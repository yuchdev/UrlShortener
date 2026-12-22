#!/bin/sh
# Use tools/clang_tidy.sh with --fix for one file
# E.g.
# tools/clang_tidy.sh -p cmake-build-tidy --fix --format-style=file src/admin/commands/admin_command_registration.cpp
#
# clang-tidy with the UrlShortener project checks plugin loaded
# (tools/clang_tidy_plugin: urlshortener-prefer-using-namespace,
# urlshortener-using-namespace-paired-header).
#
# Use it exactly like clang-tidy; all arguments are passed through. Point the
# IDE at this script to see the project checks inline (CLion: Settings >
# Languages & Frameworks > C/C++ > Clang-Tidy > "Use external Clang-Tidy").
#
# Environment overrides:
#   URL_SHORTENER_CLANG_TIDY   clang-tidy binary (default: the first of
#                              clang-tidy-mp-17, clang-tidy-17, clang-tidy)
#   URL_SHORTENER_TIDY_PLUGIN  plugin path (default:
#                              cmake-build-tidy-plugin/url_shortener_tidy.so)
#
# The plugin must be built against the same LLVM version as the clang-tidy
# binary. When it is missing, clang-tidy runs without the project checks and a
# hint is printed to stderr.
#
# Use LLVM's `run-clang-tidy` script for a directory.
# First, though, you need a compile database that covers the project's own files: the existing ones don't
# cmake -S . -B cmake-build-tidy -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
# run-clang-tidy-mp-17 -p cmake-build-tidy  -clang-tidy-binary "$PWD/tools/clang_tidy.sh" -clang-apply-replacements-binary clang-apply-replacements-mp-17 -fix -format -style=file -j8 'src/admin/'
#
# Only some checks:
# run-clang-tidy-mp-17 -p cmake-build-tidy  -clang-tidy-binary "$PWD/tools/clang_tidy.sh" -clang-apply-replacements-binary clang-apply-replacements-mp-17 -fix -format -style=file -checks='-*,urlshortener-*' -j8 'src/admin/'

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

tidy=${URL_SHORTENER_CLANG_TIDY:-}
if [ -z "$tidy" ]; then
    for candidate in clang-tidy-mp-17 clang-tidy-17 clang-tidy; do
        if command -v "$candidate" >/dev/null 2>&1; then
            tidy=$candidate
            break
        fi
    done
fi
if [ -z "$tidy" ]; then
    echo "clang_tidy.sh: no clang-tidy found; set URL_SHORTENER_CLANG_TIDY" >&2
    exit 127
fi

plugin=${URL_SHORTENER_TIDY_PLUGIN:-}
if [ -z "$plugin" ]; then
    for candidate in "$repo_root/cmake-build-tidy-plugin/url_shortener_tidy.so" \
                     "$repo_root/cmake-build-tidy-plugin/liburl_shortener_tidy.so" \
                     "$repo_root/cmake-build-tidy-plugin/url_shortener_tidy.dylib"; do
        if [ -f "$candidate" ]; then
            plugin=$candidate
            break
        fi
    done
fi

if [ -n "$plugin" ] && [ -f "$plugin" ]; then
    exec "$tidy" "--load=$plugin" "$@"
fi

echo "clang_tidy.sh: project checks plugin not built; running without it." >&2
echo "  build: cmake -S tools/clang_tidy_plugin -B cmake-build-tidy-plugin -G Ninja && cmake --build cmake-build-tidy-plugin" >&2
exec "$tidy" "$@"
