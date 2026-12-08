# 01 - Backend Console Users

> Amended 2026-12-03 per the Task 07.0 threat model (T-186..T-203) and rulings.

**Parent task:** 07.0 Console Users and Audit Log
**State:** ✅ Complete
**Depends on:** Task 01.0 (admin transport, session/CSRF, `AuthBrokerService`,
credential + session store, first-admin CLI, `PersistentAuditSink`), Task 02.0
(route->command adapter, pagination, mutation route kind)
**Blocks:** 03

## Objective

Expose console-user management as registry commands (`user.*`, permission
`manage_users`) over the existing `UserManagementService`, extended with
`enableUser`/`setUserRole`/`resetPassword`. There is **no**
`ConsoleUsersController`, `ConsoleUsersRepository`, or `ConsoleUserDto`; the
behaviour is `CommandDescriptor` + handler (ADR 0002) reusing the shipped
security service, and the REST surface is the thin `/admin/api/v1/console-users`
route->command adapter from Task 02.0.

These commands are reachable **only** over the session-authenticated admin
transport. They are refused over the public command API (ADR 0004 §3) and are
not even registered into the `cmd`/`serve-stdio`/`tui` runtimes, so those answer
`command.not_found`. The authorization boundary is `Permission::manage_users`
checked inside `CommandRegistry::execute`; the transport adds no permission layer
and nothing gates on `CallerContext.transport` (T-201).

## Files to add / modify

```text
include/url_shortener/admin/commands/user_commands.hpp      # add: user.* descriptors + handlers
src/admin/commands/user_commands.cpp                        # add
src/admin/commands/admin_command_registration.cpp           # modify: register user.* into the admin runtime
include/url_shortener/admin/commands/admin_command_registration.hpp  # modify: AdminRuntimeServices gains user-management collaborators
include/url_shortener/security/user_management_service.hpp  # modify: enableUser/setUserRole/resetPassword + last-admin + revocation
src/security/user_management_service.cpp                    # modify
include/url_shortener/security/auth_session_repository.hpp  # (no change) revokeAllForUser already exists
include/url_shortener/commands/arg_spec.hpp                 # modify: add `bool secret`
src/commands/arg_spec.cpp                                   # modify: ArgsView scrubs secret members; validate_args carries the secret flag
src/commands/command_registry.cpp                           # modify: audit_field_names excludes the addressing arg `username`; forbid secret args on job/async descriptors at registration
src/admin/http/admin_command_endpoints.cpp                  # modify: console-users routes + `{username}` token kind (ADR 0004 §7)
src/cli/admin_create_first_admin.cpp                        # modify: adopt the ONE canonical username grammar + lower-casing
```

Every new `.cpp` is appended to the admin backend source list in `sources.cmake`
(the `ADMIN_*` lists). `arg_spec.cpp`, `command_registry.cpp`,
`user_management_service.cpp`, and `admin_create_first_admin.cpp` already build.

## New / extended types and functions

### Secret-argument mechanism (T-188, ruling 1) - command layer

A first-class secret marker so a password argument's **value** can never reach a
log, trace, error, audit row, job state, or `result_json`, and is zeroised after
use. It lives on `ArgSpec` and is enforced centrally in the command layer:

