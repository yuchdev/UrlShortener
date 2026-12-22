---
name: implement-story
description: Drives one roadmap Task ({TT.t}) to completion, implementing exactly one Subtask per iteration. Resolves the Task from its milestone's plan.md, gates on status.md, then walks the Task README's "## Subtasks" table - implementing, verifying, and running quality gates per subtask. Updates the Task README after each subtask and status.md when the Task lands. Self-terminates when the Task reaches ✅ Complete.
invoke: /loop implement-story <task>
terminates-when: The target Task's row in the milestone status.md "## Current status" table shows ✅ Complete
---

# implement-story - per-subtask implementation loop for one Task

> **Vocabulary note:** this repo's own hierarchy (`docs/roadmap/README.md`) is
> **Milestone -> Task -> Subtask**, not Milestone -> Story -> Task. This command keeps
> the name `implement-story` (one level above `implement-milestone`, matching how the
> two loops compose), but it drives one **Task** (`{TT.t}`, e.g. `04.0`) and each
> iteration implements exactly one **Subtask** (`{NN}`). Read "story" below as "Task"
> and "task" as "Subtask".

This loop takes **one Task** (e.g. Task `04.0`, "Link management routes") and drives it
to completion. Each iteration implements **exactly one** pending subtask, verifies it
against its spec, runs the relevant quality-gate skills, and records progress. The loop
reschedules itself until the whole Task is ✅ Complete.

The navigation chain it follows every iteration:

```
docs/roadmap/{NNNN}-{milestone-slug}/plan.md          -> find the Task in "## Tasks"
        └─ status.md                                   -> gate on "## Current status"
              └─ {TT.t}-{task-slug}/README.md           -> read "## Subtasks"
                    └─ {NN}-{subtask-slug}.md             -> the spec for THIS iteration
```

---

## Argument

`<task>` identifies which Task to drive. Accepted forms (most specific wins):

- `0001/04.0` or `0001 04.0` - explicit milestone + Task number.
- `04.0` - Task number only; resolve the milestone by scanning every
  `docs/roadmap/{NNNN}-*/plan.md` `## Tasks` table for that number.
- `"Link management routes"` - Task name; matched (case-insensitive, substring)
  against the `Name` column of the same tables.

If the argument matches zero or more than one Task, **stop** and ask the user to
disambiguate - do not guess.

**Folder mapping:** the milestone's `## Tasks` table already stores the folder number
exactly as written (`04.0`, not `4.0`) - use it verbatim. The Task folder is
`docs/roadmap/{NNNN}-{milestone-slug}/{TT.t}-{task-slug}/`.

---

## Per-run state cursor (token-economy core)

This loop re-fires into the **same growing conversation**, so anything the main loop
reads directly stays in context for every subsequent iteration. Resolve once and
persist a small cursor instead of re-parsing `plan.md`/`status.md`/the Task README
every wakeup:

```
.claude/state/implement-story-{task-slug}.json
```
```json
{
  "milestone_path": "docs/roadmap/0001-rest-api-refactoring",
  "task_number": "04.0",
  "task_name": "Link management routes",
  "task_folder": "docs/roadmap/0001-rest-api-refactoring/04.0-link-management-routes",
  "subtask_heading": "## Subtasks",
  "subtask_queue": [
    {"nn": "01", "slug": "extract-read-preview-handlers", "status": "complete"},
    {"nn": "02", "slug": "...", "status": "not_started"}
  ],
  "security_sensitive": false,
  "next_index": 1
}
```

The cursor is a **derived cache**, not the source of truth: the Task `README.md` and
the milestone `status.md` remain authoritative. Refresh the cursor only when a subtask
closes (Step 7). `{task-slug}` is the kebab-case folder suffix after `{TT.t}-`.

## Iteration algorithm

### Step 1 - load or build the run cursor

Check for the cursor file.

- **Warm path - cursor exists:** read it (~300 tokens) and go straight to Step 3. Do
  **not** re-read `plan.md`, `status.md`, or the README - they are already distilled
  into the cursor.
