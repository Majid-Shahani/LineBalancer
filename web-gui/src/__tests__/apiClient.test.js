import { describe, it, expect, vi, afterEach } from 'vitest';
import { SAMPLE_LINE_MODEL } from '../schema/presets.js';
import {
  DEFAULT_API_BASE,
  submitSimulation,
  getSimulationStatus,
  getSimulationReport,
  cancelSimulation,
} from '../services/apiClient.js';

function mockFetch(status, body, isJson = true) {
  const fn = vi.fn(async () => ({
    ok: status >= 200 && status < 300,
    status,
    text: async () => (isJson ? JSON.stringify(body) : String(body)),
  }));
  globalThis.fetch = fn;
  return fn;
}

describe('Spec §12.1 REST API Client', () => {
  const origFetch = globalThis.fetch;

  afterEach(() => {
    globalThis.fetch = origFetch;
  });

  it('submits v2 model to POST /simulation and parses 202 warnings', async () => {
    const fetchMock = mockFetch(202, {
      state: 'running',
      warnings: [{ code: 'mean_shift', path: '/nodes/station/0/ops/0', message: 'shifted' }],
    });

    const res = await submitSimulation(SAMPLE_LINE_MODEL);
    expect(res.ok).toBe(true);
    expect(res.status).toBe(202);
    expect(res.data.state).toBe('running');
    expect(res.data.warnings).toHaveLength(1);

    const [url, init] = fetchMock.mock.calls[0];
    expect(url).toBe(`${DEFAULT_API_BASE}/simulation`);
    expect(init.method).toBe('POST');
    expect(init.headers['Content-Type']).toBe('application/json');
    const sent = JSON.parse(init.body);
    expect(sent.version).toBe(2);
    expect(sent.run.confidence).toBe(95);
    expect('analysis' in sent).toBe(false);
  });

  it('handles non-JSON 413 payload_too_large gracefully', async () => {
    mockFetch(413, 'Payload Too Large', false);
    const res = await submitSimulation(SAMPLE_LINE_MODEL);
    expect(res.ok).toBe(false);
    expect(res.status).toBe(413);
    expect(res.data.error).toBe('payload_too_large');
  });

  it('polls GET /simulation status', async () => {
    const fetchMock = mockFetch(200, {
      state: 'running',
      repsDone: 5,
      repsTotal: 20,
      fraction: 0.25,
    });
    const res = await getSimulationStatus('https://localhost:8443/');
    expect(res.ok).toBe(true);
    expect(res.data.fraction).toBe(0.25);
    expect(fetchMock.mock.calls[0][0]).toBe('https://localhost:8443/simulation');
  });

  it('fetches GET /simulation/report with detail=summary and detail=full', async () => {
    const fetchMock = mockFetch(200, { reportVersion: 1, status: 'ok' });
    const res = await getSimulationReport('full');
    expect(res.ok).toBe(true);
    expect(res.data.reportVersion).toBe(1);
    expect(fetchMock.mock.calls[0][0]).toBe(
      `${DEFAULT_API_BASE}/simulation/report?detail=full`
    );
  });

  it('sends DELETE /simulation to cancel a job', async () => {
    const fetchMock = mockFetch(200, {
      state: 'cancelled',
      repsDone: 3,
      repsTotal: 20,
      fraction: 0.15,
    });
    const res = await cancelSimulation();
    expect(res.ok).toBe(true);
    expect(res.data.state).toBe('cancelled');
    expect(fetchMock.mock.calls[0][1].method).toBe('DELETE');
  });
});
