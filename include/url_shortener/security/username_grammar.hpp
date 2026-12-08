#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace url_shortener::security
{

/**
 * @brief The ONE canonical console-username grammar, shared by every component
 * that accepts a username (Task 07.0, T-191).
 *
 * The grammar is `^[a-z0-9][a-z0-9._-]{2,63}$`: a lower-case ASCII alphanumeric
 * first byte, then `[a-z0-9._-]`, total length 3..64 bytes, ASCII only. It is
 * deliberately **case-sensitive** (only lower-case is accepted), so an
 * upper-case byte fails here; callers that want case folding (`user.create`
 * body, the first-admin CLI) lower-case first via @ref normalizeUsername,
 * whereas the `{username}` path-token validator applies this predicate directly
 * so an upper-case path segment is rejected (`400 invalid_request`).
 *
 * @param username The candidate username (already lower-cased when folding is
 * wanted).
 * @return `true` when @p username matches the canonical grammar exactly.
 */
bool isCanonicalUsername(std::string_view username);

/**
 * @brief Whether a username collides with a console routing suffix word and is
 * therefore reserved (T-191).
 *
 * The admin REST routes end in literal `enable`/`disable`/`reset-password`
 * sub-paths (`POST .../{username}/disable` etc.); reserving those words as
 * usernames removes any future ambiguity between a username segment and a
 * suffix. The comparison is case-sensitive against the already-lower-cased
 * candidate.
 *
 * @param username The candidate username (lower-cased).
 * @return `true` when @p username is `enable`, `disable`, or `reset-password`.
 */
bool isReservedUsername(std::string_view username);

/**
 * @brief Lower-cases (ASCII) and validates a username against the canonical
 * grammar and the reserved-word list (T-191).
 *
 * The single normalization entry point for by-body/by-flag usernames
 * (`user.create`, the first-admin CLI): every ASCII upper-case byte is folded
 * to lower case, then the reserved-word and grammar checks are applied to the
 * folded value. Usernames are stored lower-cased, so this is also the value
 * that is compared and inserted.
 *
 * @param raw The candidate username as supplied (may contain upper-case ASCII).
 * @return The normalized lower-case username when it is non-reserved and
 * matches the canonical grammar; `std::nullopt` otherwise (reserved word, bad
 * charset, or out-of-range length).
 */
std::optional<std::string> normalizeUsername(std::string_view raw);

}  // namespace url_shortener::security
