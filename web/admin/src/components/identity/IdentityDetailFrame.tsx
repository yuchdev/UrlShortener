import { Link, useParams } from '@tanstack/react-router';
import type { ReactNode } from 'react';

import type { IdentityRecordChecks } from '../../api/identityApi';
import { describeApiError } from '../../api/queryApi';
import {
  useIdentityRecord,
  type IdentityRelatedResult,
} from '../../hooks/useIdentityExplorer';
import {
  IDENTITY_KIND_NOUNS,
  type IdentityKind,
  type IdentityRelation,
} from '../../model/identity';
import { isIdentityId, shortIdentityId } from '../../model/identityId';
import {
  AdminOnlyPage,
  isAccessDenied,
  useReportDenied,
} from '../admin/AdminOnlyPage';
import {
  IdentityTimeline,
  type IdentityTimelineEntry,
} from '../analytics/IdentityTimeline';
import { PrivacyNotice } from '../privacy/PrivacyNotice';
import { EmptyState } from '../ui/EmptyState';
import { ErrorState } from '../ui/ErrorState';
import { Spinner } from '../ui/Spinner';
import { CopyButton } from '../ui/UntrustedText';
import { toTimelineEntries } from './RelatedSection';

const BACK_LINK_CLASS =
  'rounded text-sm font-medium text-sky-800 underline ' +
  'focus-visible:outline-2 focus-visible:outline-offset-2 ' +
  'focus-visible:outline-sky-600';

/** Area named by the gate of every explorer page. */
export const IDENTITY_AREA = 'the identity explorer';

const KIND_TITLES: Readonly<Record<IdentityKind, string>> = {
  visitor: 'Visitor profile',
  fingerprint: 'Fingerprint',
  ip: 'IP network',
};

const LIST_ROUTES = {
  visitor: '/visitor-profiles',
  fingerprint: '/fingerprints',
  ip: '/ips',
} as const satisfies Readonly<Record<IdentityKind, string>>;

const LIST_LINK_TEXT: Readonly<Record<IdentityKind, string>> = {
  visitor: 'All visitor profiles',
  fingerprint: 'All fingerprints',
  ip: 'All IP networks',
};

/** A titled block of a detail page. */
export function DetailSection({
  title,
  children,
}: {
  title: string;
  children: ReactNode;
}) {
  return (
    <section aria-label={title} className="flex flex-col gap-3">
      <h2 className="text-lg font-semibold text-slate-900">{title}</h2>
      {children}
    </section>
  );
}

/** One labelled fact of a record. */
export function Fact({ label, children }: { label: string; children: ReactNode }) {
  return (
    <div className="flex flex-col gap-0.5">
      <dt className="text-sm font-medium text-slate-600">{label}</dt>
      <dd className="text-sm text-slate-900">{children}</dd>
    </div>
  );
}

/** The facts of a record, as a description list. */
export function FactList({
  label,
  children,
}: {
  label: string;
  children: ReactNode;
}) {
  return (
    <dl
      aria-label={label}
      className="grid grid-cols-1 gap-x-6 gap-y-3 rounded-lg border border-slate-200 bg-white p-4 sm:grid-cols-2 lg:grid-cols-3"
    >
      {children}
    </dl>
  );
}

/**
 * The timeline entries of a related list - only while its section is open
 * and its page has arrived.
 *
 * @typeParam R The relation.
 * @param result The related list.
 * @returns The entries of the rows on screen; none for a closed section.
 */
export function loadedEntries<R extends IdentityRelation>(
  result: IdentityRelatedResult<R>,
): IdentityTimelineEntry[] {
  return result.open && result.query.data !== undefined
    ? toTimelineEntries(result.relation, result.query.data.items)
    : [];
}

/** Props of {@link LoadedTimeline}. */
export interface LoadedTimelineProps {
  /** Entries of the open sections ({@link loadedEntries}). */
  entries: readonly IdentityTimelineEntry[];
  /** Whether any related section is open. */
  anyOpen: boolean;
}

/**
 * The timeline of a detail page. It merges the rows of the related
 * sections the operator has opened (the pages on screen, nothing more) and
 * requests nothing itself: with every section closed it says so instead
 * of loading anything.
 */
