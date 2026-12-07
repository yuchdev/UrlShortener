import { useQuery, type UseQueryResult } from '@tanstack/react-query';

import type { ApiError } from '../api/apiClient';
import { fetchSettings, SETTINGS_SCOPE } from '../api/exportsApi';
import { buildQueryKey } from '../api/queryKeys';
import type { SystemSettings } from '../model/settings';
import { retryRead } from './usePagedQuery';

/**
 * Reads the server settings (`GET /admin/api/v1/settings` ->
 * `system.info`).
 *
 * Read-only: there is no mutation beside it. The values change only when
 * the server is restarted with another configuration, so a result stays
 * fresh for the console's default time and is re-read on "Refresh".
 *
 * @param enabled `false` holds the request back (no `settings:read`).
 * @returns The React Query result, keyed `['settings', 'info', {}]`.
 */
export function useSettings(
  enabled = true,
): UseQueryResult<SystemSettings, ApiError> {
  return useQuery<SystemSettings, ApiError>({
    queryKey: buildQueryKey([...SETTINGS_SCOPE, 'info']),
    queryFn: ({ signal }) => fetchSettings(signal),
    retry: retryRead,
    enabled,
  });
}
