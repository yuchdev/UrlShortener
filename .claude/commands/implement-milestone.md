---
name: implement-milestone
description: Drives an entire roadmap Milestone to completion. Cold-starts with a research phase - reads the milestone plan.md and status.md, reconciles the spec against as-built code, and authors specs for any decomposition gaps - then executes every Task in dependency order through the implement-story iteration algorithm, one Subtask per iteration. Updates status.md after every completed Subtask and appends a per-Task detail record at each Task close. Self-terminates when every Task row in status.md shows ✅ Complete (or a ratified deferral) and the milestone's exit gates pass.
invoke: /loop implement-milestone <milestone>
terminates-when: Every Task row in the milestone status.md "## Current status" table shows ✅ Complete (or a ratified deferral) AND the milestone's exit gates have passed
---

# implement-milestone - milestone-level execution loop

This loop drives **one whole Milestone** (e.g. `docs/roadmap/0002-admin_console/`) to
completion. It is the level above [implement-story.md](implement-story.md): that
loop builds one **Task** (this repo's `{TT.t}` tier - see the vocabulary note in that
file); this one researches the milestone, sequences its Tasks by their dependency
graph, and executes each Task *through* the implement-story algorithm - still exactly
**one Subtask per iteration**, because the Subtask is the atomic unit of verified
progress at every level (`docs/roadmap/README.md`'s Milestone → Task → Subtask
hierarchy).

The navigation chain, one level up from implement-story:

```
docs/roadmap/{NNNN}-{milestone-slug}/plan.md      -> "## Tasks" table, dependency graph, shared contracts
        └─ status.md                               -> per-Task state gate + "## Notes & decisions"
              └─ {TT.t}-{task-slug}/README.md        -> the Task's "## Subtasks" queue
                    └─ {NN}-{subtask-slug}.md          -> the spec for THIS iteration
```

---

## Argument

`<milestone>` identifies which milestone to drive. Accepted forms (most specific
wins):

- `0002` - milestone number; resolves `docs/roadmap/0002-*/`.
- `0002-admin_console` or `admin_console` - the folder slug (full or suffix).
- `"Web admin console"` - the milestone title, matched (case-insensitive, substring)
  against `docs/roadmap/README.md`'s `## Milestones` table or the `plan.md` H1.

If the argument matches zero or more than one milestone, **stop** and ask the user to
disambiguate - do not guess. If the folder exists but has no `plan.md`, **stop**: this
loop executes a specified milestone; writing the specification is `app-architect`'s
job, not an execution loop's.

---

## Composition contract with implement-story

**This loop embeds the implement-story algorithm; it never spawns it as a separate
loop.** A loop owns its own `ScheduleWakeup`: if this loop rescheduled with
`/loop implement-story <task>`, control would pass to the Task loop permanently -
implement-story terminates by *not* rescheduling, so there would be no wakeup left to
return to the milestone. Instead, each iteration of this loop executes
**Steps 2-6 of [implement-story.md](implement-story.md) verbatim, by reference** (pick
subtask → delegate to the fleet → stop-and-ask on forks → verification gate →
`/verify-subtask` + quality gates), and overrides only the boundary steps that
implement-story defines for a *single-Task* run:

| implement-story step        | Milestone-run override                                                                                        |
|-------------------------------|------------------------------------------------------------------------------------------------------------------|
| Step 1 (cursor)              | The cursor is milestone-level (below); the Task-level fields implement-story needs are embedded in it         |
| Step 7, "Task complete"      | Do **not** stop: run the Task-close gate, record the Task, advance the Task queue (Step M4 below)              |
| Step 7 (status.md)           | Additionally update `status.md`'s `## Current status` row after **every** subtask, not only at Task close (M3) |
| Step 8 (reschedule)          | Reschedule with `/loop implement-milestone <milestone>` - always the milestone prompt, never the Task prompt  |

Everything else in implement-story - the fleet routing table, briefing discipline
(paths and anchors, never pasted bodies), return discipline, stop-and-ask rules, the
verification and spec-compliance gates - applies unchanged and is **not** duplicated
here. If the two files ever disagree about a per-subtask mechanic, implement-story
wins; if they disagree about Task sequencing or milestone state, this file wins.

---

## Milestone cursor (token-economy core)

Resolve once, then never re-read `plan.md`/`status.md` wholesale in the main loop:

