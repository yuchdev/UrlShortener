import { Link } from '@tanstack/react-router';

import {
  IDENTITY_KIND_NOUNS,
  type IdentityKind,
} from '../../model/identity';
import { isIdentityId, shortIdentityId } from '../../model/identityId';
import { CopyButton } from '../ui/UntrustedText';

/** Props of {@link SurrogateId}. */
export interface SurrogateIdProps {
  /** The opaque surrogate id, as sent; `undefined` when the row has none. */
  id: string | undefined;
  /** What the id identifies; picks the page a link leads to. */
  kind: IdentityKind;
  /**
   * Links the id to the record's explorer page. Defaults to `true`. Pass
   * `false` where the reader is already on that page.
   */
  link?: boolean;
  /** Adds the "copy full ID" button. Defaults to `true`. */
  copyable?: boolean;
}

const LINK_CLASS =
  'rounded font-mono text-sky-800 underline focus-visible:outline-2 ' +
  'focus-visible:outline-offset-2 focus-visible:outline-sky-600';

const KIND_LABELS: Readonly<Record<IdentityKind, string>> = {
  visitor: 'Visitor profile',
  fingerprint: 'Fingerprint',
  ip: 'IP network',
};

/**
 * An identity record's opaque surrogate id (32 lowercase hex digits).
 *
 * Shown shortened (`0a1b2c3d…`); the full id is available only through the
 * copy button and in the address of the record's page. The id is random,
 * so there is nothing behind it to reveal. The link is a plain navigation:
 * nothing is requested until it is followed.
 *
 * A value that is not a surrogate id is never linked, copied or echoed
 * (whatever it is, it is not something this console should repeat): the
 * cell says "Unrecognised ID". An absent id is an em-dash.
 */
export function SurrogateId({
  id,
  kind,
  link = true,
  copyable = true,
}: SurrogateIdProps) {
  const noun = IDENTITY_KIND_NOUNS[kind];
  if (id === undefined || id === '') {
    return (
      <span data-state="absent" className="text-slate-500">
        <span aria-hidden="true">—</span>
        <span className="sr-only">No {noun}</span>
      </span>
    );
  }
  if (!isIdentityId(id)) {
    return (
      <span data-state="invalid" className="text-slate-600">
        Unrecognised ID
      </span>
    );
  }
  const short = shortIdentityId(id);
  const name = `${KIND_LABELS[kind]} ${short}`;
  let shown = (
    <span>
      <span className="sr-only">{KIND_LABELS[kind]} </span>
      <span className="font-mono">{short}</span>
    </span>
  );
  if (link) {
    // One literal route per kind keeps the links typed against the router.
    if (kind === 'visitor') {
      shown = (
        <Link
          to="/visitor-profiles/$id"
          params={{ id }}
          className={LINK_CLASS}
          aria-label={name}
        >
          {short}
        </Link>
      );
    } else if (kind === 'fingerprint') {
      shown = (
        <Link
          to="/fingerprints/$id"
          params={{ id }}
          className={LINK_CLASS}
          aria-label={name}
        >
          {short}
        </Link>
      );
    } else {
      shown = (
        <Link
          to="/ips/$id"
          params={{ id }}
          className={LINK_CLASS}
          aria-label={name}
        >
          {short}
        </Link>
      );
    }
  }
  return (
    <span
      data-state="value"
      className="inline-flex items-center gap-1 whitespace-nowrap"
    >
      {shown}
      {copyable && <CopyButton value={id} label={`Copy full ID of ${noun} ${short}`} />}
    </span>
  );
}
