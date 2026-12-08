import {
  FINGERPRINT_SIGNAL_LABELS,
  FINGERPRINT_SIGNAL_NAMES,
  signalDisplayValue,
  type FingerprintSignal,
  type FingerprintSignalName,
} from '../../model/fingerprint';
import { parseEnumParam } from '../../model/searchParams';
import { UntrustedText } from '../ui/UntrustedText';

/** Props of {@link FingerprintSignalsPanel}. */
export interface FingerprintSignalsPanelProps {
  /**
   * The signals of a fingerprint as the server sent them; `undefined`
   * when the response has no `signals` member (none recorded).
   */
  signals: readonly FingerprintSignal[] | undefined;
}

interface ShownSignal {
  name: FingerprintSignalName;
  value: string;
  /** Position in the response, to tell repeated names apart. */
  index: number;
}

/**
 * The normalized signals of one fingerprint.
 *
 * Only names on the server's fixed allowlist are shown, each under a fixed
 * label, in the allowlist's order; the value is rendered as untrusted text,
 * as stored - except that a flag signal's `1` / `0` reads "Yes" / "No".
 * An entry that repeats an earlier one exactly (same name, same value) is
 * shown once: the server records the signals of every event of a
 * fingerprint. An entry under any other name is **not rendered** -
 * neither its name nor its value - so a raw fingerprint component could
 * not reach the screen even if a server sent one; the panel only states
 * how many entries it left out. Absent or empty signals are the ordinary
 * "No signals recorded" state, not an error.
 */
export function FingerprintSignalsPanel({
  signals,
}: FingerprintSignalsPanelProps) {
  const all = signals ?? [];
  const shown: ShownSignal[] = [];
  const seen = new Set<string>();
  let recognised = 0;
  all.forEach((signal, index) => {
    const name = parseEnumParam(signal.name, FINGERPRINT_SIGNAL_NAMES);
    if (name === undefined) {
      return;
    }
    recognised += 1;
    // A name cannot hold a NUL, so the pair is unambiguous.
    const pair = `${name}\0${signal.value}`;
    if (!seen.has(pair)) {
      seen.add(pair);
      shown.push({ name, value: signal.value, index });
    }
  });
  shown.sort(
    (left, right) =>
      FINGERPRINT_SIGNAL_NAMES.indexOf(left.name) -
        FINGERPRINT_SIGNAL_NAMES.indexOf(right.name) ||
      left.index - right.index,
  );
  const omitted = all.length - recognised;
  return (
    <div className="flex flex-col gap-2">
      {shown.length === 0 ? (
        <p data-state="empty" className="text-sm text-slate-600">
          No signals recorded for this fingerprint.
        </p>
      ) : (
        <dl
          aria-label="Fingerprint signals"
          className="grid grid-cols-1 gap-x-6 gap-y-2 text-sm sm:grid-cols-2 lg:grid-cols-3"
        >
          {shown.map((signal) => (
            <div
              key={`${signal.name}:${String(signal.index)}`}
              className="flex flex-col"
            >
              <dt className="font-medium text-slate-600">
                {FINGERPRINT_SIGNAL_LABELS[signal.name]}
              </dt>
              <dd className="text-slate-900">
                {signal.value === '' ? (
                  <span className="text-slate-500">
                    <span aria-hidden="true">—</span>
                    <span className="sr-only">No value</span>
                  </span>
                ) : (
                  <UntrustedText
                    value={signalDisplayValue(signal.name, signal.value)}
                    truncate={false}
                  />
                )}
              </dd>
            </div>
          ))}
        </dl>
      )}
      {omitted > 0 && (
        <p role="note" className="text-xs text-slate-600">
          {omitted === 1
            ? '1 entry with an unrecognised name is not shown.'
            : `${String(omitted)} entries with unrecognised names are not shown.`}
        </p>
      )}
    </div>
  );
}