```
.claude/state/implement-milestone-{milestone-slug}.json
```
```json
{
  "milestone_path": "docs/roadmap/0002-admin_console",
  "milestone_title": "Web admin console",
  "phase": "execute",
  "task_queue": [
    {"tt": "01.0", "slug": "react-admin-shell-safe-login", "status": "complete",
     "depends_on": [], "security_sensitive": true, "subtasks_done": 5, "subtasks_total": 5},
    {"tt": "02.0", "slug": "admin-api-query-foundation", "status": "in_progress",
     "depends_on": ["01.0"], "security_sensitive": false, "subtasks_done": 1, "subtasks_total": 4},
    {"tt": "07.0", "slug": "console-users-and-audit-log", "status": "not_started",
     "depends_on": ["02.0"], "security_sensitive": true, "subtasks_done": 0, "subtasks_total": 3}
  ],
  "current_task": {
    "task_folder": "docs/roadmap/0002-admin_console/02.0-admin-api-query-foundation",
    "subtask_queue": [
      {"nn": "01", "slug": "pagination-primitives", "status": "complete"},
      {"nn": "02", "slug": "...", "status": "not_started"}
    ],
    "next_index": 1
  },
  "research_digest": {
    "contracts_anchor": "plan.md#shared-contracts-authoritative",
    "contracts": ["pagination/filter/sort envelope", "PaginatedTable component contract"],
    "exit_gates": ["full regression", "security-auditor pass (Tasks 01.0, 07.0, 08.0 surfaces)"],
    "gap_dispositions": []
  },
  "decisions": []
}
```

The cursor is a **derived cache**; `plan.md`, `status.md`, and the Task READMEs remain
the source of truth. `current_task` is the embedded implement-story cursor for the
in-flight Task. `research_digest` holds one-line pointers (anchor and label), never
copied contract text - agents are briefed with the anchors and read the plan
themselves. Refresh the cursor only at Subtask close (M3) and Task close (M4).

## Phase R - cold-start research (once per run)

Runs only when no cursor exists. This phase establishes what the plan promises, what
already exists, and what is missing - **before** any implementation. All heavy
reading happens **inside subagents** that return structured summaries; the file bodies
never enter the persistent loop context.

### R1 - digest the plan

Spawn an `Explore` agent to read `{milestone_path}/plan.md` in full and return JSON
only: the `## Tasks` table rows (Task number, Name, Category, Output); the dependency
graph (an explicit "Roadmap review and placement" / ordering section if present, else
numeric order plus any `Depends on` lines inside Task READMEs); the
`## Shared contracts (authoritative)` section's anchor plus a one-line label per
contract; a `security_sensitive` flag per Task derived from its Category/Name/Output
(auth, login, credentials, privacy, permissions, audit, exports, fingerprinting/
identity data, SSRF/private-target handling); and the milestone's own exit gates if
the plan or its closing Task (often named "Tests, CI, and Documentation" or similar)
defines them.

### R2 - classify milestone state from status.md

Read `status.md` (or note its absence - unexpected in this repo, since every existing
milestone ships one; create it from the skeleton shape if genuinely missing). Classify:

- **NEW** - every row in `## Current status` is `⬜ Not started` → full run ahead.
- **IN PROGRESS** - a mix of `✅`/`🔶`/`⬜` → resume. Trust `✅` rows *provisionally*,
  pending R3.
- **DIVERGED** - the `## Notes & decisions` section records supersession or ratified
  redesigns → read those notes into `decisions` before anything else; they override
  the plan's per-Task specs where they conflict.
- **COMPLETE** - every row `✅` → do **not** re-implement. Spot-verify (R3 probes on a
  sample), report the milestone's standing, and **stop** without rescheduling.

### R3 - as-built reconnaissance (code is the truth, status is a cache)

For every Task not marked `✅`, spawn a cheap probe: do the artifacts named in the
Task's `Output` column (or its README `## Scope`) already exist in the codebase?
Three outcomes per Task:

- **absent** → normal pending Task.
- **present and matching the spec** → status.md is stale; mark the Task for a
  `/verify-subtask` pass instead of implementation (verify, record, don't rebuild).
- **present but shaped differently** → a live divergence (someone implemented the
  idea another way). Route to the divergence protocol below **before** the Task is
  queued.

### R4 - decomposition audit and gap planning

Cross-check the plan against the decomposition on disk: every Task in the `## Tasks`
table has a folder, a `README.md` with a `## Subtasks` table, and one spec file per
subtask row; every shared contract and exit gate is exercised by at least one subtask.
For each gap:

- **Missing decomposition for promised scope** (a Task folder or subtask spec the plan
  clearly implies) → delegate `app-architect` to author the missing spec file(s) into
  the Task folder, matching the sibling specs' format (this repo's subtask specs:
  Objective, Files to add/modify, new functions/types, constraints).
