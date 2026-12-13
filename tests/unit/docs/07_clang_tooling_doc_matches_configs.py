#!/usr/bin/env python3
"""Drift test: docs/dev/clang_tooling.md must describe exactly what the repo's
.clang-format, .clang-tidy and clang-tidy plugin configure.

Scenario: parses the two config files (a minimal reader for the YAML subset
they use, so no PyYAML dependency) and the plugin source, then compares every
setting with the marker-delimited tables of the document:

  <!-- table:clang-format -->                  every .clang-format key (nested
                                               BraceWrapping keys as
                                               `BraceWrapping.X`) and value
  <!-- table:clang-format-include-categories --> IncludeCategories priority/regex
  <!-- table:clang-tidy-top -->                top-level .clang-tidy settings
  <!-- table:clang-tidy-checks -->             every entry of the Checks list
  <!-- table:clang-tidy-options -->            every CheckOptions key and value
  <!-- table:clang-tidy-plugin -->             every plugin check and option

Boundaries: scalar values are compared exactly (quotes stripped); list values
of string-list keys are compared as ordered lists; RawStringFormats is checked
for presence only (documented in prose). Markdown `\\|` is unescaped.

On failure: prints every missing, extra or mismatched setting. Fix the document
(or the config) so both describe the same state.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DOC = ROOT / "docs" / "dev" / "clang_tooling.md"
CLANG_FORMAT = ROOT / ".clang-format"
CLANG_TIDY = ROOT / ".clang-tidy"
PLUGIN_SRC = ROOT / "tools" / "clang_tidy_plugin" / "prefer_using_namespace_check.cpp"

PRESENCE_ONLY_KEYS = {"RawStringFormats"}


def strip_quotes(value):
    value = value.strip()
    if len(value) >= 2 and value[0] == value[-1] and value[0] in "'\"":
        return value[1:-1]
    return value


def uncomment(text):
    lines = []
    for line in text.replace("\r\n", "\n").split("\n"):
        if line.lstrip().startswith("#"):
            continue
        lines.append(line)
    return lines


def parse_clang_format(text):
    """Returns (scalars, lists, include_categories, presence_keys)."""
    scalars, lists, categories, present = {}, {}, [], set()
    lines = uncomment(text)
    i = 0
    while i < len(lines):
        line = lines[i]
        m = re.match(r"^([A-Za-z][A-Za-z0-9]*):\s*(.*)$", line)
        i += 1
        if not m:
            continue
        key, value = m.group(1), m.group(2).strip()
        if value:
            scalars[key] = strip_quotes(value)
            continue
        block = []
        while i < len(lines) and (lines[i].startswith(" ") or not lines[i].strip()):
            if lines[i].strip():
                block.append(lines[i])
            i += 1
        present.add(key)
        if key == "BraceWrapping":
            for b in block:
                bm = re.match(r"^\s+([A-Za-z]+):\s*(.*)$", b)
                scalars[f"BraceWrapping.{bm.group(1)}"] = strip_quotes(bm.group(2))
        elif key == "IncludeCategories":
            entry = {}
            for b in block:
                bm = re.match(r"^\s+(?:- )?(Regex|Priority):\s*(.*)$", b)
                if bm:
                    entry[bm.group(1)] = strip_quotes(bm.group(2))
                    if "Regex" in entry and "Priority" in entry:
                        categories.append((entry["Priority"], entry["Regex"]))
                        entry = {}
        elif key in PRESENCE_ONLY_KEYS:
            pass
        else:
            lists[key] = [strip_quotes(b.strip()[2:]) for b in block if b.strip().startswith("- ")]
    return scalars, lists, categories, present


def parse_clang_tidy(text):
    """Returns (checks, top, options)."""
    lines = uncomment(text)
    joined = "\n".join(lines)
    cm = re.search(r'^Checks:\s*"(.*?)"', joined, re.S | re.M)
    checks = [c.strip().rstrip("\\").strip() for c in cm.group(1).replace("\\\n", "").split(",")]
    checks = [c for c in checks if c]
    top = {}
    wm = re.search(r"^WarningsAsErrors:\s*(.*)$", joined, re.M)
    top["WarningsAsErrors"] = strip_quotes(wm.group(1))
    em = re.search(r"^ExtraArgs:\n((?:\s+- .*\n)+)", joined + "\n", re.M)
    top["ExtraArgs"] = ", ".join(strip_quotes(a.strip()[2:]) for a in em.group(1).strip().split("\n")) if em else ""
    options = {}
    for km in re.finditer(r"^\s+- key:\s*(.*)\n\s+value:\s*(.*)$", joined, re.M):
        options[strip_quotes(km.group(1))] = strip_quotes(km.group(2))
    return checks, top, options


def parse_plugin(text):
    """Returns {(check, option): default} plus (check, None) for each check."""
    checks = re.findall(r'registerCheck<\w+>\("([^"]+)"\)', text)
    options = re.findall(r'Options\.get\("([^"]+)",\s*"([^"]*)"\)', text)
    rows = {}
    for check in checks:
        rows[(check, None)] = None
        for name, default in options:
            rows[(check, name)] = default
    return rows


def split_row(line):
    cells, cur, i = [], "", 0
    body = line.strip()
    if body.startswith("|"):
        body = body[1:]
    if body.endswith("|") and not body.endswith("\\|"):
        body = body[:-1]
    while i < len(body):
        if body[i] == "\\" and i + 1 < len(body) and body[i + 1] == "|":
            cur += "|"
            i += 2
            continue
        if body[i] == "|":
            cells.append(cur.strip())
            cur = ""
        else:
            cur += body[i]
        i += 1
    cells.append(cur.strip())
    return cells


def code(cell):
    """Returns the text of the first `code span` in a cell, quotes stripped."""
    m = re.search(r"`([^`]*)`", cell)
    return strip_quotes(m.group(1)) if m else cell.strip()


def codes(cell):
    return [strip_quotes(c) for c in re.findall(r"`([^`]*)`", cell)]


def doc_table(doc, marker):
    idx = doc.find(f"<!-- table:{marker} -->")
    if idx < 0:
        return None
    rows = []
    for line in doc[idx:].split("\n")[1:]:
        if not line.strip():
            if rows:
                break
            continue
        if not line.lstrip().startswith("|"):
            break
        rows.append(split_row(line))
    return [r for r in rows[2:]]  # drop header and separator


def main():
    errors = []
    doc = DOC.read_text(encoding="utf-8").replace("\r\n", "\n")

    def need(marker):
        table = doc_table(doc, marker)
        if table is None:
            errors.append(f"missing table marker <!-- table:{marker} -->")
            return []
        return table

    def compare(label, expected, actual):
        for k in sorted(set(expected) - set(actual), key=str):
            errors.append(f"{label}: '{k}' is configured but not documented")
        for k in sorted(set(actual) - set(expected), key=str):
            errors.append(f"{label}: '{k}' is documented but not configured")
        for k in sorted(set(expected) & set(actual), key=str):
            if expected[k] != actual[k]:
                errors.append(f"{label}: '{k}' is {expected[k]!r} in the config but {actual[k]!r} in the doc")

    # .clang-format
    scalars, lists, categories, present = parse_clang_format(CLANG_FORMAT.read_text(encoding="utf-8"))
    expected = dict(scalars)
    expected.update({k: v for k, v in lists.items()})
    for k in present:
        if k in PRESENCE_ONLY_KEYS or k == "IncludeCategories":
            expected[k] = "<block>"
    actual = {}
    for row in need("clang-format"):
        key = code(row[0])
        if key in lists:
            actual[key] = codes(row[1])
        elif key in PRESENCE_ONLY_KEYS or key == "IncludeCategories":
            actual[key] = "<block>"
        else:
            actual[key] = code(row[1])
    expected = {k: (v if not isinstance(v, list) else tuple(v)) for k, v in expected.items()}
    actual = {k: (v if not isinstance(v, list) else tuple(v)) for k, v in actual.items()}
    compare(".clang-format", expected, actual)

    doc_categories = [(code(r[0]), code(r[1])) for r in need("clang-format-include-categories")]
    if doc_categories != categories:
        errors.append(f".clang-format IncludeCategories: config {categories} != doc {doc_categories}")

    # .clang-tidy
    checks, top, options = parse_clang_tidy(CLANG_TIDY.read_text(encoding="utf-8"))
    compare(".clang-tidy top-level", top, {code(r[0]): ", ".join(codes(r[1])) for r in need("clang-tidy-top")})
    doc_checks = [code(r[0]) for r in need("clang-tidy-checks")]
    compare(".clang-tidy Checks", {c: True for c in checks}, {c: True for c in doc_checks})
    if set(doc_checks) == set(checks) and doc_checks != checks:
        errors.append(".clang-tidy Checks: documented order differs from the config order")
    compare(".clang-tidy CheckOptions", options, {code(r[0]): code(r[1]) for r in need("clang-tidy-options")})

    # plugin
    plugin_expected = parse_plugin(PLUGIN_SRC.read_text(encoding="utf-8"))
    plugin_actual = {}
    for r in need("clang-tidy-plugin"):
        option = code(r[1]) if r[1].strip() not in ("", "-", "—") else None
        plugin_actual[(code(r[0]), option)] = code(r[2]) if option else None
    compare("clang-tidy plugin", plugin_expected, plugin_actual)

    if errors:
        print(f"{DOC.relative_to(ROOT)} is out of sync with the clang configs:", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1
    print(f"{DOC.relative_to(ROOT)} matches .clang-format, .clang-tidy and the clang-tidy plugin")
    return 0


if __name__ == "__main__":
    sys.exit(main())
