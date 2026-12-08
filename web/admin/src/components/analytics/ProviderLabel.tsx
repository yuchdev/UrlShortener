import { isClientReportedProvider } from '../../model/fingerprint';
import { UntrustedText } from '../ui/UntrustedText';
import { StatusBadge } from './StatusBadge';

/** Props of {@link ProviderLabel}. */
export interface ProviderLabelProps {
  /** `provider` exactly as the server sent it. Untrusted text. */
  provider: string;
  /** Whether a long name may be cut short (table cells). Default `true`. */
  truncate?: boolean;
}

/**
 * The provider of a fingerprint, as text. For a provider whose identity
 * is computed in the visitor's browser (`thumbmark`, `noop`) the name is
 * followed by "Client-reported", in words: such a fingerprint is a hint,
 * never proof of who a visitor is.
 */
export function ProviderLabel({ provider, truncate = true }: ProviderLabelProps) {
  return (
    <span className="inline-flex flex-wrap items-center gap-2">
      <UntrustedText value={provider} truncate={truncate} />
      {isClientReportedProvider(provider) && (
        <StatusBadge>Client-reported</StatusBadge>
      )}
    </span>
  );
}

/**
 * States, in a sentence, that an identity is client-reported. Rendered
 * beside the confidence and the risk of such a fingerprint; nothing is
 * rendered for any other provider.
 */
export function ClientReportedNote({ provider }: { provider: string }) {
  if (!isClientReportedProvider(provider)) {
    return null;
  }
  return (
    <p role="note" className="text-sm text-slate-700">
      Low-confidence identity: this fingerprint was computed in the
      visitor&apos;s browser and is not verified by the server. Treat it, and
      the risk derived from it, as a hint - not as proof of who the visitor
      is.
    </p>
  );
}
