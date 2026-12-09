import { normalizeModel } from '../utils/serializer.js';

/**
 * Default base URL uses the Vite dev/preview proxy (`/api` -> `https://localhost:8443`)
 * so browser requests avoid self-signed TLS and CORS blocks during development.
 * Can be pointed directly at `https://localhost:8443` or another origin if desired.
 */
export const DEFAULT_API_BASE = '/api';

function trimBase(apiBaseUrl) {
  return String(apiBaseUrl || DEFAULT_API_BASE).replace(/\/+$/, '');
}

async function readApiResponse(response) {
  const text = await response.text().catch(() => '');
  let data = null;
  if (text) {
    try {
      data = JSON.parse(text);
    } catch {
      // Spec §3.2 / §12.1: HTTP 413 from cpp-httplib is plain text, not JSON.
      data = {
        error: response.status === 413 ? 'payload_too_large' : 'http_error',
        message: text,
      };
    }
  } else if (!response.ok) {
    data = {
      error: response.status === 413 ? 'payload_too_large' : 'http_error',
      message: `HTTP ${response.status}`,
    };
  }
  return {
    ok: response.ok,
    status: response.status,
    data,
  };
}

/**
 * POST /simulation (Spec §3.2)
 * Expects 202 `{ state: "running", warnings: [...] }`.
 * Handles 400, 409, 413, 415, 422, 503.
 */
export async function submitSimulation(
  model,
  apiBaseUrl = DEFAULT_API_BASE,
  { normalize = true } = {}
) {
  const payload = normalize ? normalizeModel(model) : model;
  const response = await fetch(`${trimBase(apiBaseUrl)}/simulation`, {
    method: 'POST',
    headers: {
      'Content-Type': 'application/json',
      Accept: 'application/json',
    },
    body: JSON.stringify(payload),
  });
  return readApiResponse(response);
}

/**
 * GET /simulation (Spec §12.1, §12.2)
 * Returns 200 `{ state, repsDone, repsTotal, fraction, message? }`.
 */
export async function getSimulationStatus(apiBaseUrl = DEFAULT_API_BASE) {
  const response = await fetch(`${trimBase(apiBaseUrl)}/simulation`, {
    method: 'GET',
    headers: { Accept: 'application/json' },
  });
  return readApiResponse(response);
}

/**
 * GET /simulation/report?detail=summary|full (Spec §12.1, §12.3–§12.7)
 * Returns 200 report JSON, or 400 / 404 / 409 (`not_finished`) / 410 (`cancelled`) / 500 (`failed`).
 */
export async function getSimulationReport(
  detail = 'summary',
  apiBaseUrl = DEFAULT_API_BASE
) {
  const qs = `?detail=${encodeURIComponent(detail)}`;
  const response = await fetch(`${trimBase(apiBaseUrl)}/simulation/report${qs}`, {
    method: 'GET',
    headers: { Accept: 'application/json' },
  });
  return readApiResponse(response);
}

/**
 * DELETE /simulation (Spec §12.1)
 * Returns 200 status body, or 404 (`no_job`) / 409 (`not_running`).
 */
export async function cancelSimulation(apiBaseUrl = DEFAULT_API_BASE) {
  const response = await fetch(`${trimBase(apiBaseUrl)}/simulation`, {
    method: 'DELETE',
    headers: { Accept: 'application/json' },
  });
  return readApiResponse(response);
}
