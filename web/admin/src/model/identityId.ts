/**
 * The opaque surrogate id of an identity record (ADR 0004 §11/§12, Task
 * 05.0): the only identifier a visitor profile, a fingerprint or a coarse
 * IP network has in any response and in any console URL.
 *
 * It is random, not derived from anything: there is nothing to decode,
 * widen or reconstruct from it. The stored keyed digests never leave the
 * server, so this module knows no other identifier form.
 */

/** Grammar of a surrogate id: exactly 32 lowercase hexadecimal digits. */
export const IDENTITY_ID_PATTERN = /^[0-9a-f]{32}$/;

/** Length of a surrogate id. */
export const IDENTITY_ID_LENGTH = 32;

/** Leading characters shown by {@link shortIdentityId}. */
export const IDENTITY_ID_DISPLAY_LENGTH = 8;

/**
 * Tells whether a value is a surrogate id. Checked before every identity
 * request and before every identity link is built.
 *
 * @param value Anything: a URL segment, a field of a response.
 * @returns `true` only for a string of exactly 32 lowercase hex digits.
 *   Never throws.
 */
export function isIdentityId(value: unknown): value is string {
  return typeof value === 'string' && IDENTITY_ID_PATTERN.test(value);
}

/**
 * The display form of a surrogate id: its first eight characters and an
 * ellipsis. Purely a shortening for tables - the full id stays available
 * through the copy action and in the address of the record's page.
 *
 * @param id A surrogate id ({@link isIdentityId}).
 * @returns E.g. `0a1b2c3d…`.
 */
export function shortIdentityId(id: string): string {
  return `${id.slice(0, IDENTITY_ID_DISPLAY_LENGTH)}…`;
}
