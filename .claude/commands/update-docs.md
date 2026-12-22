---
name: update-docs
description: >
  Two modes: (A) no-arg scan - full-corpus audit that finds *.md cross-references
  pointing at missing files (the doc-registry check), auto-fixes high-confidence
  link targets, and writes a review report for everything else; (B) <path> - after
  editing a specific doc, propagates heading renames/deletions across docs/ AND
  src/tests/ docstrings and comments until doc_link_check.py exits clean.
invoke: /loop update-docs [<doc-path>]
terminates-when: >
  Scan mode: no missing *.md references remain AND no high-confidence renames are
  pending.
  Path mode: `python .claude/hooks/doc_link_check.py --check` exits 0 AND no stale
  heading references remain.
---

# update-docs

Two modes sharing one file. Dispatch on `$ARGUMENTS`:

- **No argument** → [Scan mode](#scan-mode) - full-corpus missing-file audit.
- **`<path>` argument** → [Path mode](#path-mode) - single-file heading-rename
  propagation.

> **This repo has no `scripts/doc_registry.py` or `scripts/linkify_doc_mentions.py`**
> (confirmed absent from `scripts/`; the `/doc-registry` skill already documents this
> gap and works around it with `git ls-files`/`git grep` instead of a dedicated
> script). Scan mode below follows that same workaround and keeps its own cursor,
> since there is no script to emit one. Path mode uses the real, present
> `.claude/hooks/doc_link_check.py` (the engine behind `/link-check`), which does
> exist in this repo.

---

## Scan mode

Runs when `$ARGUMENTS` is empty or equals `--scan`. Audits every `*.md` file under
`docs/` and `.claude/`, finds `.md` cross-references that point at files that do not
exist, auto-fixes the ones it can, and produces a review report for the rest.

**Supplements, does not replace** `/link-check` and `/doc-xref`. Those check outbound
anchors and inbound prose references respectively. This mode checks whether
referenced *files* exist at all - the same check `/doc-registry` performs as a
one-shot; this mode is that check wrapped in a self-paced retry loop so high-confidence
fixes land automatically and the loop stops once nothing more can be done without a
human.

### A1 - build the registry and find missing references

```bash
git ls-files '*.md' | sort > /tmp/update-docs-registry.txt
git grep -nE "\]\(([^)#]+\.md)(#[^)]*)?\)" -- '*.md'
```

Keep the registry set from the first command. For each hit from the second, resolve
the link target relative to the linking file's directory (or repo root for a
leading-`/` path, per this repo's linking convention in
`docs/roadmap/README.md`). Any resolved target not in the registry is **missing**.

For each missing reference, rank rename candidates by basename match against the
registry (same rule as `/doc-registry`):

- **high** - exactly one registry file shares the basename.
- **medium** - multiple basename matches.
- **review** (no candidates, or best match is medium-confidence and ambiguous).

### A2 - check for convergence against the cursor

Read `.claude/state/update-docs-scan.json` if present:

```json
{
  "missing": [
    {"source": "docs/foo.md", "line": 42, "target": "relative/path/in/link.md",
     "resolved": "docs/resolved/path.md", "top_candidate": "docs/actual/path.md",
     "confidence": "high|medium|review"}
  ]
}
```

If A1 found zero missing references: print
`"update-docs scan: clean - all .md references resolve."`, delete the cursor if it
exists, and **stop**.

If the newly computed `missing` list is identical to the cursor's (same
`source::resolved` pairs, no change from the previous iteration): write the review
report (Step A5) and **stop** - no further automatic progress is possible.

Otherwise, overwrite the cursor with the freshly computed list and continue.

### A3 - classify the missing references

Split `missing` into two buckets:

| Bucket     | Criterion                                             | Action                     |
|------------|--------------------------------------------------------|----------------------------|
| `auto_fix` | `confidence == "high"`                                 | delegate to `docs-updater` |
| `review`   | no candidates, or confidence is `"medium"`/`"review"`  | write report, user decides |

### A4 - auto-fix high-confidence targets

For each item in `auto_fix`, delegate to the **`docs-updater` agent** in a single call
(batch all items together), passing:

- The list of `(source_file, line, old_target, new_target)` corrections.
  - `old_target` = the raw link target as written in the source file (the `target`
    field - NOT the resolved path).
  - `new_target` = the correct repo-root-relative path from `top_candidate`,
    rewritten as the shortest correct relative path from the source file's
    directory (or an absolute `/`-prefixed path per this repo's linking convention
    when that is clearer).
- Instruction: **"Update only the link target. Do not change link text, surrounding
  prose, or any other part of the file."**

Do **not** rename files with `git mv`. The correct file already exists at
`top_candidate`; the link in the source was simply pointing at the wrong path.
Updating the link is sufficient.

After `docs-updater` returns, record the files it touched.

### A5 - write review report

Write `.claude/state/update-docs-report.md` for all items in `review`:

