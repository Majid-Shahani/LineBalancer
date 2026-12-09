import { SCHEMA_VERSION } from '../schema/limits.js';

/**
 * Normalizes an item requirement ({ itemId, tags? }) by omitting `tags` when empty.
 */
export function normalizeRequirement(req) {
  if (!req || typeof req !== 'object') {
    return { itemId: '' };
  }
  const cleanTags = Array.isArray(req.tags)
    ? req.tags.map((t) => String(t).trim()).filter(Boolean)
    : [];
  if (cleanTags.length > 0) {
    return {
      itemId: String(req.itemId || '').trim(),
      tags: Array.from(new Set(cleanTags)),
    };
  }
  return {
    itemId: String(req.itemId || '').trim(),
  };
}

function normalizeStationOp(entry) {
  const out = {
    opId: String(entry?.opId || '').trim(),
    mean: Number(entry?.mean),
    sd: Number(entry?.sd),
  };
  if (entry?.dist !== undefined && entry.dist !== '') {
    out.dist = entry.dist;
  }
  return out;
}

/**
 * Normalizes a LineBalancer JSON v2 document (Spec Rev 3, §3.5):
 * - Omits empty `tags` arrays and empty optional `transform[].consumes`
 * - Preserves `nodes.merger`, optional policies, and per-op `dist`
 * - Omits dropped v1 fields (`analysis`, `candidates`, `warmupPct`)
 * - Preserves opaque `ui` object when present
 */
export function normalizeModel(raw) {
  const doc = raw && typeof raw === 'object' ? raw : {};

  const items = Array.isArray(doc.items)
    ? doc.items.map((item) => {
        const cleanTags = Array.isArray(item.tags)
          ? Array.from(
              new Set(item.tags.map((t) => String(t).trim()).filter(Boolean))
            )
          : [];
        return cleanTags.length > 0
          ? { id: String(item.id || '').trim(), tags: cleanTags }
          : { id: String(item.id || '').trim() };
      })
    : [];

  const opsRaw = doc.operations || {};
  const operations = {
    transform: Array.isArray(opsRaw.transform)
      ? opsRaw.transform.map((op) => {
          const entry = {
            id: String(op.id || '').trim(),
            needs: normalizeRequirement(op.needs),
            output: String(op.output || '').trim(),
          };
          if (Array.isArray(op.consumes) && op.consumes.length > 0) {
            entry.consumes = op.consumes.map(normalizeRequirement);
          }
          return entry;
        })
      : [],
    tag: Array.isArray(opsRaw.tag)
      ? opsRaw.tag.map((op) => ({
          id: String(op.id || '').trim(),
          needs: normalizeRequirement(op.needs),
          adds: Array.isArray(op.adds)
            ? Array.from(
                new Set(op.adds.map((t) => String(t).trim()).filter(Boolean))
              )
            : [],
        }))
      : [],
    attach: Array.isArray(opsRaw.attach)
      ? opsRaw.attach.map((op) => ({
          id: String(op.id || '').trim(),
          needs: normalizeRequirement(op.needs),
          consumes: Array.isArray(op.consumes)
            ? op.consumes.map(normalizeRequirement)
            : [],
          adds: Array.isArray(op.adds)
            ? Array.from(
                new Set(op.adds.map((t) => String(t).trim()).filter(Boolean))
              )
            : [],
        }))
      : [],
  };

  const nodesRaw = doc.nodes || {};
  const nodes = {
    source: Array.isArray(nodesRaw.source)
      ? nodesRaw.source.map((s) => ({
          id: String(s.id || '').trim(),
          itemId: String(s.itemId || '').trim(),
          output: String(s.output || '').trim(),
        }))
      : [],
    splitter: Array.isArray(nodesRaw.splitter)
      ? nodesRaw.splitter.map((sp) => {
          const entry = {
            id: String(sp.id || '').trim(),
            input: String(sp.input || '').trim(),
            outputs: Array.isArray(sp.outputs) ? [...sp.outputs] : [],
          };
          if (sp.outputPolicy) {
            entry.outputPolicy = sp.outputPolicy;
          }
          return entry;
        })
      : [],
    merger: Array.isArray(nodesRaw.merger)
      ? nodesRaw.merger.map((mg) => {
          const entry = {
            id: String(mg.id || '').trim(),
            inputs: Array.isArray(mg.inputs) ? [...mg.inputs] : [],
            output: String(mg.output || '').trim(),
          };
          if (mg.inputPolicy) {
            entry.inputPolicy = mg.inputPolicy;
          }
          return entry;
        })
      : [],
    station: Array.isArray(nodesRaw.station)
      ? nodesRaw.station.map((st) => {
          const entry = {
            id: String(st.id || '').trim(),
            inputs: Array.isArray(st.inputs) ? [...st.inputs] : [],
            output: String(st.output || '').trim(),
          };
          if (st.inputPolicy) {
            entry.inputPolicy = st.inputPolicy;
          }
          entry.ops = (Array.isArray(st.ops) ? st.ops : []).map(
            normalizeStationOp
          );
          return entry;
        })
      : [],
    sink: Array.isArray(nodesRaw.sink)
      ? nodesRaw.sink.map((sk) => ({
          id: String(sk.id || '').trim(),
          inputs: Array.isArray(sk.inputs) ? [...sk.inputs] : [],
          needs: normalizeRequirement(sk.needs),
        }))
      : [],
    belt: Array.isArray(nodesRaw.belt)
      ? nodesRaw.belt.map((b) => ({
          id: String(b.id || '').trim(),
          from: String(b.from || '').trim(),
          to: String(b.to || '').trim(),
          travelTime: Number(b.travelTime),
          capacity: Number(b.capacity),
        }))
      : [],
  };

  const runRaw = doc.run || {};
  const run = {
    seed: Number(runRaw.seed ?? 42),
    replications: Number(runRaw.replications ?? 20),
    horizon: Number(runRaw.horizon ?? 3153600000),
    warmup: Number(runRaw.warmup ?? 63072000),
    confidence: Number(runRaw.confidence ?? 95),
  };

  const result = {
    version: doc.version !== undefined ? doc.version : SCHEMA_VERSION,
    items,
    operations,
    nodes,
    run,
  };

  if (doc.ui && typeof doc.ui === 'object' && !Array.isArray(doc.ui)) {
    result.ui = structuredClone(doc.ui);
  }

  return result;
}

export function serializeModel(model, { normalize = true } = {}) {
  return JSON.stringify(normalize ? normalizeModel(model) : model, null, 2);
}
