#!/usr/bin/env python3
"""Regression tests for the clang tooling documentation drift checker."""

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location(
    "clang_tooling_checker", HERE / "07_clang_tooling_doc_matches_configs.py"
)
CHECKER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECKER)
ROOT = HERE.parents[2]


class DriftCheckerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fmt = (ROOT / ".clang-format").read_text(encoding="utf-8")
        cls.tidy = (ROOT / ".clang-tidy").read_text(encoding="utf-8")
        cls.doc = (ROOT / "docs/dev/clang_tooling.md").read_text(encoding="utf-8")

    def test_real_files_match(self):
        self.assertEqual(CHECKER.compare(self.fmt, self.tidy, self.doc), [])

    def test_representative_drift_in_both_directions(self):
        cases = [
            ("format value", "fmt", "ColumnLimit: 120", "ColumnLimit: 121"),
            ("format doc value", "doc", "| `ColumnLimit` | `120`", "| `ColumnLimit` | `121`"),
            ("format added", "fmt", "Language: Cpp", "Language: Cpp\nNewSetting: true"),
            ("format removed", "fmt", "Language: Cpp\n", ""),
            ("format doc added", "doc", "| `Language` | `Cpp`",
             "| `Invented` | `true` | effect | reason |\n| `Language` | `Cpp`"),
            ("format doc removed", "doc", "| `Language` | `Cpp`", "| `Invented` | `Cpp`"),
            ("nested format", "fmt", "  AfterClass: true", "  AfterClass: false"),
            ("list config", "fmt", "  - BOOST_FOREACH", "  - EXTRA_FOREACH"),
            ("list docs", "doc", "`BOOST_FOREACH`]", "`EXTRA_FOREACH`]"),
            ("list type", "tidy", "ExtraArgs:\n  - '-Wmissing-prototypes'",
             "ExtraArgs: '-Wmissing-prototypes'"),
            ("check config", "tidy", "-altera-*", "-other-*"),
            ("check docs", "doc", "| `-altera-*`", "| `-other-*`"),
            ("check ordering", "tidy", "-altera-*,\\\n  -fuchsia-*",
             "-fuchsia-*,\\\n  -altera-*"),
            ("option config", "tidy", "bugprone-argument-comment.StrictMode",
             "bugprone-argument-comment.OtherMode"),
            ("option docs", "doc", "| `bugprone-argument-comment.StrictMode`",
             "| `bugprone-argument-comment.OtherMode`"),
            ("option value", "tidy",
             "bugprone-argument-comment.StrictMode'\n    value: 'true'",
             "bugprone-argument-comment.StrictMode'\n    value: 'false'"),
            ("top-level config", "tidy", "WarningsAsErrors: ''", "WarningsAsErrors: 'x'"),
            ("top-level docs", "doc", "| `WarningsAsErrors` | `''`",
             "| `WarningsAsErrors` | `x`"),
            ("category config", "fmt", "    Priority: 4", "    Priority: 5"),
            ("category docs", "doc", "| `4` | `.*`", "| `5` | `.*`"),
            ("regex config", "fmt", "  - Regex: '^<.*'", "  - Regex: '^<.+'"),
            ("regex docs", "doc", "| `3` | `^<.*`", "| `3` | `^<.+`"),
            ("raw list config", "fmt", "      - ParseTextOrDie", "      - OtherFunction"),
            ("raw list docs", "doc", "`ParseTextOrDie`", "`OtherFunction`"),
            ("raw value config", "fmt", "    BasedOnStyle: google", "    BasedOnStyle: llvm"),
            ("raw value docs", "doc", "| `''` | `google`", "| `''` | `llvm`"),
        ]
        for name, target, old, new in cases:
            with self.subTest(name=name):
                inputs = {"fmt": self.fmt, "tidy": self.tidy, "doc": self.doc}
                self.assertIn(old, inputs[target])
                inputs[target] = inputs[target].replace(old, new, 1)
                self.assertTrue(CHECKER.compare(inputs["fmt"], inputs["tidy"], inputs["doc"]))

    def test_comments_and_plugin_documentation_are_not_checked(self):
        fmt = self.fmt.replace("Language: Cpp", "# ignored comment\nLanguage: Cpp", 1)
        doc = self.doc.replace("urlshortener-prefer-using-namespace", "unavailable-plugin")
        self.assertEqual(CHECKER.compare(fmt, self.tidy, doc), [])

    def test_malformed_and_duplicate_inputs_fail_closed(self):
        cases = [
            (self.fmt + "\nLanguage: Other\n", self.tidy, self.doc),
            (self.fmt + "\nUnsupported: [x, y]\n", self.tidy, self.doc),
            (self.fmt, self.tidy, self.doc.replace("<!-- table:clang-tidy-options -->", "")),
            (self.fmt, self.tidy, self.doc.replace(
                "| `Language` | `Cpp`", "| `Language` | `Cpp` | effect | reason |\n| `Language` | `Cpp`")),
        ]
        for fmt, tidy, doc in cases:
            with self.subTest(fmt=fmt[-50:], doc=doc[:30]):
                with self.assertRaises(CHECKER.ParseError):
                    CHECKER.compare(fmt, tidy, doc)

    def test_command_exit_codes_on_temporary_copies(self):
        cases = [
            (".clang-format", "ColumnLimit: 120", "ColumnLimit: 121"),
            ("docs/dev/clang_tooling.md", "| `ColumnLimit` | `120`",
             "| `ColumnLimit` | `121`"),
            (".clang-tidy", "-altera-*", "-changed-*"),
            ("docs/dev/clang_tooling.md", "| `-altera-*`", "| `-changed-*`"),
            (".clang-tidy", "bugprone-argument-comment.StrictMode",
             "bugprone-argument-comment.ChangedMode"),
            ("docs/dev/clang_tooling.md", "| `bugprone-argument-comment.StrictMode`",
             "| `bugprone-argument-comment.ChangedMode`"),
            (".clang-format", "    Priority: 4", "    Priority: 5"),
            ("docs/dev/clang_tooling.md", "| `4` | `.*`", "| `5` | `.*`"),
        ]
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            script = root / "tests/unit/docs/07_clang_tooling_doc_matches_configs.py"
            script.parent.mkdir(parents=True)
            script.write_bytes((HERE / script.name).read_bytes())
            originals = {".clang-format": self.fmt, ".clang-tidy": self.tidy,
                         "docs/dev/clang_tooling.md": self.doc}
            for name, text in originals.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")

            def run():
                return subprocess.run([sys.executable, "-I", str(script)],
                                      capture_output=True, text=True, check=False)

            self.assertEqual(run().returncode, 0)
            for name, old, new in cases:
                with self.subTest(file=name, value=old):
                    path = root / name
                    self.assertIn(old, originals[name])
                    path.write_text(originals[name].replace(old, new, 1), encoding="utf-8")
                    result = run()
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertTrue(result.stderr)
                    path.write_text(originals[name], encoding="utf-8")
            self.assertEqual(run().returncode, 0)


if __name__ == "__main__":
    unittest.main()
