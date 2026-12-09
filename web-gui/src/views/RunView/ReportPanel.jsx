import { useState } from 'react';
import {
  TICK_MS,
  ticksToSeconds,
  formatSecondsFromTicks,
} from '../../schema/limits.js';

const FINDING_LABELS = {
  station_capacity: 'Station Capacity Bottleneck',
  upstream_limiting: 'Upstream Supply Limiting',
  downstream_blocked: 'Downstream Blocking',
  belt_limit: 'Conveyor Belt Transport Limit',
  uneven_parallel: 'Uneven Parallel Branch Load',
  merge_unfair: 'Unfair Merge / Input Priority',
  shifting_bottleneck: 'Shifting / Joint Bottleneck',
};

const HEATMAP_TITLES = {
  H1: 'H1 — Station States (working / blocked / starved)',
  H2: 'H2 — Mean Active Period (ticks)',
  H3: 'H3 — Belt Fill Ratio',
  H4: 'H4 — Belt Limit Fraction',
  H5: 'H5 — Throughput / Jobs per Bucket',
  H6: 'H6 — Line Completed & WIP',
};

function fmtNum(val, decimals = 2) {
  if (val === null || val === undefined || Number.isNaN(Number(val))) {
    return '—';
  }
  return Number(val).toLocaleString(undefined, {
    minimumFractionDigits: 0,
    maximumFractionDigits: decimals,
  });
}

function fmtPct(metric, decimals = 1) {
  if (!metric || metric.mean === undefined || metric.mean === null) return '—';
  const meanStr = `${(metric.mean * 100).toFixed(decimals)}%`;
  if (metric.half !== undefined) {
    return `${meanStr} ± ${(metric.half * 100).toFixed(decimals)}%`;
  }
  return meanStr;
}

function fmtMetric(metric, { scale = 1, decimals = 2, suffix = '' } = {}) {
  if (!metric || metric.mean === undefined || metric.mean === null) return '—';
  const meanStr = fmtNum(metric.mean * scale, decimals);
  if (metric.half !== undefined) {
    return `${meanStr} ± ${fmtNum(metric.half * scale, decimals)}${suffix}`;
  }
  return `${meanStr}${suffix}`;
}

function formatEvidenceEntry(key, val, tickMs) {
  if (Array.isArray(val)) {
    return val
      .map((item) => {
        if (item && typeof item === 'object' && item.value && typeof item.value === 'object') {
          // shifting_bottleneck member with MetricStat object ({ kind, id, value: { mean, sd?, half? } })
          const label = item.kind ? `${item.kind}:${item.id}` : item.id;
          return `${label} = ${fmtMetric(item.value, { scale: tickMs / 1000, decimals: 2, suffix: ' s' })}`;
        }
        if (item && typeof item === 'object') {
          return `${item.id} = ${fmtNum(item.value, 3)}`;
        }
        return String(item);
      })
      .join(', ');
  }
  if (typeof val === 'number') {
    if (key === 'activePeriodTicks') {
      return `${fmtNum(val, 1)} ticks (${fmtNum(ticksToSeconds(val, tickMs), 2)} s)`;
    }
    return fmtNum(val, 4);
  }
  return String(val);
}

