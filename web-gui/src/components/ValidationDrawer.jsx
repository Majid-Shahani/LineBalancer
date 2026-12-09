import { useLine } from '../context/LineContext.js';

const DOMAIN_RULE_SUMMARY = [
  {
    id: 'schema',
    title: 'AJV JSON Schema v2 (Spec Rev 3)',
    desc: 'Enforces version 2, integer ticks, ID patterns, fixed station ops, and confidence ∈ {90, 95, 99}.',
  },
  {
    id: 'op-ns',
    title: 'Shared Operations Namespace',
    desc: 'All operation IDs across transform, tag, and attach must be globally unique.',
  },
  {
    id: 'node-ns',
    title: 'Shared Nodes & Belts Namespace',
    desc: 'All IDs across source, splitter, merger, station, sink, and belt must be globally unique.',
  },
  {
    id: 'item-tag',
    title: 'Item, Tag & Sink Integrity',
    desc: 'Referenced items/tags must be declared, transforms change type, and sinks share one requirement.',
  },
  {
    id: 'port-belt',
    title: 'Bidirectional Port-Belt Agreement & DAG',
    desc: 'Belt from/to must match source, splitter, merger, station, and sink ports without cycles.',
  },
  {
    id: 'reach',
    title: 'Recipes, Routing & Warm-Up',
    desc: 'Recipes must satisfy slot/type rules, states must reach sinks, and warmup ≤ floor(horizon / 2).',
  },
];

export default function ValidationDrawer() {
  const { validation, isValidationOpen, setIsValidationOpen } = useLine();

  if (!isValidationOpen) return null;

  const { isValid, schemaErrors, domainErrors, warnings } = validation;

  return (
    <aside className="wb-drawer" aria-label="Validation Inspector">
      <div className="wb-drawer-header">
        <div>
          <h2 className="wb-drawer-title">Two-Tier Load-Time Validator</h2>
          <p className="wb-drawer-subtitle">
            AJV Schema v2 + Spec Rev 3 Semantic Checks
          </p>
        </div>
        <button
          type="button"
          className="wb-icon-btn"
          onClick={() => setIsValidationOpen(false)}
          aria-label="Close validation drawer"
        >
          ✕
        </button>
      </div>

      <div className="wb-drawer-body">
        <div
          className={`wb-banner ${isValid ? 'wb-banner-ok' : 'wb-banner-err'}`}
        >
          <strong>
            {isValid
              ? 'All Schema v2 & Semantic Checks Passing'
              : `${schemaErrors.length + domainErrors.length} Issue(s) Detected`}
          </strong>
          <span>
            {schemaErrors.length} structure error(s), {domainErrors.length}{' '}
            semantic error(s), {warnings.length} warning(s)
          </span>
        </div>

        {schemaErrors.length > 0 && (
          <section className="wb-drawer-section">
            <h3 className="wb-section-heading">
              Tier 1: JSON Schema v2 Errors ({schemaErrors.length})
            </h3>
            <ul className="wb-issue-list">
              {schemaErrors.map((err, idx) => (
                <li key={idx} className="wb-issue-item is-error">
                  <div className="wb-issue-meta">
                    {err.code && (
                      <span className="wb-badge wb-badge-red">{err.code}</span>
                    )}
                    <code className="wb-issue-path">{err.path}</code>
                  </div>
                  <span>{err.message}</span>
                </li>
              ))}
            </ul>
          </section>
        )}

        {domainErrors.length > 0 && (
          <section className="wb-drawer-section">
            <h3 className="wb-section-heading">
              Tier 2: Semantic Errors ({domainErrors.length})
            </h3>
            <ul className="wb-issue-list">
              {domainErrors.map((err, idx) => (
                <li key={idx} className="wb-issue-item is-error">
                  <div className="wb-issue-meta">
                    <span className="wb-badge wb-badge-red">
                      {err.code || err.category}
                    </span>
                    <code className="wb-issue-path">{err.path}</code>
                  </div>
                  <span>{err.message}</span>
                </li>
              ))}
            </ul>
          </section>
        )}

        {warnings.length > 0 && (
          <section className="wb-drawer-section">
            <h3 className="wb-section-heading">Warnings ({warnings.length})</h3>
            <ul className="wb-issue-list">
              {warnings.map((w, idx) => (
                <li key={idx} className="wb-issue-item is-warning">
                  <div className="wb-issue-meta">
                    <span className="wb-badge wb-badge-amber">
                      {w.code || w.category}
                    </span>
                    <code className="wb-issue-path">{w.path}</code>
                  </div>
                  <span>{w.message}</span>
                </li>
              ))}
            </ul>
          </section>
        )}

        <section className="wb-drawer-section">
          <h3 className="wb-section-heading">Active Validation Rules</h3>
          <div className="wb-rule-cards">
            {DOMAIN_RULE_SUMMARY.map((rule) => (
              <div key={rule.id} className="wb-rule-card">
                <div className="wb-rule-title">{rule.title}</div>
                <p className="wb-rule-desc">{rule.desc}</p>
              </div>
            ))}
          </div>
        </section>
      </div>
    </aside>
  );
}
