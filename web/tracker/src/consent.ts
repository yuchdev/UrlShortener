/** The browser privacy signals the tracker reads; all optional and untyped. */
export interface PrivacySignalSource {
  /** Global Privacy Control (`Sec-GPC: 1`). */
  readonly globalPrivacyControl?: unknown;
  /** Do Not Track (`DNT: 1`); legacy engines also expose it on `window`. */
  readonly doNotTrack?: unknown;
  /** Do Not Track as exposed by legacy Microsoft engines. */
  readonly msDoNotTrack?: unknown;
}

function isDoNotTrack(value: unknown): boolean {
  return value === '1' || value === 'yes' || value === 1 || value === true;
}

/**
 * Whether the visitor has opted out through Global Privacy Control or Do Not
 * Track (Task 06.0 ruling D2 / T-214). When this is `true` the tracker
 * collects nothing, computes no fingerprint and sends nothing.
 *
 * Fails closed: a missing `navigator`, or a signal that throws when read, is
 * treated as an opt-out.
 *
 * @param navigatorLike The `navigator` object, or `undefined` outside a
 *   browser.
 * @param windowLike The `window` object (legacy `window.doNotTrack`), if any.
 * @returns `true` when nothing may be collected.
 */
export function hasOptedOut(
  navigatorLike: object | undefined,
  windowLike?: object,
): boolean {
  try {
    if (navigatorLike === undefined || navigatorLike === null) {
      return true;
    }
    const nav: PrivacySignalSource = navigatorLike;
    const win: PrivacySignalSource | undefined = windowLike;
    return (
      nav.globalPrivacyControl === true ||
      isDoNotTrack(nav.doNotTrack) ||
      isDoNotTrack(nav.msDoNotTrack) ||
      isDoNotTrack(win?.doNotTrack)
    );
  } catch {
    return true;
  }
}
