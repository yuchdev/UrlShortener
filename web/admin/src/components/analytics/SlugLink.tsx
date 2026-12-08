import { Link } from '@tanstack/react-router';

import { isValidSlug } from '../../model/urlPairs';
import { UntrustedText } from '../ui/UntrustedText';

/** Props of {@link SlugLink}. */
export interface SlugLinkProps {
  /** A short code as the server sent it. */
  slug: string;
}

/**
 * A short code linking to that link's detail page. A value outside the
 * slug grammar is shown as untrusted text and not linked. Following the
 * link is a plain navigation; nothing is requested before.
 */
export function SlugLink({ slug }: SlugLinkProps) {
  if (!isValidSlug(slug)) {
    return <UntrustedText value={slug} className="font-mono" />;
  }
  return (
    <Link
      to="/url-pairs/$slug"
      params={{ slug }}
      aria-label={`Link ${slug}`}
      className="rounded font-mono text-sky-800 underline focus-visible:outline-2 focus-visible:outline-offset-2 focus-visible:outline-sky-600"
    >
      {slug}
    </Link>
  );
}
