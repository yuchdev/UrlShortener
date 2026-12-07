import { RISK_LEVELS, type RiskLevel } from '../../model/filters';
import { parseEnumParam } from '../../model/searchParams';
import { StatusBadge, type StatusTone } from './StatusBadge';

const RISK_TONE: Readonly<Record<RiskLevel, StatusTone>> = {
  low: 'success',
  medium: 'warning',
  high: 'danger',
  critical: 'danger',
};

const RISK_LABEL: Readonly<Record<RiskLevel, string>> = {
  low: 'Low risk',
  medium: 'Medium risk',
  high: 'High risk',
  critical: 'Critical risk',
};

/** Props of {@link RiskBadge}. */
export interface RiskBadgeProps {
  /**
   * Risk level exactly as the server sent it (`low|medium|high|critical`).
   * An unknown value is shown verbatim, as text, in the neutral tone.
   */
  level: string;
}

/**
 * Risk level of a visitor, fingerprint, IP address or event. The level is
 * always written out; the colour only reinforces it.
 *
 * Used by the identity explorer (visitor / fingerprint / IP lists, detail
 * pages and related lists, `current_risk_level` / `risk_level`) and by the
 * per-link visitor list.
 */
export function RiskBadge({ level }: RiskBadgeProps) {
  const known = parseEnumParam(level, RISK_LEVELS);
  if (known === undefined) {
    return <StatusBadge>{level}</StatusBadge>;
  }
  return <StatusBadge tone={RISK_TONE[known]}>{RISK_LABEL[known]}</StatusBadge>;
}
