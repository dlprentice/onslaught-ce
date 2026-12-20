#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Controls for run_suites.py and suites.tsv: the runner must be able to fail, and the table must list every suite once.

The runner cases start real child processes on authored suites in a temporary tree. No game, display, Wine or network.
"""
import csv
import hashlib
import io
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import run_suites

REPO = run_suites.ROOT

SUITES = {
    "good": "import unittest\nclass T(unittest.TestCase):\n    def test_a(self): pass\n    def test_b(self): pass\nunittest.main()\n",
    "bad": "import unittest\nclass T(unittest.TestCase):\n    def test_a(self): self.fail('authored')\nunittest.main()\n",
    "zero": "import unittest\nunittest.main(exit=False)\n",
    "skipped": ("import unittest\n@unittest.skip('authored')\nclass T(unittest.TestCase):\n    def test_a(self): pass\n"
                "    def test_b(self): pass\nunittest.main()\n"),
    "partial": ("import unittest\nclass T(unittest.TestCase):\n    def test_a(self): pass\n"
                "    @unittest.skip('authored')\n    def test_b(self): pass\nunittest.main()\n"),
    "plain": "print('checked')\n",
    "silent": "pass\n",
    "scriptred": "print('FAIL: authored check')\n",
    "scripttrace": "print('Traceback (most recent call last):')\nprint('  boom')\n",
    "hiddenred": ("import sys, unittest\nclass T(unittest.TestCase):\n    def test_a(self): self.fail('authored')\n"
                  "unittest.main(exit=False)\nsys.exit(0)\n"),
    "hiddenerr": ("import sys, unittest\nclass T(unittest.TestCase):\n    def test_a(self): raise RuntimeError('authored')\n"
                  "    def test_b(self): pass\nunittest.main(exit=False)\nsys.exit(0)\n"),
    "plainfail": "raise SystemExit(3)\n",
    "slow": "import time\ntime.sleep(30)\n",
    "args": "import sys\nprint('args checked')\nraise SystemExit(0 if sys.argv[1:] == ['one', 'two words'] else 4)\n",
    "fresh": ("import os, sys\nprint('paths checked')\nfresh, scratch = sys.argv[1], sys.argv[2]\n"
              "raise SystemExit(0 if not os.path.exists(fresh) and os.path.dirname(fresh) == scratch and os.path.isdir(scratch) else 5)\n"),
}


def authored_tree(root, rows):
    for name, body in SUITES.items():
        (root / f"{name}_tests.py").write_text(body)
    table = root / "suites.tsv"
    table.write_text("".join("\t".join(r) + "\n" for r in rows))
    return table


def run(root, rows, *extra):
    table = authored_tree(root, rows)
    out = root / "out"
    with patch.object(run_suites, "ROOT", root), redirect_stdout(io.StringIO()):
        code = run_suites.main(["--table", str(table), "--out", str(out), *extra])
    with open(out / "result.tsv", newline="") as stream:
        result = {r["suite"]: r for r in csv.DictReader(stream, delimiter="\t")}
    return code, result, out


def row(name, cls="release", needs="none", args="-", style="script", note="", timeout="-"):
    return [f"{name}_tests.py", style, args, needs, cls, timeout, note]


class JudgeTests(unittest.TestCase):
    def test_counts_sum_every_unittest_summary_and_read_skips(self):
        text = "Ran 3 tests in 0.1s\n\nOK (skipped=1)\nRan 2 tests in 0.1s\n\nFAILED (failures=1, skipped=1)\n"
        self.assertEqual((5, 2), run_suites.count_tests(text))
        self.assertIsNone(run_suites.count_tests("all checks passed\n"))

    def test_outcomes(self):
        ok = "Ran 4 tests in 0.1s\n\nOK\n"
        self.assertEqual(("pass", 4, 0), run_suites.judge(0, ok))
        self.assertEqual(("FAIL", 4, 0), run_suites.judge(1, ok))
        self.assertEqual("FAIL-zero-tests", run_suites.judge(0, "Ran 0 tests in 0.0s\n\nOK\n")[0])
        self.assertEqual("FAIL-all-skipped", run_suites.judge(0, "Ran 110 tests in 0.0s\n\nOK (skipped=110)\n")[0])
        self.assertEqual("pass", run_suites.judge(0, "Ran 110 tests in 0.0s\n\nOK (skipped=109)\n")[0])
        self.assertEqual(("pass-exit-only", None, None), run_suites.judge(0, "done\n"))
        self.assertEqual("FAIL", run_suites.judge(2, "usage: x\n")[0])

    def test_a_reported_failure_fails_whatever_the_exit_code(self):
        red = "F\n======\nFAIL: test_a (m.T.test_a)\n\nRan 2 tests in 0.1s\n\nFAILED (failures=1)\n"
        self.assertEqual("FAIL-reported", run_suites.judge(0, red)[0])
        self.assertEqual("FAIL-reported", run_suites.judge(0, "Ran 1 test in 0.1s\n\nFAILED (errors=1)\n")[0])
        self.assertEqual("FAIL-reported", run_suites.judge(0, "ERROR: test_a (m.T.test_a)\nRan 1 test in 0.1s\n\nOK\n")[0])
        self.assertEqual("FAIL", run_suites.judge(1, red)[0])
        self.assertEqual("pass", run_suites.judge(0, "a FAILED (word) mid-line\nRan 2 tests in 0.1s\n\nOK\n")[0],
                         "only a line that begins with the summary counts")

    def test_a_script_that_exits_zero_must_leave_a_clean_log(self):
        self.assertEqual("FAIL-no-output", run_suites.judge(0, "")[0])
        self.assertEqual("FAIL-no-output", run_suites.judge(0, " \n\n")[0])
        self.assertEqual("FAIL-reported", run_suites.judge(0, "FAIL: authored check\n")[0])
        self.assertEqual("FAIL-reported", run_suites.judge(0, "  ERROR parsing\n")[0])
        self.assertEqual("FAIL-reported", run_suites.judge(0, "Traceback (most recent call last):\n  boom\n")[0])
        self.assertEqual("pass-exit-only", run_suites.judge(0, "4 checks passed; no FAIL lines\n")[0])

    def test_ansi_colors_and_trailing_failures_and_malformed_blocks_never_pass(self):
        # Python 3.14 colorizes FAILED / OK (skipped=...) when FORCE_COLOR=1
        ansi_fail = "Ran 2 tests in 0.1s\n\n\x1b[31mFAILED\x1b[0m (failures=1)\n"
        ansi_skip = "Ran 2 tests in 0.1s\n\n\x1b[32mOK\x1b[0m (skipped=1)\n"
        ansi_all_skip = "Ran 2 tests in 0.1s\n\n\x1b[32mOK\x1b[0m (skipped=2)\n"
        self.assertEqual("FAIL-reported", run_suites.judge(0, ansi_fail)[0])
        self.assertEqual((2, 1), run_suites.count_tests(ansi_skip))
        self.assertEqual("FAIL-skipped", run_suites.judge(0, ansi_skip, strict_skips=True)[0])
        self.assertEqual("FAIL-all-skipped", run_suites.judge(0, ansi_all_skip)[0])
        # Trailing traceback/FAIL after a passing unittest summary must fail
        self.assertEqual("FAIL-reported", run_suites.judge(0, "Ran 1 test in 0.0s\n\nOK\nTraceback (most recent call last):\n  boom\n")[0])
        self.assertEqual("FAIL-reported", run_suites.judge(0, "Ran 1 test in 0.0s\n\nOK\nFAIL: late check\n")[0])
        # Ran N tests without a verdict line must fail
        self.assertEqual("FAIL-reported", run_suites.judge(0, "Ran 2 tests in 0.1s\n")[0])
        # A 0-test or all-skipped block cannot hide behind a later passing block
        self.assertEqual("FAIL-zero-tests", run_suites.judge(0, "Ran 0 tests in 0.0s\n\nOK\nRan 1 test in 0.0s\n\nOK\n")[0])
        self.assertEqual("FAIL-all-skipped", run_suites.judge(0, "Ran 2 tests in 0.0s\n\nOK (skipped=2)\nRan 1 test in 0.0s\n\nOK\n")[0])
        # environment() strips FORCE_COLOR and disables color
        with patch.dict("os.environ", {"FORCE_COLOR": "1"}):
            env = run_suites.environment()
            self.assertNotIn("FORCE_COLOR", env)
            self.assertEqual(env["NO_COLOR"], "1")
            self.assertEqual(env["PYTHON_COLORS"], "0")


class RunnerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="bea-run-suites-tests-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_a_good_suite_passes_and_every_row_is_recorded_with_its_log(self):
        code, result, out = run(self.root, [row("good")])
        self.assertEqual(0, code)
        got = result["good_tests.py"]
        self.assertEqual(("pass", "0", "2", "0"), (got["outcome"], got["exit"], got["tests"], got["skipped"]))
        self.assertEqual(hashlib.sha256(Path(got["log"]).read_bytes()).hexdigest(), got["log_sha256"])
        self.assertIn("good_tests.py", got["command"])

    def test_the_runner_fails_a_failing_suite_a_zero_test_suite_and_an_all_skipped_suite(self):
        rows = [row("good"), row("bad"), row("zero"), row("skipped"), row("plainfail")]
        code, result, _ = run(self.root, rows)
        self.assertEqual(1, code, "any failing suite makes the run exit non-zero")
        self.assertEqual("pass", result["good_tests.py"]["outcome"])
        self.assertEqual("FAIL", result["bad_tests.py"]["outcome"])
        self.assertEqual("FAIL-zero-tests", result["zero_tests.py"]["outcome"])
        self.assertEqual("FAIL-all-skipped", result["skipped_tests.py"]["outcome"])
        self.assertEqual("FAIL", result["plainfail_tests.py"]["outcome"])
        self.assertEqual("3", result["plainfail_tests.py"]["exit"])

    def test_zero_tests_and_all_skipped_suites_do_exit_zero_so_only_the_count_can_fail_them(self):
        authored_tree(self.root, [])
        for name in ("zero", "skipped"):
            child = subprocess.run([sys.executable, "-B", str(self.root / f"{name}_tests.py")], capture_output=True,
                                   cwd=self.root)
            self.assertEqual(0, child.returncode, name)
        code, result, _ = run(self.root, [row("zero"), row("skipped")])
        self.assertEqual(1, code)
        self.assertEqual({"FAIL-zero-tests", "FAIL-all-skipped"}, {r["outcome"] for r in result.values()})

    def test_a_unittest_run_that_reports_failure_and_exits_zero_is_recorded_as_a_failure(self):
        child = subprocess.run([sys.executable, "-B", "-c", SUITES["hiddenred"]], capture_output=True, cwd=self.root)
        self.assertEqual(0, child.returncode, "the control exits 0 after a failing test")
        code, result, _ = run(self.root, [row("hiddenred"), row("hiddenerr")])
        self.assertEqual(1, code)
        self.assertEqual({"FAIL-reported"}, {r["outcome"] for r in result.values()})
        self.assertEqual({"0"}, {r["exit"] for r in result.values()})

    def test_a_script_with_no_output_or_a_printed_failure_is_not_a_pass(self):
        code, result, _ = run(self.root, [row("silent"), row("scriptred"), row("scripttrace"), row("plain")])
        self.assertEqual(1, code)
        self.assertEqual("FAIL-no-output", result["silent_tests.py"]["outcome"])
        self.assertEqual("FAIL-reported", result["scriptred_tests.py"]["outcome"])
        self.assertEqual("FAIL-reported", result["scripttrace_tests.py"]["outcome"])
        self.assertEqual("pass-exit-only", result["plain_tests.py"]["outcome"])

    def test_a_release_suite_that_was_not_run_makes_the_run_exit_three_but_an_optional_one_does_not(self):
        code, result, _ = run(self.root, [row("good"), row("plain", needs="wine")], "--allow", "none")
        self.assertEqual(3, code, "an incomplete release table is not a clean run")
        self.assertEqual("not-run", result["plain_tests.py"]["outcome"])
        with tempfile.TemporaryDirectory(prefix="bea-run-suites-tests-") as other:
            code, _, _ = run(Path(other), [row("good"), row("plain", cls="optional", needs="wine")], "--class", "release,optional",
                             "--allow", "none")
            self.assertEqual(0, code)

    def test_a_failure_outranks_an_incomplete_table(self):
        code, _, _ = run(self.root, [row("bad"), row("plain", needs="wine")], "--allow", "none")
        self.assertEqual(1, code)

    def test_a_partly_skipped_suite_passes_and_a_suite_without_a_count_is_marked_exit_only(self):
        code, result, _ = run(self.root, [row("partial"), row("plain")])
        self.assertEqual(0, code)
        self.assertEqual(("pass", "2", "1"), tuple(result["partial_tests.py"][k] for k in ("outcome", "tests", "skipped")))
        self.assertEqual("pass-exit-only", result["plain_tests.py"]["outcome"])
        self.assertEqual("", result["plain_tests.py"]["tests"])

    def test_strict_skips_fails_a_partly_skipped_suite(self):
        code, result, _ = run(self.root, [row("good"), row("partial")], "--strict-skips")
        self.assertEqual(1, code)
        self.assertEqual("pass", result["good_tests.py"]["outcome"])
        self.assertEqual(("FAIL-skipped", "2", "1"), tuple(result["partial_tests.py"][k] for k in ("outcome", "tests", "skipped")))

    def test_a_timeout_is_a_failure_and_a_row_can_carry_its_own_limit(self):
        code, result, _ = run(self.root, [row("slow")], "--timeout", "1")
        self.assertEqual(1, code)
        self.assertEqual(("FAIL-timeout", "TIMEOUT"), (result["slow_tests.py"]["outcome"], result["slow_tests.py"]["exit"]))

    def test_a_row_limit_overrides_the_default(self):
        code, result, _ = run(self.root, [row("slow", timeout="1")], "--timeout", "600")
        self.assertEqual("FAIL-timeout", result["slow_tests.py"]["outcome"])

    def test_unmet_needs_are_not_run_and_never_pass(self):
        rows = [row("good", needs="wine+deps"), row("bad", needs="game"), row("plain", needs="deps")]
        with patch.dict(run_suites.os.environ, {"BEA_PORT_DATA": "/authored"}):
            code, result, _ = run(self.root, rows, "--allow", "none,deps")
        self.assertEqual(3, code, "release rows were not run")
        self.assertEqual("not-run", result["good_tests.py"]["outcome"])
        self.assertIn("wine", result["good_tests.py"]["command"])
        self.assertEqual("not-run", result["bad_tests.py"]["outcome"], "an unallowed need is not run, even for a suite that would fail")
        self.assertEqual("", result["good_tests.py"]["log"])
        self.assertEqual("pass-exit-only", result["plain_tests.py"]["outcome"], "an allowed and met need runs")

    def test_an_allowed_need_whose_input_is_missing_is_not_run(self):
        env = dict(run_suites.os.environ)
        for name in ("BEA_PORT_DATA", "BEA_GAME_DIR", "BEA_SUITE_MIRROR", "BEA_LAUNCHER"):
            env.pop(name, None)
        with patch.dict(run_suites.os.environ, env, clear=True):
            code, result, _ = run(self.root, [row("bad", needs="deps"), row("good", needs="game"), row("plain", needs="mirror"),
                                              row("zero", needs="launcher")],
                                  "--allow", "none,deps,game,mirror,launcher")
        self.assertEqual(3, code)
        self.assertEqual({"not-run"}, {r["outcome"] for r in result.values()})

    def test_classes_select_and_quarantined_runs_only_when_asked(self):
        rows = [row("good"), row("bad", cls="quarantined", note="authored red"), row("zero", cls="optional")]
        _, result, _ = run(self.root, rows)
        self.assertEqual({"good_tests.py"}, set(result))

    def test_arguments_are_split_like_a_shell_and_scratch_is_filled(self):
        code, result, _ = run(self.root, [row("args", args="one 'two words'")])
        self.assertEqual(0, code)
        self.assertEqual("pass-exit-only", result["args_tests.py"]["outcome"])

    def test_scratch_exists_and_fresh_is_a_name_inside_it_that_does_not(self):
        code, result, _ = run(self.root, [row("fresh", args="{fresh} {scratch}")])
        self.assertEqual(0, code, result)

    def test_a_used_output_folder_is_refused(self):
        table = authored_tree(self.root, [row("good")])
        out = self.root / "out"
        out.mkdir()
        (out / "old").write_text("x")
        with patch.object(run_suites, "ROOT", self.root), redirect_stdout(io.StringIO()):
            self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(out)]))

    def test_parallel_jobs_records_every_suite_and_rejects_nonpositive_jobs(self):
        rows = [row("good"), row("partial"), row("plain"), row("args", args="one 'two words'"),
                row("fresh", args="{fresh} {scratch}")]
        code, result, _ = run(self.root, rows, "--jobs", "4")
        self.assertEqual(0, code)
        self.assertEqual(5, len(result))
        for name, got in result.items():
            self.assertIn(got["outcome"], ("pass", "pass-exit-only"), name)
            self.assertEqual(hashlib.sha256(Path(got["log"]).read_bytes()).hexdigest(), got["log_sha256"])
        with tempfile.TemporaryDirectory(prefix="bea-run-suites-tests-") as other:
            code, result, _ = run(Path(other), [row("good"), row("bad"), row("plain", needs="wine")], "--allow", "none", "--jobs", "2")
            self.assertEqual(1, code)
            self.assertEqual("pass", result["good_tests.py"]["outcome"])
            self.assertEqual("FAIL", result["bad_tests.py"]["outcome"])
            self.assertEqual("not-run", result["plain_tests.py"]["outcome"])
        with tempfile.TemporaryDirectory(prefix="bea-run-suites-tests-") as other:
            table = authored_tree(Path(other), [row("good")])
            with patch.object(run_suites, "ROOT", Path(other)), redirect_stdout(io.StringIO()):
                self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(Path(other) / "out"), "--jobs", "0"]))

    def test_rejects_unknown_class_unmatched_only_and_empty_selection(self):
        table = authored_tree(self.root, [row("good")])
        with patch.object(run_suites, "ROOT", self.root), redirect_stdout(io.StringIO()):
            self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(self.root / "o1"), "--class", "relase"]))
            self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(self.root / "o2"), "--only", "does_not_exist"]))
            self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(self.root / "o3"), "--class", "optional"]))
            self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(self.root / "o4"), "--only"]))
            self.assertEqual(2, run_suites.main(["--table", str(table), "--out", str(self.root / "o5"), "--only", ""]))

    def test_judge_rejects_malformed_ok_modifiers_timing_and_script_skip_under_strict(self):
        self.assertEqual(("FAIL-reported", 2, 0), run_suites.judge(0, "Ran 2 tests in 0.01s\n\nOK (errors=1)\n"))
        self.assertEqual(("FAIL-reported", 2, 0), run_suites.judge(0, "Ran 2 tests in 0.01s\n\nOK (failures=1)\n"))
        self.assertEqual(("FAIL-reported", 2, 0), run_suites.judge(0, "Ran 2 tests in 0.01s\n\nOK (unexpected successes=1)\n"))
        self.assertEqual(("FAIL-zero-tests", 0, 0), run_suites.judge(0, "Ran 2 tests in nope\n\nOK\n"))
        self.assertEqual(("FAIL-zero-tests", 0, 0), run_suites.judge(0, "Ran 2 tests\n"))
        self.assertEqual(("FAIL-zero-tests", 2, 0), run_suites.judge(0, "Ran 2 tests in 0.01s\n\nOK\nRan 0 tests in 0.00s\n"))
        self.assertEqual(("FAIL-skipped", None, None),
                         run_suites.judge(0, "skipped: no inputs available\n", strict_skips=True))
        self.assertEqual(("FAIL-skipped", 1, 0),
                         run_suites.judge(0, "skipped: no inputs\nRan 1 test in 0.01s\n\nOK\n", strict_skips=True))
        self.assertEqual(("pass-exit-only", None, None),
                         run_suites.judge(0, "skipped: no inputs available\n", strict_skips=False))
        self.assertEqual(("FAIL-skipped", None, None),
                         run_suites.judge(0, "SKIP: missing optional fixture\n", strict_skips=True))
        self.assertEqual(("pass-exit-only", None, None),
                         run_suites.judge(0, "SKIP: missing optional fixture\n", strict_skips=False))
        for skip_line in (
            "[SKIP] prerequisite unavailable\n",
            "SKIP: missing optional fixture\n",
            "skipped=1\n",
            "SKIP=1\n",
            "skipped 1 test\n",
            "skip missing tool\n",
            "SKIPPED\n",
        ):
            with self.subTest(skip_line=skip_line.strip()):
                self.assertEqual(("FAIL-skipped", 1, 0),
                                 run_suites.judge(0, skip_line + "Ran 1 test in 0.01s\n\nOK\n", strict_skips=True))
                self.assertEqual(("FAIL-skipped", None, None),
                                 run_suites.judge(0, skip_line, strict_skips=True))
        # Clean zero-skip counters and prose must NOT false-fail under --strict-skips or crash regexes.
        for clean_line in (
            "skip=0\n",
            "skipped=0\n",
            "SKIP=0\n",
            "skipped: 0\n",
            "skip: 0\n",
            "skip 0\n",
            "skipped 0 tests\n",
            "PASS: Segmentation fault regression fixed\n",
        ):
            with self.subTest(clean_line=clean_line.strip()):
                self.assertEqual(("pass", 1, 0),
                                 run_suites.judge(0, clean_line + "Ran 1 test in 0.01s\n\nOK\n",
                                                  strict_skips=True, forbid_exit_only=True))
                self.assertEqual(("pass-exit-only", None, None),
                                 run_suites.judge(0, clean_line, strict_skips=True))
        # Real compiler/runtime sanitizer, crash, C assert, shell crash, and FAILED: lines fail even with exit 0
        for bad_line in (
            "==12345==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x0\n",
            "==12345==AddressSanitizer:DEADLYSIGNAL\n",
            "SUMMARY: AddressSanitizer: heap-buffer-overflow foo.cpp:12\n",
            "foo.cpp:12:5: runtime error: signed integer overflow: 2147483647 + 1\n",
            "foo.cpp:42: runtime error: signed integer overflow\n",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior foo.cpp:12:5\n",
            "driver: foo.cpp:12: int main(): Assertion 'x == 1' failed.\n",
            "driver: foo.cpp:12: int main(): Assertion `p && \"msg\"' failed.\n",
            "Fatal Python error: Segmentation fault\n",
            "/bin/sh: 1: Segmentation fault (core dumped)\n",
            "/bin/sh: 1: Aborted (core dumped)\n",
            "bash: line 1: 12345 Segmentation fault (core dumped)\n",
            "sh: line 1: 12345 Aborted (core dumped)\n",
            "sh: line 3: 98765 Bus error (core dumped)\n",
            "sh: line 4: 98765 Floating point exception (core dumped)\n",
            "AssertionError: bad state\n",
            "Segmentation fault (core dumped)\n",
            "Aborted (core dumped)\n",
            "FAILED: custom check\n",
        ):
            with self.subTest(bad_line=bad_line.strip()):
                self.assertEqual("FAIL-reported", run_suites.judge(0, "Ran 1 test in 0.01s\n\nOK\n" + bad_line)[0])
                self.assertEqual("FAIL-reported", run_suites.judge(0, "checks ok\n" + bad_line)[0])
        # --forbid-exit-only rejects pass-exit-only scripts without changing default behavior
        self.assertEqual(("FAIL-exit-only", None, None),
                         run_suites.judge(0, "all checks passed\n", forbid_exit_only=True))
        code, result, _ = run(self.root, [row("good"), row("plain")], "--forbid-exit-only")
        self.assertEqual(1, code)
        self.assertEqual("pass", result["good_tests.py"]["outcome"])
        self.assertEqual("FAIL-exit-only", result["plain_tests.py"]["outcome"])

    def test_timeout_kills_sigterm_ignoring_grandchild_before_returning(self):
        import os
        import time
        pid_file = self.root / "grandchild.pid"
        suite_path = self.root / "port/tools/spawn_stubborn_tests.py"
        suite_path.parent.mkdir(parents=True, exist_ok=True)
        suite_path.write_text(
            "import signal, subprocess, sys, time\n"
            f"pid_file = {str(pid_file)!r}\n"
            "child = subprocess.Popen([sys.executable, '-c', "
            "\"import os, signal, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); "
            "open(\" + repr(pid_file) + \", 'w').write(str(os.getpid())); time.sleep(60)\"])\n"
            "signal.signal(signal.SIGTERM, lambda s, f: sys.exit(0))\n"
            "time.sleep(60)\n"
        )
        table = self.root / "port/tools/suites.tsv"
        table.write_text(
            "port/tools/spawn_stubborn_tests.py\tscript\t-\tnone\trelease\t1\t-\n"
        )
        out = self.root / "out-stubborn"
        with patch.object(run_suites, "ROOT", self.root), redirect_stdout(io.StringIO()):
            code = run_suites.main(["--table", str(table), "--out", str(out)])
        self.assertEqual(1, code)
        self.assertTrue(pid_file.is_file(), "grandchild started before timeout")
        gpid = int(pid_file.read_text().strip())
        # Give the kernel a tiny moment to reap the SIGKILLed grandchild, then verify it is dead.
        alive = True
        for _ in range(20):
            try:
                os.kill(gpid, 0)
            except ProcessLookupError:
                alive = False
                break
            time.sleep(0.05)
        self.assertFalse(alive, f"SIGTERM-ignoring grandchild pid {gpid} survived process-group timeout kill")

    def test_parallel_sigterm_cancels_queued_and_kills_all_active_process_groups(self):
        import os
        import signal
        import time
        pid_dir = self.root / "pids"
        pid_dir.mkdir(parents=True, exist_ok=True)
        rows = []
        for idx in range(4):
            rel = f"port/tools/slow_{idx}_tests.py"
            suite_path = self.root / rel
            suite_path.parent.mkdir(parents=True, exist_ok=True)
            pfile = pid_dir / f"s{idx}.pids"
            grandchild_code = (
                "import os, signal, sys, time; "
                "signal.signal(signal.SIGTERM, signal.SIG_IGN); "
                "open(sys.argv[1], 'w').write(f'{sys.argv[2]} {os.getpid()}\\n'); "
                "time.sleep(60)"
            )
            suite_path.write_text(
                "import os, signal, subprocess, sys, time\n"
                f"pfile = {str(pfile)!r}\n"
                f"gcode = {grandchild_code!r}\n"
                "child = subprocess.Popen([sys.executable, '-c', gcode, pfile, str(os.getpid())])\n"
                "signal.signal(signal.SIGTERM, lambda s, f: sys.exit(0))\n"
                "time.sleep(60)\n"
            )
            rows.append(f"{rel}\tscript\t-\tnone\trelease\t60\t-\n")
        table = self.root / "port/tools/suites.tsv"
        table.write_text("".join(rows))
        out = self.root / "out-sigterm-j2"
        # Run run_suites.py in a real child process with ROOT redirected to self.root so we can send SIGTERM.
        launcher = (
            "import pathlib, sys\n"
            f"sys.path.insert(0, {str(REPO / 'port/tools')!r})\n"
            "import run_suites\n"
            f"run_suites.ROOT = pathlib.Path({str(self.root)!r})\n"
            f"sys.exit(run_suites.main(['--table', {str(table)!r}, '--out', {str(out)!r}, '--jobs', '2']))\n"
        )
        proc = subprocess.Popen([sys.executable, "-c", launcher], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                ready = [p for p in pid_dir.glob("*.pids") if len(p.read_text().split()) == 2]
                if len(ready) >= 2:
                    break
                time.sleep(0.05)
            self.assertGreaterEqual(len(list(pid_dir.glob("*.pids"))), 2, "two parallel suites should be active before SIGTERM")
            t_sig = time.monotonic()
            proc.send_signal(signal.SIGTERM)
            proc.communicate(timeout=15)
            elapsed = time.monotonic() - t_sig
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate(timeout=5)
        self.assertNotEqual(0, proc.returncode, "SIGTERM must terminate run_suites with non-zero exit")
        self.assertLess(elapsed, 8.0, f"SIGTERM teardown stalled on cancelled futures ({elapsed:.2f}s)")
        # Give any newly queued/cancelled worker a brief moment, then verify ZERO child or grandchild PIDs survived
        # and that the 2 queued suites did not both start and leak after cancellation.
        time.sleep(0.2)
        seen_files = sorted(pid_dir.glob("*.pids"))
        self.assertLessEqual(len(seen_files), 2, f"queued suites started after SIGTERM: {[p.name for p in seen_files]}")
        for pfile in seen_files:
            for tok in pfile.read_text().split():
                pid = int(tok)
                alive = True
                for _ in range(20):
                    try:
                        os.kill(pid, 0)
                    except ProcessLookupError:
                        alive = False
                        break
                    time.sleep(0.05)
                self.assertFalse(alive, f"child/grandchild pid {pid} from {pfile.name} survived -j 2 SIGTERM")


class TableTests(unittest.TestCase):
    def test_two_tables_may_not_list_the_same_suite(self):
        with tempfile.TemporaryDirectory(prefix="bea-run-suites-tests-") as temp:
            one, two = Path(temp) / "1.tsv", Path(temp) / "2.tsv"
            one.write_text("a_tests.py\tscript\t-\tnone\trelease\t-\t\n")
            two.write_text("a_tests.py\tscript\t-\tnone\toptional\t-\t\n")
            with self.assertRaises(ValueError):
                run_suites.read_tables([one, two])

    def test_the_tables_list_every_tracked_suite_exactly_once(self):
        tracked = subprocess.run(["git", "-C", str(REPO), "ls-files", "*_tests.py"], capture_output=True, text=True,
                                 check=True).stdout.split()
        port = [r["path"] for r in run_suites.read_table(run_suites.TABLE)]
        self.assertEqual(sorted(p for p in tracked if p.startswith("port/")), sorted(port))
        listed = port
        if run_suites.TOOLS_TABLE.exists():      # the exported tree has no tools/ and no second table
            tools = [r["path"] for r in run_suites.read_table(run_suites.TOOLS_TABLE)]
            self.assertEqual(sorted(p for p in tracked if p.startswith("tools/")), sorted(tools))
            listed = port + tools
        self.assertEqual(len(listed), len(set(listed)))
        self.assertEqual(sorted(tracked), sorted(listed), "a suite outside port/ and tools/ has no table")

    def test_every_quarantine_and_witness_has_a_reason_and_a_bad_row_is_refused(self):
        for r in run_suites.read_tables(run_suites.default_tables()):
            if r["class"] in ("quarantined", "witness"):
                self.assertTrue(r["note"].strip(), r["path"])
        with tempfile.TemporaryDirectory(prefix="bea-run-suites-tests-") as temp:
            table = Path(temp) / "t.tsv"
            for bad in ("a_tests.py\tscript\t-\tnone\tquarantined\t-\t\n", "a_tests.py\tscript\t-\tnone\tmystery\t-\tx\n",
                        "a_tests.py\tscript\t-\tmagic\trelease\t-\t\n", "a_tests.py\tscript\t-\tnone\n",
                        "a_tests.py\tscript\t-\tnone\trelease\tsoon\t\n",
                        "a_tests.py\tscript\t-\tnone\trelease\t-\t\na_tests.py\tscript\t-\tnone\trelease\t-\t\n"):
                table.write_text(bad)
                with self.assertRaises(ValueError, msg=bad):
                    run_suites.read_table(table)

    def test_module_style_suites_are_exactly_the_tools_files_that_import_the_tools_package(self):
        import re
        for r in run_suites.read_tables(run_suites.default_tables()):
            text = (REPO / r["path"]).read_text(errors="replace")
            wants = bool(re.search(r"^\s*(from tools\b|import tools\b)", text, re.M)) and r["path"].startswith("tools/")
            self.assertEqual(wants, r["style"] == "module", r["path"])


if __name__ == "__main__":
    unittest.main()
