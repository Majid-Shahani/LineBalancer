import {
  SCHEMA_VERSION,
  LIMITS,
  OUTPUT_POLICIES,
  INPUT_POLICIES,
  DISTRIBUTIONS,
  CONFIDENCE_LEVELS,
} from './limits.js';

const idSchema = {
  type: 'string',
  pattern: '^[A-Za-z][A-Za-z0-9_]{0,63}$',
};

const tagListOptionalSchema = {
  type: 'array',
  minItems: 0,
  maxItems: LIMITS.maxTagsPerItem,
  uniqueItems: true,
  items: idSchema,
};

const tagListRequiredSchema = {
  type: 'array',
  minItems: 1,
  maxItems: LIMITS.maxTagsPerItem,
  uniqueItems: true,
  items: idSchema,
};

const itemRequirementSchema = {
  type: 'object',
  required: ['itemId'],
  additionalProperties: false,
  properties: {
    itemId: idSchema,
    tags: tagListOptionalSchema,
  },
};

const stationOpEntrySchema = {
  type: 'object',
  required: ['opId', 'mean', 'sd'],
  additionalProperties: false,
  properties: {
    opId: idSchema,
    mean: { type: 'integer', minimum: 1, maximum: LIMITS.maxDuration },
    sd: { type: 'integer', minimum: 0, maximum: LIMITS.maxDuration },
    dist: { type: 'string', enum: [...DISTRIBUTIONS] },
  },
};

/**
 * LineBalancer JSON Schema v2 (Consolidated Specification Revision 3, §3.5–§3.6).
 */
export const lineSchemaV2 = {
  type: 'object',
  required: ['version', 'items', 'operations', 'nodes', 'run'],
  additionalProperties: false,
  properties: {
    version: { const: SCHEMA_VERSION },
    items: {
      type: 'array',
      minItems: 1,
      maxItems: LIMITS.maxItems,
      items: {
        type: 'object',
        required: ['id'],
        additionalProperties: false,
        properties: {
          id: idSchema,
          tags: tagListOptionalSchema,
        },
      },
    },
    operations: {
      type: 'object',
      required: ['transform', 'tag', 'attach'],
      additionalProperties: false,
      properties: {
        transform: {
          type: 'array',
          items: {
            type: 'object',
            required: ['id', 'needs', 'output'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              needs: itemRequirementSchema,
              output: idSchema,
              consumes: {
                type: 'array',
                minItems: 0,
                maxItems: LIMITS.maxConsumesPerOp,
                items: itemRequirementSchema,
              },
            },
          },
        },
        tag: {
          type: 'array',
          items: {
            type: 'object',
            required: ['id', 'needs', 'adds'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              needs: itemRequirementSchema,
              adds: tagListRequiredSchema,
            },
          },
        },
        attach: {
          type: 'array',
          items: {
            type: 'object',
            required: ['id', 'needs', 'consumes', 'adds'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              needs: itemRequirementSchema,
              consumes: {
                type: 'array',
                minItems: 1,
                maxItems: LIMITS.maxConsumesPerOp,
                items: itemRequirementSchema,
              },
              adds: tagListRequiredSchema,
            },
          },
        },
      },
    },
    nodes: {
      type: 'object',
      required: ['source', 'splitter', 'merger', 'station', 'sink', 'belt'],
      additionalProperties: false,
      properties: {
        source: {
          type: 'array',
          minItems: 1,
          items: {
            type: 'object',
            required: ['id', 'itemId', 'output'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              itemId: idSchema,
              output: idSchema,
            },
          },
        },
        splitter: {
          type: 'array',
          items: {
            type: 'object',
            required: ['id', 'input', 'outputs'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              input: idSchema,
              outputs: {
                type: 'array',
                minItems: LIMITS.minSplitterOutputs,
                maxItems: LIMITS.maxSplitterOutputs,
                uniqueItems: true,
                items: idSchema,
              },
              outputPolicy: {
                type: 'string',
                enum: [...OUTPUT_POLICIES],
              },
            },
          },
        },
        merger: {
          type: 'array',
          items: {
            type: 'object',
            required: ['id', 'inputs', 'output'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              inputs: {
                type: 'array',
                minItems: LIMITS.minMergerInputs,
                maxItems: LIMITS.maxMergerInputs,
                uniqueItems: true,
                items: idSchema,
              },
              output: idSchema,
              inputPolicy: {
                type: 'string',
                enum: [...INPUT_POLICIES],
              },
            },
          },
        },
        station: {
          type: 'array',
          maxItems: LIMITS.maxStations,
          items: {
            type: 'object',
            required: ['id', 'inputs', 'output', 'ops'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              inputs: {
                type: 'array',
                minItems: 1,
                maxItems: LIMITS.maxStationInputs,
                uniqueItems: true,
                items: idSchema,
              },
              output: idSchema,
              inputPolicy: {
                type: 'string',
                enum: [...INPUT_POLICIES],
              },
              ops: {
                type: 'array',
                minItems: 1,
                maxItems: LIMITS.maxOpsPerStation,
                items: stationOpEntrySchema,
              },
            },
          },
        },
        sink: {
          type: 'array',
          minItems: 1,
          items: {
            type: 'object',
            required: ['id', 'inputs', 'needs'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              inputs: {
                type: 'array',
                minItems: 1,
                maxItems: LIMITS.maxSinkInputs,
                uniqueItems: true,
                items: idSchema,
              },
              needs: itemRequirementSchema,
            },
          },
        },
        belt: {
          type: 'array',
          minItems: 1,
          items: {
            type: 'object',
            required: ['id', 'from', 'to', 'travelTime', 'capacity'],
            additionalProperties: false,
            properties: {
              id: idSchema,
              from: idSchema,
              to: idSchema,
              travelTime: {
                type: 'integer',
                minimum: 1,
                maximum: LIMITS.maxDuration,
              },
              capacity: {
                type: 'integer',
                minimum: 1,
                maximum: LIMITS.maxBeltCapacity,
              },
            },
          },
        },
      },
    },
    run: {
      type: 'object',
      required: ['seed', 'replications', 'horizon', 'warmup', 'confidence'],
      additionalProperties: false,
      properties: {
        seed: { type: 'integer', minimum: 0, maximum: LIMITS.maxSeed },
        replications: {
          type: 'integer',
          minimum: 1,
          maximum: LIMITS.maxReplications,
        },
        horizon: { type: 'integer', minimum: 1, maximum: LIMITS.maxHorizon },
        warmup: { type: 'integer', minimum: 0, maximum: LIMITS.maxWarmup },
        confidence: { type: 'integer', enum: [...CONFIDENCE_LEVELS] },
      },
    },
    ui: {
      type: 'object',
      additionalProperties: true,
    },
  },
};
