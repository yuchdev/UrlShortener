---
name: cpp-coding-style
description: User-invoked as /cpp-coding-style [files or directories]. Applies the repository's C++ coding standard using the pinned Clang configuration, reviewed clang-tidy fixes, and scoped CLion inspections.
allowed-tools: Read, Grep, Glob, Edit, Write, Bash
invocation: /cpp-coding-style [files or directories]
---

# C++ Coding Style

Use this skill for a bounded style cleanup or a scoped pass over C++ files. Start
with the repository's `.clang-format` and `.clang-tidy` as the deterministic
baseline, then apply the full
[`docs/dev/cpp_coding_standard.md`](../../../docs/dev/cpp_coding_standard.md).
See [`docs/dev/clang_tooling.md`](../../../docs/dev/clang_tooling.md) for what the
configured checks enforce and what still needs review. Do not invent a competing
style or silently edit those source-of-truth files.

## Scope and safety

1. Establish the exact requested files or directories. Do not turn a file-level
   request into a repository-wide sweep unless the user explicitly asks for one.
2. Check `git status` and the target files' existing diff before editing. Preserve
   unrelated and pre-existing changes; do not reformat or apply fixes to a dirty
   file unless it is explicitly in scope and its existing edits can be preserved.
3. Exclude generated, vendored, build, and external dependency files. Avoid `.h`,
   `.hpp`, and public interfaces unless they are explicitly in scope; tidy fixes
   discovered from a translation unit can still target an included header.
4. Keep this a behavior-preserving style change. Do not change API, ownership,
   control flow, names with external use, or architecture merely to silence a
   warning. Stop and ask for approval if a fix requires a semantic/design change.
5. Never edit `.clang-format` or `.clang-tidy` as part of a cleanup. If a standard
   rule is not covered, record the gap and propose a separate, reviewable tooling
   change instead of quietly changing enforcement.

## Establish the deterministic baseline

Use LLVM/Clang 17, matching the documented project baseline. On MacPorts the
formatter is `clang-format-mp-17`; on other systems use that installation's
LLVM-17 `clang-format` binary. Use the same LLVM 17 version for clang-tidy and
`clang-apply-replacements`.

Before edits, record tool versions, the selected files, the compilation database
directory, and the current targeted diff. A configured build directory such as
`cmake-build-debug` must contain `compile_commands.json`; use the build directory
that actually contains the database for the affected configuration.

Format only the selected files, then use the project Python wrapper and
compilation database for diagnostics:

```bash
clang-format-mp-17 --dry-run --Werror path/to/file.cpp
clang-format-mp-17 -i path/to/file.cpp
python3 tools/clang_tidy.py -p cmake-build-debug path/to/file.cpp
```

The wrapper loads the project clang-tidy plugin when it is present. Verify that
the project check is enabled with `python3 tools/clang_tidy.py -list-checks` and confirm
`urlshortener-prefer-using-namespace` appears. If the wrapper warns that the
plugin is missing, or that check is absent, do not report the run as complete:
the project-specific coverage is missing. Do not silently substitute a bundled
or mismatched clang-tidy. The plugin and clang-tidy must be built against the same
LLVM version; the build instructions are in `docs/dev/clang_tooling.md`.
Use `python3` for direct CLI calls on POSIX, Git Bash, or WSL. CLion and
`run-clang-tidy.py` launch the configured executable directly, so the script
must have an executable bit and usable shebang; do not assume `python3` CLI
syntax is interchangeable with IDE configuration. See
[`docs/dev/clang_commands.md`](../../../docs/dev/clang_commands.md) for details.

If the compilation database is absent, stale, or does not include a selected
translation unit, stop and identify that limitation rather than guessing compiler
flags. For a header, run clang-tidy on the relevant including translation units
and inspect every exported replacement path.

## Apply fixes deliberately

1. Run diagnostics before applying fixes. Review each finding in the context of
   the standard and surrounding code; a diagnostic is not permission to change
   behavior.
2. Prefer exported replacements over a broad `--fix` run. Write each YAML file
   into a fresh, isolated directory under the selected build directory; inspect
   every `FilePath`, replacement, and overlap before applying it. Exports contain
   source paths, so do not move or rename files after exporting. Reject fixes that
   touch files outside the approved scope or conflict with existing edits.
3. Apply only the reviewed export directory with the matching LLVM 17
   `clang-apply-replacements` binary. Then run clang-format explicitly on the
   changed files: applying clang-tidy replacements does not guarantee every
   configured formatting detail (including namespace closing comments).
4. Re-run clang-format in check mode and clang-tidy on the affected translation
   units. Review the complete diff, including headers and comments, before
   accepting it. Never use `--fix` over the repository or a broad check selection
   to churn unrelated files.