export function LoadedTimeline({ entries, anyOpen }: LoadedTimelineProps) {
  return (
    <DetailSection title="Timeline">
      <p className="text-sm text-slate-600">
        Combines the rows currently shown in the sections opened below.
      </p>
      {anyOpen ? (
        <IdentityTimeline
          entries={entries}
          emptyText="The opened sections hold no rows."
        />
      ) : (
        <p data-state="closed" className="text-sm text-slate-600">
          Nothing loaded yet: open a section below to add its rows here.
        </p>
      )}
    </DetailSection>
  );
}

interface RecordProps<T> {
  kind: IdentityKind;
  id: string;
  checks: IdentityRecordChecks<T>;
  onDenied: () => void;
  children: (record: T, id: string, onDenied: () => void) => ReactNode;
}

function IdentityRecord<T>({
  kind,
  id,
  checks,
  onDenied,
  children,
}: RecordProps<T>) {
  const { data, error, refetch } = useIdentityRecord(kind, id, checks);
  useReportDenied(error, onDenied);
  if (isAccessDenied(error)) {
    return null;
  }
  if (data === undefined) {
    if (error === null) {
      return <Spinner label={`Loading ${IDENTITY_KIND_NOUNS[kind]}`} />;
    }
    if (error.code === 'not_found') {
      return (
        <EmptyState
          title={`${KIND_TITLES[kind]} not found`}
          description={`No ${IDENTITY_KIND_NOUNS[kind]} has this ID. It may no longer be retained.`}
        />
      );
    }
    const described = describeApiError(error);
    return (
      <ErrorState
        title={described.title}
        message={described.message}
        requestId={described.requestId}
        onRetry={
          described.retryable
            ? () => {
                void refetch();
              }
            : undefined
        }
      />
    );
  }
  return <>{children(data, id, onDenied)}</>;
}

/** Props of {@link IdentityDetailFrame}. */
export interface IdentityDetailFrameProps<T> {
  /** The kind of record the page shows. */
  kind: IdentityKind;
  /** Guard and schema of the record's response. */
  checks: IdentityRecordChecks<T>;
  /** Renders the loaded record. */
  children: (record: T, id: string, onDenied: () => void) => ReactNode;
}

/**
 * Frame of the three identity detail pages
 * (`/admin/{visitor-profiles|fingerprints|ips}/{id}`).
 *
 * Admin-only (`AdminOnlyPage`): without the admin hint nothing below is
 * mounted and no request is sent; a `403` from any read of the page drops
 * the caches and re-reads the session. The id from the address is checked
 * against the surrogate grammar **before** anything is requested: anything
 * else is the invalid-address state and is never sent to the server, nor
 * echoed. A well-formed unknown id is the not-found state (`404`). Opening
 * the page requests the record alone; related lists are requested by
 * their sections.
 */
export function IdentityDetailFrame<T>({
  kind,
  checks,
  children,
}: IdentityDetailFrameProps<T>) {
  const params = useParams({ strict: false });
  const id = typeof params.id === 'string' ? params.id : '';
  const valid = isIdentityId(id);
  const noun = IDENTITY_KIND_NOUNS[kind];
  return (
    <AdminOnlyPage area={IDENTITY_AREA}>
      {(onDenied) => (
        <div className="flex flex-col gap-4">
          <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
            <h1 className="text-xl font-semibold text-slate-900">
              {valid ? (
                <>
                  {KIND_TITLES[kind]}{' '}
                  <span className="font-mono">{shortIdentityId(id)}</span>
                </>
              ) : (
                `Invalid ${noun} address`
              )}
            </h1>
            {valid && (
              <CopyButton value={id} label={`Copy full ID of this ${noun}`} />
            )}
            <Link to={LIST_ROUTES[kind]} className={BACK_LINK_CLASS}>
              {LIST_LINK_TEXT[kind]}
            </Link>
          </div>
          <PrivacyNotice />
          {valid ? (
            <IdentityRecord
              key={id}
              kind={kind}
              id={id}
              checks={checks}
              onDenied={onDenied}
            >
              {children}
            </IdentityRecord>
          ) : (
            <EmptyState
              title={`This is not a valid ${noun} address`}
              description="A record ID is exactly 32 lowercase hexadecimal characters. Check the address, or pick the record from the list. Nothing was requested."
            />
          )}
        </div>
      )}
    </AdminOnlyPage>
  );
}
