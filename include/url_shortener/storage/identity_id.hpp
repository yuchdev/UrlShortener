#pragma once

#include <string>
#include <string_view>

namespace url_shortener
{
namespace storage
{

/**
 * @brief Validates an opaque per-table identity surrogate id against its fixed
 * grammar `^[0-9a-f]{32}$` (ADR 0004 §12, Task 05.0 ruling 2).
 *
 * The surrogate id is the **only** cross-reference identifier any identity
 * response emits and the only value accepted as an `id` filter/path value
 * (T-168). It is random (128 bits), **not** derived from any hash, so it is not
 * a join key and leaks nothing on a salt compromise. This predicate is the one
 * place the grammar is enforced; it is reused by the `{id}` path-token
 * validator in the admin adapter and by the `visitor.*`/`fingerprint.*`/`ip.*`
 * command `id` ArgSpecs. A client-supplied full 64-hex hash fails this (wrong
 * length), so a hash can never be used as an `id` input.
 *
 * @param value The candidate id (decoded path segment or command argument).
 * @return `true` when @p value is exactly 32 characters, each a lowercase hex
 * digit (`0`-`9`/`a`-`f`); `false` for any other length or character (including
 * an upper-case hex digit, which is rejected so the grammar is canonical).
 */
bool isValidIdentityId(std::string_view value);

/**
 * @brief Generates a fresh opaque identity surrogate id: 128 CSPRNG bits
 * encoded as 32 lowercase hex characters (ADR 0004 §12).
 *
 * Used by the identity repositories' `Upsert` path (Task 06.0's writer) to mint
 * the `id` column of a newly inserted identity/tracking row. On a CSPRNG
 * failure it returns an **empty** string (never a predictable or fixed value),
 * which the caller must treat as a hard failure (mirroring
 * `SqlAdminAuditRepository`'s `random_id`), so a weak-entropy environment fails
 * loudly rather than writing a guessable/collision-prone id.
 *
 * @return A 32-character lowercase-hex id on success; an empty string when the
 * CSPRNG reports failure. The result always satisfies @ref isValidIdentityId
 * when non-empty.
 */
std::string generateIdentityId();

}  // namespace storage
}  // namespace url_shortener
