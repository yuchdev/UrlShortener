/**
 * The reasons the server's suspicion analyzer can attach to a risk score
 * (Task 06.0; `src/fingerprint/risk_score.cpp` is the source of truth).
 *
 * A reason arrives as a fixed machine code. The console shows it as a
 * short sentence; a code it does not know is shown verbatim, as text, so
 * a newer server is never silently misreported.
 */

/** Every reason code the analyzer emits, in its own order. */
export const RISK_REASON_CODES = [
  'bad_bot_detected',
  'anti_detect_browser_detected',
  'browser_tampering_high_confidence',
  'browser_tampering_medium_confidence',
  'high_anomaly_score',
  'virtual_machine_detected',
  'vpn_proxy_tor_or_relay_detected',
  'high_activity_device',
  'many_fingerprints_from_same_ip',
  'many_ips_for_same_fingerprint',
  'fingerprint_regeneration_burst',
  'redirect_rate_too_high',
  'failed_redirect_burst',
  'link_spike_detected',
  'ua_client_hint_inconsistency',
  'timezone_ip_geo_inconsistency',
] as const;

/** A reason code the console knows. */
export type RiskReasonCode = (typeof RISK_REASON_CODES)[number];

/** What each known reason says, in words. */
export const RISK_REASON_LABELS: Readonly<Record<RiskReasonCode, string>> = {
  bad_bot_detected: 'Automated browser (bot) reported',
  anti_detect_browser_detected: 'Anti-detect browser reported',
  browser_tampering_high_confidence: 'Browser tampering, high confidence',
  browser_tampering_medium_confidence: 'Browser tampering, medium confidence',
  high_anomaly_score: 'High anomaly score',
  virtual_machine_detected: 'Virtual machine reported',
  vpn_proxy_tor_or_relay_detected: 'VPN, proxy, Tor, relay or datacenter network',
  high_activity_device: 'Unusually high activity',
  many_fingerprints_from_same_ip: 'Many fingerprints for one visitor',
  many_ips_for_same_fingerprint: 'Many networks for one visitor',
  fingerprint_regeneration_burst: 'Fingerprint regenerated repeatedly',
  redirect_rate_too_high: 'Redirect rate too high',
  failed_redirect_burst: 'Burst of failed redirects',
  link_spike_detected: 'Spike on one link',
  ua_client_hint_inconsistency: 'User agent and client hints disagree',
  timezone_ip_geo_inconsistency: 'Time zone and network location disagree',
};

/**
 * The text shown for a reason.
 *
 * @param code The reason exactly as the server sent it. Untrusted text.
 * @returns The sentence of a known code; `undefined` for any other value,
 *   which the caller shows verbatim.
 */
export function riskReasonLabel(code: string): string | undefined {
  return Object.hasOwn(RISK_REASON_LABELS, code)
    ? RISK_REASON_LABELS[code as RiskReasonCode]
    : undefined;
}
