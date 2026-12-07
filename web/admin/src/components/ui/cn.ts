/** Joins class names, skipping falsy entries. */
export function cn(
  ...parts: ReadonlyArray<string | false | null | undefined>
): string {
  return parts.filter(Boolean).join(' ');
}
