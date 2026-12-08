import { toDisplayText } from '../../model/displayText';
import { parseServerTime, type ServerTime } from '../../model/linkAnalytics';
import { MaskedIp } from '../privacy/MaskedIp';
import { SurrogateId } from '../privacy/SurrogateId';
import { UntrustedText } from '../ui/UntrustedText';
import { RiskBadge } from './RiskBadge';
import { ServerTimestamp } from './ServerTimestamp';
import { SlugLink } from './SlugLink';

/** One entry of an {@link IdentityTimeline}. */
export type IdentityTimelineEntry =
  | {
      /** A redirect / tracking event. */
      kind: 'event';
      /** When it happened. */
      at: ServerTime;
      /** Short code of the link. */
      slug: string;
      /** Risk level of the event, as sent. */
      risk_level: string;
      /** Referrer origin; untrusted text. Empty or absent: direct. */
      referrer?: string;
    }
  | {
      /** A fingerprint seen for the record. */
      kind: 'fingerprint';
      /** When it was last seen. */
      at: ServerTime;
      /** Surrogate id of the fingerprint. */
      id: string;
      /** Provider name; untrusted text. */
      provider: string;
    }
  | {
      /** A coarse network seen for the record. */
      kind: 'ip';
      /** When it was last seen. */
      at: ServerTime;
      /** Surrogate id of the network record. */
      id: string;
      /** The coarse network, as sent. */
      ip_coarse: string;
    }
  | {
      /** A visitor profile seen for the record. */
      kind: 'visitor';
      /** When it was last seen. */
      at: ServerTime;
      /** Surrogate id of the profile. */
      id: string;
    }
  | {
      /** A fingerprint regeneration. */
      kind: 'regeneration';
      /** When it happened. */
      at: ServerTime;
      /** Surrogate id of the fingerprint, when known. */
      fingerprint_id?: string;
    };

/** Props of {@link IdentityTimeline}. */
export interface IdentityTimelineProps {
  /** The entries, in any order. */
  entries: readonly IdentityTimelineEntry[];
  /** Text shown when there are none. */
  emptyText?: string;
}

const KIND_LABELS: Readonly<Record<IdentityTimelineEntry['kind'], string>> = {
  event: 'Redirect',
  fingerprint: 'Fingerprint seen',
  ip: 'Network seen',
  visitor: 'Visitor profile seen',
  regeneration: 'Fingerprint regenerated',
};

function EntryBody({ entry }: { entry: IdentityTimelineEntry }) {
  switch (entry.kind) {
    case 'event':
      return (
        <>
          <SlugLink slug={entry.slug} />
          <RiskBadge level={toDisplayText(entry.risk_level)} />
          {entry.referrer !== undefined && entry.referrer !== '' ? (
            <span className="inline-flex items-baseline gap-1">
              <span className="text-slate-600">from</span>
              <UntrustedText value={entry.referrer} />
            </span>
          ) : (
            <span className="text-slate-600">no referrer</span>
          )}
        </>
      );
    case 'fingerprint':
      return (
        <>
          <SurrogateId id={entry.id} kind="fingerprint" copyable={false} />
          <UntrustedText value={entry.provider} />
        </>
      );
    case 'ip':
      return (
        <>
          <MaskedIp value={entry.ip_coarse} />
          <SurrogateId id={entry.id} kind="ip" copyable={false} />
        </>
      );
    case 'visitor':
      return <SurrogateId id={entry.id} kind="visitor" copyable={false} />;
    case 'regeneration':
      return entry.fingerprint_id === undefined ? null : (
        <SurrogateId
          id={entry.fingerprint_id}
          kind="fingerprint"
          copyable={false}
        />
      );
  }
}

/**
 * A mixed chronological feed - redirects, fingerprints and networks seen,
 * regenerations - newest first (entries whose time cannot be read come
 * last, in the order given).
 *
 * Presentational: it shows the entries it is handed and requests nothing.
 * Every server string is a text node (`UntrustedText`); a referrer is
 * never turned into a link, a network is shown as received (`MaskedIp`),
 * and records are referred to by their surrogate id only.
 */
export function IdentityTimeline({
  entries,
  emptyText = 'No activity to show.',
}: IdentityTimelineProps) {
  if (entries.length === 0) {
    return (
      <p data-state="empty" className="text-sm text-slate-600">
        {emptyText}
      </p>
    );
  }
  const ordered = entries
    .map((entry, index) => ({
      entry,
      index,
      seconds: parseServerTime(entry.at),
    }))
    .sort(
      (left, right) =>
        (right.seconds ?? -1) - (left.seconds ?? -1) || left.index - right.index,
    );
  return (
    <ol aria-label="Timeline" className="flex flex-col gap-2 text-sm">
      {ordered.map(({ entry, index }) => (
        <li
          key={index}
          data-kind={entry.kind}
          className="flex flex-wrap items-center gap-x-3 gap-y-1 rounded-md border border-slate-200 bg-white px-3 py-2"
        >
          <ServerTimestamp value={entry.at} emptyText="Unknown time" />
          <span className="font-medium text-slate-900">
            {KIND_LABELS[entry.kind]}
          </span>
          <EntryBody entry={entry} />
        </li>
      ))}
    </ol>
  );
}
