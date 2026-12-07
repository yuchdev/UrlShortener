import { vi } from 'vitest';

/** One file the console handed to the browser. */
export interface CapturedDownload {
  /** The `download` attribute: the file name. */
  fileName: string;
  /** The Blob's MIME type, with its parameters. */
  type: string;
  /** The Blob's content. */
  text: string;
  /** The object URL the anchor pointed at. */
  url: string;
}

/** Handle on the download capture of {@link captureDownloads}. */
export interface DownloadCapture {
  /** Files saved so far, oldest first; content is read asynchronously. */
  files: () => Promise<CapturedDownload[]>;
  /** How many downloads were triggered. */
  count: () => number;
  /** Object URLs revoked so far. */
  revoked: () => string[];
  /** Puts the real (jsdom) functions back. */
  restore: () => void;
}

function readBlob(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => {
      resolve(String(reader.result));
    };
    reader.onerror = () => {
      reject(new Error('could not read the Blob'));
    };
    reader.readAsText(blob);
  });
}

/**
 * Captures Blob downloads. jsdom implements neither
 * `URL.createObjectURL` nor navigation, so the three browser entry points
 * `saveTextFile` uses are replaced: `URL.createObjectURL` (records the
 * Blob), `HTMLAnchorElement.prototype.click` (records the anchor's
 * `download` and `href` instead of navigating) and `URL.revokeObjectURL`.
 * Everything else - building the Blob, the anchor, its removal - runs for
 * real.
 *
 * @returns The capture; call `restore` when the test is done.
 */
export function captureDownloads(): DownloadCapture {
  const blobs = new Map<string, Blob>();
  const clicks: { fileName: string; url: string }[] = [];
  const revoked: string[] = [];
  let counter = 0;
  const original = {
    create: Object.getOwnPropertyDescriptor(URL, 'createObjectURL'),
    revoke: Object.getOwnPropertyDescriptor(URL, 'revokeObjectURL'),
  };
  Object.defineProperty(URL, 'createObjectURL', {
    configurable: true,
    writable: true,
    value: (blob: Blob) => {
      counter += 1;
      const url = `blob:test/${String(counter)}`;
      blobs.set(url, blob);
      return url;
    },
  });
  Object.defineProperty(URL, 'revokeObjectURL', {
    configurable: true,
    writable: true,
    value: (url: string) => {
      revoked.push(url);
    },
  });
  const click = vi
    .spyOn(HTMLAnchorElement.prototype, 'click')
    .mockImplementation(function (this: HTMLAnchorElement) {
      clicks.push({ fileName: this.download, url: this.getAttribute('href') ?? '' });
    });

  return {
    files: () =>
      Promise.all(
        clicks.map(async ({ fileName, url }) => {
          const blob = blobs.get(url);
          return {
            fileName,
            url,
            type: blob?.type ?? '',
            text: blob === undefined ? '' : await readBlob(blob),
          };
        }),
      ),
    count: () => clicks.length,
    revoked: () => [...revoked],
    restore: () => {
      click.mockRestore();
      for (const [name, descriptor] of [
        ['createObjectURL', original.create],
        ['revokeObjectURL', original.revoke],
      ] as const) {
        if (descriptor === undefined) {
          Reflect.deleteProperty(URL, name);
        } else {
          Object.defineProperty(URL, name, descriptor);
        }
      }
    },
  };
}
