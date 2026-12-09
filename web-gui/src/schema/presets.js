/**
 * Spec Rev 3 Appendix B sample line (`tests/data/valid/sample_line.json`).
 * All durations and horizons are integer ticks (1 tick = 10 ms).
 */
export const SAMPLE_LINE_MODEL = {
  version: 2,
  items: [
    { id: 'raw' },
    { id: 'part', tags: ['drilled', 'bolted'] },
    { id: 'bolt' },
    { id: 'product' },
  ],
  operations: {
    transform: [
      { id: 'cut', needs: { itemId: 'raw' }, output: 'part' },
      {
        id: 'paint',
        needs: { itemId: 'part', tags: ['drilled', 'bolted'] },
        output: 'product',
      },
    ],
    tag: [{ id: 'drill', needs: { itemId: 'part' }, adds: ['drilled'] }],
    attach: [
      {
        id: 'bolt',
        needs: { itemId: 'part', tags: ['drilled'] },
        consumes: [{ itemId: 'bolt' }],
        adds: ['bolted'],
      },
    ],
  },
  nodes: {
    source: [
      { id: 'src', itemId: 'raw', output: 'b1' },
      { id: 'bolts', itemId: 'bolt', output: 'b6' },
    ],
    splitter: [
      {
        id: 'sp1',
        input: 'b1',
        outputs: ['b2', 'b3'],
        outputPolicy: 'shortestQueue',
      },
    ],
    merger: [],
    station: [
      {
        id: 's1',
        inputs: ['b2'],
        output: 'b4',
        ops: [{ opId: 'cut', mean: 3000, sd: 300 }],
      },
      {
        id: 's2',
        inputs: ['b3'],
        output: 'b5',
        ops: [{ opId: 'cut', mean: 3600, sd: 400 }],
      },
      {
        id: 's3',
        inputs: ['b4', 'b5', 'b6'],
        output: 'b7',
        inputPolicy: 'oldestFirst',
        ops: [
          { opId: 'drill', mean: 2000, sd: 200 },
          { opId: 'bolt', mean: 1500, sd: 100 },
          { opId: 'paint', mean: 2500, sd: 200 },
        ],
      },
    ],
    sink: [{ id: 'out', inputs: ['b7'], needs: { itemId: 'product' } }],
    belt: [
      { id: 'b1', from: 'src', to: 'sp1', travelTime: 200, capacity: 5 },
      { id: 'b2', from: 'sp1', to: 's1', travelTime: 200, capacity: 5 },
      { id: 'b3', from: 'sp1', to: 's2', travelTime: 200, capacity: 5 },
      { id: 'b4', from: 's1', to: 's3', travelTime: 200, capacity: 5 },
      { id: 'b5', from: 's2', to: 's3', travelTime: 200, capacity: 5 },
      { id: 'b6', from: 'bolts', to: 's3', travelTime: 200, capacity: 5 },
      { id: 'b7', from: 's3', to: 'out', travelTime: 200, capacity: 5 },
    ],
  },
  run: {
    seed: 42,
    replications: 20,
    horizon: 3153600000,
    warmup: 63072000,
    confidence: 95,
  },
  ui: {
    layout: {
      src: { x: 0, y: 120 },
    },
  },
};

/**
 * Second v2 preset showcasing Spec Rev 3 features:
 * - `nodes.merger` joining two parallel preparation lines
 * - `operations.transform[].consumes` (packaging consumes a box)
 * - `lognormal` station operation distribution
 */