Example for a selected translation unit (run in one shell session; create a new,
empty fixes directory for each pass):

```bash
fix_dir=$(mktemp -d cmake-build-debug/cpp-style-fixes.XXXXXX)
python3 tools/clang_tidy.py -p cmake-build-debug \
  -export-fixes="$fix_dir/file.yaml" \
  path/to/file.cpp
# Inspect the YAML and verify every FilePath is in the approved scope first.
clang-apply-replacements-mp-17 --format --style=file \
  "$fix_dir"
clang-format-mp-17 -i path/to/file.cpp
clang-format-mp-17 --dry-run --Werror path/to/file.cpp
python3 tools/clang_tidy.py -p cmake-build-debug path/to/file.cpp
# Remove only this run's exported file and directory after review.
rm -f "$fix_dir/file.yaml" && rmdir "$fix_dir"
```

Use the platform's LLVM-17 executable names where the MacPorts suffix differs.
Keep the export directory isolated: `clang-apply-replacements` searches the
directory for change files, and stale exports can point at sources that have
moved or since changed.

## Deterministic namespace rewrite

For a diagnostic such as “Use C++17 nested namespace definition,” use
`modernize-concat-nested-namespaces`. It transforms nested declarations such as
`namespace url_shortener { namespace admin { ... } }` into
`namespace url_shortener::admin { ... }`. This is a C++17 syntax rewrite; it is
not a `clang-format` operation. The project's wildcard clang-tidy selection
includes the check under LLVM 17, but verify the check is available in the actual
toolchain before relying on it.

To isolate the check for diagnosis, use the affected translation unit and its
real compilation database:

```bash
python3 tools/clang_tidy.py -p cmake-build-debug \
  --checks=-*,modernize-concat-nested-namespaces path/to/file.cpp
```

Use the reviewed-export workflow above to apply its fix, then format and re-run
the checks. Do not mechanically replace every named namespace block with a
`using` directive: the coding standard's separate preference for `using` in
implementation files is reported by the project plugin, and the developer must
decide whether each change preserves lookup and linkage behavior. Inline
namespaces and namespace specializations also need their intended semantics
preserved.

## CLion inspections

Use the repository's configured `.clang-format` and inspect the requested file
scope with CLion's C++ inspections/static analyzer. Review the inspection name,
severity, and proposed quick-fix before applying it. A batch quick-fix is suitable
only when the inspection provides a deterministic, semantics-preserving fix and
all affected files are in scope. Re-run the inspections and review the diff.

For clang-tidy diagnostics inside CLion, configure **Use external Clang-Tidy** to
`tools/clang_tidy.py` as described in `docs/dev/clang_commands.md`. CLion launches
the script directly, so it requires an executable script/launcher; direct CLI
calls can use `python3` regardless of the executable bit. CLion's bundled
clang-tidy cannot load the project plugin. Do not claim plugin coverage when the
external wrapper/check is not active. CLion versions and inspections vary, so
record the version and do not assume every warning has a batch fix.

## Rule coverage and gaps

Use `docs/dev/clang_tooling.md` as the current rule-to-tool inventory:

| Rule kind | Preferred enforcement/fix path |
|---|---|
| Whitespace, braces, include grouping, line width, namespace indentation | `.clang-format`; deterministic formatting of explicitly selected files |
| Naming patterns and static-analysis diagnostics | The enabled checks and options in `.clang-tidy`; apply only available, reviewed fixes |
| C++17 nested namespace syntax | `modernize-concat-nested-namespaces` clang-tidy check, followed by clang-format |
| IDE-only diagnostics | Scoped CLion inspection and an explicitly reviewed quick-fix, when available |
| Semantic, design, or rules listed as unenforced in the tooling guide | Manual review; do not invent a text replacement or claim automatic coverage |

Examples that remain judgment-based include verbs in function names, `is_` / `has_`
boolean prefixes, file names, `using` declarations inside a namespace in a
header, prohibited `iostream` includes, TODO format, and semantic ownership/API
rules. When a rule is repeatedly mechanical and has a correct AST-aware check or
fix, propose formalizing it in a separate change: update the check/configuration,
`docs/dev/clang_tooling.md`, and tests/documentation that validate the mapping
together. Do not treat regexes or a warning without a fix as a safe refactor.

## Verification and report

- Re-run clang-format check mode and the configured clang-tidy diagnostics on
  every affected translation unit; confirm plugin coverage.
- For syntax, declarations, includes, or other compile-affecting changes, build
  the affected target and run its relevant tests. Pure formatting-only changes
  do not need a full test suite.
- Review the final diff for behavior/API changes and unrelated churn. Preserve all
  pre-existing user changes.
- Report the exact scope, LLVM versions, checks and plugin status, changes made,
  build/tests run, unresolved manual findings, and any unverified rule coverage.