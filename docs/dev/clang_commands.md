# Clang-tidy manual tools

Use `tools/clang_tidy.py` with `--fix` for one file, or LLVM's `run-clang-tidy` script for a directory.
First, though, you need a compile database that covers the project's own files: the existing ones
don't. Every check and option is explained in [clang_tooling.md](clang_tooling.md).

Before any `--fix`/`-fix` run, commit or stash your work so `git diff` shows exactly what the fixes
changed. Do not use `--fix-errors`: it applies fixes even when the file does not compile.

## 0. One-time setup: a compile database

The `compile_commands.json` in `cmake-build-debug` and `cmake-build-release` lists only 76 dependency
files under `_deps/`, because `CMAKE_EXPORT_COMPILE_COMMANDS` is unset there (a fetched dependency
writes the file for its own targets). Pointed at either directory, `clang-tidy` has no compile flags
for your files, and a directory run silently checks nothing.

Rather than reconfiguring a build tree you already use, create a separate one just for clang-tidy:

```bash
cmake -S . -B cmake-build-tidy -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
grep -c '"file".*/src/' cmake-build-tidy/compile_commands.json   # project files: must not be 0
```

Configuring is enough; you don't need to build it. You also need the plugin built in
`cmake-build-tidy-plugin/` (see [clang_tooling.md](clang_tooling.md#project-clang-tidy-plugin)), or the
`urlshortener-*` checks won't run.

## 1. A single file

```bash
python3 tools/clang_tidy.py -p cmake-build-tidy --fix --format-style=file src/admin/http/admin_auth_endpoints.cpp
```

- `--fix` applies every fix clang-tidy suggests for the enabled checks. `tools/clang_tidy.py` does it in
  passes: export the fixes, apply them with `clang-apply-replacements`, run again, until no fix is left
  (at most `--passes=N`, default 5). One pass is not enough when fixes overlap: clang-tidy then drops one
  of them, and a fix can enable another (`modernize-concat-nested-namespaces` first merges the head, then
  `urlshortener-prefer-using-namespace` can rewrite the block).
- It prints progress every 15 seconds and a summary per pass; the last pass lists the warnings that have
  no automatic fix.
- If a pass leaves the file with new compiler errors, the script restores the files of that pass and
  exits with 1.
- `--format-style=file` runs clang-format, using `.clang-format`, on the code around each fix.
- `--export-fixes` cannot be combined with `--fix` here; for a review-first run, see the last section.
- Without a header filter, `clang-tidy` skips all warnings and fixes in headers. Adding
  `--header-filter='.*/include/url_shortener/.*'` covers **every project header the file includes**,
  not only its paired header. For `admin_auth_endpoints.cpp` that means 16 headers. To limit the run to
  the paired header, name it: `--header-filter='.*/admin_auth_endpoints\.hpp$'`.
- Expect about a minute per file: the project headers pull in a lot of Boost.

## 2. A directory

Put the file pattern first. If a line continuation breaks, the command then fails instead of running
over every file in the database.

```bash
run-clang-tidy-mp-17 'src/admin/' \
  -p cmake-build-tidy \
  -clang-tidy-binary "$PWD/tools/clang_tidy.py" \
  -clang-apply-replacements-binary clang-apply-replacements-mp-17 \
  -fix -format -style=file -j8
```

- The pattern is a regular expression matched against the file paths in `compile_commands.json`. Use
  `'src/admin/|src/http/'` for several directories. **Without a pattern, `run-clang-tidy` processes
  every file in the database**, including third-party code under `_deps/`.
- Headers are skipped here as well unless you add `-header-filter='.*/include/url_shortener/.*'`. With
  it, `run-clang-tidy` collects the fixes from all files and applies them together, so a header included
  by several files gets each fix once. That is safer than running `--fix` on each file in turn.

## 3. Only some checks

```bash
run-clang-tidy-mp-17 'src/admin/' \
  -p cmake-build-tidy \
  -clang-tidy-binary "$PWD/tools/clang_tidy.py" \
  -clang-apply-replacements-binary clang-apply-replacements-mp-17 \
  -fix -format -style=file -j8 \
  -checks='-*,modernize-concat-nested-namespaces,llvm-namespace-comment'
```

The `-checks` value is **appended** to the `Checks` list in `.clang-tidy`; it does not replace it:

- `-checks='-*,a,b'` first disables everything, then enables only `a` and `b`.
- `-checks='-misc-include-cleaner'` keeps the project selection and drops one check.
- Naming a check that `.clang-tidy` disables (e.g. `-checks='google-build-using-namespace'`) turns it
  back **on**.

Spelling: `tools/clang_tidy.py` (step 1) takes `--checks=` and `--header-filter=`; `run-clang-tidy`
takes `-checks=` and `-header-filter=`.

## What to watch for

- **`misc-include-cleaner` dominates `--fix`.** On `admin_auth_endpoints.cpp` it gives 52 of the 54
  warnings, so a plain `--fix` mostly adds and removes `#include` lines. Add `-misc-include-cleaner` to
  the checks unless that is what you want.
- **Overlapping fixes.** When two checks fix the same code, the result can be wrong. Example:
  `modernize-concat-nested-namespaces` together with `llvm-namespace-comment` leaves a stray
  `// namespace demo` comment after the merged namespace. Run once, review `git diff`, then run again.
- **Fixes without an automatic solution.** `urlshortener-using-namespace-paired-header`,
  `-Wmissing-prototypes` and several others only warn; fix those by hand.
  `urlshortener-prefer-using-namespace` fixes a block only when the rewrite is certainly safe (see
  [clang_tooling.md](clang_tooling.md#project-clang-tidy-plugin)); otherwise it only warns.
- **Renames across files.** `readability-identifier-naming` renames only in the files the run covers.
  A renamed header declaration leaves other `.cpp` files using the old name, and the build breaks.
  Either cover all users in one `run-clang-tidy` run, or exclude the check
  (`-checks='-readability-identifier-naming'`) and rename with CLion's refactoring.
- **Afterwards**, build and run the tests: some fixes (`modernize-loop-convert`, `performance-*`) can
  change behaviour in edge cases.

## Safest workflow: review before applying

Export the fixes instead of applying them, check every `FilePath` in the YAML, then apply:

```bash
fix_dir=$(mktemp -d cmake-build-tidy/fixes.XXXXXX)
run-clang-tidy-mp-17 'src/admin/' \
  -p cmake-build-tidy \
  -clang-tidy-binary "$PWD/tools/clang_tidy.py" \
  -export-fixes "$fix_dir/fixes.yaml"
grep 'FilePath' "$fix_dir/fixes.yaml" | sort -u      # every target must be in scope
clang-apply-replacements-mp-17 --format --style=file "$fix_dir"
```

`FilePath` entries under `Notes` are references, not edits. The `/cpp-coding-style <path>` command and
the `cpp-code-styler` agent follow this workflow.