- **Cold path - no cursor (first iteration, or it was deleted):** do the discovery
  **inside a cheap subagent** (`Explore`), so the large file bodies never enter the
  persistent conversation context:

  > Resolve Task `<task>` for the implement-story loop. (1) In each
  > `docs/roadmap/{NNNN}-*/plan.md` `## Tasks` table, find the row matching the Task
  > number or name; record milestone path, Task number `{TT.t}` (verbatim), name, and
  > Category column. Resolve the folder `…/{TT.t}-{task-slug}/`. (2) In that
  > milestone's `status.md` `## Current status` table, read the Task row's Status
  > cell. (3) In the Task `README.md`, read the `## Subtasks` table and list each
  > subtask's `{NN}`, slug (from its linked document filename), and Status. (4) Flag
  > `security_sensitive: true` if the Task's Category, Name, or Scope section
  > mentions auth, login, credentials, tokens, privacy, permissions, audit, exports,
  > fingerprinting/identity data, or SSRF/private-target handling.
  > **Return ONLY** a JSON object: `{milestone_path, task_number, task_name,
  > task_folder, subtask_heading, status_gate, security_sensitive,
  > subtask_queue:[{nn,slug,status}]}`. No prose, no file bodies.

  Branch on the returned `status_gate`:
  - `⬜ Not started` / `🔶 In progress` → write the cursor (`next_index` = first
    pending subtask) and continue to Step 3.
  - `✅ Complete` → do **not** re-implement. Spawn `subtask-verifier` against the
    Task folder (via `/verify-subtask`), report its verdict, and **stop** (do NOT
    reschedule). A completed Task is verified, not rebuilt.
  - Argument matched zero or >1 Task → **stop** and ask the user to disambiguate.
  - No Task folder / no README → **stop**: this loop drives a decomposed Task; an
    undecomposed Task is `app-architect`'s job, not an execution loop's.

If the main loop ever needs a single field it doesn't have, prefer a narrow `grep` of
one row (e.g. `grep -n "^| 04.0 " <status.md>`) over a full `Read` of the file.

### Step 2 - pick the next pending subtask

From the cursor's `subtask_queue`, choose the **first** subtask whose status is
`🔶`/Partial, else the first `⬜`/Not started. Partial is prioritised: unfinished work
carries higher regression risk than new work. Record its `{NN}`, slug, and spec path
`{task_folder}/{NN}-{subtask-slug}.md`.

If every subtask is `✅ Complete` (or deferred per the Step 7 completion rule), jump
straight to Step 7 to close the Task.

Read **only the chosen subtask spec** in full - it is the authoritative brief for this
iteration (Objective, Files to add/modify, new functions/types, constraints, tests).
This is a different file each iteration, so it is necessary cost, not repeated cost.

### Step 3 - implement via the dev-fleet agents

Delegate the subtask spec to the appropriate fleet agent from `CLAUDE.md`'s
"Delegating to specialized agents" roster:

| Subtask shape                                                        | Fleet agent                       | Agentic action           |
|------------------------------------------------------------------------|----------------------------------------|--------------------------------|
| Default - new/changed `src/`, `include/`, CMake                      | `cpp-expert`                          | implementation + its own tests |
| Subtask's Document name / Task Category is primarily test coverage (e.g. a "Tests" task) | `testing-expert` then `cpp-expert` | author tests, then fix regressions |
| Design is ambiguous or no governing ADR exists for a non-trivial change | `app-architect` first                 | ADR/contract, then hand to `cpp-expert` |

Brief the coder/QA agent with **paths and section references, not pasted file
bodies** - pasting a spec bills it twice (once in your context, once in theirs):

- The subtask spec **path** (`{task_folder}/{NN}-{subtask-slug}.md`) - the agent
  reads it itself. Add a one-line scope note, not the spec text.
- The cross-cutting rules in `CLAUDE.md` ("Key conventions"): C++17 only, `.clang-tidy`
  naming (`m_` member prefix, `lower_case` elsewhere), `.clang-format` (4-space,
  80 cols), manual JSON helpers in `core/utils.hpp` only (no new JSON library), the
  protected redirect fast path (`GET /{slug}`, `GET /r/{slug}` stay to cache lookup +
  repository fallback + redirect - no management-plane logic there), and the
  canonical `/api/v1/links` API shape for new endpoints. If `docs/dev/` carries a
  dedicated coding-standard document by the time this runs, name it too.
- **Hard reminder specific to this project:** every new `.cpp` compiled into
  `url_shortener_common` must be added to `sources.cmake`, and every new test file
  must be added to the matching source list in `CMakeLists.txt` (`CORE_BASIC_UNIT_SOURCES`
  / `LINK_MANAGEMENT_UNIT_SOURCES`, or the matching `register_labeled_cpp_tests` list)
  - a file left off either list silently isn't built or isn't run.

**Return discipline (keeps the parent context lean):** instruct every spawned agent to
return a **compact structured summary** - files changed, symbols added, pass/fail,
coverage delta - and to **never echo diffs, file contents, or full test logs**. A
subagent's internal reads and reasoning are discarded with its context; only its final
message persists in the loop, so that message is the only thing you pay to carry
forward.

