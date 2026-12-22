#!/bin/sh
# Compatibility wrapper: the implementation is tools/clang_tidy.py (clang-tidy
# with the project checks plugin loaded, plus a multi-pass --fix loop with
# progress output and rollback on compiler errors). Kept so existing CLion
# "external Clang-Tidy" settings and scripts that call clang_tidy.sh work
# unchanged. See docs/dev/clang_commands.md.
exec python3 "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/clang_tidy.py" "$@"
