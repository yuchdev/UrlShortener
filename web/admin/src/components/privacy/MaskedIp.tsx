import { SensitiveValue } from './SensitiveValue';

/** Props of {@link MaskedIp}. */
export interface MaskedIpProps {
  /**
   * The coarse network exactly as the server sent it (`ip_coarse`, e.g.
   * `203.0.113.0/24`). `undefined` / `null` / `''`: none was sent.
   */
  value: string | null | undefined;
  /** Adds a button that copies the displayed network. Defaults to `false`. */
  copyable?: boolean;
}

/**
 * A coarse IP **network**, as the server sent it.
 *
 * The server stores and returns networks only (IPv4 `/24`, IPv6 `/48`) -
 * there is no full address for any role - so this component has exactly
 * two paths: the received text, or "none recorded". There is no full-IP
 * mode, no reveal control, and nothing here parses, completes, widens or
 * reformats the text (no host part is ever invented from a prefix). The
 * value is named a network, in words, for sighted users and assistive
 * technology alike, so it is not read as one visitor's address.
 */
export function MaskedIp({ value, copyable = false }: MaskedIpProps) {
  const present = value !== undefined && value !== null && value !== '';
  return (
    <span className="inline-flex flex-wrap items-baseline gap-1.5">
      <SensitiveValue
        value={value}
        label="Coarse network"
        copyable={copyable}
      />
      {present && (
        <span aria-hidden="true" className="text-xs text-slate-500">
          network
        </span>
      )}
    </span>
  );
}
