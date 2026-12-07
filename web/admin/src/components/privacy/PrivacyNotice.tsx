import { cn } from '../ui/cn';

/** Props of {@link PrivacyNotice}. */
export interface PrivacyNoticeProps {
  /**
   * Shows the four points at once. Defaults to `false`: the summary - which
   * already states that counts are exact - with the points behind
   * "Details".
   */
  open?: boolean;
  /** Extra classes of the outer element. */
  className?: string;
}

/** One-sentence form of the notice; always visible. */
export const PRIVACY_NOTICE_SUMMARY =
  'Visitor data here is masked, but counts are exact and small groups ' +
  'are not hidden: treat what you see and export as personal data.';

/**
 * The privacy notice of the console (ADR 0004 §11, threat model T-231).
 *
 * It says, in plain words, what is stored (hashes only, shown as the
 * console's own ids), what is coarse (IP addresses, for every role), that
 * counts are exact - the accepted residual: with no small-group
 * suppression, a small count, or several exports joined offline, can
 * single out a person - and what an export file contains.
 *
 * Mounted on the pages that show identity data (visitor profiles,
 * fingerprints, IP networks), next to every export control and on the
 * settings page. Static text: it reads nothing and sends nothing.
 */
export function PrivacyNotice({ open = false, className }: PrivacyNoticeProps) {
  return (
    <aside
      aria-label="Privacy notice"
      className={cn(
        'rounded-lg border border-sky-200 bg-sky-50 px-4 py-3 text-sm text-slate-800',
        className,
      )}
    >
      <p>
        <span className="font-semibold">Privacy notice.</span>{' '}
        {PRIVACY_NOTICE_SUMMARY}
      </p>
      <details open={open} className="mt-1">
        <summary className="cursor-pointer text-sky-900 underline">
          Details
        </summary>
        <dl className="mt-2 flex flex-col gap-2">
          <div>
            <dt className="font-semibold">What is stored</dt>
            <dd>
              Visitors, fingerprints and IP addresses are stored as keyed
              hashes only. The console shows short ids of its own in their
              place; the hashes, the raw fingerprint components and the
              provider&apos;s payloads are never shown and never exported.
            </dd>
          </div>
          <div>
            <dt className="font-semibold">What is coarse</dt>
            <dd>
              An IP address is kept and shown as its network only (IPv4
              /24, IPv6 /48), for every role. Nobody can see a full
              address in the console. A referrer is reduced to its origin.
            </dd>
          </div>
          <div>
            <dt className="font-semibold">Counts are exact</dt>
            <dd>
              Counts are exact: small groups are neither hidden nor
              rounded. A count of one or two - or several exports joined by
              link, time bucket, referrer or network - can point to a
              single person even though the identifiers are removed.
            </dd>
          </div>
          <div>
            <dt className="font-semibold">What exports contain</dt>
            <dd>
              An analytics export holds counts per time bucket. A URL-pair
              export holds links, not visitors. A redirect-event export
              (Admin only) holds one row per redirect attempt - event id,
              time, status, domain, referrer origin, user agent - without
              any IP address, visitor or fingerprint id, or hash. A saved
              file leaves the console: store and share it as personal
              data. Every export is recorded in the audit log.
            </dd>
          </div>
        </dl>
      </details>
    </aside>
  );
}
