#!/usr/bin/env python3
"""clang-tidy with the UrlShortener project checks plugin loaded.

Use it exactly like clang-tidy; all arguments are passed through and the
project plugin (tools/clang_tidy_plugin: urlshortener-prefer-using-namespace,
urlshortener-using-namespace-paired-header) is loaded with --load. Direct CLI
calls can use `python3 tools/clang_tidy.py ...` even when this file is not
executable. CLion and run-clang-tidy launch the configured binary directly, so
they require an executable script/launcher and a usable shebang. See
docs/dev/clang_commands.md for the manual CLI, review-first, CLion, and MCP
workflows.

With --fix (or -fix) the script runs its own fix loop instead of clang-tidy's
single pass, because fixes from different checks can overlap (clang-tidy then
drops one of them) and one fix can enable another:

  1. run clang-tidy with --export-fixes and report progress while it runs;
  2. stop when no replacement is left;
  3. back up every file the replacements touch, apply them with
     clang-apply-replacements (formatted when --format-style is given);
  4. if the next pass reports more compiler errors than the previous pass,
     restore that preceding pass's backups and stop with exit code 1;
  5. repeat, at most --passes=N times (default 5).

The final pass prints the warnings that remain (those without an automatic
fix). The rollback compares error counts between adjacent passes; it cannot
prove that a fix compiles or preserves behavior, so build and test after
refactorings. `--fix-errors` bypasses the initial compiler-error guard and is
not intended for routine cleanup. `--export-fixes` is review-only and cannot
be combined with `--fix` in this wrapper. Examples:

  python3 tools/clang_tidy.py -p cmake-build-tidy --fix --format-style=file \\
      src/admin/commands/admin_command_registration.cpp
  python3 tools/clang_tidy.py -p cmake-build-tidy src/admin/http/admin_routes.cpp

For a directory use LLVM's run-clang-tidy with
-clang-tidy-binary "$PWD/tools/clang_tidy.py" (see docs/dev/clang_commands.md).
The runner needs the wrapper to be executable; do not assume the direct
`python3` invocation shown above satisfies that executable requirement.

Environment overrides:
  URL_SHORTENER_CLANG_TIDY                 clang-tidy binary (default: the
                                           first of clang-tidy-mp-17,
                                           clang-tidy-17, clang-tidy)
  URL_SHORTENER_TIDY_PLUGIN                plugin path (default: the build in
                                           cmake-build-tidy-plugin/)
  URL_SHORTENER_CLANG_APPLY_REPLACEMENTS   clang-apply-replacements binary
                                           (fix mode only)

The plugin must be built against the same LLVM version as the clang-tidy
binary. When it is missing, clang-tidy runs without the project checks and a
hint is printed to stderr.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
PREFIX = "clang_tidy.py:"
TIDY_CANDIDATES = ("clang-tidy-mp-17", "clang-tidy-17", "clang-tidy")
APPLY_CANDIDATES = ("clang-apply-replacements-mp-17", "clang-apply-replacements-17", "clang-apply-replacements")
PLUGIN_CANDIDATES = (
    "cmake-build-tidy-plugin/url_shortener_tidy.so",
    "cmake-build-tidy-plugin/liburl_shortener_tidy.so",
    "cmake-build-tidy-plugin/url_shortener_tidy.dylib",
)
DEFAULT_PASSES = 5
HEARTBEAT_SECONDS = 15
WARNING_RE = re.compile(r"^(?P<file>[^\s:][^:]*):\d+:\d+: warning: .* \[[^\]]+\]$")
ERROR_RE = re.compile(r"^(?P<file>[^\s:][^:]*):\d+:\d+: error: ")


def note(message):
    """Print a progress or status line to stderr."""
    print(f"{PREFIX} {message}", file=sys.stderr, flush=True)


def find_tool(env_name, candidates, sibling_of=None):
    """Return the binary from env_name, a sibling of another binary, or PATH."""
    explicit = os.environ.get(env_name)
    if explicit:
        return explicit
    if sibling_of:
        resolved = shutil.which(sibling_of)
        if resolved:
            directory = Path(os.path.realpath(resolved)).parent
            for candidate in candidates:
                if (directory / candidate).is_file():
                    return str(directory / candidate)
    for candidate in candidates:
        if shutil.which(candidate):
            return candidate
    return None


def find_plugin():
    """Return the project plugin path, or None when it is not built."""
    explicit = os.environ.get("URL_SHORTENER_TIDY_PLUGIN")
    if explicit:
        return explicit if Path(explicit).is_file() else None
    for candidate in PLUGIN_CANDIDATES:
        path = REPO_ROOT / candidate
        if path.is_file():
            return str(path)
    return None


def tidy_command(tidy, plugin, args):
    """Build the clang-tidy command line with the plugin loaded."""
    if plugin:
        return [tidy, f"--load={plugin}", *args]
    note("project checks plugin not built; running without it.")
    note("  build: cmake -S tools/clang_tidy_plugin -B cmake-build-tidy-plugin -G Ninja "
         "&& cmake --build cmake-build-tidy-plugin")
    return [tidy, *args]


def split_fix_args(args):
    """Separate the fix-mode options from the clang-tidy arguments.

    Returns (fix, fix_errors, format_style, passes, export_fixes, rest).
    --fix/--fix-errors and --format-style are handled by this script;
    --passes=N is this script's own option.
    """
    fix = False
    fix_errors = False
    format_style = None
    passes = DEFAULT_PASSES
    export_fixes = None
    rest = []
    iterator = iter(args)
    for arg in iterator:
        if arg == "--":  # everything after `--` is the compiler command line
            rest += [arg, *iterator]
            break
        name, _, value = arg.lstrip("-").partition("=")
        dashed = arg.startswith("-") and not arg.startswith("---")
        if dashed and name == "fix" and not value:
            fix = True
        elif dashed and name == "fix-errors" and not value:
            fix = True
            fix_errors = True
        elif dashed and name == "format-style":
            format_style = value if "=" in arg else next(iterator, "none")
        elif dashed and name == "passes":
            passes = int(value if "=" in arg else next(iterator, DEFAULT_PASSES))
        elif dashed and name == "export-fixes":
            export_fixes = value if "=" in arg else next(iterator, None)
        else:
            rest.append(arg)
    return fix, fix_errors, format_style, passes, export_fixes, rest


def replacement_files(yaml_path):
    """Return (count, files) of the Replacements in a clang-tidy fixes file.

    Notes also carry FilePath keys; only entries listed under a
    `Replacements:` key are counted. The file is the fixed YAML layout that
    clang-tidy writes, so a line scanner is enough (no PyYAML dependency).
    """
    if not yaml_path.is_file():
        return 0, set()
    count = 0
    files = set()
    replacements_indent = None
    for line in yaml_path.read_text(encoding="utf-8", errors="replace").splitlines():
        stripped = line.strip()
        indent = len(line) - len(line.lstrip())
        if stripped.startswith("Replacements:"):
            replacements_indent = None if stripped.endswith("[]") else indent
            continue
        if replacements_indent is None:
            continue
        if indent <= replacements_indent and not stripped.startswith("- "):
            replacements_indent = None
            continue
        match = re.match(r"- FilePath:\s*(.+)$", stripped)
        if match:
            value = match.group(1).strip()
            if len(value) >= 2 and value[0] == value[-1] and value[0] in "'\"":
                value = value[1:-1].replace("''", "'")
            files.add(value)
            count += 1
    return count, files


def run_with_heartbeat(command, label):
    """Run a command, printing a heartbeat to stderr while it runs."""
    start = time.monotonic()
    finished = threading.Event()

    def heartbeat():
        while not finished.wait(HEARTBEAT_SECONDS):
            note(f"{label}: still running ({int(time.monotonic() - start)}s)")

    thread = threading.Thread(target=heartbeat, daemon=True)
    thread.start()
    try:
        result = subprocess.run(command, capture_output=True, text=True, check=False)
    finally:
        finished.set()
        thread.join()
    return result, time.monotonic() - start


def with_tidy_option(base_command, args, option):
    """Return the command with a clang-tidy option inserted before `--`.

    Arguments after `--` go to the compiler, so an option appended there would
    be silently passed to clang instead of clang-tidy.
    """
    if "--" in args:
        split = args.index("--")
        return [*base_command, *args[:split], option, *args[split:]]
    return [*base_command, *args, option]


def user_lines(output, pattern):
    """Return the lines of clang-tidy output that match pattern."""
    return [line for line in output.splitlines() if pattern.match(line)]


def fix_loop(base_command, apply_tool, fix_errors, format_style, passes, args):
    """Run clang-tidy, apply its fixes and repeat until nothing is left.

    base_command is the clang-tidy command with the plugin already loaded.
    """
    total_applied = 0
    changed_files = set()
    backups = {}
    previous_errors = None
    with tempfile.TemporaryDirectory(prefix="clang-tidy-fixes-") as temporary:
        for number in range(1, passes + 2):
            pass_dir = Path(temporary) / f"pass{number}"
            pass_dir.mkdir()
            fixes = pass_dir / "fixes.yaml"
            command = with_tidy_option(base_command, args, f"--export-fixes={fixes}")
            note(f"pass {number}: running clang-tidy...")
            result, seconds = run_with_heartbeat(command, f"pass {number}")
            errors = user_lines(result.stdout, ERROR_RE)
            warnings = user_lines(result.stdout, WARNING_RE)
            count, files = replacement_files(fixes)
            note(f"pass {number}: {len(warnings)} warning(s), {len(errors)} error(s), "
                 f"{count} replacement(s) in {len(files)} file(s) ({seconds:.0f}s)")

            if previous_errors is not None and len(errors) > previous_errors:
                for path, content in backups.items():
                    Path(path).write_bytes(content)
                sys.stdout.write(result.stdout)
                note(f"the fixes of pass {number - 1} introduced compiler errors; restored "
                     f"{len(backups)} file(s): {', '.join(sorted(backups))}")
                return 1
            if errors and not fix_errors and number == 1:
                sys.stdout.write(result.stdout)
                sys.stderr.write(result.stderr)
                note("compiler errors found; no fixes applied (pass --fix-errors to apply anyway)")
                return 1 if result.returncode == 0 else result.returncode
            if count == 0 or number > passes:
                sys.stdout.write(result.stdout)
                if result.returncode != 0:
                    sys.stderr.write(result.stderr)
                if count != 0:
                    note(f"stopped after {passes} passes with {count} replacement(s) left; rerun to continue")
                note(f"done: {total_applied} replacement(s) applied in {number - 1} pass(es) to "
                     f"{len(changed_files)} file(s); {len(warnings)} warning(s) remain")
                for path in sorted(changed_files):
                    note(f"  changed: {os.path.relpath(path)}")
                return result.returncode

            backups = {path: Path(path).read_bytes() for path in files if Path(path).is_file()}
            apply_command = [apply_tool]
            if format_style and format_style != "none":
                apply_command += ["--format", f"--style={format_style}"]
            apply_command.append(str(pass_dir))
            applied = subprocess.run(apply_command, capture_output=True, text=True, check=False)
            if applied.returncode != 0:
                sys.stderr.write(applied.stderr)
                note(f"clang-apply-replacements failed (exit {applied.returncode})")
                return applied.returncode
            modified = {path for path, content in backups.items() if Path(path).read_bytes() != content}
            if not modified:
                sys.stdout.write(result.stdout)
                note(f"pass {number}: the {count} replacement(s) changed nothing (conflicting fixes?); stopping")
                return result.returncode
            total_applied += count
            changed_files |= modified
            previous_errors = len(errors)
    return 0


def main(argv):
    tidy = find_tool("URL_SHORTENER_CLANG_TIDY", TIDY_CANDIDATES)
    if not tidy:
        note("no clang-tidy found; set URL_SHORTENER_CLANG_TIDY")
        return 127
    plugin = find_plugin()
    fix, fix_errors, format_style, passes, export_fixes, rest = split_fix_args(argv)
    if not fix:
        command = tidy_command(tidy, plugin, argv)
        os.execvp(command[0], command)
    if export_fixes:
        note("--export-fixes cannot be combined with --fix; export without --fix and apply the file yourself")
        return 2
    apply_tool = find_tool("URL_SHORTENER_CLANG_APPLY_REPLACEMENTS", APPLY_CANDIDATES, sibling_of=tidy)
    if not apply_tool:
        note("no clang-apply-replacements found; set URL_SHORTENER_CLANG_APPLY_REPLACEMENTS")
        return 127
    # clang-tidy itself never gets --fix/--fix-errors here: it only exports, this script applies.
    return fix_loop(tidy_command(tidy, plugin, []), apply_tool, fix_errors, format_style, passes, rest)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
