/**
 * Same-origin API prefix of the admin console.
 *
 * The SPA is served by the dedicated loopback admin listener under `/admin`,
 * and every API request targets that same listener (ADR 0004 §1). This is a
 * compile-time constant on purpose: there is no separate API host, no
 * cross-origin configuration, and no env/runtime override that could point
 * the console at the public `0.0.0.0` listener. `apiClient` (subtask 03)
 * builds relative `/admin/api/v1/...` paths from it.
 */
export const API_BASE_PATH = '/admin/api/v1';
