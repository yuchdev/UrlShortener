import { roleLabel } from '../../model/auth';
import { CONSOLE_USER_ROLES } from '../../model/consoleUser';
import { toDisplayText } from '../../model/displayText';
import { parseEnumParam } from '../../model/searchParams';
import { StatusBadge, type StatusTone } from '../analytics/StatusBadge';

const ROLE_TONE: Readonly<Record<(typeof CONSOLE_USER_ROLES)[number], StatusTone>> =
  {
    admin: 'warning',
    'read-only': 'neutral',
  };

/** Props of {@link RoleBadge}. */
export interface RoleBadgeProps {
  /**
   * Role exactly as the server sent it (`admin` | `read-only`). An unknown
   * value is shown verbatim, as text, in the neutral tone.
   */
  role: string;
}

/**
 * Role of a console user, following the `RiskBadge` conventions: the role
 * is always written out and the colour only reinforces it.
 */
export function RoleBadge({ role }: RoleBadgeProps) {
  const known = parseEnumParam(role, CONSOLE_USER_ROLES);
  if (known === undefined) {
    return <StatusBadge>{toDisplayText(role)}</StatusBadge>;
  }
  return <StatusBadge tone={ROLE_TONE[known]}>{roleLabel(known)}</StatusBadge>;
}
