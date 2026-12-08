/**
 * Saves text as a file from the browser, without a server download route.
 *
 * The text is wrapped in a `Blob`, addressed by a short-lived object URL
 * and offered through a temporary `<a download>`: the browser writes it
 * to the operator's download folder. The text is never parsed, inserted
 * into the document or evaluated, whatever it contains.
 */

/** How long the object URL lives after the click, in milliseconds. */
export const OBJECT_URL_LIFETIME_MS = 1_000;

/**
 * Offers `text` as a download.
 *
 * @param fileName Name of the file; pass a name the console built itself
 *   (`exportFileName`), never server or user text.
 * @param mimeType MIME type without parameters, e.g. `text/csv`. It is
 *   sent with `charset=utf-8`.
 * @param text The file's content.
 * @returns The size of the file in bytes.
 */
export function saveTextFile(
  fileName: string,
  mimeType: string,
  text: string,
): number {
  const blob = new Blob([text], { type: `${mimeType};charset=utf-8` });
  const url = URL.createObjectURL(blob);
  const anchor = document.createElement('a');
  anchor.href = url;
  anchor.download = fileName;
  anchor.rel = 'noopener';
  anchor.hidden = true;
  document.body.appendChild(anchor);
  try {
    anchor.click();
  } finally {
    anchor.remove();
    // The browser has taken the Blob by now; a little slack costs nothing
    // and keeps slower engines from losing the download.
    setTimeout(() => {
      URL.revokeObjectURL(url);
    }, OBJECT_URL_LIFETIME_MS);
  }
  return blob.size;
}
