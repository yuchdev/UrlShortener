import type { ReactNode } from 'react';

import { openableShortUrl } from '../../model/displayText';
import { CAMPAIGN_FIELDS } from '../../model/linkEdit';
import type { UrlPair } from '../../model/urlPairs';
import { Card } from '../ui/Card';
import { CopyButton, UntrustedText } from '../ui/UntrustedText';
import { ServerTimestamp } from './ServerTimestamp';
import { StatusBadge, type StatusTone } from './StatusBadge';

const STATUS_TONE: Readonly<Record<string, StatusTone>> = {
  active: 'success',
  disabled: 'neutral',
  expired: 'warning',
  deleted: 'danger',
};

/** Props of {@link LinkStatusBadge}. */
export interface LinkStatusBadgeProps {
  /** `status` exactly as the server sent it; shown as text. */
  status: string;
}

/** Lifecycle state of a link, written out (the colour only reinforces). */
export function LinkStatusBadge({ status }: LinkStatusBadgeProps) {
  return (
    <StatusBadge tone={STATUS_TONE[status] ?? 'neutral'}>
      <UntrustedText value={status} truncate={false} />
    </StatusBadge>
  );
}

/** Props of {@link OpenShortLink}. */
export interface OpenShortLinkProps {
  /** `short_url` as the server returned it. */
  shortUrl: string;
  /** Slug of the same link. */
  slug: string;
}

/**
 * "Open short link": the only anchor ever built from link data. Rendered
 * solely when the server-returned `short_url` passes `openableShortUrl`
 * (absolute `http(s)`, no credentials, ending in the slug); otherwise
 * nothing is rendered and the value stays copy-only. Opens a new tab with
 * `rel="noopener noreferrer"`; it is never followed or prefetched by the
 * console itself.
 */
export function OpenShortLink({ shortUrl, slug }: OpenShortLinkProps) {
  const href = openableShortUrl(shortUrl, slug);
  if (href === undefined) {
    return null;
  }
  return (
    <a
      href={href}
      target="_blank"
      rel="noopener noreferrer"
      aria-label={`Open short link ${slug} in a new tab`}
      className="rounded px-2.5 py-1.5 text-sm font-medium text-sky-800 underline hover:bg-slate-100 focus-visible:outline-2 focus-visible:outline-offset-2 focus-visible:outline-sky-600"
    >
      Open short link
    </a>
  );
}

function Field({ label, children }: { label: string; children: ReactNode }) {
  return (
    <div className="flex min-w-0 flex-col gap-0.5">
      <dt className="text-xs font-semibold text-slate-600">{label}</dt>
      <dd className="m-0 flex min-w-0 flex-wrap items-center gap-2 text-sm text-slate-900">
        {children}
      </dd>
    </div>
  );
}

/** Props of {@link UrlPairSummaryCard}. */
export interface UrlPairSummaryCardProps {
  /** The link, as last confirmed by the server. */
  pair: UrlPair;
  /** Controls shown in the card header (edit, enable / disable). */
  actions?: ReactNode;
}

/**
 * Identity header of a link. Everything is read-only here: slug, target
 * URL and redirect type are immutable through the console, and every
 * user-controlled value (target, short URL, tags, metadata, campaign) is
 * rendered as text with a copy button for the raw value.
 */
export function UrlPairSummaryCard({ pair, actions }: UrlPairSummaryCardProps) {
  const metadata = Object.entries(pair.metadata);
  const campaign = CAMPAIGN_FIELDS.flatMap((field) => {
    const value = pair.campaign?.[field];
    return value === undefined ? [] : [{ field, value }];
  });
  return (
    <Card title="Link" actions={actions} aria-label="Link">
      <dl className="grid gap-4 md:grid-cols-2">
        <Field label="Short code">
          <span className="font-mono">{pair.slug}</span>
          <CopyButton value={pair.slug} label="Copy short code" />
        </Field>
        <Field label="Status">
          <LinkStatusBadge status={pair.status} />
        </Field>
        <Field label="Target URL">
          <UntrustedText value={pair.url} className="max-w-md" />
          <CopyButton value={pair.url} label="Copy target URL" />
        </Field>
        <Field label="Short URL">
          <UntrustedText value={pair.short_url} className="max-w-md" />
          <CopyButton value={pair.short_url} label="Copy short URL" />
          <OpenShortLink shortUrl={pair.short_url} slug={pair.slug} />
        </Field>
        <Field label="Redirect type">
          <UntrustedText value={pair.redirect_type} />
        </Field>
        <Field label="Expires">
          <ServerTimestamp value={pair.expires_at} emptyText="Never" />
        </Field>
        <Field label="Redirects (all time)">
          <span data-testid="lifetime-redirects">
            {pair.stats.total_redirects.toLocaleString('en-US')}
          </span>
        </Field>
        <Field label="Created">
          <ServerTimestamp value={pair.created_at} />
        </Field>
        <Field label="Last updated">
          <ServerTimestamp value={pair.updated_at} />
        </Field>
        <Field label="Tags">
          {pair.tags.length === 0 ? (
            <span className="text-slate-500">None</span>
          ) : (
            <ul aria-label="Tags" className="flex flex-wrap gap-1">
              {pair.tags.map((tag) => (
                <li
                  key={tag}
                  className="rounded-full bg-slate-200 px-2 py-0.5 text-xs font-medium text-slate-800"
                >
                  <UntrustedText value={tag} className="max-w-40" />
                </li>
              ))}
            </ul>
          )}
        </Field>
        <Field label="Campaign">
          {campaign.length === 0 ? (
            <span className="text-slate-500">None</span>
          ) : (
            <ul aria-label="Campaign" className="flex min-w-0 flex-col gap-0.5">
              {campaign.map(({ field, value }) => (
                <li key={field} className="flex min-w-0 gap-1">
                  <span className="text-slate-600">{field}:</span>
                  <UntrustedText value={value} />
                </li>
              ))}
            </ul>
          )}
        </Field>
        <Field label="Metadata">
          {metadata.length === 0 ? (
            <span className="text-slate-500">None</span>
          ) : (
            <ul aria-label="Metadata" className="flex min-w-0 flex-col gap-0.5">
              {metadata.map(([key, value]) => (
                <li key={key} className="flex min-w-0 gap-1">
                  <UntrustedText value={key} className="max-w-40 font-mono" />
                  <span aria-hidden="true">=</span>
                  <UntrustedText value={value} />
                </li>
              ))}
            </ul>
          )}
        </Field>
      </dl>
    </Card>
  );
}
