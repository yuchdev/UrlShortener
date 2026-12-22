# Clang and IDE code tools

This guide covers the repository's manual `clang-format` and `clang-tidy` commands, plus the
corresponding JetBrains CLion inspection and quick-fix workflows. Start with the project's
[`clang_tooling.md`](clang_tooling.md) for the exact configured checks and
[`cpp_coding_standard.md`](cpp_coding_standard.md) for the rules. A clean run of one tool is not proof
that the whole standard is satisfied: formatters, clang-tidy, compiler diagnostics, and CLion inspections
have different coverage.

## Choose the tool

| Need | Use | Important limit |
|---|---|---|
| Deterministic layout | LLVM 17 `clang-format` with `.clang-format` | Changes whitespace/layout, not C++ syntax or semantics. |
| Clang-Tidy diagnostics/fixes for a translation unit | `tools/clang_tidy.py` and the real compilation database | The project plugin must be built for the same LLVM version; header fixes may extend beyond the named source file. |
| A selected project/directory of translation units | LLVM's `run-clang-tidy.py` | Always provide a narrow file pattern; otherwise it may process every compilation-database entry. |
| CLion-native inspections and refactorings | CLion's inspection UI and offered quick-fixes | Batch fixes exist only for findings with an offered fix; there is no documented CLI command that applies arbitrary CLion quick-fixes. |
| Clang-Tidy inside CLion | Configure the external tool as `tools/clang_tidy.py` | The script must be executable for CLion to launch it directly; the current tracked mode may not permit this. |

Commands below use a POSIX shell (`bash`, including Git Bash or WSL). Adapt executable names and paths
to the LLVM 17 installation on the machine. On MacPorts, for example, the tools are commonly suffixed
`-mp-17`; on other systems they may be `clang-format-17`, `clang-tidy-17`, or unsuffixed. Do not mix
LLVM versions for `clang-tidy`, its plugin, and `clang-apply-replacements`.

## 0. One-time setup: compilation database and plugin

Clang-Tidy needs the project's actual compiler flags from `compile_commands.json`; it cannot reliably
infer them. The repository's `cmake-build-debug` and `cmake-build-release` databases may contain only
fetched dependencies. Check that the selected database includes project translation units before using
it. A separate tree avoids disturbing an existing build configuration:

```bash
cmake -S . -B cmake-build-tidy -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
python3 -c "import json; p='cmake-build-tidy/compile_commands.json'; d=json.load(open(p, encoding='utf-8')); n=sum('/src/' in x['file'].replace(chr(92), '/') for x in d); print(f'{n} project source entries'); raise SystemExit(n == 0)"
```

Install Ninja if needed. Configuring is enough for the database; a build is not required just to create
it. Use a build tree that was configured for the current source checkout and compiler. If a selected
translation unit is missing, reconfigure or choose the correct database rather than guessing flags.

The project-specific `urlshortener-*` checks require the plugin in `cmake-build-tidy-plugin/`; without
it, ordinary Clang checks can still run but the project checks are silently absent apart from the
wrapper's warning. See [the plugin build instructions](clang_tooling.md#project-clang-tidy-plugin).
Build it against the exact LLVM version used by the `clang-tidy` executable. Then verify the loaded
check instead of inferring plugin coverage from a successful exit:

```bash
python3 tools/clang_tidy.py -list-checks
```

Confirm `urlshortener-prefer-using-namespace` and the other expected project check names are present.
The wrapper chooses a binary from `PATH` by default; `URL_SHORTENER_CLANG_TIDY` selects another
`clang-tidy`, `URL_SHORTENER_TIDY_PLUGIN` selects the plugin, and
`URL_SHORTENER_CLANG_APPLY_REPLACEMENTS` selects the fix-application tool. Keep all three on the same
LLVM build. See [`tools/clang_tidy.py`](../../tools/clang_tidy.py) for exact defaults.

## 1. A single file

Run the formatter in check mode before changing a file. Then format only the intended scope and run
Clang-Tidy using the compilation database:

```bash
clang-format-mp-17 --dry-run --Werror src/admin/http/admin_auth_endpoints.cpp
clang-format-mp-17 -i src/admin/http/admin_auth_endpoints.cpp
python3 tools/clang_tidy.py -p cmake-build-tidy src/admin/http/admin_auth_endpoints.cpp
```

Use the matching LLVM 17 formatter name on the current system. `python3 tools/clang_tidy.py` works
even when the script is not marked executable. The wrapper passes ordinary arguments through to
`clang-tidy` and loads the project plugin when it is available.

Without a header filter, Clang-Tidy reports and fixes only the main file. A filter such as
`--header-filter='.*/include/url_shortener/.*'` includes **all matching project headers** reached from
that translation unit, not just its paired header. Narrow with an anchored expression when appropriate,
for example `--header-filter='.*/admin_auth_endpoints\.hpp$'`. Inspect every affected path before applying
any fix; a single-file command does not guarantee a single-file change when headers are enabled.

## 2. A directory

Use LLVM's `run-clang-tidy.py` for several translation units. Set `RUN_CLANG_TIDY` to the installed
runner script. The wrapper is passed as the `clang-tidy` executable so it can load the project plugin:

```bash
RUN_CLANG_TIDY=/path/to/llvm-17/run-clang-tidy.py
python3 "$RUN_CLANG_TIDY" 'src/admin/' \
  -p cmake-build-tidy \
  -clang-tidy-binary "$PWD/tools/clang_tidy.py" \
  -clang-apply-replacements-binary clang-apply-replacements-mp-17 \
  -fix -format -style=file -j8
```

The exact runner name/location varies by LLVM distribution. Use the runner shipped with LLVM 17 and
provide the `-clang-tidy-binary` and `-clang-apply-replacements-binary` paths from the same toolchain.
`tools/clang_tidy.py` must be executable when a runner or IDE launches it directly; the Python
interpreter invocation above is for direct CLI use only. If the repository checkout tracks the script
without its executable bit, make any permission change deliberately and review it as a separate diff.

The first positional pattern is a regular expression matched against source paths in the database;
use `'src/admin/|src/http/'` for multiple directories. **Never omit the pattern for a project fix run**:
otherwise all database entries, potentially including `_deps/`, may be processed. Header checks still
need a `-header-filter`, and matching headers included by any selected translation unit can be changed.
The runner collects fixes for the selected run before applying them, avoiding repeated application of
the same included-header fix, but it does not guarantee that each target is within your intended scope.

## 3. Only some checks

For `tools/clang_tidy.py`, the spelling is `--checks=` and `--header-filter=`. For
`run-clang-tidy.py`, use `-checks=` and `-header-filter=`. For example, isolate the C++17 nested
namespace rewrite:

```bash
python3 tools/clang_tidy.py -p cmake-build-tidy \
  --checks='-*,modernize-concat-nested-namespaces' \
  src/admin/commands/admin_command_registration.cpp
```

The supplied check list is appended to the `Checks` setting in `.clang-tidy`, rather than replacing it:

- `-checks='-*,check-a,check-b'` disables the configured set, then enables only the named checks.
- `-checks='-misc-include-cleaner'` keeps the configured selection and disables that one check.
- Naming a check disabled in `.clang-tidy` turns it back on.

Check the output for the expected check and plugin before treating a scoped run as complete. Avoid a
wide `--fix` with all checks enabled: for example, `misc-include-cleaner` can produce extensive include
churn. Identifier-naming fixes can require all declarations and uses across the project; use a
project-wide refactoring or CLion's rename refactoring rather than a partial translation-unit pass.

## Safest workflow: review before applying

For an individual translation unit, export fixes without `--fix`, inspect the replacements and affected
paths, then apply only the approved export directory:

```bash
fix_dir=$(mktemp -d cmake-build-tidy/fixes.XXXXXX)
python3 tools/clang_tidy.py -p cmake-build-tidy \
  --checks='-*,modernize-concat-nested-namespaces' \
  --export-fixes="$fix_dir/fixes.yaml" \
  src/admin/commands/admin_command_registration.cpp
# Inspect the YAML: review actual Replacements, paths, overlaps, and scope before continuing.
clang-apply-replacements-mp-17 --format --style=file "$fix_dir"
clang-format-mp-17 -i src/admin/commands/admin_command_registration.cpp
python3 tools/clang_tidy.py -p cmake-build-tidy \
  --checks='-*,modernize-concat-nested-namespaces' \
  src/admin/commands/admin_command_registration.cpp
```

For a directory export, use the same narrow source pattern with `run-clang-tidy.py` and
`-export-fixes "$fix_dir/fixes.yaml"` instead of `-fix`. Inspect all replacement targets before running
`clang-apply-replacements-mp-17 --format --style=file "$fix_dir"`. In both cases, keep each export in a
fresh directory: `clang-apply-replacements` consumes change files in that directory, and stale YAML can
refer to paths or source contents that have since changed. `FilePath` entries under YAML `Notes` are
references, not edits; inspect the actual `Replacements` entries.

The Python wrapper's `--fix` is different from `--export-fixes`: it performs its own multi-pass loop,
applying replacements between diagnostics passes (up to `--passes=N`, default 5). This can resolve
overlaps and enable later fixes, but it applies changes immediately and does not provide a review gate.
Do not combine `--fix` with `--export-fixes` in this wrapper. The loop's error safeguard compares
compiler-error counts between adjacent passes and restores the preceding pass if the count increases;
it is a best-effort rollback, not a proof of successful compilation or preserved behavior. A final build
and relevant tests are still required for syntax/refactoring changes. `--fix-errors` explicitly allows
application despite initial compiler errors and should not be used for routine cleanup.

## What to watch for

- **Headers:** a selected `.cpp` file may include many headers. A header filter is not limited to its
  paired header; review every file that appears in the replacements.
- **Overlapping fixes:** different checks can target the same syntax. For example, concatenating nested
  namespaces and changing namespace comments may leave an obsolete comment. Apply reviewed fixes,
  format, and re-run the relevant diagnostics.
