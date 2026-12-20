#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exhaustive compiled C++ host truth-table proof for CE run-context & career policy predicates.

    python3 port/tools/ce_policy_truth_table_tests.py [-v]

Compiles the real refactored port/platform/common/ce.cpp + port/platform/common/ce_record_mode.h +
port/game/ce_policy.h via port/tools/test_cc.py (zero .cpp text scraping) for BOTH CE_VERSION defined
and CE_VERSION undefined, and verifies 100% equivalence against the exact pre-Wave-4C reference
predicates across:
  - 1,772,928 env combinations per build flavour (6^6 core env states over {unset, "", "0", "1", "10",
    "other"} x 38 hard-block patterns across all 6 hard-block env vars) x CE_VERSION on/off;
  - All 16 live-input combinations of PortCeMenus / PortCeProjectCareerAllowed / PortCeExtrasActive /
    require_extras, plus real fork() first-call latch and post-latch BEA_PORT_CE_LAYER=1 replay checks;
  - Five negative mutated-clause controls that MUST fail.
"""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PORT = ROOT / "port"
sys.path.insert(0, str(PORT / "tools"))
import test_cc  # noqa: E402

CE_CPP = PORT / "platform/common/ce.cpp"
DRIVER_CPP = PORT / "tools/tests/ce_policy_truth_table_driver.cpp"

SDL_STUB = """#pragma once
#include <stdint.h>
typedef uint64_t Uint64;
extern "C" {
Uint64 SDL_GetTicks(void);
bool SDL_OpenURL(const char *url);
}
"""


class CePolicyTruthTableTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="ce-policy-truth-")
        cls.root = Path(cls.tmp.name)
        sdl_dir = cls.root / "SDL3"
        sdl_dir.mkdir(parents=True, exist_ok=True)
        (sdl_dir / "SDL.h").write_text(SDL_STUB, encoding="utf-8")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def _compile(self, name: str, *, ce_version: bool, mutant: int = 0) -> Path:
        defines = ["CE_NETWORK_OFF=1"]
        if ce_version:
            defines.append('CE_VERSION="truth-table"')
        if mutant:
            defines.append(f"CE_TRUTH_MUTANT={mutant}")
        out = self.root / name
        return test_cc.compile_driver(
            [DRIVER_CPP, CE_CPP],
            out,
            include_dirs=[self.root, PORT / "platform/common", PORT / "game"],
            defines=defines,
            extra_flags=[
                "-O2",
                "-ffunction-sections",
                "-fdata-sections",
                "-Wl,--gc-sections",
                "-Wl,--wrap=getenv",
                "-Wno-unused-function",
                "-Wno-format-truncation",
            ],
            std="c++17",
            with_stubs=False,
        )

    def test_exhaustive_truth_table_ce_version_on_and_off(self):
        totals = {"env_cases": 0, "career_live_cases": 0, "fork_latch_cases": 0}
        for label, ce_on in (("ce-version-on", True), ("ce-version-off", False)):
            with self.subTest(flavour=label):
                exe = self._compile(f"truth-{label}", ce_version=ce_on)
                res = test_cc.run_driver(exe, timeout=60)
                self.assertEqual(0, res.returncode, f"{label} failed:\n{res.stdout}\n{res.stderr}")
                data = json.loads(res.stdout)
                self.assertTrue(data["ok"])
                self.assertEqual(ce_on, data["ce_version"])
                self.assertEqual(1_772_928, data["env_cases"])
                self.assertEqual(4_852_224, data["career_live_cases"])
                self.assertEqual(174, data["fork_latch_cases"])
                for k in totals:
                    totals[k] += data[k]
        print(
            f"\ntruth-table PASS: env_cases={totals['env_cases']} "
            f"career_live_cases={totals['career_live_cases']} "
            f"fork_latch_cases={totals['fork_latch_cases']} "
            f"(CE_VERSION on+off)"
        )

    def test_negative_mutated_clause_controls_must_fail(self):
        mutants = (
            (1, True, "BEA_PORT_CE_LAYER='10' exact-match mutation"),
            (2, True, "career predicate drops BEA_PORT_RECORD/BEA_PORT_TAPE fence under BEA_PORT_CE_LAYER=1"),
            (3, True, "BEA_LOCKSTEP_JOIN dropped from hard-block table"),
            (4, True, "CePolicyCareerFilesAllowed ignores require_extras"),
            (5, True, "BEA_PORT_RECORD_CE='10' prefix-match mutation"),
        )
        for mid, ce_on, desc in mutants:
            with self.subTest(mutant=mid, desc=desc):
                exe = self._compile(f"truth-mutant-{mid}", ce_version=ce_on, mutant=mid)
                res = test_cc.run_driver(exe, timeout=30)
                self.assertNotEqual(0, res.returncode, f"mutant {mid} ({desc}) unexpectedly passed!")
                self.assertIn("MISMATCH", res.stderr)


if __name__ == "__main__":
    unittest.main()
