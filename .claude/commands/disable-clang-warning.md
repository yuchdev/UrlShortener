---
name: disable-clang-warning
description: Disables one clang-tidy / clang-format warning (as pasted from CLion or a clang-tidy run) in the narrowest possible way - a check option if one turns off just that case, otherwise the whole check - and records the change in .clang-tidy / .clang-format and docs/dev/clang_tooling.md, keeping the docs__07/docs__08 drift tests green.
argument-hint: "\"Clang-Tidy: <warning text as shown>\""
allowed-tools: Read, Edit, Write, Grep, Glob, Bash, WebSearch
---

# disable-clang-warning

Warning to disable: **$ARGUMENTS**

Change only `.clang-tidy`, `.clang-format` and `docs/dev/clang_tooling.md`. Do not
touch source files, do not commit, and do not reconfigure any build directory.
Scratch files go in the session scratchpad, never in the repo.

## 1. Classify the warning

Strip a leading `Clang-Tidy:` / `Clang-Format:` / `Clang:` and surrounding quotes.

| Prefix / shape | Origin | Where it is disabled |
|---|---|---|
| `Clang-Tidy: …`, or text ending in `[check-name]` | clang-tidy check | `.clang-tidy` |
| `… [clang-diagnostic-xxx]` | compiler flag seen by clang-tidy | `.clang-tidy` (`ExtraArgs` or `-clang-diagnostic-xxx`) |
| `Clang-Format: …`, "Code should be clang-formatted" | clang-format | `.clang-format` |
| `Clang: …` (no check name) | CLion's own compiler diagnostic | **Not configurable here**: stop and tell the user it needs a CMake `-Wno-…` flag or a CLion inspection setting |

## 2. Find the exact check

1. If the text names the check (`[readability-foo]`), use it. Several names in the
   brackets (`[hicpp-braces-around-statements,readability-braces-around-statements]`)
   are aliases: all of them must be handled.
2. Otherwise reproduce it. Write a minimal probe `.cpp` in the scratchpad, copy
   `.clang-tidy` next to it, and run
   `python3 tools/clang_tidy.py <probe>.cpp -- -std=c++17`. The check name is printed in
   brackets. Copying the config matters: `--checks=` on the command line overrides
   the `Checks` list and gives misleading results.
3. If LLVM 17 (`clang-tidy-mp-17 --checks='*' --list-checks`) does not have a
   matching check, the warning comes from a newer clang-tidy (CLion bundles one).
   Find the check name with WebSearch (`clang-tidy "<message fragment>"`, prefer
   clang.llvm.org). Do not guess a name. Do not claim a release version you have
   not confirmed.
4. Project plugin checks (`urlshortener-*`) are listed in the plugin table of
   `docs/dev/clang_tooling.md`. Disabling one goes against a mandatory rule of
   `docs/dev/cpp_coding_standard.md`, so ask the user before doing it.

## 3. Choose the narrowest switch

Read the check's options from
`clang-tidy-mp-17 --dump-config <probe>.cpp -- | grep '<check-name>\.'`, or from the
check's documentation page for newer checks.

- **Option, if one turns off exactly this case.** For example, "Variable name 'to'
  is too short" sets `readability-identifier-length.MinimumVariableNameLength` to
  `'0'`, leaving parameters, loop counters and exception names alone. Another example
  is changing one `readability-identifier-naming.*` key instead of disabling naming.
- **Whole check** (`-check-name`), when the warning is the check's only purpose or
  no option covers it. Disable every alias from step 2.1.
- **Compiler flag:** if it comes from the project's own `ExtraArgs` (for example
  `-Wmissing-prototypes`), removing it means dropping a rule of the coding standard,
  so ask first. Otherwise add `-clang-diagnostic-<flag>` to `Checks`.
- **clang-format:** change the one `.clang-format` key that produces the layout.
  Check the result with `clang-format-mp-17` on a probe file.

If the warning enforces a rule written in `docs/dev/cpp_coding_standard.md`, say so in
the report and ask whether the standard should change too. Do not edit the standard
silently.

## 4. Edit the config

`.clang-tidy`:
- A disabled check goes at the **end** of the `Checks` list. Use `,\` line
  continuations and keep the closing `"` on the last entry. Add a one- or two-line
  reason to the comment block above `Checks:`, in the existing
  `# check-name: reason` style. For a check that LLVM 17 lacks, note
  "(recent clang-tidy, e.g. CLion's bundled one)".
- An option goes into `CheckOptions` next to the related keys, as
  `- key: '<check>.<Option>'` / `value: '<v>'`, with a `#` comment line above it.
- The drift-test parser accepts only block-style YAML. Do not use flow lists
  (`[a, b]`), tabs, `#` inside plain scalars, or backslashes in double-quoted
  strings.

`.clang-format`: edit the key in place and keep the file's ordering.

## 5. Edit docs/dev/clang_tooling.md

Each config change needs a matching row in the marker table
(`<!-- table:… -->`) that mirrors the edited file. Rows in that table follow the
same order as the config file.

| Change | Table | Row format |
|---|---|---|
| `-check` | `clang-tidy-checks` | `` \| `-check` \| Disables: "<message>" <what it required, e.g. example>. \| <reason> \| ``, placed in the same position as in `Checks` (the test compares order) |
| option | `clang-tidy-options` | `` \| `check.Option` \| `value` \| <effect, incl. default and what still applies> \| <reason> \| `` |
| top-level (`ExtraArgs`) | `clang-tidy-top` | lists as `` [`a`, `b`] `` |
| clang-format key | `clang-format` | `` \| `Key` \| `value` \| effect \| reason \| ``; lists as `` [`a`, `b`] ``, nested keys as `Parent.Key` |

Inside cells, escape `|` as `\|`. Then `grep -n '<check-name>'` the whole doc and
update any prose that mentions the check, such as "How identifier naming
resolves", "Namespace rules", the Toolchain note on newer checks, or "Rules not
enforced by tooling".

## 6. Verify

Run every one of these, and report failures with their output:

```bash
python3 -I tests/unit/docs/07_clang_tooling_doc_matches_configs.py
python3 -I tests/unit/docs/08_clang_tooling_drift_checker_test.py
clang-tidy-mp-17 --dump-config >/dev/null && echo "config parses"
```

Rerun the probe from step 2.2 with the new config copied next to it. The warning
must be gone, and an unrelated case of the same check must still fire when only
an option was changed. If LLVM 17 does not have the check, say that the
user has to confirm in CLion.

If a drift test fails on rows you did not touch (for example, list brackets
`[…]` stripped by an editor), restore the table format and mention it in the report.

## 7. Report

Keep it short:
- the check name and the switch used (option or whole check), and why
- the files changed, with the doc row added
- the verification results
- what is still reported
- any coding-standard rule the change contradicts

Nothing is committed.
