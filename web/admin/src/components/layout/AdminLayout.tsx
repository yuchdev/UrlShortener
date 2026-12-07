import { Outlet } from '@tanstack/react-router';
import { useState } from 'react';

import { useAuth } from '../../auth/useAuth';
import { useDateRange } from '../../hooks/useDateRange';
import {
  TIME_RANGE_PRESETS,
  TIMEZONE_MODES,
} from '../../model/analytics';
import { roleLabel } from '../../model/auth';
import { parseEnumParam } from '../../model/searchParams';
import { Sidebar } from './Sidebar';
import { CUSTOM_TIME_RANGE_VALUE, TopBar } from './TopBar';

/**
 * Layout chrome for every authenticated page: Sidebar + TopBar around the
 * routed page outlet. Stacks vertically on small screens.
 *
 * Feeds the TopBar from the session (username, role badge), wires its
 * logout button, and binds its time-range and timezone selectors to the
 * URL-held global selection (`useDateRange`). A successful logout flips the session to `anonymous`, and
 * the route guard around this layout navigates to the login page.
 */
export function AdminLayout() {
  const { user, logout } = useAuth();
  const [loggingOut, setLoggingOut] = useState(false);
  const [logoutFailed, setLogoutFailed] = useState(false);
  const { dateRange, setPreset, setTimezone } = useDateRange();

  const handleTimeRangeChange = (value: string) => {
    const preset = parseEnumParam(value, TIME_RANGE_PRESETS);
    if (preset !== undefined) {
      setPreset(preset);
    }
  };

  const handleTimezoneChange = (value: string) => {
    const mode = parseEnumParam(value, TIMEZONE_MODES);
    if (mode !== undefined) {
      setTimezone(mode);
    }
  };

  const handleLogout = () => {
    setLoggingOut(true);
    setLogoutFailed(false);
    logout()
      .catch(() => {
        // Still signed in as far as the server confirmed: say so.
        setLogoutFailed(true);
      })
      .finally(() => {
        setLoggingOut(false);
      });
  };

  return (
    <div className="flex min-h-full flex-col md:flex-row">
      <a
        href="#main-content"
        className="sr-only focus:not-sr-only focus:absolute focus:top-2 focus:left-2 focus:z-10 focus:rounded-md focus:bg-white focus:px-3 focus:py-2 focus:text-sm focus:shadow"
      >
        Skip to main content
      </a>
      <Sidebar />
      <div className="flex min-w-0 flex-1 flex-col">
        <TopBar
          username={user?.username}
          role={user === null ? undefined : roleLabel(user.role)}
          onLogout={loggingOut ? undefined : handleLogout}
          timeRange={
            dateRange.kind === 'preset'
              ? dateRange.preset
              : CUSTOM_TIME_RANGE_VALUE
          }
          onTimeRangeChange={handleTimeRangeChange}
          timezone={dateRange.timezone}
          onTimezoneChange={handleTimezoneChange}
        />
        {logoutFailed && (
          <p
            role="alert"
            className="border-b border-red-200 bg-red-50 px-4 py-2 text-sm text-red-800 md:px-6"
          >
            Sign-out could not be confirmed. You may still be signed in; try
            again.
          </p>
        )}
        <main id="main-content" tabIndex={-1} className="flex-1 p-4 md:p-6">
          <Outlet />
        </main>
      </div>
    </div>
  );
}