- `commands::ArgSpec` gains `bool secret = false;` (Doxygen: "When `true`, the
  argument's VALUE is a secret; the command layer must never log, trace, echo in
  an error, audit, persist, or return it, and zeroises its decoded/raw storage
  after use. A secret argument may not appear on a `job`/`async_capable`
  descriptor.").
- `validate_args` carries the secret flag onto the `ArgsView`; `ArgsView`
  `OPENSSL_cleanse`s the storage of every secret-marked member in its destructor
  (the raw token in `m_members` and any decoded copy it materialized). `raw()`/
  `get_string` for a secret member still return a copy to the handler, which must
  itself scrub its local copy (see `SecretScrubber` in
  `admin_create_first_admin.cpp`) immediately after hashing.
- `CommandRegistry::add` rejects a descriptor that carries a `secret` arg when
  `kind == job` or `async_capable == true` (so a secret value can never reach
  `args_digest`/`JobRunner` state). `user.*` are all `sync`, so this is a guard
  rail, not a runtime path.

**Enumerated `args_json` sinks that must redact a secret - each gets a test in
subtask 05 (ruling 1 checklist):**

1. Admin transport request/trace/debug logging - the admin transport MUST NOT log
   request bodies (no body in any log line). (Task 01.0 middleware.)
2. `commands::args_digest(args_json)` -> `JobRunner` state / job id - a secret arg
   is forbidden on job/async descriptors (registration check above), so a
   password never reaches the digest.
3. `CommandResult::result_json` - the `user.*` handlers build the user summary by
   hand and never echo an input argument.
4. `commands::AuditRecord` / `admin_audit_log.metadata_json` - names only, never
   values (already the contract); `audit_field_names` reads KEYS only.
5. Command error messages (`invalid_request`/`invalid_field`) - `validate_args`
   and the handlers name only the field, never the value (already the contract).
6. The `CommandRequest::args_json` buffer and `ArgsView` member storage - the
   `ArgsView` scrubs secret members on destruction; the admin command adapter
   `OPENSSL_cleanse`s the decoded request body and the `args_json` string it built
   after `execute` returns (the adapter owns those buffers; `execute` receives
   `request` by `const&` and cannot scrub it - see "Open design item" below).
7. Committed MSW/conformance fixtures - synthetic passwords only (subtask 05).

Password policy (T-189, ruling 1): the `password` arg is `ArgType::string`,
`required`, `secret = true`, `max_length = 1024` (bounds PBKDF2 CPU). The handler
enforces a **minimum of 12 bytes**; a value shorter than 12 or longer than 1024
fails `invalid_request` naming the field only (never the value). No composition
rules; no breached-list check. There is **no** must-change-password flow in this
milestone (known limitation, recorded in the README); the operator communicates
the password out of band.

### Username grammar and `{username}` path-token kind (T-191, ruling 4)

**ONE canonical grammar everywhere** (handler, store, route token, and the
first-admin CLI): `^[a-z0-9][a-z0-9._-]{2,63}$` - a lower-case ASCII
alphanumeric first byte, then `[a-z0-9._-]`, total length 3..64 bytes, NFC/ASCII
only. Usernames are **immutable**, **stored lower-cased**, **unique**, and **not
reusable** after a user is disabled (there is no delete in this milestone - a
disabled row is retained, and the `UNIQUE(username)` constraint plus
lower-casing therefore block reuse and `Admin`/`admin` case-folding collisions).

This grammar is **stricter than the as-built first-admin CLI**, which validates
`^[A-Za-z0-9._-]{1,64}$` case-sensitively and does **not** lower-case
(`admin_create_first_admin.cpp` `valid_username`). This subtask tightens the CLI
to the canonical grammar and lower-cases the username before bootstrap, so the
whole system uses one grammar (cross-component change; migration path below). The
handler and the store also lower-case before compare/insert.

A new `{username}` path-token kind is added to the admin adapter's template
matcher through the general token-kind -> validator mechanism Task 05.0
introduces for `{id}` (coordinate wording; whichever of 05.0/07.0 lands second
reuses the mechanism and only registers its token kind + validator). The
`{username}` validator: split the path on `/`, capture the segment, percent-decode
it **once**, reject any surviving `/`, `\`, `%`, NUL, control byte, or `.`/`..`
dot-segment (as for `{slug}`), lower-case, then require the canonical grammar
(else `400 invalid_request` before dispatch, never a store probe). Reserve the
routing suffix words `enable`, `disable`, and `reset-password` as usernames to
avoid any future ambiguity with the path suffixes (reject them with
`invalid_request`).

### `UserManagementService` (extend, same hash-only contract)

Add to `include/url_shortener/security/user_management_service.hpp`
(`createUser`/`listUsers`/`deactivateUser` already exist). Every method takes the
caller's `AccessGuard`, lower-cases the username, and throws `AccessDeniedError`
when the guard lacks `manage_users`:

```cpp
/// Reactivates a previously deactivated account. Does NOT resurrect sessions
/// (a re-enabled user logs in fresh); @see resetPassword/disable which revoke.
/// @return the post-change record (for the user summary).
UserCredentials enableUser(const AccessGuard& guard,
                           const std::string& username);

/// Changes the account's role. Refuses (invalid_request, value-free message)
/// when the change would demote the LAST active Admin; the count-and-mutate runs
/// in ONE `BEGIN IMMEDIATE` transaction (no TOCTOU). On success revokes the
/// target's sessions (defence in depth; per-request introspection also drops the
/// privilege on the next request).
/// @return the post-change record.
UserCredentials setUserRole(const AccessGuard& guard,
                            const std::string& username,
                            ControlSet controlSet);

/// Re-hashes and stores a new password; the plaintext is never logged or
/// returned and is zeroised after hashing. ALWAYS revokes ALL of the target's
/// sessions (required, not defence in depth - a reset must evict a stolen or
/// concurrent session). For a self-reset the actor's own session is among those
/// revoked, so the actor is bounced to login (see "Self-service" below).
/// @return the post-change record.
UserCredentials resetPassword(const AccessGuard& guard,
                              const std::string& username,
                              const std::string& plainPassword);
```

`deactivateUser` is adjusted to return the post-change `UserCredentials` (Task
01.0 callers ignore the value) and to (a) refuse disabling the **last active
Admin** under the same one-transaction rule and (b) `revokeAllForUser(targetId)`
on success. The last-admin check and the mutation share one `BEGIN IMMEDIATE`
transaction on the store session (the pattern in `admin_create_first_admin.cpp`),
so two concurrent Admins demoting/disabling each other cannot both pass the "there
is still another admin" check - exactly one succeeds, the other gets
`invalid_request`.

The service needs the `AuthSessionRepository` (for `revokeAllForUser`, already
implemented) and the store session handle (for `BEGIN IMMEDIATE`) in addition to
its current `UserCredentialsRepository`/`PasswordHasher`/`AuthAuditLogRepository`.
Add these as non-owning constructor references; document the lifetime contract.
The existing broker-log audit (`auth_audit_log`) entries continue
(`UserEnable`/`UserRoleChange`/`UserPasswordReset` extend the `AuditAction`
enum); the command-layer `admin_audit_log` row is written separately by
`PersistentAuditSink`.

**Self-service guards (T-195, ruling 5).** Self-disable and self-demote are
allowed only subject to the last-admin rule. Detection is uniform: compare the
lower-cased target username to `caller.principal`; no special handler branch is
needed because `resetPassword`/`disable`/`setUserRole` already
`revokeAllForUser(targetId)`, which for a self-action revokes the actor's current
session too. The actor is therefore bounced on the next request (`401`); the SPA
(subtask 03) purges its caches and redirects to login.

**Self password reset - session rule (ruling 5, decided here).**
`resetPassword` revokes **all** of the target's sessions, including the acting
session for a self-reset; the actor re-logs-in with the new password. We do NOT
keep or re-issue the current session, because (a) a registry command has no
session id in its `CallerContext`, so "revoke all except current" is not
expressible without threading transport state into the command layer, and (b) a
command cannot mint a replacement token (the command model has no secret
side-channel - the reason `auth.login` is a transport endpoint, ADR 0004 §2).
Revoke-all-and-relogin is the safest buildable posture and is uniform with
resetting another user.

### `user.*` command descriptors (ADR 0004 §6)

Registered into the one admin `CommandRegistry` via
`admin_command_registration.cpp` (append-only). All carry
`Permission::manage_users`; all are `sync`; the four addressing a single user are
mutating (`Mut`). `AdminRuntimeServices` is extended with the
`UserManagementService*` (and the session-revocation + store handle it needs);
public runtimes pass no admin bundle, so `user.*` never enter their registries.

**Closed argument sets (T-196, ruling 3).** Each ArgSpec declares exactly the
args below and nothing else; any other member (`is_active`, `control_set`, `id`,
...) is rejected by `validate_args` as `unknown` -> `invalid_request`. `role` is a
strict two-value `enumeration` (`admin` | `read-only`) mapped `admin` ->
`ControlSet::Admin`, `read-only` -> `ControlSet::User`; any other string ->
`invalid_request`. There is never a default-to-Admin.

| Command | Kind | Args (ArgSpec, closed set) | Result KEY set |
|---|---|---|---|
| `user.list` | sync | `page?`, `page_size?`, `sort_by?`, `sort_direction?` | `{ items:[user-summary], total, offset, limit }` |
| `user.create` | sync, Mut | `username`, `password`(secret), `role`(`admin`\|`read-only`) | user-summary |
| `user.disable` | sync, Mut | `username` | user-summary |
| `user.enable` | sync, Mut | `username` | user-summary |
| `user.reset_password` | sync, Mut | `username`, `password`(secret) | user-summary |
| `user.set_role` | sync, Mut | `username`, `role`(`admin`\|`read-only`) | user-summary |

**user-summary** = `{ username, role, status, created_at, last_login_at? }` -
`role` is `admin`\|`read-only` on the wire; `status` is `active`\|`disabled`
(derived from `UserCredentials::isActive`). A user summary **never** carries a
password hash, the opaque id, or any credential material. The `username` arg is
the addressing argument supplied by the route's `{username}` segment for the five
single-user commands.

**Audit target + fields (T-203, ruling 4).** Each `user.*` handler sets
`CommandResult::audit_target` to the user's **opaque id** (`UserCredentials::id`;
for `user.create`, the freshly assigned id), so the `admin_audit_log.target_id`
is the stable opaque id, not the username. `target_type` stays null for command
rows (the shared `commands::AuditRecord` carries none, unchanged). The addressing
argument `username` is excluded from `admin_audit_log.metadata_json.fields`: extend
`command_registry.cpp` `audit_field_names` to drop `username` in addition to
`slug`/`id` (so a `user.create` row records `fields:["password","role"]` as NAMES
only - a name, never a value). This is a change to shared command-layer code; see
the migration note.

### REST adapter rows (ADR 0004 §7; one command per route, ruling 3)

Add to `admin_command_endpoints.cpp` the query/body->`args_builder` rows. Each
route maps to **exactly one** command (no multiplexed PATCH); the `{username}`
segment feeds the `username` arg and the body never overrides it:

| Method | Admin route | Command | Route kind |
|---|---|---|---|
| GET | `/admin/api/v1/console-users` | `user.list` | list |
| POST | `/admin/api/v1/console-users` | `user.create` | mutation (collection) |
| PATCH | `/admin/api/v1/console-users/{username}` | `user.set_role` (body `role`) | template + mutation |
| POST | `/admin/api/v1/console-users/{username}/reset-password` | `user.reset_password` (body `password`) | template + mutation |
| POST | `/admin/api/v1/console-users/{username}/disable` | `user.disable` | template + mutation |
| POST | `/admin/api/v1/console-users/{username}/enable` | `user.enable` | template + mutation |

Mutating routes require a valid `X-CSRF-Token`, `Content-Type: application/json`,
and an authenticated `Admin` session (Task 01.0 middleware, before the command
runs) and count against the per-session mutation budget. The adapter adds no
per-command logic and no error switch; failures render through
`makeApiErrorResponse` and the as-built command error-code -> HTTP table.

## Constraints

- No `src/admin/controllers/*`, no `ConsoleUserDto`. New business logic is only
  the three `UserManagementService` methods (+ the last-admin/revocation changes
  to `deactivateUser`); everything else is descriptors + the shared adapter.
- No response, audit line, log, or trace ever contains a password, a hash, or any
  credential material (secret mechanism above). The admin transport must not
  enable request-body logging.
- `manage_users` is refused over the public command API (`rest_policy_refusal`
  in `src/http/command_bridge.cpp`, unchanged) and is registered only in the
  admin runtime.
- `auth.me` is owned by Task 01.0 and is not (re)defined here.

## Cross-component changes and migration paths

- **`ArgSpec::secret` + ArgsView scrubbing + registration guard** affect the
  shared command layer (`arg_spec.hpp`, `arg_spec.cpp`, `command_registry.cpp`),
  used by every transport. Migration: `secret` defaults `false`, so all existing
  descriptors are unchanged; only `user.create`/`user.reset_password` set it.
- **`audit_field_names` exclusion of `username`** is shared command-layer code.
  Migration: `username` is not a non-addressing argument of any existing command,
  so link.*/db.*/etc. audit rows are unchanged; only `user.*` rows lose a noisy
  name. (If a cleaner descriptor-driven "addressing argument name" is preferred,
  it must still exclude `username` for `user.*`.)
- **First-admin CLI grammar tightening + lower-casing** changes
  `admin_create_first_admin.cpp` (owned by Task 01.0). Migration: update its
  `valid_username` to the canonical grammar, lower-case the username before
  `createFirstAdmin`, and update the Task 01.0 first-admin tests/fixtures that
  use out-of-grammar usernames (uppercase, 1-2 chars, leading punctuation).
  Because the milestone is pre-deployment, there is no stored-data migration.
- **`AdminRuntimeServices` extension** (`UserManagementService*` + session
  revocation + store handle) is additive; public runtimes leave the new pointers
  null and never register `user.*`.
- **`AuthAuditLogRepository::AuditAction`** gains `UserEnable`/`UserRoleChange`/
  `UserPasswordReset`; additive, affects only the broker log.

### Open design item for `cpp-expert`

`CommandRegistry::execute` receives `request` by `const CommandRequest&`, so it
cannot zeroise the transport-owned `args_json` buffer; and `CallerContext` has no
session id, so a command cannot implement "revoke all sessions except the current
one". This spec resolves both without a command-layer signature change (the admin
adapter scrubs its own buffers after `execute`; self password reset revokes all
sessions and re-logs-in). If a future requirement needs in-`execute` scrubbing or
keep-current-session, it requires a command-layer contract change (a mutable
request handed to `execute`, or a session-id field on `CallerContext`) and a new
ADR - out of scope here.