- **Contract-level ambiguity or genuinely new scope** → `AskUserQuestion`. An
  execution loop fills in missing *decomposition*; it never quietly extends the
  milestone's *scope*.

Record every gap and its disposition in `status.md`'s `## Notes & decisions` (create
the section if genuinely absent, though every shipped milestone in this repo already
has one) - one line each, so the audit trail survives the run.

### R5 - write the cursor and enter the execute phase

Build `task_queue` (dependency-ordered), `research_digest`, and `decisions`; write the
cursor; set `phase: "execute"`; proceed to Step M1 in the same iteration if budget
allows, else reschedule.

This repo's milestones typically gate completion on: full regression across the
`unit|contract|integration|e2e` ctest labels, and a `security-auditor` pass (via
`/pr-review`) scoped to any Task flagged `security_sensitive` in R1. If a milestone's
closing Task (e.g. "Tests, CI, and Documentation") defines additional gates - a
coverage floor via the `coverage` CMake target, a `/link-check docs/` pass, ADR
acceptance (flipping a `Proposed` ADR to `Accepted`) - R1 collects those too.

## Iteration algorithm (execute phase)

### Step M1 - load the cursor

Warm path only reads the cursor (~400 tokens). Never re-read `plan.md`/`status.md`
wholesale in the main loop; a single necessary field is a `grep` of one row.

### Step M2 - select the active Task

If `current_task` is in flight, continue it. Otherwise, pick the first `task_queue`
entry whose status is pending and whose `depends_on` are all `complete` - plan order
within a parallel-eligible group (this loop is one conversation, so "parallel" Tasks
still execute serially; parallelism lives *inside* a subtask, at the agent level, per
implement-story Step 3). If no Task is eligible but pending Tasks remain, the
dependency graph is cyclic or blocked on a deferral - **stop** and surface it.

On first entering a Task: build `current_task` from the Task README (via a cheap
subagent, as implement-story Step 1 does); and if the Task is flagged
`security_sensitive`, spawn `security-auditor` on the Task's spec **before the first
subtask** - its threat model becomes a standing input for every coder briefing in this
Task (implement-story's per-subtask trigger still applies on top).

### Step M3 - execute ONE subtask

Run implement-story **Steps 2-6** against `current_task`, with one milestone-run
addition to the briefing: include the plan's shared-contracts anchor
(`research_digest.contracts_anchor`) plus the names of the contracts this Task
touches, so every agent reads the authoritative contract instead of re-deriving it.

Then close the subtask with implement-story Step 7's first two actions (Task README
row edit and cursor refresh) **plus the milestone addendum - a `status.md` update
after every completed subtask** (a hard rule of this loop, not an option): a targeted
edit of the Task's row in `## Current status`, e.g. Status cell
`🔶 In progress (3/6 subtasks)`. One row, one edit; never rewrite the table.

### Step M4 - Task close

When the Task's completion condition holds (implement-story Step 7's rule: core
deliverable built and green; 1-2 *minor* subtasks may be explicitly deferred), run
that step's Task-complete actions - full suite once, `/pr-review` to LGTM, targeted
`status.md` row flip to `✅ Complete` - but **do not stop**. Additionally:

1. Append/extend the `### Task {TT.0} - {Name} (✅)` subsection under `status.md`'s
   `## Per-task detail`: a **Delivered** list and a **Tests / gate** summary, written
   from the Task cursor and agent return summaries - never by re-reading diffs.
2. If the as-built shape diverged from the Task's spec (superset, redesign, dropped
   subtask, renamed files - as happened in milestone 0001), update `## Decomposition
   tree (as built)` if that section exists, and append a reconciliation note recording
   the disposition of each affected subtask spec: *consumed* / *superseded by <what>*
   / *not applicable*. Future readers of the decomposition must be able to tell which
   spec files still describe reality.
3. Mark the Task `complete` in `task_queue`, clear `current_task`, refresh the cursor.

### Step M5 - milestone close

When every `task_queue` entry is `complete` (or carries a ratified deferral recorded
in `## Notes & decisions`):

1. Run the milestone exit gates from `research_digest.exit_gates`. If the plan defines
   a closing Task (tests/CI/documentation), its subtasks *are* the gates and have
   already run as Step M3/M4 - do not run them twice; run only whatever the digest
   lists beyond them (e.g. flipping a `Proposed` ADR in `docs/adr/` to `Accepted` once
   its gates have actually passed).
2. Run `/link-check docs/roadmap/` - the run has edited status.md, READMEs, and
   possibly authored new spec files.
3. Final `status.md` pass: a gate-status line under the `## Current status` table
   (which gates ran, verdict, date).
