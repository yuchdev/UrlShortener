import { useEffect, useRef } from 'react';

import { useAuth } from '../auth/useAuth';
import type { LinkStatusFilter } from '../model/filters';
import {
  isStatusRefusedForRole,
  linkStatusOptions,
  URL_PAIR_FILTER_FIELDS,
  type UrlPairFilterField,
} from '../model/urlPairs';
import { useFilters, type FilterControls } from './useFilters';

/** Result of {@link useLinkListFilters}. */
export interface LinkListFilters {
  /**
   * The filters to request and to show, with their transitions. A
   * `status` the viewer's role may not request is already left out.
   */
  filters: FilterControls<UrlPairFilterField>;
  /** The `status` values to offer this viewer. */
  statusOptions: readonly LinkStatusFilter[];
  /**
   * Whether the viewer's role is known (the session is established). Until
   * then `filters` is the URL as it is - nothing dropped yet - and the
   * list must not be requested: pass this as the query's `enabled`.
   */
  ready: boolean;
}

/**
 * The URL-backed filters shared by the two link lists (URL pairs and link
 * analytics), with the one role rule both routes have: `status=all` and
 * `status=deleted` need `url_pairs:write` (`403 not_authorized` otherwise).
 *
 * Without that permission the two values are not offered, and one that
 * arrives through the address bar (a hand-edited or shared URL) is dropped
 * before any request is made: the list shows its default (active links)
 * instead of an error, and the key is removed from the URL so the address
 * does not claim a view that is not shown. A UI rule only - the server
 * enforces the permission.
 *
 * The rewrite cannot loop or fight the router:
 *  - nothing is decided before the role is known. While the session is
 *    still being read (`ready: false`) the filter stays in the URL and no
 *    list request is made, so an admin's deep link is not stripped by a
 *    premature "no permission" and is requested once, with the filter;
 *  - the URL is rewritten only when a refused value is actually there, by
 *    ONE `replace` navigation (Back does not return to the refused URL
 *    and bounce), and at most once per refused value: should anything put
 *    the key back unchanged, it is left alone - the request is made
 *    without it either way.
 *
 * @returns The effective filters, the status options to offer, and
 *   whether the role is known yet.
 */
export function useLinkListFilters(): LinkListFilters {
  const { status: authStatus, hasPermission } = useAuth();
  // Only an established session states a role; `checking` (and a failed
  // or absent session) states none.
  const ready = authStatus === 'authenticated';
  const canWrite = hasPermission('url_pairs:write');
  const controls = useFilters(URL_PAIR_FILTER_FIELDS);
  const { filters, setFilters } = controls;
  const refused = ready && isStatusRefusedForRole(filters.status, canWrite);
  const refusedStatus = refused ? filters.status : undefined;
  // The refused value whose removal was already asked of the router.
  const dropped = useRef<LinkStatusFilter | undefined>(undefined);

  useEffect(() => {
    if (refusedStatus === undefined) {
      dropped.current = undefined;
      return;
    }
    if (dropped.current === refusedStatus) {
      return;
    }
    dropped.current = refusedStatus;
    setFilters({ status: undefined }, { replace: true });
  }, [refusedStatus, setFilters]);

  // Structural equality is what the query key compares, so a fresh object
  // per render is fine here.
  const effective = refused
    ? (Object.fromEntries(
        Object.entries(filters).filter(([field]) => field !== 'status'),
      ) as typeof filters)
    : filters;

  return {
    filters: { ...controls, filters: effective },
    statusOptions: linkStatusOptions(canWrite),
    ready,
  };
}
