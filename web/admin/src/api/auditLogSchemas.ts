import type { AuditLogEntry } from '../model/auditLog';
import { z } from './schemas';

/**
 * Development/test-only schema of an audit row (see `SchemaLoader` in
 * `queryApi.ts`); loaded with a dynamic import, never part of the release
 * bundle.
 *
 * Strict on purpose: the projection is exactly these keys. Anything else -
 * a `source_ip_hash` above all - is a contract violation the console must
 * not swallow silently. Absent optional members are absent, not `null`.
 */
export const auditLogEntrySchema: z.ZodType<AuditLogEntry> = z.strictObject({
  occurred_at: z.union([z.number().int().min(0), z.string().min(1)]),
  console_user: z.string(),
  transport: z.string(),
  action: z.string(),
  target_type: z.string().optional(),
  target_id: z.string().optional(),
  result: z.string(),
  request_id: z.string().optional(),
  fields: z.array(z.string()).optional(),
  source_present: z.boolean(),
});