```markdown
# Documentation Link Review - <ISO date>

Generated by `/loop update-docs`. The following broken .md references could not be
auto-fixed. For each entry: decide whether to (a) update the link to point at an
existing file, (b) create the missing file, or (c) remove the link.

## Items requiring human decision

| # | Source | Line | Missing target | Top candidate | Confidence |
|---|--------|------|-----------------|-----------------|------------|
...rows from the review bucket...

## How to resolve

- To update a link: edit the source file and run `/link-check <source>`.
- To create a missing file: create it, then run `/loop update-docs` again to verify
  the reference resolves.
- To remove a link: delete it and run `/link-check <source>`.

After all items are resolved, re-run `/loop update-docs` to confirm clean.
```

Print the full contents of the report to the conversation so the user sees it
immediately without reading the file.

### A6 - re-verify

If Step A4 made any changes, re-run Step A1's scan to confirm fixes landed.

- If the recomputed `missing` count is zero: print a one-line summary (N references
  fixed, files touched), delete the cursor, and **stop**.
- If remaining items are all in the `review` bucket (no new `high`-confidence items
  emerged): write/update the cursor, print the summary plus a note that the review
  report is at `.claude/state/update-docs-report.md`, and **stop**.

### A7 - reschedule

Only reschedule if Step A6 reveals *new* `high`-confidence items that were not in the
cursor before A4's fixes (unusual - it would mean a fix introduced a new broken link).
In that case call `ScheduleWakeup` with:

- `prompt`: `/loop update-docs`
- `delaySeconds`: `60`
- `reason`: "update-docs scan: N new high-confidence renames appeared after fixes"
- `noop`: `false`

---

## Path mode

Runs when `$ARGUMENTS` is a file path. Propagates heading renames and deletions from
a single edited file across the whole repo - **this repo's `.claude/hooks/
doc_link_check.py`** already runs the cheap, scoped version of this check on every
Markdown `Write`/`Edit` (see its own docstring); this mode is the heavier, full-corpus
pass for when a heading actually moved or was deleted, not just edited in place.

**Supplements, does not replace** `/doc-xref` and `/link-check`. Those skills are
atomic discovery/validation steps; this mode calls them at the right checkpoints and
routes their findings to the right agent.

### Step 1 - resolve the target file

Read the argument supplied to the loop invocation (`$ARGUMENTS`).

- If a path was provided: resolve it relative to the repo root. Confirm the file
  exists. Record it as `TARGET`.
- If no path was provided: run `git diff --name-only HEAD` and filter to `*.md`
  files. If exactly one changed file: use it. If multiple: print the list and ask the
  user which one to process, then **stop** - it cannot proceed without a single
  unambiguous target.

### Step 2 - detect what changed in TARGET

Run `git diff HEAD -- <TARGET>` to obtain the unified diff.

From the diff, extract two lists:

**Removed headings** - lines starting with `-#` (any level). For each:
- Record the raw heading text (e.g. `Data Adapter Layer`).
- Compute the old GitHub-style anchor: lowercase, spaces→`-`, strip punctuation
  except `-`. Example: `Data Adapter Layer` → `#data-adapter-layer`.

**Added headings** - lines starting with `+#`. If a removed heading has a
corresponding added heading that is clearly a rename (same level, similar words,
adjacent in diff), record the pair as `old_anchor → new_anchor`. Otherwise treat the
removal as a deletion with no replacement.

If the diff shows no heading changes (only content edits within existing sections),
skip to Step 3b - there are no anchor renames to propagate, but outbound links from
TARGET may still be broken.

### Step 3a - find stale inbound references to changed headings

For each old anchor or heading text identified in Step 2, search across the full
repo:

```bash
# Markdown links with anchor
git grep -rn "#<old-anchor>" -- "docs/" "*.md" ".claude/"

# Prose mentions of the old heading text (case-insensitive)
git grep -rin "<old heading text>" -- "docs/" "*.md" ".claude/"

# Code: docstrings and comments pointing at the section
git grep -rn "<old-anchor>\|<old heading text>" -- "src/" "tests/" "include/"
```

Collect results as `(file, line_number, match_text, ref_type)` tuples where `ref_type`
is one of: `md-link`, `prose`, `code-docstring`, `code-comment`.

Discard matches in TARGET itself (its own edits are already applied).

### Step 3b - find broken outbound links in TARGET

```bash
python .claude/hooks/doc_link_check.py --check <TARGET>
```

Collect each `missing anchor` or `missing file` finding as a separate fix item - these
arise when TARGET references another doc that was simultaneously changed.

### Step 4 - check for convergence

If Step 3a produced zero stale references AND Step 3b produced zero broken links:
print `"update-docs: clean - no stale references remain."` and **stop** (do NOT call
`ScheduleWakeup`).

If the same stale references appeared in the previous iteration unchanged (no
progress): stop and surface each remaining reference to the user as "Needs human
review - could not auto-resolve."

Otherwise continue to Step 5.

### Step 5 - delegate fixes to the right agent

Split the findings from Steps 3a and 3b into two buckets:

#### Bucket A - documentation files (.md)

Files under `docs/`, repo-root `*.md`, `.claude/**/*.md`.

