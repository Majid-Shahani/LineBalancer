import { useState, useEffect, useRef, useCallback } from 'react';
import { useLine } from '../../context/LineContext.js';
import {
  LIMITS,
  CONFIDENCE_LEVELS,
  ticksToSeconds,
  secondsToTicks,
} from '../../schema/limits.js';
import {
  DEFAULT_API_BASE,
  submitSimulation,
  getSimulationStatus,
  getSimulationReport,
  cancelSimulation,
} from '../../services/apiClient.js';
import ReportPanel from './ReportPanel.jsx';

const HORIZON_PRESETS = [
  { label: '1 Shift', seconds: 28800 },
  { label: '1 Day', seconds: 86400 },
  { label: '1 Week', seconds: 604800 },
  { label: '1 Month', seconds: 2592000 },
  { label: '1 Year', seconds: 31536000 },
];

const WARMUP_PCT_PRESETS = [0, 2, 5, 10, 25, 50];

export default function RunStageView() {
  const {
    model,
    updateRunConfig,
    validation,
    simulationReport,
    setSimulationReport,
  } = useLine();

  const [apiBaseUrl, setApiBaseUrl] = useState(DEFAULT_API_BASE);
  const [jobStatus, setJobStatus] = useState(null);
  const [submitWarnings, setSubmitWarnings] = useState([]);
  const [serverIssues, setServerIssues] = useState([]);
  const [requestBanner, setRequestBanner] = useState(null);
  const [isSubmitting, setIsSubmitting] = useState(false);
  const [loadingDetail, setLoadingDetail] = useState(null);
  const pollTimerRef = useRef(null);
  const reportFileRef = useRef(null);

  const run = model?.run || {
    seed: 42,
    replications: 20,
    horizon: 3153600000,
    warmup: 63072000,
    confidence: 95,
  };

  const horizonSeconds = ticksToSeconds(run.horizon || 0);
  const warmupSeconds = ticksToSeconds(run.warmup || 0);
  const maxWarmupTicks = Math.floor((run.horizon || 0) / 2);
  const warmupPctDisplay =
    run.horizon > 0 ? ((run.warmup || 0) / run.horizon) * 100 : 0;

  const stopPolling = useCallback(() => {
    if (pollTimerRef.current !== null) {
      clearInterval(pollTimerRef.current);
      pollTimerRef.current = null;
    }
  }, []);

  useEffect(() => stopPolling, [stopPolling]);

  const fetchReport = useCallback(
    async (detail = 'summary') => {
      setLoadingDetail(detail);
      try {
        const res = await getSimulationReport(detail, apiBaseUrl);
        if (res.ok && res.data) {
          setSimulationReport(res.data);
          setRequestBanner({
            state: 'ok',
            message: `Loaded ${detail} report (status: ${res.data.status}).`,
          });
        } else {
          const code = res.data?.error || `HTTP ${res.status}`;
          const msg = res.data?.message ? ` — ${res.data.message}` : '';
          if (res.status === 409 && res.data?.status) {
            setJobStatus(res.data.status);
          }
          setRequestBanner({
            state: 'error',
            message: `GET /simulation/report (${res.status}): ${code}${msg}`,
          });
        }
      } catch (err) {
        setRequestBanner({
          state: 'error',
          message: `Failed to fetch report: ${err.message}`,
        });
      } finally {
        setLoadingDetail(null);
      }
    },
    [apiBaseUrl, setSimulationReport]
  );

  const pollOnce = useCallback(async () => {
    try {
      const res = await getSimulationStatus(apiBaseUrl);
      if (!res.ok || !res.data) {
        stopPolling();
        setRequestBanner({
          state: 'error',
          message: `GET /simulation failed (HTTP ${res.status}).`,
        });
        return;
      }
      setJobStatus(res.data);
      if (res.data.state !== 'running') {
        stopPolling();
        if (res.data.state === 'completed') {
          await fetchReport('summary');
        } else if (res.data.state === 'cancelled') {
          setRequestBanner({
            state: 'ok',
            message: 'Simulation was cancelled.',
          });
        } else if (res.data.state === 'failed') {
          setRequestBanner({
            state: 'error',
            message: `Simulation failed: ${res.data.message || 'unknown error'}`,
          });
        }
      }
    } catch (err) {
      stopPolling();
      setRequestBanner({
        state: 'error',
        message: `Polling failed: ${err.message}`,
      });
    }
  }, [apiBaseUrl, fetchReport, stopPolling]);

  const startPolling = useCallback(() => {
    stopPolling();
    pollTimerRef.current = setInterval(() => {
      pollOnce();
    }, 300);
  }, [pollOnce, stopPolling]);

  const handleStartSimulation = async () => {
    setIsSubmitting(true);
    setServerIssues([]);
    setSubmitWarnings([]);
    setRequestBanner({
      state: 'ok',
      message: `Sending POST ${apiBaseUrl}/simulation ...`,
    });

    try {
      const res = await submitSimulation(model, apiBaseUrl);
      if (res.status === 202 && res.data) {
        setSubmitWarnings(
          Array.isArray(res.data.warnings) ? res.data.warnings : []
        );
        setJobStatus({
          state: 'running',
          repsDone: 0,
          repsTotal: run.replications,
          fraction: 0,
        });
        setRequestBanner({
          state: 'ok',
          message: `202 Accepted — simulation running (${res.data.warnings?.length || 0} warning(s)).`,
        });
        startPolling();
        await pollOnce();
      } else {
        const issues = Array.isArray(res.data?.issues) ? res.data.issues : [];
        setServerIssues(issues);
        const code = res.data?.error || `HTTP ${res.status}`;
        const msg = res.data?.message ? `: ${res.data.message}` : '';
        setRequestBanner({
          state: 'error',
          message: `POST /simulation rejected (${res.status}) — ${code}${msg}`,
        });
      }
    } catch (err) {
      setRequestBanner({
        state: 'error',
        message: `REST request failed: ${err.message}`,
      });
    } finally {
      setIsSubmitting(false);
    }
  };

  const handleCancelSimulation = async () => {
    try {
      const res = await cancelSimulation(apiBaseUrl);
      if (res.ok && res.data) {
        setJobStatus(res.data);
        setRequestBanner({
          state: 'ok',
          message: `Cancellation requested (state: ${res.data.state}).`,
        });
      } else {
        setRequestBanner({
          state: 'error',
          message: `DELETE /simulation (${res.status}): ${res.data?.error || 'error'}`,
        });
      }
    } catch (err) {
      setRequestBanner({
        state: 'error',
        message: `Cancel failed: ${err.message}`,
      });
    }
  };

  const handleCheckStatus = async () => {
    try {
      const res = await getSimulationStatus(apiBaseUrl);
      if (res.ok && res.data) {
        setJobStatus(res.data);
        setRequestBanner({
          state: 'ok',
          message: `Server state: ${res.data.state} (${res.data.repsDone}/${res.data.repsTotal}).`,
        });
        if (res.data.state === 'running') {
          startPolling();
        }
      } else {
        setRequestBanner({
          state: 'error',
          message: `GET /simulation failed (${res.status}).`,
        });
      }
    } catch (err) {
      setRequestBanner({
        state: 'error',
        message: `Could not reach server at "${apiBaseUrl}": ${err.message}`,
      });
    }
  };

  const handleLoadReportFile = (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = (evt) => {
      try {
        const parsed = JSON.parse(String(evt.target?.result || '{}'));
        setSimulationReport(parsed);
        setRequestBanner({
          state: 'ok',
          message: `Loaded report file "${file.name}".`,
        });
      } catch (err) {
        setRequestBanner({
          state: 'error',
          message: `Invalid report JSON: ${err.message}`,
        });
      }
    };
    reader.readAsText(file);
    e.target.value = '';
  };

  const handleHorizonSecondsChange = (secVal) => {
    const ticks = Math.max(
      1,
      Math.min(LIMITS.maxHorizon, secondsToTicks(secVal || 1))
    );
    const nextPatch = { horizon: ticks };
    if ((run.warmup || 0) > Math.floor(ticks / 2)) {
      nextPatch.warmup = Math.floor(ticks / 2);
    }
    updateRunConfig(nextPatch);
  };

  const handleWarmupSecondsChange = (secVal) => {
    const ticks = Math.max(
      0,
      Math.min(LIMITS.maxWarmup, secondsToTicks(secVal || 0))
    );
    updateRunConfig({ warmup: ticks });
  };

  const isRunning = jobStatus?.state === 'running';

  return (
    <div className="wb-stage-container wb-run-stack">
      <div className="wb-run-grid">
        <section className="wb-card">
          <div className="wb-card-header">
            <div>
              <h2 className="wb-card-title">Run Configuration (Spec v2)</h2>
              <p className="wb-card-subtitle">
                Entered in seconds and serialized as integer ticks (1 tick = 10
                ms, 100 ticks = 1 s)
              </p>
            </div>
          </div>

          <div className="wb-form-grid">
            <label className="wb-field">
              <span className="wb-field-label">Master Seed</span>
              <input
                type="number"
                min="0"
                max={LIMITS.maxSeed}
                step="1"
                className="wb-input"
                value={run.seed}
                onChange={(e) =>
                  updateRunConfig({
                    seed: Math.max(
                      0,
                      Math.min(
                        LIMITS.maxSeed,
                        parseInt(e.target.value || '0', 10)
                      )
                    ),
                  })
                }
              />
            </label>

            <label className="wb-field">
              <span className="wb-field-label">
                Replications (1–{LIMITS.maxReplications})
              </span>
              <input
                type="number"
                min="1"
                max={LIMITS.maxReplications}
                step="1"
                className="wb-input"
                value={run.replications}
                onChange={(e) =>
                  updateRunConfig({
                    replications: Math.max(
                      1,
                      Math.min(
                        LIMITS.maxReplications,
                        parseInt(e.target.value || '1', 10)
                      )
                    ),
                  })
                }
              />
            </label>

            <label className="wb-field">
              <span className="wb-field-label">Horizon (Seconds)</span>
              <input
                type="number"
                min="0.01"
                max={ticksToSeconds(LIMITS.maxHorizon)}
                step="any"
                className="wb-input"
                value={horizonSeconds}
                onChange={(e) =>
                  handleHorizonSecondsChange(Number(e.target.value || 1))
                }
              />
              <span className="wb-muted-note">
                Serialized: <code>{(run.horizon || 0).toLocaleString()}</code>{' '}
                ticks
              </span>
              <div className="wb-chip-picker" style={{ marginTop: '0.3rem' }}>
                {HORIZON_PRESETS.map((preset) => {
                  const presetTicks = secondsToTicks(preset.seconds);
                  return (
                    <button
                      key={preset.label}
                      type="button"
                      className={`wb-pick-chip ${
                        run.horizon === presetTicks ? 'is-picked' : ''
                      }`}
                      onClick={() => handleHorizonSecondsChange(preset.seconds)}
                    >
                      {preset.label}
                    </button>
                  );
                })}
              </div>
            </label>

            <label className="wb-field">
              <span className="wb-field-label">
                Warm-Up (Seconds, ≤ 50% of horizon)
              </span>
              <input
                type="number"
                min="0"
                max={ticksToSeconds(maxWarmupTicks)}
                step="any"
                className="wb-input"
                value={warmupSeconds}
                onChange={(e) =>
                  handleWarmupSecondsChange(Number(e.target.value || 0))
                }
              />
              <span className="wb-muted-note">
                Serialized: <code>{(run.warmup || 0).toLocaleString()}</code>{' '}
                ticks ({warmupPctDisplay.toFixed(1)}% of horizon)
              </span>
              <div className="wb-chip-picker" style={{ marginTop: '0.3rem' }}>
                {WARMUP_PCT_PRESETS.map((pct) => {
                  const targetTicks = Math.floor(
                    ((run.horizon || 0) * pct) / 100
                  );
                  return (
                    <button
                      key={pct}
                      type="button"
                      className={`wb-pick-chip ${
                        run.warmup === targetTicks ? 'is-picked' : ''
                      }`}
                      onClick={() => updateRunConfig({ warmup: targetTicks })}
                    >
                      {pct}%
                    </button>
                  );
                })}
              </div>
            </label>

            <label className="wb-field">
              <span className="wb-field-label">Confidence Level (%)</span>
              <select
                className="wb-select"
                value={run.confidence}
                onChange={(e) =>
                  updateRunConfig({ confidence: Number(e.target.value) })
                }
              >
                {CONFIDENCE_LEVELS.map((lvl) => (
                  <option key={lvl} value={lvl}>
                    {lvl}%
                  </option>
                ))}
              </select>
            </label>
          </div>
        </section>

        <section className="wb-card">
          <div className="wb-card-header">
            <div>
              <h2 className="wb-card-title">Simulator REST Runner (§12.1)</h2>
              <p className="wb-card-subtitle">
                <code>POST/GET/DELETE /simulation</code> &amp;{' '}
                <code>GET /simulation/report</code>
              </p>
            </div>
            <input
              ref={reportFileRef}
              type="file"
              accept=".json,application/json"
              style={{ display: 'none' }}
              onChange={handleLoadReportFile}
            />
            <button
              type="button"
              className="wb-btn wb-btn-secondary wb-btn-sm"
              onClick={() => reportFileRef.current?.click()}
              title="Inspect a saved Spec Rev 3 report JSON offline"
            >
              Load Report JSON
            </button>
          </div>

          <div className="wb-field">
            <span className="wb-field-label">Server Base URL</span>
            <div className="wb-inline-form">
              <input
                type="text"
                className="wb-input"
                value={apiBaseUrl}
                onChange={(e) => setApiBaseUrl(e.target.value)}
                placeholder="/api or https://localhost:8443"
              />
              <button
                type="button"
                className="wb-btn wb-btn-primary"
                disabled={!validation.isValid || isSubmitting || isRunning}
                onClick={handleStartSimulation}
              >
                {isSubmitting
                  ? 'Submitting...'
                  : isRunning
                    ? 'Running...'
                    : 'Run Simulation'}
              </button>
            </div>
            <span className="wb-muted-note">
              Default <code>/api</code> proxies via Vite to{' '}
              <code>https://localhost:8443</code> (handles self-signed TLS &amp;
              CORS in dev/preview).
            </span>

            <div className="wb-row-gap" style={{ marginTop: '0.45rem' }}>
              <button
                type="button"
                className="wb-btn wb-btn-secondary wb-btn-sm"
                onClick={handleCheckStatus}
              >
                Check Status
              </button>
              <button
                type="button"
                className="wb-btn wb-btn-secondary wb-btn-sm"
                disabled={Boolean(loadingDetail)}
                onClick={() => fetchReport('summary')}
              >
                Fetch Summary
              </button>
              <button
                type="button"
                className="wb-btn wb-btn-secondary wb-btn-sm"
                disabled={Boolean(loadingDetail)}
                onClick={() => fetchReport('full')}
              >
                Fetch Full
              </button>
              {isRunning && (
                <button
                  type="button"
                  className="wb-btn wb-btn-danger wb-btn-sm"
                  onClick={handleCancelSimulation}
                >
                  Cancel Job
                </button>
              )}
            </div>

            {!validation.isValid && (
              <p className="wb-form-error" style={{ marginTop: '0.35rem' }}>
                Resolve the {validation.allErrors.length} v2 validation error(s)
                before submitting to the simulator.
              </p>
            )}
          </div>

          {jobStatus && (
            <div className="wb-progress-box">
              <div className="wb-row-between">
                <span className="wb-field-label">
                  Job State: <strong>{jobStatus.state}</strong>
                </span>
                <span className="wb-muted-note">
                  {jobStatus.repsDone} / {jobStatus.repsTotal} reps (
                  {Math.round((jobStatus.fraction || 0) * 100)}%)
                </span>
              </div>
              <div className="wb-progress-track">
                <div
                  className={`wb-progress-fill is-${jobStatus.state}`}
                  style={{
                    width: `${Math.max(0, Math.min(100, (jobStatus.fraction || 0) * 100))}%`,
                  }}
                />
              </div>
            </div>
          )}

          {requestBanner && (
            <div
              className={`wb-banner ${
                requestBanner.state === 'error'
                  ? 'wb-banner-err'
                  : 'wb-banner-ok'
              }`}
            >
              <span>{requestBanner.message}</span>
            </div>
          )}

          {submitWarnings.length > 0 && (
            <ul className="wb-issue-list">
              {submitWarnings.map((w, idx) => (
                <li key={idx} className="wb-issue-item is-warning">
                  <div className="wb-issue-meta">
                    <span className="wb-badge wb-badge-amber">{w.code}</span>
                    <code className="wb-issue-path">{w.path}</code>
                  </div>
                  <span>{w.message}</span>
                </li>
              ))}
            </ul>
          )}

          {serverIssues.length > 0 && (
            <ul className="wb-issue-list">
              {serverIssues.map((iss, idx) => (
                <li key={idx} className="wb-issue-item is-error">
                  <div className="wb-issue-meta">
                    <span className="wb-badge wb-badge-red">{iss.code}</span>
                    <code className="wb-issue-path">
                      {iss.path || '/'}
                      {iss.line ? ` (line ${iss.line}, col ${iss.column})` : ''}
                    </code>
                  </div>
                  <span>{iss.message}</span>
                </li>
              ))}
            </ul>
          )}
        </section>
      </div>

      {simulationReport && (
        <ReportPanel
          report={simulationReport}
          loadingDetail={loadingDetail}
          onFetchDetail={fetchReport}
          onClear={() => setSimulationReport(null)}
        />
      )}
    </div>
  );
}