- **Fixes without an automatic solution:** checks such as `urlshortener-using-namespace-paired-header`
  and `-Wmissing-prototypes` may only diagnose. The project plugin's
  `urlshortener-prefer-using-namespace` fix-it is offered only for cases documented as meaning-preserving
  in [the plugin reference](clang_tooling.md#project-clang-tidy-plugin).
- **Names used across files:** renaming a declaration in one translation unit can leave other uses
  unchanged. Use a complete project scope or an IDE rename refactoring.
- **Behavior and build:** a clang-tidy fix is not guaranteed to preserve behavior in edge cases. Review
  the diff, build affected targets, and run relevant tests after changes to declarations or syntax.

## CLion: inspections and native quick-fixes

`clang-format` uses the repository's `.clang-format` when invoked with `--style=file`. In CLion, configure
the C/C++ code style and formatter integration to follow the repository configuration, then inspect only
the requested scope.

To run a native IDE inspection, use **Code → Inspect Code** with a selected scope/profile, or **Run
Inspection by Name** for a specific rule. Review findings in the Problems/Inspection results, select the
intended findings, and use an offered quick-fix or **Fix partially** where the installed CLion version
supports it. Re-run the inspection and review the complete diff; a diagnostic without a quick-fix is not
automatically refactorable. JetBrains documents [running inspections](https://www.jetbrains.com/help/clion/running-inspections.html)
and [resolving problems](https://www.jetbrains.com/help/clion/resolving-problems.html), but availability
of batch application is specific to the inspection and version.

For Clang-Tidy diagnostics in CLion, configure **Settings → Languages & Frameworks → C/C++ → Clang-Tidy
→ Use external Clang-Tidy** to the repository's `tools/clang_tidy.py`, as described in
[clang_tooling.md](clang_tooling.md#project-clang-tidy-plugin). CLion's bundled Clang-Tidy may be a
different LLVM version and cannot load a plugin built for another version. CLion launches the configured
tool directly: the script needs its executable bit and a usable shebang, and the IDE process must inherit
the plugin/tool environment. The current file mode may be non-executable; do not silently change it just
to make IDE configuration work. In that case, direct CLI use with `python3` remains available, while
direct IDE integration requires an intentional executable-launcher/permission decision.

The command-line inspector (`inspect.sh`) creates inspection reports; JetBrains does not document it as
a general command-line executor for applying native IDE quick-fixes. Use the GUI for CLion-native batch
quick-fixes, and use `run-clang-tidy.py` for Clang-Tidy fixes when that is the diagnostic source.

For C++17 nested namespaces, set the desired declaration style in **Settings → Editor → Code Style →
C/C++ → Syntax Style → Nested namespaces**, then use the installed version's relevant inspection (often
named **Enforce nested namespaces style** under **Use preferred declaration style**). The Inspectopedia
entry and ID can vary by IDE/version; confirm the name and offered fix locally. CLion's specific
nested-namespace batch fix is not verified across versions. This IDE inspection is distinct from
`modernize-concat-nested-namespaces`, which has a Clang-Tidy fix-it and can be exported/reviewed using
the command above. Concatenating namespace syntax also does not satisfy the separate project rule
preferring `using namespace` in some implementation files.

References: [CLion C/C++ code style](https://www.jetbrains.com/help/clion/settings-code-style-c-cpp.html),
[Clang-Tidy integration](https://www.jetbrains.com/help/clion/clang-tidy-checks-support.html),
[command-line inspector](https://www.jetbrains.com/help/clion/command-line-code-inspector.html), and the
[C++ nested-namespace inspection entry](https://www.jetbrains.com/help/inspectopedia/C-c++-Enforce-Nested-Namespaces-Style-Cppenforcenestednamespacesstyle.html).

## MCP limitations

CLion's built-in [MCP server](https://www.jetbrains.com/help/clion/mcp-server.html) can report file
problems and lint files, but its documented tools do not expose an operation for invoking and applying
existing native quick-fixes project-wide. Editing a file through MCP is not equivalent to applying the
IDE's inspection fix. The built-in server is bundled from CLion 2025.2 onward and must be enabled in the
IDE; available tools depend on the installed version.

The third-party [MCP Server AI Companion](https://github.com/maximeh/mcp-intellij-all) documents
`run_inspections`, `get_quick_fixes`, and `apply_quick_fix`, so it is a candidate for iterating over
individual findings and invoking a returned fix. This is not a documented one-call project-wide fix, and
support for the specific C++ nested-namespace/Clang-Tidy fixes is unverified. Check the installed plugin's
tool schemas and test on a disposable fixture first. Save editor buffers before applying fixes: the plugin
may reload files from disk and lose unsaved editor changes. Do not send sensitive project content to an
MCP server unless its access and data handling are acceptable.

## A repeatable project-wide warning workflow

1. Identify the diagnostic source: `clang-format`, Clang-Tidy, a compiler warning, or a CLion-native
   inspection. These tools do not share one universal fix engine.
2. Select the exact check/inspection and a source-file scope. Verify the compilation database and,
   for Clang-Tidy, the LLVM-matched project plugin.
3. Use a deterministic Clang fix-it when available: export replacements, review paths and overlaps,
   apply only approved changes, then format. Use a CLion quick-fix only if the IDE offers it for the
   selected findings; verify locally that it supports batch application.
4. Re-run the same diagnostic, inspect the full diff, build affected targets, and run relevant tests.
   Record any warnings that remain manual-only or could not be checked.

For the nested namespace example specifically, `modernize-concat-nested-namespaces` is the
deterministic C++17 syntax rewrite. CLion's similar inspection may offer an IDE refactoring, but its
batch behavior is version-specific and not established by the existence of the warning itself.