Delegate to the **`docs-updater` agent** in a single call, passing:
- The full list of `(file, line, old_text, new_text)` replacements to make. For a
  rename, `new_text` is the new anchor/heading text; for a deletion with no
  replacement, `new_text` is `""` and the agent must decide whether to drop the link,
  replace it with plain prose, or repoint it to the nearest surviving section.
- The instruction: "Do not change anything beyond the stale references listed. Prefer
  updating the anchor slug over rewriting surrounding prose."
- Step 3b findings (broken outbound links from TARGET itself) go to the same agent
  call, to fix in place.

#### Bucket B - code files (src/, tests/, include/)

Classify each hit:
- **Doc comment reference** (`/** See docs/… */`, `\see`, `References:` block) or
  **inline comment** (`// See §X.Y`, `// docs/…#anchor`) → delegate to the
  **`cpp-expert` agent**.

Brief `cpp-expert` with:
- The list of files and line numbers to fix.
- The old anchor/text and its replacement.
- The instruction: "Update the reference text only. Do not change logic, signatures,
  or surrounding comments. Keep the project's clang-tidy/clang-format output clean
  after edits."

Both buckets may be delegated **in parallel** when the file sets do not overlap.

### Step 6 - verify

```bash
python .claude/hooks/doc_link_check.py --check
```

If it exits 0: the iteration is clean. Proceed to Step 7.

If it exits non-zero: treat its output as the input to the next iteration - go back
to Step 3b and Step 5 for those specific files. Do **not** re-diff TARGET (Step 2 is
skipped on subsequent passes; the heading-rename map is computed once and reused).

### Step 7 - reschedule or terminate

If Step 6 was clean AND Step 3a found no stale refs this pass:
- Print a summary: number of references fixed, files touched, agents called.
- **Stop** (do NOT call `ScheduleWakeup`).

Otherwise call `ScheduleWakeup` with:
- `prompt`: the literal text `/loop update-docs <TARGET>` (preserve the path).
- `delaySeconds`: `60`.
- `reason`: "continuing update-docs pass for <TARGET> - N stale refs remain".
- `noop`: `false`.

---

## Agent delegation quick-reference

| Finding type                                               | File location              | Agent          |
|--------------------------------------------------------------|------------------------------|-----------------|
| Broken `.md` link target (high-confidence rename)          | `docs/`, `.claude/`         | `docs-updater` |
| Broken anchor in a Markdown link                            | `docs/`, repo `*.md`, `.claude/` | `docs-updater` |
| Stale prose mention of old heading text                     | `docs/`, repo `*.md`         | `docs-updater` |
| `docs/roadmap/README.md` milestone-index row (file renamed/moved) | `docs/roadmap/README.md`   | `docs-updater` |
| Doc comment `See X §Y` or `\see` reference                 | `src/`, `tests/`, `include/` | `cpp-expert`   |
| Inline comment pointing to old anchor                      | `src/`, `tests/`, `include/` | `cpp-expert`   |
| Broken outbound link inside TARGET itself                   | TARGET                       | `docs-updater` |

Never delegate `CLAUDE.md` edits to an agent - surface those to the user; they require
deliberate human review.

---

## Skill integration

| Point in loop     | Skill / tool                               | Purpose                                              |
|---------------------|-----------------------------------------------|---------------------------------------------------------|
| Scan A1            | `git ls-files` / `git grep` (inline, no script) | Build file registry + detect missing-file refs       |
| Path 3b            | `python .claude/hooks/doc_link_check.py --check <TARGET>` | Validates TARGET's outbound links/anchors |
| Path 6             | `python .claude/hooks/doc_link_check.py --check` (whole repo) | Final gate; loop continues until exit 0 |
| Optional, before path loop | `/doc-xref <TARGET>`                  | Broader reference audit including prose mentions       |

> `/link-check` and `/doc-xref` remain the one-shot, user-invocable skills for ad-hoc
> checks. This loop calls the same underlying checks (and, in scan mode, the same
> check `/doc-registry` performs) but adds a self-paced retry loop around them so
> high-confidence fixes land automatically and the run stops cleanly once nothing
> more can be done without a human.

---

## Termination conditions

### Scan mode

| Condition                                              | Action                       |
|-------------------------------------------------------------|---------------------------------|
| A1 finds zero missing `.md` references                | Print "clean", stop            |
| All remaining items are in the `review` bucket         | Write report, stop             |
| Same `missing` list two iterations in a row             | Write report, stop             |
| New `high`-confidence items after A4's fixes            | Reschedule at 60 s              |

### Path mode

| Condition                                                        | Action                               |
|------------------------------------------------------------------------|------------------------------------------|
| Step 6 exits 0 AND Step 3a found 0 stale refs                     | Print summary, stop                  |
| Identical stale refs after two consecutive passes                 | Surface to user, stop                |
| No heading changes AND Step 3b finds 0 broken links                | Print "Nothing to update", stop immediately |
| `docs-updater` or `cpp-expert` returns an edit conflict             | Surface file:line to user, continue with rest |
