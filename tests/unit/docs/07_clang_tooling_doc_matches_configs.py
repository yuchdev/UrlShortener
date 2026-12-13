#!/usr/bin/env python3
"""Compare the checked-in clang configuration with its documentation.

This deliberately supports the block-style YAML used by these two files, not
arbitrary YAML. Unsupported syntax fails closed instead of silently skipping a
setting. No clang or third-party Python packages are needed.
"""

import re
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]


class ParseError(ValueError):
    """An input is ambiguous or outside the supported configuration syntax."""


def scalar(text):
    text = text.strip()
    if not text:
        raise ParseError("empty scalar")
    if text.startswith("'"):
        if not text.endswith("'") or len(text) < 2:
            raise ParseError(f"invalid quoted scalar: {text!r}")
        return text[1:-1].replace("''", "'")
    if text.startswith('"'):
        if not text.endswith('"') or "\\" in text:
            raise ParseError(f"unsupported double-quoted scalar: {text!r}")
        return text[1:-1]
    if any(c in text for c in "[]{}#\"'"):
        raise ParseError(f"unsupported scalar: {text!r}")
    return text


def parse_config(text):
    # Checks is the only multiline quoted scalar in the current files.
    text = re.sub(r"\\\n[ ]*", "", text)
    lines = []
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        if line.strip() in ("---", "..."):
            continue
        if "\t" in line:
            raise ParseError(f"line {number}: tabs are unsupported")
        lines.append((len(line) - len(line.lstrip()), line.strip(), number))

    def parse_block(index, indent):
        sequence = lines[index][1].startswith("- ")
        result = [] if sequence else {}
        while index < len(lines) and lines[index][0] == indent:
            _, content, number = lines[index]
            is_item = content.startswith("- ")
            if is_item != sequence:
                raise ParseError(f"line {number}: mixed sequence and mapping")
            if is_item:
                content = content[2:]
            match = re.fullmatch(r"([A-Za-z][A-Za-z0-9_]*):(?:\s+(.*))?", content)
            if not match:
                if not is_item:
                    raise ParseError(f"line {number}: expected a mapping entry")
                result.append(scalar(content))
                index += 1
                continue
            key, value = match.groups()
            index += 1
            if value is not None:
                value = scalar(value)
            elif index < len(lines) and lines[index][0] > indent:
                value, index = parse_block(index, lines[index][0])
            else:
                raise ParseError(f"line {number}: empty or unsupported block")
            if is_item:
                item = {key: value}
                if index < len(lines) and lines[index][0] > indent:
                    more, index = parse_block(index, lines[index][0])
                    if not isinstance(more, dict) or key in more:
                        raise ParseError(f"line {number}: invalid sequence mapping")
                    item.update(more)
                result.append(item)
            else:
                if key in result:
                    raise ParseError(f"line {number}: duplicate key {key}")
                result[key] = value
        if index < len(lines) and lines[index][0] > indent:
            raise ParseError(f"line {lines[index][2]}: unexpected indentation")
        return result, index

    if not lines or lines[0][0] != 0:
        raise ParseError("expected a top-level mapping")
    result, end = parse_block(0, 0)
    if end != len(lines) or not isinstance(result, dict):
        raise ParseError("invalid top-level mapping")
    return result


def table(document, name, columns):
    marker = f"<!-- table:{name} -->"
    if document.count(marker) != 1:
        raise ParseError(f"expected exactly one {marker}")
    lines = document.split(marker, 1)[1].lstrip("\n").splitlines()
    rows = []
    for line in lines:
        if not line.startswith("|"):
            break
        # A Markdown-escaped pipe is part of the cell, not a separator.
        cells = re.split(r"(?<!\\)\|", line)[1:-1]
        rows.append([cell.strip().replace(r"\|", "|") for cell in cells])
    if len(rows) < 2 or rows[0][:len(columns)] != columns:
        raise ParseError(f"{name}: missing or invalid table header")
    if not all(re.fullmatch(r":?-{3,}:?", cell) for cell in rows[1]):
        raise ParseError(f"{name}: invalid table separator")
    if any(len(row) != len(rows[0]) for row in rows[2:]):
        raise ParseError(f"{name}: invalid table row")
    return rows[2:]


def code(cell):
    if not (cell.startswith("`") and cell.endswith("`") and cell.count("`") == 2):
        raise ParseError(f"expected one inline code value: {cell!r}")
    value = cell[1:-1]
    return "" if value == "''" else value


def code_list(cell):
    if cell == "*(none)*":
        return []
    return [code(part.strip()) for part in cell.split(",")]