export const MERGER_ASSEMBLY_LINE_MODEL = {
  version: 2,
  items: [
    { id: 'chassis_raw' },
    { id: 'chassis', tags: ['welded', 'wired', 'tested'] },
    { id: 'harness' },
    { id: 'box' },
    { id: 'finished_unit' },
  ],
  operations: {
    transform: [
      { id: 'stamp', needs: { itemId: 'chassis_raw' }, output: 'chassis' },
      {
        id: 'pack',
        needs: { itemId: 'chassis', tags: ['welded', 'wired', 'tested'] },
        consumes: [{ itemId: 'box' }],
        output: 'finished_unit',
      },
    ],
    tag: [
      { id: 'weld', needs: { itemId: 'chassis' }, adds: ['welded'] },
      {
        id: 'qa_test',
        needs: { itemId: 'chassis', tags: ['welded', 'wired'] },
        adds: ['tested'],
      },
    ],
    attach: [
      {
        id: 'wire_mount',
        needs: { itemId: 'chassis', tags: ['welded'] },
        consumes: [{ itemId: 'harness' }],
        adds: ['wired'],
      },
    ],
  },
  nodes: {
    source: [
      { id: 'src_chassis', itemId: 'chassis_raw', output: 'b_raw' },
      { id: 'src_harness', itemId: 'harness', output: 'b_har' },
      { id: 'src_box', itemId: 'box', output: 'b_box' },
    ],
    splitter: [
      {
        id: 'sp_prep',
        input: 'b_raw',
        outputs: ['b_p1', 'b_p2'],
        outputPolicy: 'roundRobin',
      },
    ],
    merger: [
      {
        id: 'mg_prep',
        inputs: ['b_m1', 'b_m2'],
        output: 'b_mid',
        inputPolicy: 'firstBlocked',
      },
    ],
    station: [
      {
        id: 'st_prep_a',
        inputs: ['b_p1'],
        output: 'b_m1',
        ops: [
          { opId: 'stamp', mean: 1800, sd: 200 },
          { opId: 'weld', mean: 2200, sd: 300, dist: 'lognormal' },
        ],
      },
      {
        id: 'st_prep_b',
        inputs: ['b_p2'],
        output: 'b_m2',
        ops: [
          { opId: 'stamp', mean: 1800, sd: 200 },
          { opId: 'weld', mean: 2200, sd: 300, dist: 'lognormal' },
        ],
      },
      {
        id: 'st_final',
        inputs: ['b_mid', 'b_har', 'b_box'],
        output: 'b_out',
        inputPolicy: 'oldestFirst',
        ops: [
          { opId: 'wire_mount', mean: 2400, sd: 250 },
          { opId: 'qa_test', mean: 1400, sd: 150, dist: 'lognormal' },
          { opId: 'pack', mean: 1200, sd: 100 },
        ],
      },
    ],
    sink: [
      {
        id: 'sink_main',
        inputs: ['b_out'],
        needs: { itemId: 'finished_unit' },
      },
    ],
    belt: [
      { id: 'b_raw', from: 'src_chassis', to: 'sp_prep', travelTime: 200, capacity: 6 },
      { id: 'b_p1', from: 'sp_prep', to: 'st_prep_a', travelTime: 200, capacity: 4 },
      { id: 'b_p2', from: 'sp_prep', to: 'st_prep_b', travelTime: 200, capacity: 4 },
      { id: 'b_m1', from: 'st_prep_a', to: 'mg_prep', travelTime: 200, capacity: 4 },
      { id: 'b_m2', from: 'st_prep_b', to: 'mg_prep', travelTime: 200, capacity: 4 },
      { id: 'b_mid', from: 'mg_prep', to: 'st_final', travelTime: 300, capacity: 6 },
      { id: 'b_har', from: 'src_harness', to: 'st_final', travelTime: 300, capacity: 8 },
      { id: 'b_box', from: 'src_box', to: 'st_final', travelTime: 300, capacity: 8 },
      { id: 'b_out', from: 'st_final', to: 'sink_main', travelTime: 200, capacity: 6 },
    ],
  },
  run: {
    seed: 101,
    replications: 20,
    horizon: 8640000,
    warmup: 172800,
    confidence: 95,
  },
  ui: {
    layout: {
      src_chassis: { x: 40, y: 80 },
      src_harness: { x: 40, y: 240 },
      src_box: { x: 40, y: 360 },
      sp_prep: { x: 200, y: 80 },
      st_prep_a: { x: 360, y: 20 },
      st_prep_b: { x: 360, y: 150 },
      mg_prep: { x: 540, y: 80 },
      st_final: { x: 720, y: 160 },
      sink_main: { x: 920, y: 160 },
    },
  },
};

export const PRESETS = [
  {
    id: 'sample-v2',
    name: 'Spec Sample Line (v2)',
    description:
      'Spec Rev 3 Appendix B line with raw & bolt sources, splitter, 3 stations, and 4 operations (ticks).',
    model: SAMPLE_LINE_MODEL,
  },
  {
    id: 'merger-assembly-v2',
    name: 'Merger & Lognormal Assembly (v2)',
    description:
      'Parallel prep stations feeding a merger, lognormal durations, and a transform operation with consumes.',
    model: MERGER_ASSEMBLY_LINE_MODEL,
  },
];
