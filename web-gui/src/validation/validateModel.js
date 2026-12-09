import Ajv from 'ajv';
import { lineSchemaV2 } from '../schema/lineSchemaV2.js';
import { LIMITS, SCHEMA_VERSION } from '../schema/limits.js';

const ajv = new Ajv({ allErrors: true, verbose: false });
const validateSchema = ajv.compile(lineSchemaV2);

// Abramowitz & Stegun 7.1.26 erf approximation (max error < 1.5e-7)
function erf(x) {
  const sign = x < 0 ? -1 : 1;
  const ax = Math.abs(x);
  const t = 1 / (1 + 0.3275911 * ax);
  const y =
    1 -
    (((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) *
      t +
      0.254829592) *
      t) *
      Math.exp(-ax * ax);
  return sign * y;
}

function normalCdf(z) {
  return 0.5 * (1 + erf(z / Math.SQRT2));
}

function normalPdf(z) {
  return Math.exp(-0.5 * z * z) / Math.sqrt(2 * Math.PI);
}

/**
 * Truncated distribution effective mean on [1, LIMITS.maxDuration] (Spec §8.3–§8.4).
 */
export function computeEffectiveMean(dist, mean, sd) {
  if (!sd || sd <= 0) return mean;
  const lo = 1;
  const hi = LIMITS.maxDuration;

  if (dist === 'lognormal') {
    const cv2 = (sd / mean) * (sd / mean);
    const sigma2 = Math.log(1 + cv2);
    const sigma = Math.sqrt(sigma2);
    const mu = Math.log(mean) - 0.5 * sigma2;
    const zLo = (Math.log(lo) - mu) / sigma;
    const zHi = (Math.log(hi) - mu) / sigma;
    const mass = normalCdf(zHi) - normalCdf(zLo);
    if (mass <= 1e-12) return mean;
    const num = normalCdf(zHi - sigma) - normalCdf(zLo - sigma);
    return (Math.exp(mu + 0.5 * sigma2) * num) / mass;
  }

  // Normal truncated to [lo, hi]
  const a = (lo - mean) / sd;
  const b = (hi - mean) / sd;
  const mass = normalCdf(b) - normalCdf(a);
  if (mass <= 1e-12) return mean;
  return mean + (sd * (normalPdf(a) - normalPdf(b))) / mass;
}

function mapAjvError(err) {
  const basePath = err.instancePath || '';
  switch (err.keyword) {
    case 'const':
      return {
        tier: 'schema',
        code: 'unsupported_version',
        category: 'Schema',
        path: basePath || '/version',
        message: `version must equal ${SCHEMA_VERSION}.`,
      };
    case 'additionalProperties': {
      const key = err.params?.additionalProperty || '';
      return {
        tier: 'schema',
        code: 'unknown_key',
        category: 'Schema',
        path: `${basePath}/${key}`,
        message: `Unknown key "${key}" at ${basePath || '/'}.`,
      };
    }
    case 'required': {
      const key = err.params?.missingProperty || '';
      return {
        tier: 'schema',
        code: 'missing_key',
        category: 'Schema',
        path: `${basePath}/${key}`,
        message: `Missing required key "${key}" at ${basePath || '/'}.`,
      };
    }
    case 'type':
      return {
        tier: 'schema',
        code: 'wrong_type',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} ${err.message}.`,
      };
    case 'minimum':
    case 'maximum':
      return {
        tier: 'schema',
        code: 'out_of_range',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} ${err.message}.`,
      };
    case 'pattern':
      return {
        tier: 'schema',
        code: 'bad_id',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} must match ^[A-Za-z][A-Za-z0-9_]{0,63}$.`,
      };
    case 'enum':
      return {
        tier: 'schema',
        code: 'bad_enum',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} ${err.message} (${(err.params?.allowedValues || []).join(', ')}).`,
      };
    case 'minItems':
      return {
        tier: 'schema',
        code: 'too_few',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} ${err.message}.`,
      };
    case 'maxItems':
      return {
        tier: 'schema',
        code: 'too_many',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} ${err.message}.`,
      };
    case 'uniqueItems': {
      const dupIdx = err.params?.j ?? err.params?.i ?? 0;
      return {
        tier: 'schema',
        code: 'duplicate_entry',
        category: 'Schema',
        path: `${basePath}/${dupIdx}`,
        message: `Duplicate entry in ${basePath || '/'} at index ${dupIdx}.`,
      };
    }
    default:
      return {
        tier: 'schema',
        code: 'wrong_type',
        category: 'Schema',
        path: basePath || '/',
        message: `${basePath || '/'} ${err.message || 'invalid value'}.`,
      };
  }
}

