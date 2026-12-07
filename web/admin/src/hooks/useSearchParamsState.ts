import { useNavigate, useRouter, useRouterState } from '@tanstack/react-router';
import { useCallback, useMemo } from 'react';

import {
  readRawSearch,
  type SearchParamsCodec,
  type SearchPatch,
} from '../model/searchParams';

/** How a state change is written to the URL. */
export interface SearchParamsStateOptions {
  /**
   * Replace the current history entry instead of pushing a new one. Use it
   * for changes made while typing; leave it off for deliberate steps (page,
   * sort, range) so Back undoes them. Defaults to `false`.
   */
  replace?: boolean;
  /**
   * Further URL keys to clear with every change, e.g. `['page']` so that a
   * filter change lands on the first page in the same navigation.
   */
  resetKeys?: readonly string[];
}

/** A new state, a partial patch of an object state, or an updater. */
export type SearchParamsStateUpdate<T> = Partial<T> | ((previous: T) => T);

/**
 * Setter returned by {@link useSearchParamsState}.
 *
 * @typeParam T The typed state.
 * @param update A partial patch merged into the current state, or a
 *   function of the current state.
 * @param options Per-call overrides of the hook options.
 */
export type SetSearchParamsState<T> = (
  update: SearchParamsStateUpdate<T>,
  options?: SearchParamsStateOptions,
) => void;

/**
 * Keeps a typed state in the URL search params of the current route.
 *
 * The URL is the only store: a reload, a shared link and Back/Forward all
 * restore the state, and nothing is written to web storage. Reading goes
 * through `codec.parse`, so a tampered URL yields defaults rather than an
 * error; writing omits default values and leaves the search params of other
 * codecs untouched.
 *
 * Must be rendered inside the router.
 *
 * @typeParam T The typed state (an object).
 * @param codec The two-way mapping. Pass a stable reference (module
 *   constant or memoised): the returned state is recomputed when it changes.
 * @param options Default write behaviour.
 * @returns `[state, setState]`. `state` keeps its identity until one of the
 *   codec's own URL keys changes; `setState` is stable.
 */
export function useSearchParamsState<T extends object>(
  codec: SearchParamsCodec<T>,
  options: SearchParamsStateOptions = {},
): [T, SetSearchParamsState<T>] {
  const router = useRouter();
  const navigate = useNavigate();
  const { replace: defaultReplace = false, resetKeys: defaultResetKeys } =
    options;

  // A string, so this component re-renders only when an owned key changes.
  const signature = useRouterState({
    select: (state) =>
      JSON.stringify(readRawSearch(state.location.searchStr, codec.keys)),
  });

  const state = useMemo(
    () => codec.parse(JSON.parse(signature) as Record<string, string>),
    [codec, signature],
  );

  const setState = useCallback<SetSearchParamsState<T>>(
    (update, callOptions) => {
      // The history holds the latest URL even when several setters run in
      // one tick, before React has re-rendered.
      const current = codec.parse(
        readRawSearch(router.history.location.search, codec.keys),
      );
      const next =
        typeof update === 'function'
          ? update(current)
          : { ...current, ...update };
      const serialized = codec.serialize(next);

      // Every owned key is written explicitly; `undefined` removes it (and
      // tells the "retain" search middleware not to carry the old value).
      const patch: SearchPatch = {};
      for (const key of callOptions?.resetKeys ?? defaultResetKeys ?? []) {
        patch[key] = undefined;
      }
      for (const key of codec.keys) {
        patch[key] = serialized[key];
      }

      void navigate({
        to: '.',
        replace: callOptions?.replace ?? defaultReplace,
        // The hook is route-agnostic, so the search type of the current
        // route is not known here; the codec is the type authority.
        search: ((previous: Record<string, unknown>) => ({
          ...previous,
          ...patch,
        })) as never,
      });
    },
    [codec, defaultReplace, defaultResetKeys, navigate, router],
  );

  return [state, setState];
}