**Security-sensitive subtasks:** if the cursor's `security_sensitive` is `true`, or
this specific subtask touches `security/`, auth, token/credential handling, or
untrusted-input ingestion (SSRF guard, request-body parsing), spawn `security-auditor`
on the subtask's diff before Step 7 closes it - its threat model becomes a standing
input for the Task-close `/pr-review` pass. A CRITICAL finding stops the loop (see
Termination conditions).

### Step 4 - stop-and-ask when implementation needs a decision

During implementation the loop **may pause to ask the user** whenever the spec is
ambiguous, a design choice materially shapes the final implementation, or a deviation
from the spec looks warranted. Use `AskUserQuestion` with concrete options, apply the
answer, and continue the same iteration. Prefer asking over guessing for anything that
is expensive to reverse. (Routine, unambiguous implementation does **not** pause - only
genuine forks.)

### Step 5 - verification gate

Run **only this subtask's** test target(s), not the whole suite. Build and run them
using this project's two target-naming rules (`CLAUDE.md`):

```bash
# target in CORE_BASIC_UNIT_SOURCES / LINK_MANAGEMENT_UNIT_SOURCES -> filename stem
cmake --build cmake-build --target <filename_stem>
ctest --test-dir cmake-build -R "^<filename_stem>$" --output-on-failure

# target registered via register_labeled_cpp_tests -> <parent_dir>__<filename_stem>
cmake --build cmake-build --target <parent_dir>__<filename_stem>
ctest --test-dir cmake-build -R "^<parent_dir>__<filename_stem>$" --output-on-failure
```

Do **not** pipe full test output into context - a green run is one summary line; on
failure, tail only the failing assertions. The full suite runs once at Task completion
(Step 7).

On failure:

- Diagnose, delegate the fix to `cpp-expert`, re-run. Repeat until green or until the
  failure is clearly a spec ambiguity needing human input - in that case stop the loop
  and surface the blocker.

### Step 6 - spec-compliance gate (`/verify-subtask`)

With verification green, run `/verify-subtask {relative-path}` where `{relative-path}`
is the subtask spec path relative to `docs/roadmap/`, without the `.md` extension
(e.g. `0001-rest-api-refactoring/04.0-link-management-routes/01-extract-read-preview-handlers`):

- **PASS** → record a **single line** (`✓ verify-subtask PASS`), not the full matrix -
  the matrix only earns its tokens when there is something to act on. Continue to
  Step 7.
- **PARTIAL** → log the deviation list (this is worth carrying); continue, and feed
  those deviations into the `/pr-review` context so the reviewer sees them.
- **FAIL** → delegate the blocking gaps back to `cpp-expert` (max 1 retry), re-run
  Step 5 then this step. If still FAIL after one retry, surface the gaps and stop the
  loop.

Then run the applicable quality-gate skills. **Skip any gate whose trigger condition is
false** - do not spawn an agent that can only find nothing. Each gate is module-scoped,
never tree-wide:

| Condition                                                                              | Skill / action                                                   |
|--------------------------------------------------------------------------------------------|------------------------------------------------------------------|
| A new `.cpp`/header was added                                                          | Confirm it is listed in `sources.cmake` (and the matching CMakeLists test source list for a test file) - a quick `grep` check, not a full build-gate skill |
| Any file under `security/`, auth, or anywhere parsing untrusted input/secrets changed  | `/secret-scan <changed-module>/`                                 |
| Subtask touches `docs/` or the public API                                             | `/link-check docs/` - inbound references still resolve           |

### Step 7 - record the subtask, then check the Task

**After each subtask completes:**

1. Edit the Task README `{task_folder}/README.md` - set **only this subtask's** row
   Status cell (in the `## Subtasks` table) to `✅ Complete` (or `🔶`/deferred with a
   one-line note if only partially done). A targeted row edit, not a rewrite.
2. **Refresh the cursor** (`.claude/state/implement-story-{task-slug}.json`): update
   this subtask's `status` and advance `next_index`. This keeps the next iteration on
   the warm path.

**Then test the Task-completion condition** over the cursor's `subtask_queue`:

> The Task is **✅ Complete** when the deliverable named in its `## Scope` section is
> overall built and working - even if 1-2 **minor** subtasks are explicitly deferred.
> Do not block completion on optional/enhancement subtasks once the core deliverable is
> delivered and green. A *major* subtask still `⬜`/`🔶` means the Task is
> **🔶 In progress**, not complete.

