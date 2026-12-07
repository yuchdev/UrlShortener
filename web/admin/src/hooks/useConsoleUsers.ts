import { useQueryClient } from '@tanstack/react-query';
import { useCallback, useRef, useState } from 'react';

import type { ApiError } from '../api/apiClient';
import { AUTH_ME_QUERY_KEY } from '../api/authApi';
import {
  CONSOLE_USERS_SCOPE,
  consoleUserItemSchema,
  withoutSecret,
} from '../api/consoleUsersApi';
import { toApiError } from '../api/queryApi';
import {
  clearSignOutNotice,
  setSignOutNotice,
  type SignOutNotice,
} from '../auth/signOutNotice';
import {
  CONSOLE_USER_PAGINATION,
  CONSOLE_USERS_PATH,
  type ConsoleUser,
} from '../model/consoleUser';
import { usePagedQuery } from './usePagedQuery';
import { usePagination } from './usePagination';

/**
 * The console-user list (`GET /admin/api/v1/console-users` -> `user.list`)
 * with its URL-backed pagination. Sends `page`, `page_size` and - only
 * when the operator sorted a column - `sort_by` / `sort_direction`;
 * nothing else. No polling: it is read on mount, after a change, and on
 * "Refresh".
 *
 * @returns `pagination` (state plus transitions) and the React Query
 *   result of the current page, keyed `['consoleUsers', 'list', {page}]`.
 */
export function useConsoleUsers() {
  const pagination = usePagination(CONSOLE_USER_PAGINATION);
  const query = usePagedQuery<ConsoleUser>({
    scope: [...CONSOLE_USERS_SCOPE, 'list'],
    path: CONSOLE_USERS_PATH,
    page: pagination.pageRequest,
    itemSchema: consoleUserItemSchema,
  });
  return { pagination, query };
}

/** One console-user request, as handed to {@link ConsoleUserRequests.run}. */
export interface ConsoleUserRequestOptions {
  /** Issues the request (a function of `api/consoleUsersApi.ts`). */
  send: () => Promise<unknown>;
  /**
   * The password the request carries, if any. Used once, to make sure a
   * failure's message cannot repeat it; not kept.
   */
  secret?: string;
  /**
   * Called the moment the server has answered, whatever the answer and
   * before anything is refetched: where a form forgets its password.
   */
  onSettled?: () => void;
  /**
   * Set when the request, if it succeeds, revokes the acting user's own
   * session (a reset, disable or role change of oneself): the reason the
   * login page will then give.
   */
  signOut?: SignOutNotice;
  /** Called after the server confirmed **and** the list was refetched. */
  onSuccess: () => void;
  /** Called with the failure; nothing on screen has changed. */
  onError: (error: ApiError) => void;
}

/** The request runner of the console-users page. */
export interface ConsoleUserRequests {
  /** A request is in flight. */
  pending: boolean;
  /**
   * Runs one request. Ignored while another is in flight, so a double
   * click sends one request.
   */
  run: (options: ConsoleUserRequestOptions) => void;
}

/**
 * Runs the mutations of the console-users page.
 *
 * Same guarantees as the URL-pair mutation - nothing is applied
 * optimistically, one request at a time (a synchronous flag, so a double
 * click cannot slip through between renders), the list is refetched before
 * success is reported, never retried - but deliberately **not** a React
 * Query mutation: `user.create` and `user.reset_password` carry a
 * password, and the mutation cache retains a mutation's variables. Here a
 * request is a closure that lives only until its promise settles; no
 * cache, key, log or state ever holds it.
 *
 * When the request ends the acting user's own session (`signOut`), the
 * refetch that follows answers `401`; `apiClient` then drops the session
 * and the route guard shows the login page with that reason. Should the
 * session survive after all, the reason is withdrawn.
 *
 * @returns The runner.
 */
export function useConsoleUserRequests(): ConsoleUserRequests {
  const client = useQueryClient();
  const inFlight = useRef(false);
  const [pending, setPending] = useState(false);

  const run = useCallback(
    (options: ConsoleUserRequestOptions) => {
      if (inFlight.current) {
        return;
      }
      inFlight.current = true;
      setPending(true);
      const refetchList = () =>
        client.invalidateQueries({ queryKey: CONSOLE_USERS_SCOPE });
      void (async () => {
        let failure: ApiError | null = null;
        try {
          await options.send();
        } catch (error) {
          failure = withoutSecret(toApiError(error), options.secret ?? '');
        }
        options.onSettled?.();
        try {
          if (failure === null) {
            if (options.signOut !== undefined) {
              setSignOutNotice(options.signOut);
            }
            await refetchList();
            const session = client.getQueryData(AUTH_ME_QUERY_KEY);
            if (session !== null && session !== undefined) {
              // Still signed in: there is nothing to explain at login.
              clearSignOutNotice();
            }
            options.onSuccess();
          } else {
            if (failure.code === 'not_found' || failure.status === 409) {
              // The list on screen is out of date: show the server's.
              await refetchList();
            }
            options.onError(failure);
          }
        } finally {
          inFlight.current = false;
          setPending(false);
        }
      })();
    },
    [client],
  );

  return { pending, run };
}
