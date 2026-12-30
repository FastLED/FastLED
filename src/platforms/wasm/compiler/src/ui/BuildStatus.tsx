import { useState, useSyncExternalStore } from 'react';
import { formatBuildError, hasLocatedError, parseDiagnostic } from '../engine/buildStream.ts';
import type { BuildDiagnostic, BuildState } from '../engine/buildStream.ts';
import { engineStore } from '../engine/store.ts';
import { CloseIcon } from './icons.tsx';

function useBuild(): BuildState {
  return useSyncExternalStore(engineStore.subscribeBuild, engineStore.getBuild);
}

const BADGE_TEXT: Record<Exclude<BuildState['status'], 'idle'>, string> = {
  compiling: 'Compiling…',
  live: 'Live',
  error: 'Build Error',
};

/**
 * FastLED/cli's build status in the toolbar. Nothing is shown where there is
 * no build stream. After a failed build it is a button that brings the error
 * overlay back.
 */
export function BuildBadge() {
  const build = useBuild();
  if (build.status === 'idle') {
    return null;
  }
  const label = BADGE_TEXT[build.status];
  return (
    <span className="fl-build-badge" data-status={build.status} role="status" aria-live="polite">
      <span className="fl-build-dot" aria-hidden="true" />
      {build.status === 'error' ? (
        <button
          type="button"
          className="fl-build-badge-btn"
          title={build.errorDismissed ? 'Show the build error' : build.message}
          onClick={() => engineStore.setBuild({ ...build, errorDismissed: false })}
        >
          {label}
        </button>
      ) : (
        <span title={build.message || undefined}>{label}</span>
      )}
    </span>
  );
}

function Diagnostic({ item }: { item: BuildDiagnostic }) {
  return (
    <li className="fl-build-diagnostic" data-severity={item.severity}>
      <span className="where">
        <span className="file">{item.file}</span>
        <span className="punct">:</span>
        <span className="line">{item.line}</span>
        {item.column !== null && (
          <>
            <span className="punct">:</span>
            <span className="column">{item.column}</span>
          </>
        )}
      </span>
      <span className="severity">{item.severity}</span>
      <span className="message">{item.message}</span>
    </li>
  );
}

/** How much of the build's raw output is shown when no diagnostic could be read from it. */
const RAW_LOG_LINES = 30;

/**
 * Shown over the canvas after a failed build. The sketch underneath is the
 * last good build and keeps running; the overlay goes away by itself when
 * the next build starts.
 */
export function BuildErrorOverlay() {
  const build = useBuild();
  const [copied, setCopied] = useState(false);
  if (build.status !== 'error' || build.errorDismissed) {
    return null;
  }
  const problems = build.diagnostics.filter((d) => d.severity !== 'note');
  const errors = problems.filter((d) => d.severity === 'error').length;
  const warnings = problems.length - errors;
  const counts = [
    errors > 0 ? `${errors} ${errors === 1 ? 'error' : 'errors'}` : '',
    warnings > 0 ? `${warnings} ${warnings === 1 ? 'warning' : 'warnings'}` : '',
  ].filter((part) => part !== '');

  const copy = async (): Promise<void> => {
    try {
      await navigator.clipboard.writeText(formatBuildError(build));
      setCopied(true);
      window.setTimeout(() => setCopied(false), 1500);
    } catch {
      engineStore.showToast('Clipboard unavailable; select the text and copy it.', 3000);
    }
  };

  return (
    <section className="fl-build-error" role="alert" aria-label="Build error">
      <header className="fl-build-error-header">
        <strong>{build.message}</strong>
        {counts.length > 0 && <span className="fl-build-error-counts">{counts.join(', ')}</span>}
        <button type="button" className="fl-btn" onClick={() => void copy()}>
          {copied ? 'Copied' : 'Copy error'}
        </button>
        <button
          type="button"
          className="fl-btn icon-only"
          aria-label="Dismiss build error"
          title="Hide; the Build Error badge in the toolbar shows it again"
          onClick={() => engineStore.setBuild({ ...build, errorDismissed: true })}
        >
          <CloseIcon />
        </button>
      </header>
      <p className="fl-build-error-note">The canvas shows the last build that worked.</p>
      <div className="fl-build-error-body">
        {build.diagnostics.length > 0 && (
          <ol className="fl-build-diagnostics">
            {build.diagnostics.map((item, index) => (
              <Diagnostic key={index} item={item} />
            ))}
          </ol>
        )}
        {/* A linker or driver error has no file and line: it is only in the output. */}
        {!hasLocatedError(build) && (
          <pre className="fl-build-log">
            {build.log
              .filter((line) => parseDiagnostic(line) === null)
              .slice(-RAW_LOG_LINES)
              .join('\n')}
          </pre>
        )}
      </div>
    </section>
  );
}