def mapping(rows, name, value_parser=code):
    result = {}
    for row in rows:
        key = code(row[0])
        if key in result:
            raise ParseError(f"{name}: duplicate key {key}")
        result[key] = value_parser(row[1])
    return result


def flatten_format(config):
    result = {}
    for key, value in config.items():
        if isinstance(value, dict):
            for subkey, subvalue in value.items():
                if not isinstance(subvalue, str):
                    raise ParseError(f"unsupported nested setting {key}.{subkey}")
                result[f"{key}.{subkey}"] = subvalue
        elif key in ("IncludeCategories", "RawStringFormats"):
            result[key] = "*(block)*"
        else:
            result[key] = value
    return result


def format_value(cell):
    if cell == "*(block)*":
        return cell
    if cell.startswith("[") and cell.endswith("]"):
        return code_list(cell[1:-1].strip())
    return code(cell)


def compare(format_text, tidy_text, document):
    fmt = parse_config(format_text)
    tidy = parse_config(tidy_text)
    if not isinstance(tidy.get("Checks"), str):
        raise ParseError("clang-tidy Checks must be a scalar")
    if not isinstance(tidy.get("CheckOptions"), list):
        raise ParseError("clang-tidy CheckOptions must be a list")
    format_doc = mapping(table(document, "clang-format", ["Setting", "Value"]),
                         "clang-format", format_value)
    categories = []
    for row in table(document, "clang-format-include-categories", ["Priority", "Regex"]):
        categories.append({"Priority": code(row[0]), "Regex": code(row[1])})

    raw_formats = []
    for row in table(document, "clang-format-raw-strings",
                     ["Language", "Delimiters", "EnclosingFunctions",
                      "CanonicalDelimiter", "BasedOnStyle"]):
        entry = {"Language": code(row[0]), "Delimiters": code_list(row[1]),
                 "CanonicalDelimiter": code(row[3]), "BasedOnStyle": code(row[4])}
        if row[2] != "*(none)*":
            entry["EnclosingFunctions"] = code_list(row[2])
        raw_formats.append(entry)

    checks = [code(row[0]) for row in table(document, "clang-tidy-checks", ["Pattern"])]
    options = mapping(table(document, "clang-tidy-options", ["Option", "Value"]),
                      "clang-tidy-options")
    top = mapping(table(document, "clang-tidy-top", ["Setting", "Value"]),
                  "clang-tidy-top", format_value)
    configured_options = {}
    for option in tidy["CheckOptions"]:
        if not isinstance(option, dict) or set(option) != {"key", "value"}:
            raise ParseError("invalid CheckOptions entry")
        if not all(isinstance(option[key], str) for key in ("key", "value")):
            raise ParseError("CheckOptions keys and values must be scalars")
        if option["key"] in configured_options:
            raise ParseError(f"duplicate CheckOptions key {option['key']}")
        configured_options[option["key"]] = option["value"]
    configured_top = {key: value for key, value in tidy.items()
                      if key not in ("Checks", "CheckOptions")}

    comparisons = [
        ("clang-format settings", flatten_format(fmt), format_doc),
        ("include categories", fmt.get("IncludeCategories"), categories),
        ("raw string formats", fmt.get("RawStringFormats"), raw_formats),
        ("clang-tidy top-level settings", configured_top, top),
        ("clang-tidy checks", tidy["Checks"].split(","), checks),
        ("clang-tidy options", configured_options, options),
    ]
    errors = []
    for name, actual, documented in comparisons:
        if isinstance(actual, dict) and isinstance(documented, dict):
            for key in sorted(actual.keys() | documented.keys()):
                if key not in actual:
                    errors.append(f"{name}: {key}: documented but not configured")
                elif key not in documented:
                    errors.append(f"{name}: {key}: configured but not documented")
                elif actual[key] != documented[key]:
                    errors.append(f"{name}: {key}: config {actual[key]!r}, docs {documented[key]!r}")
        elif actual != documented:
            errors.append(f"{name}: config {actual!r}, docs {documented!r}")
    return errors


def main():
    try:
        errors = compare(
            (ROOT / ".clang-format").read_text(encoding="utf-8"),
            (ROOT / ".clang-tidy").read_text(encoding="utf-8"),
            (ROOT / "docs/dev/clang_tooling.md").read_text(encoding="utf-8"),
        )
    except (OSError, ParseError) as error:
        print(f"clang tooling drift check: {error}", file=sys.stderr)
        return 1
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print("clang tooling configuration tables match")
    return 0


if __name__ == "__main__":
    sys.exit(main())
