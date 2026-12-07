#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Verify package.machine_paths() allows embedded public repository URLs even when the build user's home directory name
matches the public GitHub owner, while still catching POSIX/macOS/Windows machine paths and user@host strings.
No compiler, game files, or network required."""
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from urllib.parse import urlparse

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package  # noqa: E402


class MachinePathsTests(unittest.TestCase):
    @staticmethod
    def _public_owner() -> str:
        parts = urlparse(package.PUBLIC_REPO).path.strip("/").split("/")
        assert len(parts) == 2 and parts[0], f"unexpected PUBLIC_REPO: {package.PUBLIC_REPO!r}"
        return parts[0]

    @staticmethod
    def _write_blob(folder: Path, name: str, ascii_lines: list[str], utf16_lines: list[str] = ()) -> Path:
        chunks = [b"\x00" + line.encode("ascii") + b"\x00" for line in ascii_lines]
        chunks += [b"\x00\x00" + line.encode("utf-16-le") + b"\x00\x00" for line in utf16_lines]
        p = folder / name
        p.write_bytes(b"".join(chunks))
        return p

    def test_public_repo_urls_pass_when_home_user_matches_public_owner(self):
        owner = self._public_owner()
        home_dir = Path("/") / "home" / owner
        bare_repo = package.PUBLIC_REPO.removeprefix("https://")
        allowed_lines = [
            package.PUBLIC_REPO,
            f"{package.PUBLIC_REPO}/issues/new?template=bug_report.md&title=%s&body=%s",
            f"{package.PUBLIC_REPO}/releases/latest/download/ce-update-v2.json",
            f"{package.PUBLIC_REPO}/releases/download/",
            bare_repo,
            f"{bare_repo}/issues",
            f"Visit {package.PUBLIC_REPO} for updates.",
        ]
        with tempfile.TemporaryDirectory() as tmp:
            blob = self._write_blob(Path(tmp), "clean.bin", allowed_lines, utf16_lines=allowed_lines)
            with patch.object(package.Path, "home", return_value=home_dir), \
                 patch.dict(os.environ, {"BEA_PRIVATE_PATHS": ""}, clear=False):
                self.assertEqual([], package.machine_paths(blob))

    def test_machine_paths_and_user_at_host_still_fail_when_home_user_matches_public_owner(self):
        owner = self._public_owner()
        home_dir = Path("/") / "home" / owner
        posix_root = "/" + "home"
        macos_root = "/" + "Users"
        win_root = "C:\\" + "Users"
        win_fwd_root = "C:/" + "Users"
        bare_repo = package.PUBLIC_REPO.removeprefix("https://")

        leak_cases = {
            "posix home": f"{posix_root}/{owner}/secret",
            "macos home": f"{macos_root}/{owner}/secret",
            "windows backslash home": f"{win_root}\\{owner}\\foo",
            "windows forward home": f"{win_fwd_root}/{owner}/foo",
            "user at host": f"{owner}@buildhost",
            "prose user at host": f"built by {owner}@buildhost",
            "public url plus leaked path on same line": f"{package.PUBLIC_REPO} {posix_root}/{owner}/secret",
            "leaked home prefix before public url": f"{posix_root}/{owner}/{bare_repo}",
            "other repo under same owner": f"https://github.com/{owner}/other-repo",
            "prefixed repo name under same owner": f"{package.PUBLIC_REPO}-private",
        }
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with patch.object(package.Path, "home", return_value=home_dir), \
                 patch.dict(os.environ, {"BEA_PRIVATE_PATHS": ""}, clear=False):
                for label, line in leak_cases.items():
                    with self.subTest(encoding="ascii", leak=label):
                        blob = self._write_blob(root, "leak-ascii.bin", [line])
                        self.assertEqual([line], package.machine_paths(blob))
                    with self.subTest(encoding="utf16le", leak=label):
                        blob = self._write_blob(root, "leak-utf16.bin", [], utf16_lines=[line])
                        self.assertEqual([line], package.machine_paths(blob))

    def test_private_paths_and_other_home_users_still_fail(self):
        home_dir = Path("/") / "home" / "builder"
        posix_leak = "/" + "home" + "/builder/work/file.c"
        private_dir = "/custom-private-staging"
        with tempfile.TemporaryDirectory() as tmp:
            blob = self._write_blob(Path(tmp), "private.bin", [
                package.PUBLIC_REPO,
                posix_leak,
                f"{private_dir}/artifact.o",
                "builder@workstation",
            ])
            with patch.object(package.Path, "home", return_value=home_dir), \
                 patch.dict(os.environ, {"BEA_PRIVATE_PATHS": private_dir}, clear=False):
                found = package.machine_paths(blob)
                self.assertEqual(sorted([posix_leak, f"{private_dir}/artifact.o", "builder@workstation"]), found)


if __name__ == "__main__":
    unittest.main()