- **Task not yet complete** → go to Step 8 (reschedule for the next subtask).
- **Task complete** → this is the **one** place the whole suite runs for this Task:
  execute `ctest --test-dir cmake-build -L "unit|contract|integration|e2e" --output-on-failure`
  once (summary line only), then run `/pr-review` (must reach LGTM, or REQUEST_CHANGES
  resolved). Then update `{milestone_path}/status.md` with **targeted edits**:
  - `## Current status` table: set the Task row's Status cell to `✅ Complete` (note
    any deferred subtasks inline), and update the Tests cell with the test
    files/suites introduced.
  - `## Per-task detail`: append or extend the `### Task {TT.0} - {Name} (✅)`
    subsection with a **Delivered** list and a **Tests / gate** line, written from the
    cursor and agent return summaries - never by re-reading diffs.
  - `## Decomposition tree (as built)`, if the milestone keeps one: add this Task's
    as-built shape if it diverged from the proposed shape (file renames, consolidated
    test files, etc. - this project's own convention per the 0001 milestone).
  - Run `/link-check docs/roadmap/` to confirm the edits keep every link/anchor
    resolving.
  - **Delete the cursor** `.claude/state/implement-story-{task-slug}.json` - the run
    is over; a stale cursor would mislead a future invocation.
  - **Stop** (do NOT reschedule) - the Task is done.

### Step 8 - reschedule

This loop is self-paced work-continuation, not idle polling - there is nothing
external to wait on, so the delay just yields control between iterations rather than
preserving a cache window. Call `ScheduleWakeup` with:

- `prompt`: the literal `/loop implement-story <task>` (the **same** `<task>` argument).
- `delaySeconds`: `60`.
- `reason`: "Task {TT.t}: advancing to subtask {NN} after completing subtask {prev-NN}
  ({done}/{total} subtasks complete)".
- `noop`: `false` (a subtask closed - that's real progress, not a quiet hold).

---

## Task-specific notes

Most Tasks need nothing here - Steps 3-6 already cover the general case. Add a
`### Task {TT.t} - <Name>` subsection only when a specific Task carries a real gotcha
future iterations must not rediscover from scratch: a non-obvious ordering dependency
between its subtasks, a security-sensitive subsystem needing extra review before
coding starts, or a dependency that must land before a subtask can pass. Keep each
note to what the next iteration needs to act correctly on.

---

## Token-economy invariants

Because the loop re-fires into one growing conversation, the cost that compounds is
whatever **permanently lands in the main-loop context**. Hold these every iteration:

1. **Resolve once, cache forever (per run).** Steps 1-2 read the cursor (~300 tokens),
   never re-parse `plan.md`/`status.md`/README. Cold-start discovery happens *inside a
   subagent* so the file bodies never enter the persistent context.
2. **Read narrow.** Grep single rows; never full-`Read` a large doc from the main loop.
   Full reads of the *current subtask spec* are the only exception (necessary, and a
   different file each time).
3. **Delegate, then demand terse returns.** Push reads, analysis, and reasoning into
   subagents (discarded with their context); require compact structured summaries back
   - no diffs, file bodies, or full test logs. `/verify-subtask` PASS = one line.
4. **Run the minimum gate.** Subtask-scoped tests only; full suite once at Task close;
   skip any quality gate whose trigger is false.
5. **Keep narration terse.** A status line, not a recap.

## Termination conditions

| Condition                                             | Action                                              |
|----------------------------------------------------------|----------------------------------------------------------|
| Target Task reaches `✅ Complete` (Step 7)            | Update status.md, print summary, do NOT reschedule  |
| Task already `✅ Complete` at Step 1                  | Run `/verify-subtask` against it, report, do NOT reschedule |
| Argument matches zero or >1 Task                      | Stop, ask the user to disambiguate                  |
| Verification fails after the fix retries (Step 5)     | Surface the blocker, stop the loop                  |
| `/verify-subtask` FAIL after one retry (Step 6)        | Surface blocking gaps, stop the loop                |
| `security-auditor` returns a CRITICAL finding          | Stop the loop immediately; surface the finding       |
| `/pr-review` returns REQUEST_CHANGES after 2 rounds    | Stop the loop, surface the diff                     |

---

## Loop ↔ skill relationship

This loop is the **sentence**; the skills are its **vocabulary**. It calls
`/verify-subtask` (spec compliance), `/secret-scan`, `/link-check`, and `/pr-review` at
the right checkpoints, and delegates implementation to the dev-fleet agents listed in
`CLAUDE.md`'s "Delegating to specialized agents" section. For a one-off spec-compliance
audit of an already-built Task, invoke `/verify-subtask` directly against each subtask
spec - no separate audit loop exists.