4. If the milestone unblocks downstream milestones per `docs/roadmap/README.md`'s
   "Execution order" section (e.g. milestone 0006 unblocking 0002/0004), note that in
   the closing summary so the user knows what can start next - do not edit
   `docs/roadmap/README.md` itself without the user's say, since it is the shared
   project-wide index.
5. **Delete the cursor** and **stop** (do NOT reschedule). Print a closing summary:
   Tasks delivered, gates passed, deferrals, and decisions ratified during the run.

### Step M6 - reschedule

Like implement-story, this is self-paced continuation, not idle waiting. Call
`ScheduleWakeup` with:

- `prompt`: the literal `/loop implement-milestone <milestone>` (the **same**
  argument).
- `delaySeconds`: `60`.
- `reason`: "milestone {NNNN}: advancing to subtask {NN} of Task {TT.t}
  ({done}/{total} Tasks complete)".
- `noop`: `false`.

---

## Divergence & decision protocol

The hardest real-world state: a Task's design already exists in the codebase **in a
different shape** than its spec - a superset, a refactor, a rename (milestone 0001's
snake_case rename is this repo's own precedent). Blind execution builds a duplicate;
blind acceptance silently abandons the plan. When R3 or an in-flight subtask discovers
a material departure:

1. **Pause the affected work** (finish nothing against the stale spec).
2. Present the fork with `AskUserQuestion`: follow the spec as written (rework the
   as-built code) vs. ratify the as-built shape (rework the spec's remaining promises
   onto it), with one line on the consequence of each.
3. Record the ruling in `status.md`'s `## Notes & decisions` - dated, with the
   per-subtask disposition list (consumed / superseded / n-a) - and add it to the
   cursor's `decisions` so later Tasks brief against the ratified reality. If the
   departure changes something an **Accepted** ADR in `docs/adr/` asserts, also flag
   that an ADR amendment via `/adr-write` is needed - a status.md note alone does not
   update the normative design record.
4. Re-audit downstream `task_queue` entries whose specs referenced the superseded
   design; author spec amendments via `app-architect` where the ruling changed them.

Minor deviations (a field default, a file path) stay at the implement-story level: its
`/verify-subtask` PARTIAL flow already logs them. This protocol is for *contract-level*
departures only.

---

## Token-economy invariants

All five implement-story invariants hold per subtask. At milestone level, three more
compound across the (much longer) run:

1. **Research once, digest forever.** Phase R is the only wholesale read of the plan,
   and it happens inside subagents. After R5 the main loop touches only the cursor,
   single grepped rows, and the *current* subtask spec.
2. **Write records from the state you already hold.** Per-Task detail sections (M4)
   come from the Task cursor and agent summaries; never re-read diffs or re-run gates
   to write prose.
3. **Compact at Task boundaries.** A milestone run spans dozens of iterations; the
   accumulated narration tail is the dominant compounding cost. Task close (M4) is the
   natural compact point - everything worth keeping is already in status.md and the
   cursor.

## Termination conditions

| Condition                                             | Action                                                                           |
|-----------------------------------------------------------|---------------------------------------------------------------------------------------|
| All Tasks `✅` + exit gates pass (M5)                  | Final status.md pass, delete cursor, do NOT reschedule                           |
| Milestone already COMPLETE at Phase R                  | Spot-verify, report standing, do NOT reschedule                                  |
| Argument matches zero or >1 milestone / no plan.md     | Stop, ask the user                                                               |
| Dependency cycle, or pending Tasks all blocked          | Stop, surface the graph                                                          |
| Divergence fork the user declines to resolve            | Stop; record the open fork in Notes & decisions                                  |
| Any implement-story stop condition fires mid-Task      | Stop the whole loop, surface it - never skip to the next Task over a failed gate |
| Exit gate fails at M5                                   | Stop, surface the failing gate; do not flip status.md to complete                |

An implement-story-level failure (verification red after retries, `/verify-subtask`
FAIL, CRITICAL security finding, `/pr-review` unresolved) stops the **milestone**
loop, not just the Task: a milestone must never advance past a Task that could not
pass its own gates.

---

## Loop ↔ loop ↔ skill relationship

Three levels, same vocabulary: this loop *sequences Tasks*;
[implement-story.md](implement-story.md) *builds one Task* (and remains independently
invocable for single-Task work - this loop reuses its algorithm rather than wrapping
its invocation); the skills - `/verify-subtask`, `/secret-scan`, `/link-check`,
`/pr-review` - are the per-checkpoint gates both loops call. Implementation is
delegated to the dev-fleet agents in `CLAUDE.md`'s roster; `app-architect` additionally
serves this loop in Phase R (gap-spec authoring) and the divergence protocol (spec
amendments).
