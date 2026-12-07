import type { ConsoleUser } from '../model/consoleUser';
import { z } from './schemas';

/**
 * Development/test-only schema of a user summary (see `SchemaLoader` in
 * `queryApi.ts`); loaded with a dynamic import, never part of the release
 * bundle.
 *
 * Strict on purpose: a summary holds exactly `username, role, status,
 * created_at, last_login_at?`. Any other key - a password hash, the opaque
 * id - is a contract violation the console must not swallow silently.
 */
export const consoleUserSchema: z.ZodType<ConsoleUser> = z.strictObject({
  username: z.string().min(1),
  role: z.string(),
  status: z.string(),
  created_at: z.union([z.string(), z.number()]),
  last_login_at: z.union([z.string(), z.number()]).nullable().optional(),
});