## Tests / success criteria

Backend unit/integration tests under `tests/unit/admin/` and
`tests/integration/admin/` (CTest prefix `admin__`); see subtask 05 for the file
list and the threat-model requirement -> test map.

- [ ] Admin can create, list, disable, re-enable, reset the password of, and
      change the role of a console user; every result is a user-summary and never
      carries a hash, the opaque id, or any credential.
- [ ] `role` maps strictly `admin`/`read-only` -> `ControlSet`; any other value
      and any undeclared body member -> `invalid_request`.
- [ ] A password shorter than 12 or longer than 1024 bytes -> `invalid_request`
      naming the field only; the plaintext never appears in any sink (subtask 05
      checklist).
- [ ] Usernames are lower-cased-unique, non-reusable, validated by the one
      canonical grammar in the handler, the store, the `{username}` token, and the
      first-admin CLI.
- [ ] The last active Admin cannot be disabled or demoted (one `BEGIN IMMEDIATE`
      transaction); two concurrent demotions leave exactly one Admin refused.
- [ ] `disable`/`reset_password`/`set_role` revoke the target's sessions;
      `enable` does not resurrect any; a self password reset bounces the actor to
      login.
- [ ] A `User`-role admin session receives `not_authorized` for every `user.*`
      command; the public command API and the local transports never run them.
