import { useLine } from '../../context/LineContext.js';
import { ticksToSeconds } from '../../schema/limits.js';

export default function LayoutStagePlaceholder() {
  const { model, setActiveStage } = useLine();
  const nodes = model?.nodes || {};
  const source = Array.isArray(nodes.source) ? nodes.source : [];
  const splitter = Array.isArray(nodes.splitter) ? nodes.splitter : [];
  const merger = Array.isArray(nodes.merger) ? nodes.merger : [];
  const station = Array.isArray(nodes.station) ? nodes.station : [];
  const sink = Array.isArray(nodes.sink) ? nodes.sink : [];
  const belt = Array.isArray(nodes.belt) ? nodes.belt : [];
  const layoutEntries = Object.entries(model?.ui?.layout || {});

  return (
    <div className="wb-stage-container">
      <div className="wb-card">
        <div className="wb-card-header">
          <div>
            <h2 className="wb-card-title">Line Layout Architect (Spec v2)</h2>
            <p className="wb-card-subtitle">
              Current model nodes (including <code>merger</code>), belts in
              integer ticks (1 tick = 10 ms), and explicit{' '}
              <code>ui.layout</code> coordinates
            </p>
          </div>
          <button
            type="button"
            className="wb-btn wb-btn-secondary"
            onClick={() => setActiveStage('recipe')}
          >
            ← Back to Recipe
          </button>
        </div>

        <div className="wb-summary-grid">
          <div className="wb-stat-box">
            <span className="wb-stat-label">Sources</span>
            <strong className="wb-stat-value">{source.length}</strong>
            <span className="wb-stat-meta">
              {source.map((s) => `${s.id}: ${s.itemId}`).join(', ') || 'None'}
            </span>
          </div>

          <div className="wb-stat-box">
            <span className="wb-stat-label">Splitters</span>
            <strong className="wb-stat-value">{splitter.length}</strong>
            <span className="wb-stat-meta">
              {splitter
                .map((sp) => `${sp.id}: ${sp.outputPolicy || 'shortestQueue'}`)
                .join(', ') || 'None'}
            </span>
          </div>

          <div className="wb-stat-box">
            <span className="wb-stat-label">Mergers</span>
            <strong className="wb-stat-value">{merger.length}</strong>
            <span className="wb-stat-meta">
              {merger
                .map((mg) => `${mg.id}: ${mg.inputPolicy || 'firstBlocked'}`)
                .join(', ') || 'None'}
            </span>
          </div>

          <div className="wb-stat-box">
            <span className="wb-stat-label">Stations</span>
            <strong className="wb-stat-value">{station.length}</strong>
            <span className="wb-stat-meta">
              {station
                .map((st) => {
                  const ops = Array.isArray(st.ops) ? st.ops : [];
                  const hasLognorm = ops.some((o) => o.dist === 'lognormal');
                  return `${st.id} (${ops.length} op${ops.length === 1 ? '' : 's'}${hasLognorm ? ', lognormal' : ''})`;
                })
                .join(', ') || 'None'}
            </span>
          </div>

          <div className="wb-stat-box">
            <span className="wb-stat-label">Sinks</span>
            <strong className="wb-stat-value">{sink.length}</strong>
            <span className="wb-stat-meta">
              {sink
                .map((sk) => `${sk.id}: ${sk.needs?.itemId || '?'}`)
                .join(', ') || 'None'}
            </span>
          </div>

          <div className="wb-stat-box">
            <span className="wb-stat-label">Conveyor Belts</span>
            <strong className="wb-stat-value">{belt.length}</strong>
            <span className="wb-stat-meta">
              {belt
                .map(
                  (b) =>
                    `${b.id}: ${b.from}→${b.to} (${ticksToSeconds(b.travelTime)}s, cap ${b.capacity})`
                )
                .join(' | ') || 'None'}
            </span>
          </div>

          <div className="wb-stat-box">
            <span className="wb-stat-label">Saved ui.layout Coords</span>
            <strong className="wb-stat-value">{layoutEntries.length}</strong>
            <span className="wb-stat-meta">
              {layoutEntries
                .map(([id, pos]) => `${id}: ${pos.x}, ${pos.y}`)
                .join(' | ') || 'None'}
            </span>
          </div>
        </div>
      </div>
    </div>
  );
}
