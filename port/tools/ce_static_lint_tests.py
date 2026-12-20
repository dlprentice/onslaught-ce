#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Registered test wrapper for port/tools/ce_static_lint.py."""
from __future__ import annotations

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
sys.path.insert(0, str(ROOT / "port/tools"))
import ce_static_lint  # noqa: E402

_HAS_TIDY_ENV = bool(shutil.which("ninja") and ce_static_lint.find_clang_tidy(ROOT))


class CeStaticLintTests(unittest.TestCase):
    def _run_tool(self, rel: str, *args: str, timeout: int = 120) -> None:
        proc = subprocess.run(
            [PY, str(ROOT / rel), *args],
            cwd=ROOT,
            text=True,
            capture_output=True,
            timeout=timeout,
        )
        if proc.returncode != 0:
            self.fail(
                f"{rel} {' '.join(args)} failed (rc={proc.returncode}):\n"
                f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
            )

    def test_static_lint_self_test(self):
        self._run_tool("port/tools/ce_static_lint.py", "--self-test")

    def test_static_lint_repo(self):
        self._run_tool("port/tools/ce_static_lint.py")

    def test_files_flag_validation(self):
        # --files with no arguments is refused by argparse (rc=2).
        empty_files = subprocess.run(
            [PY, str(ROOT / "port/tools/ce_static_lint.py"), "--files"],
            cwd=ROOT, text=True, capture_output=True, timeout=30,
        )
        self.assertEqual(empty_files.returncode, 2, empty_files.stderr)

        # --files without --ninja-file fails explicitly (rc=1).
        no_ninja = subprocess.run(
            [PY, str(ROOT / "port/tools/ce_static_lint.py"), "--files", "port/game/ce_hooks.cpp"],
            cwd=ROOT, text=True, capture_output=True, timeout=30,
        )
        self.assertEqual(no_ninja.returncode, 1, no_ninja.stdout + no_ninja.stderr)
        self.assertIn("--files requires --ninja-file", no_ninja.stderr)

        # Absolute paths and '..' traversal in --files must be rejected explicitly (not stripped into repo-relative paths).
        for bad_path in ("/port/game/ce_hooks.cpp", "../port/game/ce_hooks.cpp", "port/../port/game/ce_hooks.cpp"):
            with self.subTest(bad_path=bad_path):
                bad = subprocess.run(
                    [PY, str(ROOT / "port/tools/ce_static_lint.py"), "--ninja-file", "dummy.ninja", "--files", bad_path],
                    cwd=ROOT, text=True, capture_output=True, timeout=30,
                )
                self.assertEqual(bad.returncode, 1, bad.stdout + bad.stderr)
                self.assertIn("invalid --files path", bad.stderr)

    @unittest.skipUnless(_HAS_TIDY_ENV, "requires ninja and clang-tidy")
    def test_files_flag_rejects_unresolved_compdb_member(self):
        with tempfile.TemporaryDirectory(prefix="ce-lint-files-") as td:
            ninja_file = Path(td) / "build.ninja"
            ninja_file.write_text(
                "rule pcxx\n  command = clang++ -c $in -o $out\n"
                f"build a.o: pcxx {ROOT / 'port/game/ce_hooks.cpp'}\n",
                encoding="utf-8",
            )
            partial = subprocess.run(
                [
                    PY, str(ROOT / "port/tools/ce_static_lint.py"),
                    "--ninja-file", str(ninja_file),
                    "--files", "port/game/ce_hooks.cpp", "port/game/does_not_exist.cpp",
                ],
                cwd=ROOT, text=True, capture_output=True, timeout=60,
            )
            self.assertEqual(partial.returncode, 1, partial.stdout + partial.stderr)
            self.assertIn("port/game/does_not_exist.cpp", partial.stderr)


if __name__ == "__main__":
    unittest.main()
