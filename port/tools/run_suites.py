#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the suites that port/tools/suites.tsv lists, one process each, and record what each one did.

    python3 port/tools/run_suites.py --out DIR [--class release,optional] [--allow none,deps,game] [--only SUBSTRING ...]

The tables (port/tools/suites.tsv for port/, tools/suites.tsv for the repository tools) list every *_tests.py: path, how to start it (`script`, or `module`
for the tools/ files that import `tools.`), extra arguments, what it needs, its class, a time limit in seconds (`-` for the
--timeout default) and a note. Classes: release (gates the shipped build), optional (a suite the shipped build does not
depend on, such as the unfinished multiplayer line or decompilation tooling), witness (reproduces a defect against frozen
input and is not a pass or fail suite) and quarantined (known red or unrunnable; the note says why).

`needs` is `none`, or `+`-joined tokens: deps (the dependency cache, BEA_PORT_DATA), game (BEA_GAME_DIR, an isolated
game-data copy), mirror (BEA_SUITE_MIRROR), launcher (BEA_LAUNCHER: a launcher built with build.build_launcher), clone (a local bare clone of the
public release tags for updater_v2_tests), venv (local-data/venv's Python, or BEA_VENV_PYTHON), wine, xvfb, bwrap, vm and
fixture (an input this tree does not hold). A suite whose needs are not all in --allow is recorded as not-run, never as a pass.

Arguments may use {repo}, {data} (BEA_PORT_DATA), {game} (BEA_GAME_DIR), {mirror} (BEA_SUITE_MIRROR: the src folder of a
generated mirror, see premirror.py) {scratch} (a folder per suite under OUT/scratch, made for it) and {fresh} (a name inside that folder
that does not exist yet, for suites that insist on creating their own output folder).

Every row of OUT/result.tsv is written after its log is closed and carries the commit, the command, the exit code, the
seconds, the parsed unittest counts and the log's SHA-256, so a row and its log cannot come from different runs. A suite
fails when it exits non-zero, times out, ran zero tests or skipped every test it ran. A suite that is not a unittest run and
exits 0 is recorded as pass-exit-only: nothing in its output says how many checks ran, so that row is exit-code evidence and
nothing more (it must still leave a log, and a log line that begins with FAIL, FAILED, ERROR or a traceback fails it). A unittest
log whose summary says FAILED fails the suite whatever its exit code. Exit codes: 0 every selected suite passed, 1 a suite
failed, 3 nothing failed but a release-class suite was not run (a need not in --allow, or an input missing): the release table
is then incomplete. Output text is never copied into the
table: logs stay in OUT (private, ignored local-data) and a row keeps counts only. Run it inside the machine's heavy-job
wrappers (memory scope, heavy slot); it starts one suite at a time.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed, wait
import hashlib
import os
import re
import shlex
import signal
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TABLE = Path(__file__).resolve().with_name("suites.tsv")        # the port's suites; exported with port/
TOOLS_TABLE = ROOT / "tools/suites.tsv"                          # the repository tools' suites; present only where tools/ is
CLASSES = ("release", "optional", "witness", "quarantined")
NEEDS = ("none", "deps", "game", "mirror", "launcher", "clone", "venv", "wine", "xvfb", "bwrap", "vm", "fixture")
STYLES = ("script", "module")
COLUMNS = ("path", "style", "args", "needs", "class", "timeout", "note")
RESULT_COLUMNS = ("suite", "outcome", "exit", "seconds", "tests", "skipped", "commit", "command", "log_sha256", "log")


def default_tables():
    return [TABLE] + ([TOOLS_TABLE] if TOOLS_TABLE.exists() else [])


def read_tables(paths):
    rows = []
    for path in paths:
        rows += read_table(path)
    paths_seen = [r["path"] for r in rows]
    if len(paths_seen) != len(set(paths_seen)):
        raise ValueError("a suite is listed in two tables")
    return rows


def read_table(path=TABLE):
    rows = []
    for number, line in enumerate(Path(path).read_text().splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        cells = line.split("\t")
        if len(cells) != len(COLUMNS):
            raise ValueError(f"{path}:{number}: {len(cells)} columns, expected {len(COLUMNS)}")
        row = dict(zip(COLUMNS, cells))
        needs = row["needs"].split("+")
        if row["class"] not in CLASSES or row["style"] not in STYLES or any(n not in NEEDS for n in needs):
            raise ValueError(f"{path}:{number}: unknown class, style or need in {row['path']}")
        if row["class"] in ("witness", "quarantined") and not row["note"].strip():
            raise ValueError(f"{path}:{number}: {row['class']} suite {row['path']} has no reason")
        if row["timeout"] != "-" and not row["timeout"].isdigit():
            raise ValueError(f"{path}:{number}: timeout must be seconds or -")
        row["needs"] = needs
        rows.append(row)
    paths = [r["path"] for r in rows]
    if len(paths) != len(set(paths)):
        raise ValueError(f"{path}: a suite is listed twice")
    return rows


ANSI_RX = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
RAN_LINE_RX = re.compile(r"^Ran (\d+) tests? in \d+(?:\.\d+)?s\s*$", re.M)
MALFORMED_RAN_RX = re.compile(r"^Ran \d+ tests?\b", re.M)
VERDICT_LINE_RX = re.compile(r"^(OK|FAILED)(?: \(([^)]*)\))?\s*$", re.M)
OK_MODIFIER_RX = re.compile(r"^(?:skipped|expected failures)=\d+$")
SKIPPED_SCRIPT_RX = re.compile(
    r"^.*\bskipped:\s+no\s+inputs\b|"
    r"^\s*\[\s*SKIP(?:PED)?\s*\](?:\s|$|:|-)|"
    r"^\s*SKIP(?:PED)?\s*(?:"
    r"=\s*(?!0(?:\s|,|$))\S+|"
    r":\s*(?!0(?:\s*(?:tests?|cases?|suites?)?(?:\s|,|$)))\S|"
    r":\s*$|"
    r"\s+(?!0(?:\s*(?:tests?|cases?|suites?)?(?:\s|,|$)))\S|"
    r"\s*$)",
    re.I | re.M,
)


def strip_ansi(text):
    """Remove ANSI SGR/CSI escape sequences (such as Python 3.14 unittest color output)."""
    return ANSI_RX.sub("", text)


def parse_unittest_blocks(text):
    """Parse every unittest summary block into [(ran, verdict, skipped), ...], or None if none found.

    A `Ran N tests` line with malformed timing, missing verdict, or disallowed modifiers inside `OK (...)`
    (such as `OK (errors=1)`) records verdict=None so judge() rejects it."""
    clean = strip_ansi(text)
    raw_matches = list(MALFORMED_RAN_RX.finditer(clean))
    if not raw_matches:
        return None
    blocks = []
    for idx, rm in enumerate(raw_matches):
        line_end = clean.find("\n", rm.start())
        line_text = clean[rm.start():] if line_end < 0 else clean[rm.start():line_end]
        m = RAN_LINE_RX.match(line_text)
        if m is None:
            blocks.append((0, None, 0))
            continue
        ran = int(m.group(1))
        end = raw_matches[idx + 1].start() if idx + 1 < len(raw_matches) else len(clean)
        tail = clean[rm.start() + len(line_text):end]
        vm = VERDICT_LINE_RX.search(tail)
        if vm is None:
            blocks.append((ran, None, 0))
            continue
        verdict = vm.group(1)
        group = (vm.group(2) or "").strip()
        if verdict == "OK" and group:
            parts = [p.strip() for p in group.split(",")]
            if not parts or any(not OK_MODIFIER_RX.match(p) for p in parts):
                blocks.append((ran, None, 0))
                continue
        skipped = sum(int(n) for n in re.findall(r"skipped=(\d+)", group))
        blocks.append((ran, verdict, skipped))
    return blocks


def count_tests(text):
    """Sum the unittest summaries in a log: (ran, skipped), or None when the log holds no unittest summary."""
    blocks = parse_unittest_blocks(text)
    if not blocks:
        return None
    return sum(r for r, _v, _s in blocks), sum(s for _r, _v, s in blocks)


FAILED_SUMMARY = re.compile(r"^FAILED(?:\s*$|\s*\(|\s*:)", re.M)
FAILED_CASE = re.compile(r"^(?:FAIL|ERROR): \S+ \(", re.M)
SCRIPT_FAILURE = re.compile(
    r"(?:^\W*(?:(?:FAIL|FAILED|ERROR)\b|Traceback \(most recent call last\)|"
    r"AssertionError\b|AddressSanitizer\b|UndefinedBehaviorSanitizer\b)|"
    r"(?:^\W*|^Fatal Python error:\s+|"
    r"(?:^|\S+/(?:ba|da|z)?sh|^sh):\s+\d+:\s+(?:\d+\s+)?|"
    r": line \d+:\s+\d+\s+)(?:Segmentation fault|Aborted|Bus error|Floating point exception)\b|"
    r"==\d+==\s*(?:ERROR:\s*)?\w+Sanitizer\b|"
    r"^SUMMARY:\s*\w+Sanitizer:|"
    r":\d+(?::\d+)?:\s*runtime error:\s|"
    r"\bAssertion\s+[`'\x22][^\n]+['\x22]\s+failed\.)",
    re.M,
)


def judge(exit_code, text, *, strict_skips=False, forbid_exit_only=False):
    """Outcome of one finished suite from its exit code and its log: (outcome, ran, skipped).

    The exit code alone never passes a suite: ANSI color codes are stripped first, a unittest log that says FAILED
    (or names a failed case, or leaves a Ran block without a verdict, or emits a trailing traceback/FAIL line) fails
    whatever the exit code, because unittest.main(exit=False) followed by sys.exit(0) hides a red run. Each unittest
    summary block is also validated independently (a 0-test or all-skipped block cannot hide behind another block)."""
    clean = strip_ansi(text)
    blocks = parse_unittest_blocks(clean)
    counts = (sum(r for r, _v, _s in blocks), sum(s for _r, _v, s in blocks)) if blocks else None
    ran, skipped = counts if counts else (None, None)
    if exit_code != 0:
        return "FAIL", ran, skipped
    if FAILED_SUMMARY.search(clean) or FAILED_CASE.search(clean):
        return "FAIL-reported", ran, skipped
    if SCRIPT_FAILURE.search(clean):
        return "FAIL-reported", ran, skipped
    if blocks is None:
        if not clean.strip():
            return "FAIL-no-output", None, None
        if strict_skips and SKIPPED_SCRIPT_RX.search(clean):
            return "FAIL-skipped", None, None
        if forbid_exit_only:
            return "FAIL-exit-only", None, None
        return "pass-exit-only", None, None
    for b_ran, b_verdict, b_skipped in blocks:
        if b_verdict is None:
            return ("FAIL-zero-tests" if b_ran == 0 else "FAIL-reported"), ran, skipped
        if b_ran == 0:
            return "FAIL-zero-tests", ran, skipped
        if b_verdict != "OK":
            return "FAIL-reported", ran, skipped
        if b_skipped >= b_ran:
            return "FAIL-all-skipped", ran, skipped
        if strict_skips and b_skipped > 0:
            return "FAIL-skipped", ran, skipped
    if strict_skips and SKIPPED_SCRIPT_RX.search(clean):
        return "FAIL-skipped", ran, skipped
    return "pass", ran, skipped


def commit_id():
    head = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    dirty = subprocess.run(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"],
                           capture_output=True, text=True).stdout.strip()
    return head + ("+dirty" if dirty else "")


def environment():
    env = dict(os.environ, BEA_REPORT_NO_OPEN="1", BROWSER="/bin/true", SDL_AUDIO_DRIVER="dummy",
               PYTHONDONTWRITEBYTECODE="1", NO_COLOR="1", PYTHON_COLORS="0")
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "FORCE_COLOR"):
        env.pop(name, None)
    return env


def command_for(row, out, env, python):
    path = row["path"]
    if row["style"] == "module":
        base = [python, "-B", "-m", "unittest", path[:-3].replace("/", ".")]
    else:
        base = [python, "-B", path]
    scratch = out / "scratch" / path.replace("/", "__")
    fill = {"repo": str(ROOT), "data": env.get("BEA_PORT_DATA", ""), "game": env.get("BEA_GAME_DIR", ""),
            "scratch": str(scratch), "fresh": str(scratch / "run"), "mirror": env.get("BEA_SUITE_MIRROR", "")}
    extra = [word.format(**fill) for word in shlex.split(row["args"])] if row["args"] != "-" else []
    if "{scratch}" in row["args"] or "{fresh}" in row["args"]:
        scratch.mkdir(parents=True, exist_ok=True)       # {fresh} is a name inside it that does not exist yet
    return base + extra


def blocked(row, allow, env, venv_python):
    """Why this suite may not run here, or None."""
    missing = [n for n in row["needs"] if n != "none" and n not in allow]
    if missing:
        return "needs " + "+".join(missing) + " (not allowed in this run)"
    if "deps" in row["needs"] and not env.get("BEA_PORT_DATA"):
        return "needs deps: BEA_PORT_DATA is not set"
    if "game" in row["needs"] and not env.get("BEA_GAME_DIR"):
        return "needs game: BEA_GAME_DIR is not set"
    if "mirror" in row["needs"] and not env.get("BEA_SUITE_MIRROR"):
        return "needs mirror: BEA_SUITE_MIRROR is not set"
    if "clone" in row["needs"] and not (ROOT / "local-data/updater-v2-tests/onslaught-ce.git").is_dir():
        return "needs clone: local-data/updater-v2-tests/onslaught-ce.git (the public release tags) is missing"
    if "launcher" in row["needs"] and not Path(env.get("BEA_LAUNCHER", "")).is_file():
        return "needs launcher: BEA_LAUNCHER does not name a built launcher"
    if "venv" in row["needs"] and not venv_python.exists():
        return "needs venv: " + str(venv_python) + " is missing"
    return None


_ACTIVE_PGIDS_LOCK = threading.Lock()
_ACTIVE_PGIDS: dict[int, subprocess.Popen] = {}


def _pgid_alive(pgid):
    try:
        os.killpg(pgid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False


def _terminate_process_group(pgid, proc=None):
    """Terminate an entire process group, escalating to SIGKILL until no member remains alive."""
    try:
        os.killpg(pgid, signal.SIGTERM)
    except (ProcessLookupError, PermissionError, OSError):
        if proc is not None and proc.poll() is None:
            try:
                proc.terminate()
            except OSError:
                pass
    deadline = time.monotonic() + 2.0
    if proc is not None and proc.poll() is None:
        try:
            proc.wait(timeout=max(0.0, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            pass
    while time.monotonic() < deadline and _pgid_alive(pgid):
        time.sleep(0.05)
    if _pgid_alive(pgid) or (proc is not None and proc.poll() is None):
        try:
            os.killpg(pgid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError, OSError):
            if proc is not None and proc.poll() is None:
                try:
                    proc.kill()
                except OSError:
                    pass
        if proc is not None and proc.poll() is None:
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        kill_deadline = time.monotonic() + 2.0
        while time.monotonic() < kill_deadline and _pgid_alive(pgid):
            time.sleep(0.02)


def _terminate_all_active_pgids():
    with _ACTIVE_PGIDS_LOCK:
        active = list(_ACTIVE_PGIDS.items())
    for pgid, proc in active:
        _terminate_process_group(pgid, proc)


def run_one(row, out, env, python, timeout, commit, *, strict_skips=False, forbid_exit_only=False, cancel_event=None):
    if row["timeout"] != "-":
        timeout = int(row["timeout"])
    command = command_for(row, out, env, python)
    log = out / "logs" / (row["path"].replace("/", "__") + ".log")
    log.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    with _ACTIVE_PGIDS_LOCK:
        if cancel_event is not None and cancel_event.is_set():
            raise KeyboardInterrupt("cancelled before start")
    with open(log, "wb") as stream:
        proc = None
        pgid = None
        try:
            proc = subprocess.Popen(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT, env=env,
                                    stdin=subprocess.DEVNULL, start_new_session=True)
            pgid = proc.pid
            cancelled_mid_spawn = False
            with _ACTIVE_PGIDS_LOCK:
                if cancel_event is not None and cancel_event.is_set():
                    cancelled_mid_spawn = True
                else:
                    _ACTIVE_PGIDS[pgid] = proc
            if cancelled_mid_spawn:
                _terminate_process_group(pgid, proc)
                raise KeyboardInterrupt("cancelled during spawn")
            code = proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            if proc is not None:
                _terminate_process_group(proc.pid, proc)
            code = "TIMEOUT"
        except BaseException:
            if proc is not None:
                _terminate_process_group(proc.pid, proc)
            raise
        finally:
            if pgid is not None:
                with _ACTIVE_PGIDS_LOCK:
                    _ACTIVE_PGIDS.pop(pgid, None)
    seconds = int(time.monotonic() - started)
    data = log.read_bytes()
    if code == "TIMEOUT":
        outcome, ran, skipped = "FAIL-timeout", None, None
    else:
        outcome, ran, skipped = judge(code, data.decode("utf-8", "replace"),
                                      strict_skips=strict_skips, forbid_exit_only=forbid_exit_only)
    return dict(suite=row["path"], outcome=outcome, exit=code, seconds=seconds, tests="" if ran is None else ran,
                skipped="" if skipped is None else skipped, commit=commit, command=shlex.join(command[1:]),
                log_sha256=hashlib.sha256(data).hexdigest(), log=str(log))


def selected(rows, classes, only):
    chosen = [r for r in rows if r["class"] in classes]
    if only:
        chosen = [r for r in chosen if any(word in r["path"] for word in only)]
    return chosen


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--table", type=Path, action="append", help="a suites table (repeat for more); default: port/tools/suites.tsv and tools/suites.tsv where present")
    ap.add_argument("--out", type=Path, required=True, help="a new folder for result.tsv, logs/ and scratch/")
    ap.add_argument("--class", dest="classes", default="release", help="comma list of classes to run (default release)")
    ap.add_argument("--allow", default="none,deps,game", help="comma list of needs this run can meet (default none,deps,game)")
    ap.add_argument("--only", nargs="*", default=None, help="run only suites whose path contains one of these")
    ap.add_argument("--timeout", type=int, default=1800, help="seconds per suite without a time limit of its own in the table")
    ap.add_argument("-j", "--jobs", type=int, default=1, help="maximum suites to run concurrently (default 1)")
    ap.add_argument("--strict-skips", action="store_true", help="fail any unittest suite that skips one or more tests")
    ap.add_argument("--forbid-exit-only", action="store_true", help="fail scripts that emit no unittest summary (pass-exit-only)")
    ap.add_argument("--list", action="store_true", help="print the selection and exit")
    args = ap.parse_args(argv)
    if args.jobs < 1:
        print(f"--jobs must be >= 1, got {args.jobs}", file=sys.stderr)
        return 2
    rows = read_tables(args.table or default_tables())
    requested_classes = [c.strip() for c in args.classes.split(",") if c.strip()]
    unknown_classes = [c for c in requested_classes if c not in CLASSES]
    if not requested_classes or unknown_classes:
        print(f"unknown --class value(s): {', '.join(unknown_classes) or '(empty)'} (allowed: {', '.join(sorted(CLASSES))})",
              file=sys.stderr)
        return 2
    class_rows = [r for r in rows if r["class"] in set(requested_classes)]
    only_patterns = args.only
    if only_patterns is not None:
        if not only_patterns or any(not w.strip() for w in only_patterns):
            print("--only requires at least one non-empty pattern", file=sys.stderr)
            return 2
        unmatched = [w for w in only_patterns if not any(w in r["path"] for r in class_rows)]
        if unmatched:
            print(f"--only pattern(s) matched no suites: {', '.join(unmatched)}", file=sys.stderr)
            return 2
    chosen = selected(rows, set(requested_classes), only_patterns or [])
    if not chosen:
        print(f"no suites selected for --class {args.classes!r}", file=sys.stderr)
        return 2
    allow = set(args.allow.split(","))
    env = environment()
    venv_python = Path(os.environ.get("BEA_VENV_PYTHON", ROOT / "local-data/venv/bin/python"))
    if args.list:
        for r in chosen:
            print(r["path"], r["class"], "+".join(r["needs"]), blocked(r, allow, env, venv_python) or "runnable", sep="\t")
        return 0
    if args.out.exists() and any(args.out.iterdir()):
        print(f"{args.out} is not empty; use a fresh folder", file=sys.stderr)
        return 2
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "logs").mkdir(exist_ok=True)
    commit = commit_id()
    result = args.out / "result.tsv"
    result.write_text("\t".join(RESULT_COLUMNS) + "\n")
    failed = 0
    unrun = []

    def record_row(row, record):
        nonlocal failed
        failed += record["outcome"].startswith("FAIL")
        if record["outcome"] == "not-run" and row["class"] == "release":
            unrun.append(row["path"])
        with open(result, "a") as stream:
            stream.write("\t".join(str(record[c]) for c in RESULT_COLUMNS) + "\n")
        print(record["outcome"], record["suite"], record["seconds"], flush=True)

    # Per-invocation cancellation token (never cleared) so late workers never observe a reset flag.
    cancel_event = threading.Event()
    prev_sigterm = None
    in_main_thread = threading.current_thread() is threading.main_thread()
    if in_main_thread:
        def _on_sigterm(_signum, _frame):
            # Signal-safe: acquire zero locks and perform zero I/O inside the signal handler.
            raise KeyboardInterrupt("terminated by SIGTERM")
        prev_sigterm = signal.signal(signal.SIGTERM, _on_sigterm)

    try:
        runnable = []
        for row in chosen:
            why = blocked(row, allow, env, venv_python)
            if why:
                record_row(row, dict(suite=row["path"], outcome="not-run", exit="", seconds="", tests="", skipped="", commit=commit,
                                     command=why, log_sha256="", log=""))
            else:
                runnable.append(row)

        if runnable:
            # Always execute subprocesses on worker thread(s) (including -j 1) so SIGTERM only interrupts the main thread
            # waiting in as_completed(), never mid-Popen, and cleanup kills every active process group deterministically.
            pool = ThreadPoolExecutor(max_workers=args.jobs)
            futures = {}
            try:
                for row in runnable:
                    python = str(venv_python) if "venv" in row["needs"] else sys.executable
                    futures[pool.submit(run_one, row, args.out, env, python, args.timeout, commit,
                                        strict_skips=args.strict_skips, forbid_exit_only=args.forbid_exit_only,
                                        cancel_event=cancel_event)] = row
                for future in as_completed(futures):
                    record_row(futures[future], future.result())
            except BaseException:
                cancel_event.set()
                pool.shutdown(wait=False, cancel_futures=True)
                _terminate_all_active_pgids()
                # Filter out already-cancelled queued futures so wait() does not stall for the full timeout on CPython 3.14.
                pending = [f for f in futures if not f.cancelled()]
                if pending:
                    wait(pending, timeout=10.0)
                _terminate_all_active_pgids()
                raise
            else:
                pool.shutdown(wait=True)
    except BaseException:
        cancel_event.set()
        _terminate_all_active_pgids()
        raise
    finally:
        if in_main_thread and prev_sigterm is not None:
            signal.signal(signal.SIGTERM, prev_sigterm)
    counts = {}
    for line in result.read_text().splitlines()[1:]:
        outcome = line.split("\t")[1]
        counts[outcome] = counts.get(outcome, 0) + 1
    print("outcomes:", ", ".join(f"{k} {v}" for k, v in sorted(counts.items())) or "none", flush=True)
    if failed:
        return 1
    if unrun:
        print(f"{len(unrun)} release suite(s) not run, so the release table is incomplete: " + ", ".join(unrun), file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
