import type { ReactNode } from 'react';

import { describeApiError } from '../api/queryApi';
import { PermissionGate } from '../auth/PermissionGate';
import { PrivacyNotice } from '../components/privacy/PrivacyNotice';
import { Button } from '../components/ui/Button';
import { Card } from '../components/ui/Card';
import { EmptyState } from '../components/ui/EmptyState';
import { ErrorState } from '../components/ui/ErrorState';
import { Spinner } from '../components/ui/Spinner';
import { UntrustedText } from '../components/ui/UntrustedText';
import { useSettings } from '../hooks/useSettings';
import {
  describeExpiry,
  describeFingerprintProvider,
  describeIpGranularity,
  describeMasking,
  describeRetention,
  type SystemSettings,
} from '../model/settings';

function Row({
  label,
  field,
  children,
}: {
  label: string;
  /** Wire name of the field; the row's test id. */
  field: string;
  children: ReactNode;
}) {
  return (
    <div className="grid gap-1 py-2 sm:grid-cols-[16rem_1fr] sm:gap-4">
      <dt className="text-sm font-medium text-slate-700">{label}</dt>
      <dd data-testid={`setting-${field}`} className="text-sm text-slate-900">
        {children}
      </dd>
    </div>
  );
}

function yesNo(value: boolean, yes = 'Yes', no = 'No'): string {
  return value ? yes : no;
}

/** A configured name, shown as text whatever it holds. */
function Name({ value }: { value: string }) {
  return <UntrustedText truncate={false} className="font-mono" value={value} />;
}

function bytes(value: number): string {
  return `${value.toLocaleString('en-US')} bytes`;
}

function SettingsView({ settings }: { settings: SystemSettings }) {
  const { privacy, shortener, backend } = settings;
  return (
    <>
      <Card title="Privacy and retention">
        <dl className="divide-y divide-slate-100">
          <Row label="Visitor tracking" field="tracking_enabled">
            {yesNo(
              privacy.tracking_enabled,
              'On: fingerprints and visitor profiles are collected',
              'Off: no fingerprints or visitor profiles are collected',
            )}
          </Row>
          <Row label="Fingerprint provider" field="fingerprint_provider">
            {describeFingerprintProvider(privacy.fingerprint_provider)}
          </Row>
          <Row label="Masking" field="masking">
            {describeMasking(privacy.masking)}
          </Row>
          <Row label="IP addresses" field="coarse_ip_granularity">
            {describeIpGranularity(privacy.coarse_ip_granularity)}
          </Row>
          <Row label="Visitor data is kept for" field="identity_retention_days">
            {describeRetention(privacy.identity_retention_days)}
          </Row>
          <Row label="Audit log is kept for" field="audit_retention_days">
            {describeRetention(privacy.audit_retention_days)}
          </Row>
        </dl>
      </Card>
      <PrivacyNotice open />
      <Card title="Short links">
        <dl className="divide-y divide-slate-100">
          <Row label="Address of short links" field="base_domain">
            {shortener.base_domain === '' ? (
              'Not set (the address of the request is used)'
            ) : (
              <Name value={shortener.base_domain} />
            )}
          </Row>
          <Row label="Length of generated short codes" field="generated_slug_length">
            {shortener.generated_slug_length.toLocaleString('en-US')} characters
          </Row>
          <Row label="Default redirect" field="default_redirect_type">
            <Name value={shortener.default_redirect_type} />
          </Row>
          <Row label="New links expire after" field="default_expiry_seconds">
            {describeExpiry(shortener.default_expiry_seconds)}
          </Row>
          <Row label="Targets on private networks" field="allow_private_targets">
            {yesNo(shortener.allow_private_targets, 'Allowed', 'Refused')}
          </Row>
          <Row label="Redirect analytics" field="analytics_enabled">
            {yesNo(shortener.analytics_enabled, 'On', 'Off')}
          </Row>
        </dl>
      </Card>
      <Card title="Server">
        <dl className="divide-y divide-slate-100">
          <Row label="Version" field="version">
            <Name value={settings.version} />
          </Row>
          <Row label="Link storage" field="backend.metadata">
            <Name value={backend.metadata} />{' '}
            {yesNo(
              settings.persistent,
              '(links survive a restart)',
              '(links are lost on restart)',
            )}
          </Row>
          <Row label="Cache" field="backend.cache">
            <Name value={backend.cache} />
          </Row>
          <Row label="Analytics storage" field="backend.analytics">
            <Name value={backend.analytics} />
          </Row>
          <Row label="Rate limiting of the public API" field="backend.rate_limit">
            <Name value={backend.rate_limit} />
          </Row>
          <Row label="Your access" field="read_only">
            {yesNo(
              settings.read_only,
              'Read-only: you can view and export aggregates',
              'Admin: you can also change links and manage users',
            )}
          </Row>
          <Row label="Largest request body" field="max_request_body_bytes">
            {bytes(shortener.max_request_body_bytes)}
          </Row>
          <Row label="Longest request address" field="max_request_target_length">
            {bytes(shortener.max_request_target_length)}
          </Row>
          <Row label="Longest request ID" field="request_id_max_length">
            {bytes(shortener.request_id_max_length)}
          </Row>
        </dl>
      </Card>
    </>
  );
}

function SettingsBody() {
  const { data, error, isPending, isFetching, refetch } = useSettings();
  const described = error === null ? null : describeApiError(error);

  return (
    <>
      <div className="flex flex-wrap items-center justify-between gap-3">
        <p className="max-w-3xl text-sm text-slate-600">
          How this server is configured. Nothing here can be changed in the
          console: settings come from the server&apos;s start-up
          configuration and take effect when it is restarted. Secrets -
          keys, salts, passwords, storage addresses - are never sent to the
          console.
        </p>
        <div className="flex items-center gap-2">
          {isFetching && <Spinner label="Loading settings" />}
          <Button
            variant="secondary"
            aria-disabled={isFetching}
            onClick={() => {
              if (!isFetching) {
                void refetch();
              }
            }}
          >
            Refresh
          </Button>
        </div>
      </div>
      {described !== null && (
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
      )}
      {data === undefined && isPending && described === null && (
        <p className="text-sm text-slate-600">Loading settings…</p>
      )}
      {data !== undefined && described === null && (
        <SettingsView settings={data} />
      )}
    </>
  );
}

/**
 * Settings (`/admin/settings`): the allowlisted, non-secret facts of
 * `system.info`, read-only, in plain words - privacy and retention first
 * (tracking, provider, masking, IP granularity, the two retention
 * windows), then the short-link behaviour and the server itself - with
 * the privacy notice.
 *
 * There is no edit control and no request other than the one `GET`: the
 * console cannot change a setting (ADR 0004 §9). Needs `settings:read`,
 * which both roles hold.
 */
export function SettingsPage() {
  return (
    <div className="flex flex-col gap-4">
      <h1 className="text-xl font-semibold text-slate-900">Settings</h1>
      <PermissionGate
        permission="settings:read"
        fallback={
          <EmptyState
            title="Not available"
            description="Your role does not include settings."
          />
        }
      >
        <SettingsBody />
      </PermissionGate>
    </div>
  );
}