function HeatmapGrid({ series, tickMs }) {
  const matrices = Array.isArray(series?.matrices) ? series.matrices : [];
  const [selectedId, setSelectedId] = useState(matrices[0]?.id || 'H1');
  const [layerIdx, setLayerIdx] = useState(0);

  const active = matrices.find((m) => m.id === selectedId) || matrices[0];
  if (!active) {
    return <p className="wb-muted-note">No heatmap matrices available.</p>;
  }

  const hasLayers = Array.isArray(active.layers) && active.layers.length > 0;
  const safeLayerIdx = hasLayers
    ? Math.min(layerIdx, active.layers.length - 1)
    : 0;
  const rowsData = hasLayers ? active.data[safeLayerIdx] || [] : active.data || [];
  const rowsSd = hasLayers ? active.sd[safeLayerIdx] || [] : active.sd || [];
  const rowsMeta = active.rows || [];
  const bucketEndTicks = series.bucketEndTicks || [];
  const firstMeasured = series.firstMeasuredBucket ?? 0;

  let maxVal = 1;
  if (active.id === 'H2') {
    maxVal = Math.max(1, series.bucketTicks || 1);
  } else if (active.id === 'H5' || active.id === 'H6') {
    maxVal = Math.max(1e-9, active.max || 1);
  }

  return (
    <div className="wb-heatmap-wrap">
      <div className="wb-heatmap-toolbar">
        <div className="wb-filter-tabs" style={{ marginBottom: 0 }}>
          {matrices.map((m) => (
            <button
              key={m.id}
              type="button"
              className={`wb-filter-tab ${active.id === m.id ? 'is-active' : ''}`}
              onClick={() => {
                setSelectedId(m.id);
                setLayerIdx(0);
              }}
            >
              {m.id}
            </button>
          ))}
        </div>

        {hasLayers && (
          <div className="wb-segmented">
            {active.layers.map((layer, idx) => (
              <button
                key={layer}
                type="button"
                className={`wb-seg-btn ${safeLayerIdx === idx ? 'is-active' : ''}`}
                onClick={() => setLayerIdx(idx)}
              >
                {layer}
              </button>
            ))}
          </div>
        )}
      </div>

      <p className="wb-muted-note">
        {HEATMAP_TITLES[active.id] || active.id} — {series.bucketCount} buckets
        (width {formatSecondsFromTicks(series.bucketTicks, tickMs)}; measured
        starts at bucket #{firstMeasured})
      </p>

      <div className="wb-heatmap-scroll">
        <div className="wb-heatmap-table">
          {rowsMeta.map((rowMeta, rIdx) => {
            const cells = rowsData[rIdx] || [];
            const sds = rowsSd[rIdx] || [];
            return (
              <div key={`${rowMeta.kind}-${rowMeta.id}-${rIdx}`} className="wb-hm-row">
                <div className="wb-hm-label" title={`${rowMeta.kind}:${rowMeta.id}`}>
                  <span className="wb-hm-kind">{rowMeta.kind}</span>
                  <code>{rowMeta.id}</code>
                </div>
                <div className="wb-hm-cells">
                  {cells.map((v, bIdx) => {
                    const norm = Math.max(0, Math.min(1, v / maxVal));
                    const isWarmup = bIdx < firstMeasured;
                    const alpha = 0.08 + norm * 0.88;
                    const bg = isWarmup
                      ? `rgba(148, 163, 184, ${0.15 + norm * 0.55})`
                      : `rgba(79, 70, 229, ${alpha.toFixed(3)})`;
                    const sdVal = sds[bIdx];
                    const endSec = ticksToSeconds(bucketEndTicks[bIdx] || 0, tickMs);
                    return (
                      <div
                        key={bIdx}
                        className={`wb-hm-cell ${bIdx === firstMeasured ? 'is-cutoff' : ''}`}
                        style={{ backgroundColor: bg }}
                        title={`${rowMeta.id} | bucket #${bIdx} (end ${fmtNum(endSec, 1)} s${isWarmup ? ', warm-up' : ''}): ${fmtNum(v, 4)}${sdVal !== undefined ? ` (sd ${fmtNum(sdVal, 4)})` : ''}`}
                      />
                    );
                  })}
                </div>
              </div>
            );
          })}
        </div>
      </div>
    </div>
  );
}

export default function ReportPanel({
  report,
  loadingDetail,
  onFetchDetail,
  onClear,
}) {
  const [activeTab, setActiveTab] = useState('overview');

  if (!report) return null;

  const tickMs = report.run?.tickMs || TICK_MS;
  const ticksPerSec = 1000 / tickMs;
  const hasFull = Boolean(report.series || report.replications);
  const hasStats = Boolean(report.line);
  const errors = Array.isArray(report.errors) ? report.errors : [];
  const warnings = Array.isArray(report.warnings) ? report.warnings : [];

  const handleDownloadReport = () => {
    const blob = new Blob([JSON.stringify(report, null, 2)], {
      type: 'application/json',
    });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `line-report.${hasFull ? 'full' : 'summary'}.json`;
    a.click();
    URL.revokeObjectURL(url);
  };

  return (
    <section className="wb-card wb-report-card">
      <div className="wb-card-header">
        <div>
          <div className="wb-row-gap">
            <h2 className="wb-card-title">Simulation Report (v{report.reportVersion ?? 1})</h2>
            <span
              className={`wb-badge ${
                report.status === 'ok' ? 'wb-badge-green' : 'wb-badge-red'
              }`}
            >
              {report.status === 'ok' ? 'OK' : 'DEADLOCK'}
            </span>
            {report.integrity && (
              <span
                className={`wb-badge ${
                  report.integrity.ok ? 'wb-badge-blue' : 'wb-badge-red'
                }`}
              >
                {report.integrity.ok
                  ? 'Integrity OK'
                  : `Integrity Fail (rep #${report.integrity.firstBadReplication})`}
              </span>
            )}
          </div>
          <p className="wb-card-subtitle">
            Seed {report.run?.seed} · {report.run?.used}/{report.run?.replications}{' '}
            replications used ({report.run?.deadlocked ?? 0} deadlocked) ·{' '}
            {report.run?.confidence}% CI · Window{' '}
            {formatSecondsFromTicks(report.run?.windowTicks, tickMs)}
          </p>
        </div>

        <div className="wb-row-gap">
          {onFetchDetail && (
            <button
              type="button"
              className="wb-btn wb-btn-secondary wb-btn-sm"
              disabled={Boolean(loadingDetail)}
              onClick={() => onFetchDetail(hasFull ? 'summary' : 'full')}
            >
              {loadingDetail
                ? `Loading ${loadingDetail}...`
                : hasFull
                  ? 'Switch to Summary'
                  : 'Fetch Full (Heatmaps)'}
            </button>
          )}
          <button
            type="button"
            className="wb-btn wb-btn-secondary wb-btn-sm"
            onClick={handleDownloadReport}
          >
            Export Report
          </button>
          {onClear && (
            <button
              type="button"
              className="wb-icon-btn"
              onClick={onClear}
              aria-label="Close report"
              title="Clear report"
            >
              ✕
            </button>
          )}
        </div>
      </div>

      {/* Hints & Warnings */}
      {report.hints &&
        (report.hints.moreReplications ||
          report.hints.warmupTooShort ||
          report.hints.horizonTooShort) && (
          <div className="wb-issue-list">
            {report.hints.moreReplications && (
              <div className="wb-issue-item is-warning">
                <strong>Precision Hint:</strong> Relative half-width exceeds 5%.
                Suggested replications: {report.hints.suggestedReplications}.
              </div>
            )}
            {report.hints.warmupTooShort && (
              <div className="wb-issue-item is-warning">
                <strong>Warm-Up Hint (MSER):</strong> Suggested warm-up is{' '}
                {report.hints.suggestedWarmupTicks.toLocaleString()} ticks (
                {formatSecondsFromTicks(report.hints.suggestedWarmupTicks, tickMs)}).
              </div>
            )}
            {report.hints.horizonTooShort && (
              <div className="wb-issue-item is-warning">
                <strong>Horizon Hint (MSER):</strong> Series may not have
                reached steady state; consider increasing the horizon.
              </div>
            )}
          </div>
        )}

      {warnings.length > 0 && (
        <div className="wb-issue-list">
          {warnings.map((w, idx) => (
            <div key={idx} className="wb-issue-item is-warning">
              <div className="wb-issue-meta">
                <span className="wb-badge wb-badge-amber">{w.code}</span>
                <code className="wb-issue-path">{w.path}</code>
              </div>
              <span>{w.message}</span>
            </div>
          ))}
        </div>
      )}

      {/* Deadlock Errors Section (§12.6) */}
      {errors.length > 0 && (
        <div className="wb-deadlock-box">
          <h3 className="wb-section-heading" style={{ color: '#991b1b' }}>
            Deadlock Detected ({report.run?.deadlocked} replication
            {report.run?.deadlocked === 1 ? '' : 's'})
          </h3>
          {errors.map((err, eIdx) => (
            <div key={eIdx} className="wb-deadlock-entry">
              <p className="wb-muted-note" style={{ color: '#7f1d1d' }}>
                Affected replications:{' '}
                <code>{(err.replications || []).join(', ')}</code>
              </p>
              <div className="wb-deadlock-details">
                {(err.details || []).slice(0, 6).map((d, dIdx) => {
                  const pathNodes = d.cycle || d.chain || [];
                  const pathKind = d.cycle ? 'Cycle' : 'Chain';
                  return (
                    <div key={dIdx} className="wb-rule-card">
                      <div className="wb-rule-title">
                        Replication #{d.replication} — jammed at{' '}
                        {d.deadlockAt.toLocaleString()} ticks (
                        {formatSecondsFromTicks(d.deadlockAt, tickMs)})
                      </div>
                      <p className="wb-rule-desc">
                        <strong>{pathKind}:</strong>{' '}
                        {pathNodes
                          .map((v) => `${v.kind}:${v.id} (${v.state})`)
                          .join(' → ')}
                      </p>
                      <p className="wb-rule-desc">
                        <strong>Stuck ({(d.stuck || []).length}):</strong>{' '}
                        {(d.stuck || []).map((v) => v.id).join(', ')}
                      </p>
                    </div>
                  );
                })}
              </div>
            </div>
          ))}
        </div>
      )}

      {/* Report Sub-Tabs */}
      <div className="wb-filter-tabs">
        {[
          { id: 'overview', label: 'Overview & Diagnosis' },
          { id: 'stations', label: `Stations (${(report.stations || []).length})` },
          { id: 'belts', label: `Belts (${(report.belts || []).length})` },
          { id: 'flow', label: 'Sources / Splitters / Mergers / Sinks' },
          { id: 'series', label: hasFull ? 'Heatmaps & Replications' : 'Heatmaps (Full)' },
        ].map((tab) => (
          <button
            key={tab.id}
            type="button"
            className={`wb-filter-tab ${activeTab === tab.id ? 'is-active' : ''}`}
            onClick={() => setActiveTab(tab.id)}
          >
            {tab.label}
          </button>
        ))}
      </div>

      {/* TAB 1: Overview & Diagnosis */}
      {activeTab === 'overview' && (
        <div className="wb-report-section-stack">
          {!hasStats ? (
            <div className="wb-banner wb-banner-err">
              <strong>No non-deadlocked replications available.</strong>
              <span>
                All replications deadlocked, so line metrics, bottleneck ranking,
                and diagnosis are null (§12.3).
              </span>
            </div>
          ) : (
            <>
              <div className="wb-summary-grid">
                <div className="wb-stat-box">
                  <span className="wb-stat-label">Finished Units</span>
                  <strong className="wb-stat-value">
                    {fmtMetric(report.line.finished, { decimals: 1 })}
                  </strong>
                  <span className="wb-stat-meta">
                    Range: {fmtNum(report.line.finishedMin, 0)} –{' '}
                    {fmtNum(report.line.finishedMax, 0)} (rel HW{' '}
                    {(report.line.relHalfWidth * 100).toFixed(2)}%)
                  </span>
                </div>

                <div className="wb-stat-box">
                  <span className="wb-stat-label">Throughput</span>
                  <strong className="wb-stat-value">
                    {fmtMetric(report.line.throughput, {
                      scale: ticksPerSec * 3600,
                      decimals: 1,
                      suffix: ' u/hr',
                    })}
                  </strong>
                  <span className="wb-stat-meta">
                    {fmtMetric(report.line.throughput, {
                      scale: ticksPerSec,
                      decimals: 4,
                      suffix: ' u/s',
                    })}
                  </span>
                </div>

                <div className="wb-stat-box">
                  <span className="wb-stat-label">Work In Process (WIP)</span>
                  <strong className="wb-stat-value">
                    {fmtMetric(report.line.wip, { decimals: 2, suffix: ' u' })}
                  </strong>
                  <span className="wb-stat-meta">Mean units in line</span>
                </div>

                <div className="wb-stat-box">
                  <span className="wb-stat-label">Lead Time (Mean / Max)</span>
                  <strong className="wb-stat-value">
                    {fmtMetric(report.line.leadTicks, {
                      scale: tickMs / 1000,
                      decimals: 2,
                      suffix: ' s',
                    })}
                  </strong>
                  <span className="wb-stat-meta">
                    Max:{' '}
                    {fmtMetric(report.line.leadMaxTicks, {
                      scale: tickMs / 1000,
                      decimals: 2,
                      suffix: ' s',
                    })}
                  </span>
                </div>
              </div>

              {/* Diagnosis & Findings */}
              {report.diagnosis && (
                <div className="wb-report-two-col">
                  <div className="wb-field-box">
                    <div className="wb-row-between">
                      <div className="wb-field-box-title">
                        Bottleneck Ranking
                      </div>
                      <span className="wb-muted-note">
                        Top:{' '}
                        <strong>
                          {report.diagnosis.top
                            ? `${report.diagnosis.top.kind}:${report.diagnosis.top.id}`
                            : 'None'}
                        </strong>{' '}
                        · Shift Index:{' '}
                        <strong>
                          {(report.diagnosis.shiftIndex * 100).toFixed(1)}%
                        </strong>
                      </span>
                    </div>

                    <div className="wb-table-scroll">
                      <table className="wb-table">
                        <thead>
                          <tr>
                            <th>#</th>
                            <th>Component</th>
                            <th>Active Period</th>
                            <th>Active Share</th>
                            <th>Status</th>
                          </tr>
                        </thead>
                        <tbody>
                          {(report.ranking || []).map((row) => (
                            <tr key={`${row.kind}-${row.id}`}>
                              <td>{row.rank}</td>
                              <td>
                                <span className="wb-hm-kind">{row.kind}</span>{' '}
                                <code>{row.id}</code>
                              </td>
                              <td>
                                {fmtMetric(row.activePeriodTicks, {
                                  scale: tickMs / 1000,
                                  decimals: 2,
                                  suffix: ' s',
                                })}
                              </td>
                              <td>{(row.activeShare * 100).toFixed(1)}%</td>
                              <td>
                                {row.joint ? (
                                  <span className="wb-badge wb-badge-red">
                                    Joint Bottleneck
                                  </span>
                                ) : (
                                  <span className="wb-muted-note">—</span>
                                )}
                              </td>
                            </tr>
                          ))}
                        </tbody>
                      </table>
                    </div>
                  </div>

                  <div className="wb-field-box">
                    <div className="wb-field-box-title">
                      Diagnostic Findings (
                      {(report.diagnosis.findings || []).length})
                    </div>
                    {(report.diagnosis.findings || []).length === 0 ? (
                      <p className="wb-muted-note">
                        No rule-based bottleneck findings triggered.
                      </p>
                    ) : (
                      <ul className="wb-issue-list">
                        {report.diagnosis.findings.map((f, idx) => (
                          <li key={idx} className="wb-rule-card">
                            <div className="wb-row-between">
                              <strong>
                                {FINDING_LABELS[f.code] || f.code}
                              </strong>
                              <span className="wb-badge wb-badge-blue">
                                {f.subject?.kind}
                                {f.subject?.id ? `:${f.subject.id}` : ''}
                                {f.slot !== undefined ? ` [slot ${f.slot}]` : ''}
                              </span>
                            </div>

                            {f.evidence &&
                              Object.keys(f.evidence).length > 0 && (
                                <p className="wb-rule-desc">
                                  {Object.entries(f.evidence)
                                    .map(
                                      ([k, v]) =>
                                        `${k}: ${formatEvidenceEntry(k, v, tickMs)}`
                                    )
                                    .join(' · ')}
                                </p>
                              )}

                            {Array.isArray(f.trace) && f.trace.length > 0 && (
                              <p className="wb-rule-desc">
                                <strong>Trace:</strong>{' '}
                                {f.trace.map((t) => `${t.kind}:${t.id}`).join(' → ')}
                              </p>
                            )}

                            {f.hintCapacity !== undefined && (
                              <div style={{ marginTop: '0.25rem' }}>
                                <span className="wb-badge wb-badge-amber">
                                  Capacity Hint: {f.hintCapacity} units
                                </span>
                              </div>
                            )}
                          </li>
                        ))}
                      </ul>
                    )}
                  </div>
                </div>
              )}
            </>
          )}
        </div>
      )}

      {/* TAB 2: Stations */}
      {activeTab === 'stations' && (
        <div className="wb-table-scroll">
          <table className="wb-table">
            <thead>
              <tr>
                <th>Station</th>
                <th>Level</th>
                <th>Utilization</th>
                <th>Blocked</th>
                <th>Starved</th>
                <th>Job Rate (u/hr)</th>
                <th>Mean Job (s)</th>
                <th>Nominal (s)</th>
                <th>Active Period (s)</th>
              </tr>
            </thead>
            <tbody>
              {(report.stations || []).map((st) => (
                <tr key={st.id}>
                  <td>
                    <code>{st.id}</code>
                  </td>
                  <td>{st.level}</td>
                  <td>{fmtPct(st.utilization)}</td>
                  <td>{fmtPct(st.blocked)}</td>
                  <td>{fmtPct(st.starved)}</td>
                  <td>
                    {fmtMetric(st.jobRate, {
                      scale: ticksPerSec * 3600,
                      decimals: 1,
                    })}
                  </td>
                  <td>
                    {fmtMetric(st.meanJobTicks, {
                      scale: tickMs / 1000,
                      decimals: 2,
                    })}
                  </td>
                  <td>{fmtNum(ticksToSeconds(st.nominalJobTicks, tickMs), 2)}</td>
                  <td>
                    {fmtMetric(st.activePeriodTicks, {
                      scale: tickMs / 1000,
                      decimals: 2,
                    })}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}

      {/* TAB 3: Belts */}
      {activeTab === 'belts' && (
        <div className="wb-table-scroll">
          <table className="wb-table">
            <thead>
              <tr>
                <th>Belt</th>
                <th>Route</th>
                <th>Cap / Travel</th>
                <th>Fill Ratio</th>
                <th>Full</th>
                <th>Empty</th>
                <th>Limit</th>
                <th>Saturation</th>
                <th>Flow (u/hr)</th>
                <th>Sojourn (s)</th>
              </tr>
            </thead>
            <tbody>
              {(report.belts || []).map((b) => (
                <tr key={b.id}>
                  <td>
                    <code>{b.id}</code>
                  </td>
                  <td>
                    <code>{b.from}</code> → <code>{b.to}</code>
                  </td>
                  <td>
                    {b.capacity} / {fmtNum(ticksToSeconds(b.travelTicks, tickMs), 2)}s
                  </td>
                  <td>{fmtPct(b.fillRatio)}</td>
                  <td>{fmtPct(b.full)}</td>
                  <td>{fmtPct(b.empty)}</td>
                  <td>{fmtPct(b.limit)}</td>
                  <td>{fmtPct(b.saturation)}</td>
                  <td>
                    {fmtMetric(b.flow, {
                      scale: ticksPerSec * 3600,
                      decimals: 1,
                    })}
                  </td>
                  <td>
                    {fmtMetric(b.sojournTicks, {
                      scale: tickMs / 1000,
                      decimals: 2,
                    })}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}

      {/* TAB 4: Sources, Splitters, Mergers, Sinks */}
      {activeTab === 'flow' && (
        <div className="wb-report-two-col">
          <div className="wb-field-box">
            <div className="wb-field-box-title">Sources &amp; Sinks</div>
            <div className="wb-table-scroll">
              <table className="wb-table">
                <thead>
                  <tr>
                    <th>Kind</th>
                    <th>ID</th>
                    <th>Rate (u/hr)</th>
                  </tr>
                </thead>
                <tbody>
                  {(report.sources || []).map((s) => (
                    <tr key={`src-${s.id}`}>
                      <td>source</td>
                      <td>
                        <code>{s.id}</code>
                      </td>
                      <td>
                        {fmtMetric(s.rate, {
                          scale: ticksPerSec * 3600,
                          decimals: 1,
                        })}
                      </td>
                    </tr>
                  ))}
                  {(report.sinks || []).map((sk) => (
                    <tr key={`sink-${sk.id}`}>
                      <td>sink</td>
                      <td>
                        <code>{sk.id}</code>
                      </td>
                      <td>
                        {fmtMetric(sk.rate, {
                          scale: ticksPerSec * 3600,
                          decimals: 1,
                        })}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>

          <div className="wb-field-box">
            <div className="wb-field-box-title">Splitters &amp; Mergers</div>
            {(report.splitters || []).length === 0 &&
            (report.mergers || []).length === 0 ? (
              <p className="wb-muted-note">
                No splitters or mergers in this model.
              </p>
            ) : (
              <div className="wb-rule-cards">
                {(report.splitters || []).map((sp) => (
                  <div key={`sp-${sp.id}`} className="wb-rule-card">
                    <div className="wb-rule-title">
                      Splitter <code>{sp.id}</code> ({sp.policy})
                    </div>
                    <p className="wb-rule-desc">
                      {(sp.outputs || [])
                        .map(
                          (outId, i) =>
                            `${outId}: ${fmtPct(sp.share ? sp.share[i] : null)}`
                        )
                        .join(' · ')}
                    </p>
                  </div>
                ))}
                {(report.mergers || []).map((mg) => (
                  <div key={`mg-${mg.id}`} className="wb-rule-card">
                    <div className="wb-rule-title">
                      Merger <code>{mg.id}</code> ({mg.policy}) →{' '}
                      <code>{mg.output}</code>
                    </div>
                    <p className="wb-rule-desc">
                      {(mg.inputs || [])
                        .map(
                          (inId, i) =>
                            `${inId}: ${fmtPct(mg.share ? mg.share[i] : null)}`
                        )
                        .join(' · ')}
                    </p>
                  </div>
                ))}
              </div>
            )}
          </div>
        </div>
      )}

      {/* TAB 5: Full Detail Heatmaps & Replications */}
      {activeTab === 'series' && (
        <div className="wb-report-section-stack">
          {!hasFull ? (
            <div className="wb-banner wb-banner-ok">
              <strong>Summary Report Loaded</strong>
              <span>
                Click &ldquo;Fetch Full (Heatmaps)&rdquo; above to load the H1–H6
                time-series matrices and per-replication counts (
                <code>GET /simulation/report?detail=full</code>).
              </span>
            </div>
          ) : (
            <>
              {report.series ? (
                <HeatmapGrid series={report.series} tickMs={tickMs} />
              ) : (
                <p className="wb-muted-note">
                  No time-series matrices (all replications deadlocked).
                </p>
              )}

              {Array.isArray(report.replications?.finished) && (
                <div className="wb-field-box">
                  <div className="wb-field-box-title">
                    Per-Replication Finished Counts (
                    {report.replications.finished.length})
                  </div>
                  <div className="wb-rep-chips">
                    {report.replications.finished.map((val, idx) => (
                      <span
                        key={idx}
                        className={`wb-rep-chip ${val === null ? 'is-deadlock' : ''}`}
                      >
                        #{idx}:{' '}
                        <strong>
                          {val === null ? 'DEADLOCK' : fmtNum(val, 0)}
                        </strong>
                      </span>
                    ))}
                  </div>
                </div>
              )}
            </>
          )}
        </div>
      )}
    </section>
  );
}
