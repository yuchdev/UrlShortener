import { Link } from '@tanstack/react-router';

import { NAV_ITEMS } from '../../app/navigation';
import { useAuth } from '../../auth/useAuth';

const LINK_BASE =
  'block rounded-md px-3 py-2 text-sm font-medium whitespace-nowrap ' +
  'transition-colors focus-visible:outline-2 focus-visible:outline-offset-2 ' +
  'focus-visible:outline-sky-400';

/**
 * Main navigation. Lists the top-level pages whose UI permission the current
 * user's `permissions[]` hint includes (e.g. no "Console Users" for the
 * read-only role). Visibility only - never an authorization decision.
 */
export function Sidebar() {
  const { hasPermission } = useAuth();
  const visibleItems = NAV_ITEMS.filter((item) =>
    hasPermission(item.permission),
  );
  return (
    <aside className="shrink-0 bg-slate-900 text-slate-100 md:w-60">
      <div className="px-4 py-3 text-base font-semibold md:py-4">
        URL Shortener Admin
      </div>
      <nav aria-label="Main navigation" className="px-2 pb-2 md:pb-4">
        <ul className="flex gap-1 overflow-x-auto md:flex-col md:overflow-visible">
          {visibleItems.map((item) => (
            <li key={item.to}>
              <Link
                to={item.to}
                className={LINK_BASE}
                activeProps={{ className: 'bg-slate-700 text-white' }}
                inactiveProps={{
                  className:
                    'text-slate-300 hover:bg-slate-800 hover:text-white',
                }}
              >
                {item.label}
              </Link>
            </li>
          ))}
        </ul>
      </nav>
    </aside>
  );
}
