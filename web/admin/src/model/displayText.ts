/**
 * Display rules for untrusted strings (target URLs, referrers, user agents,
 * domains, tags, metadata, campaign values): they are rendered as text
 * only, and characters that could hide or reorder that text are made
 * visible. The raw value is kept for copy-to-clipboard.
 */

/**
 * C0 / C1 controls and DEL, plus the invisible format characters that can
 * reorder or hide text: zero-width characters and bidi marks
 * (U+200B-U+200F), bidi embeddings / overrides (U+202A-U+202E), line and
 * paragraph separators, word joiner and bidi isolates (U+2060-U+2069), the
 * Arabic letter mark and the byte-order mark.
 */
const HIDDEN_RANGES: readonly (readonly [number, number])[] = [
  [0x0000, 0x001f],
  [0x007f, 0x009f],
  [0x061c, 0x061c],
  [0x200b, 0x200f],
  [0x2028, 0x202e],
  [0x2060, 0x2069],
  [0xfeff, 0xfeff],
];

function isHidden(code: number): boolean {
  return HIDDEN_RANGES.some(([first, last]) => code >= first && code <= last);
}

/**
 * Makes an untrusted string safe to read.
 *
 * Decision: hidden characters are **shown**, not stripped, so an operator
 * sees that a value carries them: each becomes `<U+XXXX>` (for instance
 * `<U+202E>` for a right-to-left override), which also removes its effect
 * on the surrounding text.
 *
 * @param raw The value as the server sent it.
 * @returns The text to render (and to use for a `title`); printable input
 *   is returned unchanged.
 */
export function toDisplayText(raw: string): string {
  let text = '';
  for (let index = 0; index < raw.length; index += 1) {
    const code = raw.charCodeAt(index);
    text += isHidden(code)
      ? `<U+${code.toString(16).toUpperCase().padStart(4, '0')}>`
      : raw.charAt(index);
  }
  return text;
}

/**
 * Tells whether {@link toDisplayText} changes a value.
 *
 * @param raw The value as the server sent it.
 * @returns `true` when it holds a control or invisible format character.
 */
export function hasHiddenCharacters(raw: string): boolean {
  return toDisplayText(raw) !== raw;
}

/**
 * Decides whether a server-returned short URL may be offered as an "open"
 * link.
 *
 * @param raw The `short_url` of a link, as sent.
 * @param slug The slug of the same link.
 * @returns The normalised absolute URL when `raw` has no hidden character
 *   or whitespace, parses as an absolute `http:` / `https:` URL without
 *   credentials, and its last path segment is `slug`; otherwise
 *   `undefined` (the value is then copy-only). Never throws.
 */
export function openableShortUrl(raw: string, slug: string): string | undefined {
  if (raw === '' || hasHiddenCharacters(raw) || /\s/.test(raw)) {
    return undefined;
  }
  let url: URL;
  try {
    url = new URL(raw);
  } catch {
    return undefined;
  }
  if (url.protocol !== 'http:' && url.protocol !== 'https:') {
    return undefined;
  }
  if (url.username !== '' || url.password !== '' || url.hostname === '') {
    return undefined;
  }
  const segments = url.pathname.split('/');
  if (segments[segments.length - 1] !== slug) {
    return undefined;
  }
  return url.href;
}