/**
 * Validates a LineBalancer JSON v2 document against Spec Rev 3:
 * - Tier 1 (Structure): Schema version short-circuit, AJV v2 schema, and cross-array totals
 * - Tier 2 (Semantics P1–P8): ID namespaces, wiring & port-belt agreement (incl. merger),
 *   DAG acyclicity, item/tag/op references, transform_same_type, sink_mismatch,
 *   station recipes & slots, state reachability & routing, warmup <= horizon/2,
 *   and §4.10 duration warnings (`mean_shift`, `high_cv_normal`).
 */
export function validateModel(rawModel) {
  const schemaErrors = [];
  const domainErrors = [];
  const warnings = [];

  const finish = () => {
    const allErrors = [...schemaErrors, ...domainErrors];
    return {
      isValid: allErrors.length === 0,
      schemaErrors,
      domainErrors,
      warnings,
      allErrors,
    };
  };

  if (!rawModel || typeof rawModel !== 'object' || Array.isArray(rawModel)) {
    schemaErrors.push({
      tier: 'schema',
      code: 'wrong_type',
      category: 'Schema',
      path: '/',
      message: 'Root document must be a JSON object.',
    });
    return finish();
  }

  // Spec §3.1: check `version` first; if wrong version, stop immediately.
  if (!Object.prototype.hasOwnProperty.call(rawModel, 'version')) {
    schemaErrors.push({
      tier: 'schema',
      code: 'missing_key',
      category: 'Schema',
      path: '/version',
      message: 'Missing required key "version".',
    });
    return finish();
  }
  if (
    typeof rawModel.version !== 'number' ||
    !Number.isInteger(rawModel.version)
  ) {
    schemaErrors.push({
      tier: 'schema',
      code: 'wrong_type',
      category: 'Schema',
      path: '/version',
      message: '/version must be an integer.',
    });
    return finish();
  }
  if (rawModel.version !== SCHEMA_VERSION) {
    schemaErrors.push({
      tier: 'schema',
      code: 'unsupported_version',
      category: 'Schema',
      path: '/version',
      message: `Unsupported schema version ${rawModel.version}; expected ${SCHEMA_VERSION}.`,
    });
    return finish();
  }

  // Tier 1: AJV JSON Schema v2 validation (against raw document so unknown keys aren't stripped)
  const valid = validateSchema(rawModel);
  if (!valid && Array.isArray(validateSchema.errors)) {
    const seen = new Set();
    for (const err of validateSchema.errors) {
      const mapped = mapAjvError(err);
      const dedupKey = `${mapped.code}|${mapped.path}`;
      if (!seen.has(dedupKey)) {
        seen.add(dedupKey);
        schemaErrors.push(mapped);
      }
    }
  }

  // Cross-array structural limits (§3.5, §3.6)
  const opsObj = rawModel.operations;
  if (
    opsObj &&
    typeof opsObj === 'object' &&
    Array.isArray(opsObj.transform) &&
    Array.isArray(opsObj.tag) &&
    Array.isArray(opsObj.attach)
  ) {
    const totalOps =
      opsObj.transform.length + opsObj.tag.length + opsObj.attach.length;
    if (totalOps > LIMITS.maxOperations) {
      schemaErrors.push({
        tier: 'schema',
        code: 'too_many',
        category: 'Schema',
        path: '/operations',
        message: `Total operations (${totalOps}) exceeds maximum ${LIMITS.maxOperations}.`,
      });
    }
  }

  const nodesObj = rawModel.nodes;
  const nodeKinds = ['source', 'splitter', 'merger', 'station', 'sink', 'belt'];
  if (
    nodesObj &&
    typeof nodesObj === 'object' &&
    nodeKinds.every((k) => Array.isArray(nodesObj[k]))
  ) {
    const totalComps = nodeKinds.reduce((sum, k) => sum + nodesObj[k].length, 0);
    if (totalComps < LIMITS.minComponents) {
      schemaErrors.push({
        tier: 'schema',
        code: 'too_few',
        category: 'Schema',
        path: '/nodes',
        message: `Total components (${totalComps}) is below minimum ${LIMITS.minComponents}.`,
      });
    } else if (totalComps > LIMITS.maxComponents) {
      schemaErrors.push({
        tier: 'schema',
        code: 'too_many',
        category: 'Schema',
        path: '/nodes',
        message: `Total components (${totalComps}) exceeds maximum ${LIMITS.maxComponents}.`,
      });
    }
  }

  // Stop after structure phase if any Tier 1 error exists (Spec §3.4).
  if (schemaErrors.length > 0) {
    return finish();
  }

  const pushDomain = (code, category, path, message) => {
    domainErrors.push({ tier: 'domain', code, category, path, message });
  };

  // --- P1: Unique IDs per namespace (items, operations, nodes+belts) ---
  const itemMap = new Map(); // id -> { idx, tagIndex: Map<tag, bit> }
  rawModel.items.forEach((item, idx) => {
    if (itemMap.has(item.id)) {
      pushDomain(
        'duplicate_id',
        'Items Namespace',
        `/items/${idx}/id`,
        `Duplicate item ID "${item.id}".`
      );
    } else {
      const tagIndex = new Map();
      (item.tags || []).forEach((t, bi) => tagIndex.set(t, bi));
      itemMap.set(item.id, { idx, tagIndex });
    }
  });

  const opMap = new Map(); // id -> { kind, idx, op }
  for (const kind of ['transform', 'tag', 'attach']) {
    rawModel.operations[kind].forEach((op, idx) => {
      if (opMap.has(op.id)) {
        const prev = opMap.get(op.id);
        pushDomain(
          'duplicate_id',
          'Operations Namespace',
          `/operations/${kind}/${idx}/id`,
          `Duplicate operation ID "${op.id}" (already declared in operations.${prev.kind}).`
        );
      } else {
        opMap.set(op.id, { kind, idx, op });
      }
    });
  }

  const nodeMap = new Map(); // id -> { kind, idx, entry }
  for (const kind of nodeKinds) {
    rawModel.nodes[kind].forEach((entry, idx) => {
      if (nodeMap.has(entry.id)) {
        const prev = nodeMap.get(entry.id);
        pushDomain(
          'duplicate_id',
          'Nodes Namespace',
          `/nodes/${kind}/${idx}/id`,
          `Duplicate node/belt ID "${entry.id}" (already declared in nodes.${prev.kind}).`
        );
      } else {
        nodeMap.set(entry.id, { kind, idx, entry });
      }
    });
  }

  if (domainErrors.length > 0) return finish();

  // --- P2: Wiring & bidirectional port-belt agreement (including merger) ---
  const beltProducerClaim = new Map(); // beltId -> nodeId
  const beltConsumerClaim = new Map(); // beltId -> nodeId

  const claimBelt = (beltId, nodeId, isProducer, path) => {
    const ref = nodeMap.get(beltId);
    if (!ref) {
      pushDomain(
        'unknown_reference',
        'Port-Belt Agreement',
        path,
        `Node "${nodeId}" references unknown belt "${beltId}".`
      );
      return;
    }
    if (ref.kind !== 'belt') {
      pushDomain(
        'wrong_kind_reference',
        'Port-Belt Agreement',
        path,
        `Node "${nodeId}" references "${beltId}" (${ref.kind}), expected a belt.`
      );
      return;
    }
    const map = isProducer ? beltProducerClaim : beltConsumerClaim;
    if (map.has(beltId)) {
      pushDomain(
        'belt_claimed_twice',
        'Port-Belt Agreement',
        path,
        `Belt "${beltId}" is already claimed as ${isProducer ? 'an output' : 'an input'} by "${map.get(beltId)}".`
      );
      return;
    }
    map.set(beltId, nodeId);
  };

  rawModel.nodes.source.forEach((s, i) =>
    claimBelt(s.output, s.id, true, `/nodes/source/${i}/output`)
  );
  rawModel.nodes.splitter.forEach((sp, i) => {
    claimBelt(sp.input, sp.id, false, `/nodes/splitter/${i}/input`);
    sp.outputs.forEach((b, j) =>
      claimBelt(b, sp.id, true, `/nodes/splitter/${i}/outputs/${j}`)
    );
  });
  rawModel.nodes.merger.forEach((mg, i) => {
    mg.inputs.forEach((b, j) =>
      claimBelt(b, mg.id, false, `/nodes/merger/${i}/inputs/${j}`)
    );
    claimBelt(mg.output, mg.id, true, `/nodes/merger/${i}/output`);
  });
  rawModel.nodes.station.forEach((st, i) => {
    st.inputs.forEach((b, j) =>
      claimBelt(b, st.id, false, `/nodes/station/${i}/inputs/${j}`)
    );
    claimBelt(st.output, st.id, true, `/nodes/station/${i}/output`);
  });
  rawModel.nodes.sink.forEach((sk, i) => {
    sk.inputs.forEach((b, j) =>
      claimBelt(b, sk.id, false, `/nodes/sink/${i}/inputs/${j}`)
    );
  });

  rawModel.nodes.belt.forEach((b, i) => {
    const fromRef = nodeMap.get(b.from);
    const toRef = nodeMap.get(b.to);
    let fromOk = true;
    let toOk = true;

    if (!fromRef) {
      pushDomain(
        'unknown_reference',
        'Port-Belt Agreement',
        `/nodes/belt/${i}/from`,
        `Belt "${b.id}" references unknown producer "${b.from}".`
      );
      fromOk = false;
    } else if (fromRef.kind === 'sink' || fromRef.kind === 'belt') {
      pushDomain(
        'wrong_kind_reference',
        'Port-Belt Agreement',
        `/nodes/belt/${i}/from`,
        `Belt "${b.id}" producer "${b.from}" is a ${fromRef.kind} and cannot emit items.`
      );
      fromOk = false;
    }

    if (!toRef) {
      pushDomain(
        'unknown_reference',
        'Port-Belt Agreement',
        `/nodes/belt/${i}/to`,
        `Belt "${b.id}" references unknown consumer "${b.to}".`
      );
      toOk = false;
    } else if (toRef.kind === 'source' || toRef.kind === 'belt') {
      pushDomain(
        'wrong_kind_reference',
        'Port-Belt Agreement',
        `/nodes/belt/${i}/to`,
        `Belt "${b.id}" consumer "${b.to}" is a ${toRef.kind} and cannot accept items.`
      );
      toOk = false;
    }

    if (fromOk && toOk && b.from === b.to) {
      pushDomain(
        'belt_self_loop',
        'Port-Belt Agreement',
        `/nodes/belt/${i}`,
        `Belt "${b.id}" connects "${b.from}" to itself.`
      );
      return;
    }

    if (fromOk) {
      const claimant = beltProducerClaim.get(b.id);
      if (!claimant) {
        pushDomain(
          'belt_not_listed_by_producer',
          'Port-Belt Agreement',
          `/nodes/belt/${i}/from`,
          `Belt "${b.id}" claims from="${b.from}", but no producer lists it.`
        );
      } else if (claimant !== b.from) {
        pushDomain(
          'belt_endpoint_mismatch',
          'Port-Belt Agreement',
          `/nodes/belt/${i}/from`,
          `Belt "${b.id}" has from="${b.from}", but "${claimant}" lists it as an output.`
        );
      }
    }

    if (toOk) {
      const claimant = beltConsumerClaim.get(b.id);
      if (!claimant) {
        pushDomain(
          'belt_not_listed_by_consumer',
          'Port-Belt Agreement',
          `/nodes/belt/${i}/to`,
          `Belt "${b.id}" claims to="${b.to}", but no consumer lists it.`
        );
      } else if (claimant !== b.to) {
        pushDomain(
          'belt_endpoint_mismatch',
          'Port-Belt Agreement',
          `/nodes/belt/${i}/to`,
          `Belt "${b.id}" has to="${b.to}", but "${claimant}" lists it as an input.`
        );
      }
    }
  });

  if (domainErrors.length > 0) return finish();

  // --- P3: Acyclicity & topological sort (Kahn's algorithm) ---
  const nonBeltKinds = ['source', 'splitter', 'merger', 'station', 'sink'];
  const allNonBelt = [];
  const inDeg = new Map();
  const adj = new Map();
  for (const kind of nonBeltKinds) {
    rawModel.nodes[kind].forEach((entry, idx) => {
      allNonBelt.push({ id: entry.id, kind, idx, entry });
      inDeg.set(entry.id, 0);
      adj.set(entry.id, []);
    });
  }
  for (const b of rawModel.nodes.belt) {
    adj.get(b.from).push(b.to);
    inDeg.set(b.to, inDeg.get(b.to) + 1);
  }

  const queue = [];
  for (const node of allNonBelt) {
    if (inDeg.get(node.id) === 0) queue.push(node);
  }
  const topo = [];
  for (let qi = 0; qi < queue.length; qi++) {
    const u = queue[qi];
    topo.push(u);
    for (const vId of adj.get(u.id)) {
      const d = inDeg.get(vId) - 1;
      inDeg.set(vId, d);
      if (d === 0) {
        const ref = nodeMap.get(vId);
        queue.push({ id: vId, kind: ref.kind, idx: ref.idx, entry: ref.entry });
      }
    }
  }

  if (topo.length < allNonBelt.length) {
    for (const node of allNonBelt) {
      if (inDeg.get(node.id) > 0) {
        pushDomain(
          'graph_cycle',
          'Layout Acyclicity',
          `/nodes/${node.kind}/${node.idx}`,
          `Node "${node.id}" is part of or blocked by a cycle in the layout.`
        );
      }
    }
    return finish();
  }

  // --- P4: Items, Tags, Operations, TransformSameType, SinkMismatch ---
  const resolveRequirement = (req, basePath) => {
    const itemInfo = itemMap.get(req.itemId);
    if (!itemInfo) {
      pushDomain(
        'unknown_item',
        'Item Reference',
        `${basePath}/itemId`,
        `Unknown item "${req.itemId}".`
      );
      return null;
    }
    let mask = 0n;
    let ok = true;
    (req.tags || []).forEach((tag, ti) => {
      const bit = itemInfo.tagIndex.get(tag);
      if (bit === undefined) {
        pushDomain(
          'unknown_tag',
          'Tag Reference',
          `${basePath}/tags/${ti}`,
          `Tag "${tag}" is not declared on item "${req.itemId}".`
        );
        ok = false;
      } else {
        mask |= 1n << BigInt(bit);
      }
    });
    return ok ? { itemId: req.itemId, mask } : null;
  };

  const resolvedOps = new Map(); // opId -> { kind, needs, consumes, output?, addsMask? }

  rawModel.operations.transform.forEach((op, i) => {
    const needs = resolveRequirement(
      op.needs,
      `/operations/transform/${i}/needs`
    );
    const consumes = [];
    (op.consumes || []).forEach((c, ci) => {
      const rc = resolveRequirement(
        c,
        `/operations/transform/${i}/consumes/${ci}`
      );
      if (rc) consumes.push(rc);
    });
    const outInfo = itemMap.get(op.output);
    if (!outInfo) {
      pushDomain(
        'unknown_item',
        'Item Reference',
        `/operations/transform/${i}/output`,
        `Transform "${op.id}" outputs unknown item "${op.output}".`
      );
    } else if (op.output === op.needs.itemId) {
      pushDomain(
        'transform_same_type',
        'Operation Semantics',
        `/operations/transform/${i}/output`,
        `Transform "${op.id}" output "${op.output}" must differ from input "${op.needs.itemId}".`
      );
    }
    if (needs && outInfo && op.output !== op.needs.itemId) {
      resolvedOps.set(op.id, {
        kind: 'transform',
        needs,
        consumes,
        output: op.output,
      });
    }
  });

  rawModel.operations.tag.forEach((op, i) => {
    const needs = resolveRequirement(op.needs, `/operations/tag/${i}/needs`);
    const itemInfo = itemMap.get(op.needs.itemId);
    let addsMask = 0n;
    if (itemInfo) {
      op.adds.forEach((tag, ti) => {
        const bit = itemInfo.tagIndex.get(tag);
        if (bit === undefined) {
          pushDomain(
            'unknown_tag',
            'Tag Reference',
            `/operations/tag/${i}/adds/${ti}`,
            `Tag operation "${op.id}" adds undeclared tag "${tag}" on item "${op.needs.itemId}".`
          );
        } else {
          addsMask |= 1n << BigInt(bit);
        }
      });
    }
    if (needs) {
      resolvedOps.set(op.id, { kind: 'tag', needs, consumes: [], addsMask });
    }
  });

  rawModel.operations.attach.forEach((op, i) => {
    const needs = resolveRequirement(
      op.needs,
      `/operations/attach/${i}/needs`
    );
    const consumes = [];
    op.consumes.forEach((c, ci) => {
      const rc = resolveRequirement(
        c,
        `/operations/attach/${i}/consumes/${ci}`
      );
      if (rc) consumes.push(rc);
    });
    const itemInfo = itemMap.get(op.needs.itemId);
    let addsMask = 0n;
    if (itemInfo) {
      op.adds.forEach((tag, ti) => {
        const bit = itemInfo.tagIndex.get(tag);
        if (bit === undefined) {
          pushDomain(
            'unknown_tag',
            'Tag Reference',
            `/operations/attach/${i}/adds/${ti}`,
            `Attach operation "${op.id}" adds undeclared tag "${tag}" on item "${op.needs.itemId}".`
          );
        } else {
          addsMask |= 1n << BigInt(bit);
        }
      });
    }
    if (needs) {
      resolvedOps.set(op.id, { kind: 'attach', needs, consumes, addsMask });
    }
  });

  rawModel.nodes.source.forEach((s, i) => {
    if (!itemMap.has(s.itemId)) {
      pushDomain(
        'unknown_item',
        'Item Reference',
        `/nodes/source/${i}/itemId`,
        `Source "${s.id}" emits unknown item "${s.itemId}".`
      );
    }
  });

  rawModel.nodes.station.forEach((st, i) => {
    st.ops.forEach((entry, j) => {
      if (!opMap.has(entry.opId)) {
        pushDomain(
          'unknown_operation',
          'Operation Reference',
          `/nodes/station/${i}/ops/${j}/opId`,
          `Station "${st.id}" references unknown operation "${entry.opId}".`
        );
      }
    });
  });

  let firstSinkReq = null;
  let firstSinkId = null;
  rawModel.nodes.sink.forEach((sk, i) => {
    const r = resolveRequirement(sk.needs, `/nodes/sink/${i}/needs`);
    if (r) {
      if (!firstSinkReq) {
        firstSinkReq = r;
        firstSinkId = sk.id;
      } else if (
        r.itemId !== firstSinkReq.itemId ||
        r.mask !== firstSinkReq.mask
      ) {
        pushDomain(
          'sink_mismatch',
          'Sink Requirement',
          `/nodes/sink/${i}/needs`,
          `Sink "${sk.id}" requirement differs from sink "${firstSinkId}".`
        );
      }
    }
  });

  if (domainErrors.length > 0) return finish();

  // --- P5: Station recipes & slot counts (§4.6) ---
  const stationRecipes = new Map(); // stationId -> { slots, outType, addedMask, transformed }

  rawModel.nodes.station.forEach((st, i) => {
    let baseType = null;
    let baseReqMask = 0n;
    let curType = null;
    let addedMask = 0n;
    let transformed = false;
    const extraSlots = [];

    st.ops.forEach((entry, j) => {
      const op = resolvedOps.get(entry.opId);
      if (!op) return;
      if (j === 0) {
        baseType = op.needs.itemId;
        baseReqMask = op.needs.mask;
        curType = baseType;
      } else {
        if (op.needs.itemId !== curType) {
          pushDomain(
            'recipe_type_mismatch',
            'Station Recipe',
            `/nodes/station/${i}/ops/${j}`,
            `Operation "${entry.opId}" expects "${op.needs.itemId}", but current item type is "${curType}".`
          );
          return;
        }
        const missing = op.needs.mask & ~addedMask;
        if (missing !== 0n) {
          if (transformed) {
            pushDomain(
              'recipe_unsatisfiable',
              'Station Recipe',
              `/nodes/station/${i}/ops/${j}`,
              `Operation "${entry.opId}" requires tags on "${curType}" that cannot be present after an earlier transform.`
            );
          } else {
            baseReqMask |= missing;
          }
        }
      }

      for (const c of op.consumes) {
        extraSlots.push(c);
      }

      if (op.kind === 'transform') {
        curType = op.output;
        addedMask = 0n;
        transformed = true;
      } else {
        addedMask |= op.addsMask;
      }
    });

    const slots = [{ itemId: baseType, mask: baseReqMask }, ...extraSlots];
    if (slots.length > LIMITS.maxSlotsPerStation) {
      pushDomain(
        'too_many_slots',
        'Station Recipe',
        `/nodes/station/${i}/ops`,
        `Station "${st.id}" requires ${slots.length} input slots (max ${LIMITS.maxSlotsPerStation}).`
      );
    }

    stationRecipes.set(st.id, {
      slots,
      outType: curType,
      addedMask,
      transformed,
    });
  });

  if (domainErrors.length > 0) return finish();

  // --- P6: State reachability & routing (§4.7) ---
  const stateKey = (itemId, mask) => `${itemId}:${mask.toString(16)}`;
  const globalStates = new Set();
  let tooManyStatesHit = false;

  const registerState = (itemId, mask) => {
    const k = stateKey(itemId, mask);
    if (!globalStates.has(k)) {
      globalStates.add(k);
      if (globalStates.size > LIMITS.maxStates) {
        if (!tooManyStatesHit) {
          tooManyStatesHit = true;
          pushDomain(
            'too_many_states',
            'State Reachability',
            '/nodes',
            `Reachable state space exceeds maximum ${LIMITS.maxStates} states.`
          );
        }
        return false;
      }
    }
    return true;
  };

  const beltStates = new Map(); // beltId -> Map<key, { itemId, mask }>
  const beltIndex = new Map();
  rawModel.nodes.belt.forEach((b, i) => {
    beltStates.set(b.id, new Map());
    beltIndex.set(b.id, i);
  });

  const addBeltState = (beltId, itemId, mask) => {
    if (!registerState(itemId, mask)) return false;
    const k = stateKey(itemId, mask);
    beltStates.get(beltId).set(k, { itemId, mask });
    return true;
  };

  const matchesReq = (st, req) =>
    st.itemId === req.itemId && (st.mask & req.mask) === req.mask;

  const unroutableBelts = new Set();
  const stationSlotFed = new Map(); // stationId -> boolean[]
  let finalStateReached = false;

  for (const node of topo) {
    if (tooManyStatesHit) break;
    if (node.kind === 'source') {
      addBeltState(node.entry.output, node.entry.itemId, 0n);
    } else if (node.kind === 'splitter') {
      const inMap = beltStates.get(node.entry.input);
      for (const outB of node.entry.outputs) {
        const dst = beltStates.get(outB);
        for (const [k, st] of inMap.entries()) {
          dst.set(k, st);
        }
      }
    } else if (node.kind === 'merger') {
      const dst = beltStates.get(node.entry.output);
      for (const inB of node.entry.inputs) {
        for (const [k, st] of beltStates.get(inB).entries()) {
          dst.set(k, st);
        }
      }
    } else if (node.kind === 'station') {
      const recipe = stationRecipes.get(node.id);
      const fed = recipe.slots.map(() => false);
      const slot0States = [];

      for (const inB of node.entry.inputs) {
        for (const st of beltStates.get(inB).values()) {
          let matchedAny = false;
          recipe.slots.forEach((slot, si) => {
            if (matchesReq(st, slot)) {
              matchedAny = true;
              fed[si] = true;
              if (si === 0) slot0States.push(st);
            }
          });
          if (!matchedAny && !unroutableBelts.has(inB)) {
            unroutableBelts.add(inB);
            pushDomain(
              'unroutable_state',
              'State Routing',
              `/nodes/belt/${beltIndex.get(inB)}`,
              `Belt "${inB}" delivers state "${st.itemId}" which no slot of station "${node.id}" can consume.`
            );
          }
        }
      }

      stationSlotFed.set(node.id, fed);
      if (fed.every(Boolean)) {
        for (const st0 of slot0States) {
          const outMask = recipe.transformed
            ? recipe.addedMask
            : st0.mask | recipe.addedMask;
          if (!addBeltState(node.entry.output, recipe.outType, outMask)) {
            break;
          }
        }
      }
    } else if (node.kind === 'sink') {
      for (const inB of node.entry.inputs) {
        for (const st of beltStates.get(inB).values()) {
          if (matchesReq(st, firstSinkReq)) {
            finalStateReached = true;
          } else if (!unroutableBelts.has(inB)) {
            unroutableBelts.add(inB);
            pushDomain(
              'unroutable_state',
              'State Routing',
              `/nodes/belt/${beltIndex.get(inB)}`,
              `Belt "${inB}" delivers state "${st.itemId}" which does not satisfy sink "${node.id}".`
            );
          }
        }
      }
    }
  }

  if (!tooManyStatesHit) {
    if (!finalStateReached && unroutableBelts.size === 0) {
      pushDomain(
        'sink_unreachable',
        'State Routing',
        '/nodes/sink',
        'No reachable state satisfies the sink requirement.'
      );
    }
    rawModel.nodes.station.forEach((st, i) => {
      const fed = stationSlotFed.get(st.id) || [];
      if (fed.some((f) => !f)) {
        pushDomain(
          'slot_unsatisfiable',
          'State Routing',
          `/nodes/station/${i}/inputs`,
          `One or more input slots of station "${st.id}" cannot be satisfied by any incoming belt.`
        );
      }
    });
  }

  // --- P7: Warm-up <= floor(horizon / 2) (§4.9) ---
  const maxWarmupForHorizon = Math.floor(rawModel.run.horizon / 2);
  if (rawModel.run.warmup > maxWarmupForHorizon) {
    pushDomain(
      'warmup_too_long',
      'Run Settings',
      '/run/warmup',
      `Warm-up (${rawModel.run.warmup} ticks) exceeds half the horizon (${maxWarmupForHorizon} ticks).`
    );
  }

  // --- P8: Duration truncation & CV warnings (§4.10) ---
  if (domainErrors.length === 0) {
    rawModel.nodes.station.forEach((st, i) => {
      st.ops.forEach((entry, j) => {
        const dist = entry.dist || 'normal';
        if (entry.sd > 0) {
          const effMean = computeEffectiveMean(dist, entry.mean, entry.sd);
          if (Math.abs(effMean - entry.mean) / entry.mean > 0.01) {
            warnings.push({
              tier: 'warning',
              code: 'mean_shift',
              category: 'Mean Shift',
              path: `/nodes/station/${i}/ops/${j}`,
              message: `Truncation shifted mean of "${entry.opId}" on "${st.id}" from ${entry.mean} to ${effMean.toFixed(1)} ticks (>1%).`,
            });
          }
          if (dist === 'normal' && entry.sd > 0.3 * entry.mean) {
            warnings.push({
              tier: 'warning',
              code: 'high_cv_normal',
              category: 'High CV Normal',
              path: `/nodes/station/${i}/ops/${j}`,
              message: `Normal op "${entry.opId}" on "${st.id}" has sd (${entry.sd}) > 0.3 × mean (${entry.mean}); consider lognormal.`,
            });
          }
        }
      });
    });
  }

  return finish();
}
