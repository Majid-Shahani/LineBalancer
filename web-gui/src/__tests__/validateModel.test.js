import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { describe, it, expect } from 'vitest';
import {
  SAMPLE_LINE_MODEL,
  MERGER_ASSEMBLY_LINE_MODEL,
} from '../schema/presets.js';
import { normalizeModel } from '../utils/serializer.js';
import { validateModel } from '../validation/validateModel.js';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const SHARED_DATA_DIR = path.resolve(__dirname, '../../../tests/data');

function listFixtures(dir) {
  return fs
    .readdirSync(dir)
    .filter((name) => name.endsWith('.json') && !name.endsWith('.expect.json'))
    .sort()
    .map((name) => path.join(dir, name));
}

describe('LineBalancer Spec Rev 3 — Serializer & Validator v2', () => {
  it('validates the Spec v2 SAMPLE_LINE_MODEL with zero errors and zero warnings', () => {
    const res = validateModel(SAMPLE_LINE_MODEL);
    expect(res.isValid).toBe(true);
    expect(res.schemaErrors).toHaveLength(0);
    expect(res.domainErrors).toHaveLength(0);
    expect(res.warnings).toHaveLength(0);
  });

  it('validates MERGER_ASSEMBLY_LINE_MODEL (merger, transform.consumes, lognormal)', () => {
    const res = validateModel(MERGER_ASSEMBLY_LINE_MODEL);
    expect(res.isValid).toBe(true);
    expect(res.allErrors).toHaveLength(0);
  });

  it('omits empty tags and empty transform consumes during normalization, while preserving v2 fields', () => {
    const copy = structuredClone(MERGER_ASSEMBLY_LINE_MODEL);
    copy.items[0].tags = [];
    copy.operations.transform[0].needs.tags = [];
    copy.operations.transform[0].consumes = [];
    copy.analysis = { probes: true };
    const normalized = normalizeModel(copy);

    expect(normalized.version).toBe(2);
    expect('tags' in normalized.items[0]).toBe(false);
    expect('tags' in normalized.operations.transform[0].needs).toBe(false);
    expect('consumes' in normalized.operations.transform[0]).toBe(false);
    expect(normalized.operations.transform[1].consumes).toHaveLength(1);
    expect(normalized.nodes.merger).toHaveLength(1);
    expect(normalized.nodes.station[0].ops[1].dist).toBe('lognormal');
    expect('analysis' in normalized).toBe(false);
  });

  it('rejects dropped v1 fields (version 1, analysis, candidates, warmupPct)', () => {
    const v1 = structuredClone(SAMPLE_LINE_MODEL);
    v1.version = 1;
    const rV1 = validateModel(v1);
    expect(rV1.isValid).toBe(false);
    expect(rV1.schemaErrors).toEqual([
      expect.objectContaining({
        code: 'unsupported_version',
        path: '/version',
      }),
    ]);

    const withAnalysis = structuredClone(SAMPLE_LINE_MODEL);
    withAnalysis.analysis = { probes: true };
    expect(
      validateModel(withAnalysis).schemaErrors.some(
        (e) => e.code === 'unknown_key' && e.path === '/analysis'
      )
    ).toBe(true);

    const withCandidates = structuredClone(SAMPLE_LINE_MODEL);
    withCandidates.nodes.station[0].candidates = [];
    expect(
      validateModel(withCandidates).schemaErrors.some(
        (e) =>
          e.code === 'unknown_key' && e.path === '/nodes/station/0/candidates'
      )
    ).toBe(true);

    const withWarmupPct = structuredClone(SAMPLE_LINE_MODEL);
    withWarmupPct.run.warmupPct = 2;
    expect(
      validateModel(withWarmupPct).schemaErrors.some(
        (e) => e.code === 'unknown_key' && e.path === '/run/warmupPct'
      )
    ).toBe(true);
  });
});

describe('LineBalancer Spec Rev 3 — Shared Backend Fixtures (tests/data)', () => {
  const validDir = path.join(SHARED_DATA_DIR, 'valid');
  const invalidDir = path.join(SHARED_DATA_DIR, 'invalid');

  it('passes every valid fixture and matches expected warnings', () => {
    const fixtures = listFixtures(validDir);
    expect(fixtures.length).toBeGreaterThanOrEqual(2);

    for (const file of fixtures) {
      const name = path.basename(file);
      const doc = JSON.parse(fs.readFileSync(file, 'utf-8'));
      const res = validateModel(doc);
      expect(
        res.isValid,
        `${name} unexpectedly failed: ${JSON.stringify(res.allErrors)}`
      ).toBe(true);

      const expFile = path.join(
        validDir,
        `${path.basename(file, '.json')}.expect.json`
      );
      if (fs.existsSync(expFile)) {
        const exp = JSON.parse(fs.readFileSync(expFile, 'utf-8'));
        for (const ew of exp.warnings || []) {
          const found = res.warnings.some(
            (w) => w.code === ew.code && w.path === ew.path
          );
          expect(
            found,
            `${name} missing warning ${ew.code} at ${ew.path}; got ${JSON.stringify(res.warnings)}`
          ).toBe(true);
        }
      }
    }
  });

  it('rejects every invalid fixture with the exact Spec issue code and path', () => {
    const fixtures = listFixtures(invalidDir);
    expect(fixtures.length).toBeGreaterThanOrEqual(33);

    for (const file of fixtures) {
      const name = path.basename(file);
      const stem = path.basename(file, '.json');
      const exp = JSON.parse(
        fs.readFileSync(path.join(invalidDir, `${stem}.expect.json`), 'utf-8')
      );
      const raw = fs.readFileSync(file, 'utf-8');

      if (exp.httpStatus === 400) {
        expect(() => JSON.parse(raw), `${name} should fail JSON.parse`).toThrow();
        continue;
      }

      const doc = JSON.parse(raw);
      const res = validateModel(doc);
      expect(res.isValid, `${name} unexpectedly passed validation`).toBe(false);

      for (const ei of exp.issues) {
        const found = res.allErrors.some(
          (e) => e.code === ei.code && e.path === ei.path
        );
        expect(
          found,
          `${name}: expected ${ei.code} at "${ei.path}", got ${JSON.stringify(res.allErrors.slice(0, 3))}`
        ).toBe(true);
      }
    }
  });
});
