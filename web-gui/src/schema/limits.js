/**
 * LineBalancer Specification Rev 3 constants and time helpers (§3.1, §3.5, §3.6).
 * Kept in lockstep with `simulator/include/model.ixx`.
 */
export const SCHEMA_VERSION = 2;
export const TICK_MS = 10;
export const TICKS_PER_SECOND = 1000 / TICK_MS; // 100 ticks = 1 s

export const ID_REGEX = /^[A-Za-z][A-Za-z0-9_]{0,63}$/;

export const LIMITS = Object.freeze({
  maxBodyBytes: 2097152,
  maxIssues: 64,
  maxIdLength: 64,
  maxItems: 255,
  maxTagsPerItem: 56,
  maxOperations: 1024,
  minComponents: 3,
  maxComponents: 2048,
  maxStations: 512,
  minSplitterOutputs: 2,
  maxSplitterOutputs: 16,
  minMergerInputs: 2,
  maxMergerInputs: 16,
  maxStationInputs: 16,
  maxSinkInputs: 16,
  maxOpsPerStation: 32,
  maxConsumesPerOp: 7,
  maxSlotsPerStation: 8,
  maxBeltCapacity: 64,
  maxDuration: 8640000, // 1 day in ticks
  maxHorizon: 3153600000, // 365 days in ticks
  maxWarmup: 1576800000, // half of maxHorizon
  maxReplications: 1000,
  maxSeed: 9007199254740991, // 2^53 - 1
  maxStates: 4096,
  maxBuckets: 256,
});

export const OUTPUT_POLICIES = Object.freeze([
  'shortestQueue',
  'roundRobin',
  'random',
  'fillFirst',
]);

export const INPUT_POLICIES = Object.freeze([
  'firstBlocked',
  'oldestFirst',
  'roundRobin',
  'priority',
]);

export const DISTRIBUTIONS = Object.freeze(['normal', 'lognormal']);

export const CONFIDENCE_LEVELS = Object.freeze([90, 95, 99]);

export function ticksToSeconds(ticks, tickMs = TICK_MS) {
  return (Number(ticks) * tickMs) / 1000;
}

export function secondsToTicks(seconds, tickMs = TICK_MS) {
  return Math.round((Number(seconds) * 1000) / tickMs);
}

export function formatSecondsFromTicks(ticks, tickMs = TICK_MS) {
  if (ticks === null || ticks === undefined || Number.isNaN(Number(ticks))) {
    return '—';
  }
  const sec = ticksToSeconds(ticks, tickMs);
  if (sec >= 86400) {
    const days = sec / 86400;
    return `${sec.toLocaleString(undefined, { maximumFractionDigits: 2 })} s (${days.toFixed(1)} d)`;
  }
  if (sec >= 3600) {
    const hours = sec / 3600;
    return `${sec.toLocaleString(undefined, { maximumFractionDigits: 2 })} s (${hours.toFixed(1)} h)`;
  }
  return `${sec.toLocaleString(undefined, { maximumFractionDigits: 2 })} s`;
}
