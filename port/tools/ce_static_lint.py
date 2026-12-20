#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Static language & ABI linter for Onslaught CE (port/game, port/platform, port/tools, tools, scripts).

Runs zero-dependency bug checks plus optional external language linters:
  1. /QIfist float-to-byte wrap guard across port/game/ and port/ce-src/:
     Flags `(T)(... + 0.5f) & 0xff` patterns where x87 `fistp` round-to-nearest-even turns
     255.0f + 0.5f = 255.5f into 256, wrapping `& 0xff` to 0x00 (which silently blanks HUD
     alpha or contact-shadow decals!). Never modifies retail src/.
  2. Python AST syntax check across port/tools/ and tools/, plus `ruff check --no-cache`
     using `ruff.toml` when ruff is installed.
  3. ShellCheck across tracked shell scripts (including extensionless shebang launchers)
     when `shellcheck` is installed.
  4. `clang-tidy` (using `port/.clang-tidy`) strictly on authored `port/game/` and
     `port/platform/` translation units via cleaned Ninja `qcxx`/`pcxx` compdb entries
     when `--ninja-file` is provided.
"""
from __future__ import annotations

import argparse
import ast
from collections import Counter
import concurrent.futures
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PORT = ROOT / "port"

# Allow only the remaining pre-existing diagnostics in port/{game,platform}.
# Every other check, including integer division, has a ceiling of zero.
CLANG_TIDY_BASELINE_MAX: dict[str, int] = {
    "bugprone-undefined-memory-manipulation": 12,
}

_CLANG_TIDY_DIAG_RE = re.compile(
    r"^(.+?):(\d+):(\d+):\s*(warning|error):\s*(.+?)\s*\[([^\]]+)\]\s*$"
)

# Matches float-to-int rounding with `+ 0.5f` (or `+ 0.5`) immediately masked with `& 0xff` / `& 0xFFu`
# or packed directly via `<< 24` without an intervening clamp.
# Under /QIfist (x87 fistp round-to-nearest-even), 255.5f -> 256, and (256 & 0xff) == 0!
_QIFIST_BYTE_WRAP_RE = re.compile(
    r"(?:static_cast\s*<[^>]+>\s*\([^;\n]*?\+\s*0?\.5f?\b[^;\n]*?\)"
    r"|\(\s*(?:unsigned|DWORD|uint32_t|uint8_t|int)\s*\)\s*\([^;\n]*?\+\s*0?\.5f?\b[^;\n]*?\)"
    r"|\b(?:unsigned|DWORD|uint32_t|uint8_t)\s*\([^;\n]*?\+\s*0?\.5f?\b[^;\n]*?\))"
    r"\s*(?:&\s*0x[fF]{2}[uUlL]*\b|<<\s*24[uUlL]*\b)"
)


def _strip_comments_line(line: str, in_block: bool) -> tuple[str, bool]:
    """Strip // and /* ... */ comments from a single C/C++ source line while preserving code and string/char literals."""
    out: list[str] = []
    i = 0
    n = len(line)
    quote: str | None = None
    while i < n:
        if in_block:
            end = line.find("*/", i)
            if end == -1:
                return "".join(out), True
            in_block = False
            i = end + 2
        elif quote is not None:
            ch = line[i]
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(line[i + 1])
                i += 2
                continue
            if ch == quote:
                quote = None
            i += 1
        else:
            ch = line[i]
            if ch == '"':
                quote = ch
                out.append(ch)
                i += 1
            elif ch == "'":
                # C++14 digit separators (e.g. 1'000, 0xff'ff) sit between hex/decimal digits and do not start char literals.
                is_digit_sep = (
                    i > 0
                    and i + 1 < n
                    and line[i - 1] in "0123456789abcdefABCDEF"
                    and line[i + 1] in "0123456789abcdefABCDEF"
                    and (i < 2 or line[i - 2] != "u")
                )
                if not is_digit_sep:
                    quote = ch
                out.append(ch)
                i += 1
            elif line[i : i + 2] == "//":
                break
            elif line[i : i + 2] == "/*":
                in_block = True
                i += 2
            else:
                out.append(ch)
                i += 1
    return "".join(out), in_block


def scan_qifist_byte_wraps(text: str, rel_path: str) -> list[dict]:
    findings: list[dict] = []
    lines = text.splitlines()
    code_lines: list[str] = []
    in_block = False
    for line in lines:
        code, in_block = _strip_comments_line(line, in_block)
        code_lines.append(code)
    covered_until = -1
    for idx, line in enumerate(lines):
        if idx <= covered_until:
            continue
        lineno = idx + 1
        if "qifist-wrap-ok" in line:
            continue
        code_part = code_lines[idx]
        if not code_part.strip():
            continue
        # Join up to 3 non-comment continuation lines when an expression wraps before ';'.
        joined_part = code_part
        end_idx = idx
        if ";" not in code_part:
            for step in range(1, 4):
                if idx + step >= len(lines):
                    break
                nxt = lines[idx + step]
                if "qifist-wrap-ok" in nxt:
                    joined_part = ""
                    break
                nxt_code = code_lines[idx + step].strip()
                if not nxt_code:
                    continue
                joined_part = joined_part + " " + nxt_code
                end_idx = idx + step
                if ";" in nxt_code:
                    break
        if joined_part and _QIFIST_BYTE_WRAP_RE.search(joined_part):
            covered_until = end_idx
            findings.append({
                "rule": "qifist-byte-wrap",
                "file": rel_path,
                "line": lineno,
                "message": "unclamped +0.5f cast masked with & 0xff or << 24 wraps 255.5f -> 256 -> 0x00 under /QIfist; clamp > 255u instead",
                "snippet": line.strip(),
            })
    return findings


_FORBIDDEN_TRACKED_EXTS = frozenset({
    ".exe", ".dll", ".aya", ".vid", ".bes", ".wrd", ".msh",
    ".o", ".obj", ".bc", ".ppm", ".mp4", ".wav", ".ogg", ".bik",
})


def scan_tracked_hygiene(tracked_paths: list[str]) -> list[dict]:
    """Reject tracked retail game assets, saves, object files, or raw media captures."""
    findings: list[dict] = []
    for rel in tracked_paths:
        ext = Path(rel).suffix.lower()
        if ext in _FORBIDDEN_TRACKED_EXTS:
            findings.append({
                "rule": "tracked-hygiene",
                "file": rel,
                "line": 1,
                "message": f"forbidden tracked binary/retail/capture extension {ext!r}",
                "snippet": rel,
            })
    return findings


def run_tracked_hygiene_check(root: Path) -> tuple[int, list[dict]]:
    if (root / ".git").exists():
        try:
            out = subprocess.check_output(
                ["git", "-C", str(root), "ls-files"],
                text=True,
                stderr=subprocess.PIPE,
            )
            tracked = [line for line in out.splitlines() if line.strip()]
            return len(tracked), scan_tracked_hygiene(tracked)
        except (OSError, subprocess.CalledProcessError) as exc:
            return 0, [{
                "rule": "tracked-hygiene",
                "file": ".",
                "line": 1,
                "message": f"git ls-files failed: {exc}",
                "snippet": "git ls-files",
            }]
    # Non-git snapshot (e.g. unpacked export without --init): walk repo files excluding scratch dirs.
    walked: list[str] = []
    for p in sorted(root.rglob("*")):
        if not p.is_file():
            continue
        rel_parts = p.relative_to(root).parts
        if any(part in (".git", "local-data", ".worktrees", "__pycache__") for part in rel_parts):
            continue
        walked.append(p.relative_to(root).as_posix())
    return len(walked), scan_tracked_hygiene(walked)


def run_qifist_check(root: Path) -> list[dict]:
    findings: list[dict] = []
    for sub in ("port/game", "port/ce-src", "port/platform/common"):
        base = root / sub
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            if p.suffix.lower() not in (".h", ".hpp", ".cpp", ".cc", ".inc"):
                continue
            rel = p.relative_to(root).as_posix()
            try:
                txt = p.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            findings.extend(scan_qifist_byte_wraps(txt, rel))
    return findings


def run_python_ast_check(root: Path) -> tuple[int, list[dict]]:
    checked = 0
    findings: list[dict] = []
    for sub in ("port/tools", "tools"):
        base = root / sub
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*.py")):
            if any(part in ("__pycache__", ".worktrees", "local-data") for part in p.relative_to(root).parts):
                continue
            checked += 1
            rel = p.relative_to(root).as_posix()
            try:
                src = p.read_text(encoding="utf-8")
                ast.parse(src, filename=rel)
            except SyntaxError as exc:
                findings.append({
                    "rule": "python-syntax",
                    "file": rel,
                    "line": exc.lineno or 1,
                    "message": f"SyntaxError: {exc.msg}",
                    "snippet": (exc.text or "").strip(),
                })
    return checked, findings


def discover_shell_scripts(root: Path) -> list[Path]:
    scripts: list[Path] = []
    for sub in ("port", "tools"):
        base = root / sub
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file():
                continue
            if any(part in ("local-data", ".worktrees", "__pycache__", "build") for part in p.relative_to(root).parts):
                continue
            if p.suffix == ".sh":
                scripts.append(p)
                continue
            if p.suffix == "" and p.stat().st_size < 256 * 1024:
                try:
                    first = p.open("rb").readline(128)
                except OSError:
                    continue
                if first.startswith(b"#!") and (b"sh" in first or b"bash" in first):
                    scripts.append(p)
    return scripts


def _canonical_port_rel(abs_file: Path, raw_fpath: str, root: Path) -> str:
    """Normalize a compdb file path, stripping local-data/port/build/resolved/ if present."""
    try:
        rel = abs_file.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        rel = raw_fpath.replace("\\", "/")
    resolved_marker = "local-data/port/build/resolved/"
    if resolved_marker in rel:
        rel = rel.split(resolved_marker, 1)[1]
    return rel


def clean_ninja_compdb_entries(raw_entries: list[dict], root: Path) -> list[dict]:
    """Strip qcxx post-compile IR/qifist/objcopy shell tails and filter to port/{game,platform}."""
    cleaned: list[dict] = []
    root_posix = root.resolve().as_posix()
    for ent in raw_entries:
        fpath = str(ent.get("file", ""))
        directory = str(ent.get("directory", root_posix))
        abs_file = Path(fpath) if Path(fpath).is_absolute() else (Path(directory) / fpath)
        rel = _canonical_port_rel(abs_file, fpath, root)
        cmd = str(ent.get("command", ""))
        # qcxx wraps `clang ... -emit-llvm -o foo.bc && python3 qifist.py ... && clang ...`; keep the
        # first frontend compile command and drop `-emit-llvm` so clang-tidy runs cleanly.
        first_stage = cmd.split("&&", 1)[0].strip()
        try:
            argv = shlex.split(first_stage)
        except ValueError:
            continue
        if not argv:
            continue
        # Strictly exclude retail src/ and non-replaced src mirrors; include port/platform/public/
        # replacements staged into public-src/ or mirror/src/ without -w.
        if not (rel.startswith("port/game/") or rel.startswith("port/platform/")):
            pub_name = None
            for marker in ("/public-src/", "local-data/port/mirror/src/"):
                if marker in rel and "-w" not in argv:
                    cand = rel.split(marker, 1)[1]
                    if "/" not in cand and (root / "port/platform/public" / cand).is_file():
                        pub_name = cand
                        break
            if pub_name:
                rel = f"port/platform/public/{pub_name}"
            else:
                continue
        out_argv = [a for a in argv if a not in ("-emit-llvm",)]
        cleaned.append({
            "directory": directory,
            "file": str(abs_file),
            "canonical_rel": rel,
            "arguments": out_argv,
        })
    return cleaned


def find_clang_tidy(root: Path) -> str | None:
    """Prefer the repo's pinned LLVM clang-tidy matching port/build.py, then PATH."""
    candidates: list[Path] = []
    if env_data := os.environ.get("BEA_PORT_DATA"):
        candidates.append(Path(env_data) / "llvm/bin/clang-tidy")
    candidates.extend((
        root / "local-data/port-deps-canonical/llvm/bin/clang-tidy",
        root / "local-data/port/llvm/bin/clang-tidy",
    ))
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate)
    return shutil.which("clang-tidy")


def audit_clang_tidy_diagnostics(
    diagnostics: list[tuple[str, str, str, str, str, str]],
    *,
    baseline_max: dict[str, int] | None = None,
) -> tuple[bool, list[str], dict[str, int]]:
    """Enforce zero errors, zero clang-analyzer-* findings, and exact-count ratchet on baseline checks."""
    unique = sorted(set(diagnostics))
    caps = CLANG_TIDY_BASELINE_MAX if baseline_max is None else baseline_max
    counts: Counter[str] = Counter()
    failures: list[str] = []
    for fpath, line, col, severity, msg, check in unique:
        if severity == "error" or check.startswith("clang-analyzer-"):
            failures.append(f"{fpath}:{line}:{col}: {severity}: {msg} [{check}]")
            continue
        counts[check] += 1
        if check not in caps:
            failures.append(f"{fpath}:{line}:{col}: unexpected {check}: {msg}")
    for check, count in sorted(counts.items()):
        cap = caps.get(check, 0)
        if count > cap:
            failures.append(f"{check}: {count} diagnostics exceed baseline cap {cap}")
            failures.extend(
                f"{path}:{line}:{col}: {message} [{check}]"
                for path, line, col, severity, message, kind in unique
                if kind == check and severity == "warning"
            )
    return (not failures), failures, dict(sorted(counts.items()))


def run_self_test() -> int:
    # 1. Confirm /QIfist guard catches BOTH real Pass-3 regressions plus unsigned/split-line << 24u packs
    bad_playunit = "const unsigned na = static_cast<unsigned>(float(a) * factor + 0.5f) & 0xffu;\n"
    bad_citadel = "const DWORD fadeAlpha = static_cast<DWORD>(shadowFade * 255.0f + 0.5f) & 0xffu;\n"
    bad_shift_u = "const DWORD c = DWORD(alpha * 255.0f + 0.5f) << 24u;\n"
    bad_split = "const DWORD c2 = DWORD(alpha * 255.0f + 0.5f)\n    << 24u;\n"
    bad_split3 = "const DWORD c3 =\n    static_cast<DWORD>(alpha * 255.0f\n        + 0.5f)\n    & 0xffu;\n"
    bad_dot5 = "const DWORD c4 = (DWORD)(a * 255.f + .5f) << 24;\n"
    bad_star_lhs = "*dst = static_cast<DWORD>(alpha * 255.0f + 0.5f) & 0xffu;\n"
    bad_after_str_cmt = 'const char *p = "/*";\n*dst = DWORD(alpha * 255.0f + 0.5f) << 24;\n'
    good_block_cmt = "/*\n * (DWORD)(alpha * 255.0f + 0.5f) & 0xffu\n */\n"
    good_clamped = (
        "unsigned na = static_cast<unsigned>(float(a) * factor + 0.5f);\n"
        "if (na > 255u) na = 255u;\n"
    )
    f1 = scan_qifist_byte_wraps(bad_playunit, "synthetic_playunit.h")
    f2 = scan_qifist_byte_wraps(bad_citadel, "synthetic_citadel.cpp")
    f3 = scan_qifist_byte_wraps(good_clamped, "synthetic_good.h")
    f4 = scan_qifist_byte_wraps(bad_shift_u, "synthetic_shift_u.h")
    f5 = scan_qifist_byte_wraps(bad_split, "synthetic_split.h")
    f6 = scan_qifist_byte_wraps(bad_split3, "synthetic_split3.h")
    f7 = scan_qifist_byte_wraps(bad_dot5, "synthetic_dot5.h")
    f8 = scan_qifist_byte_wraps(bad_star_lhs, "synthetic_star_lhs.cpp")
    f9 = scan_qifist_byte_wraps(good_block_cmt, "synthetic_block_cmt.cpp")
    f10 = scan_qifist_byte_wraps(bad_after_str_cmt, "synthetic_str_cmt.cpp")
    if (len(f1) != 1 or len(f2) != 1 or len(f3) != 0 or len(f4) != 1 or len(f5) != 1
            or len(f6) != 1 or len(f7) != 1 or len(f8) != 1 or len(f9) != 0 or len(f10) != 1):
        print(
            f"FAIL qifist guard self-test: f1={len(f1)} f2={len(f2)} f3={len(f3)} f4={len(f4)} "
            f"f5={len(f5)} f6={len(f6)} f7={len(f7)} f8={len(f8)} f9={len(f9)} f10={len(f10)}",
            file=sys.stderr,
        )
        return 1

    # 2. Confirm Ninja compdb cleaner strips qcxx tail, maps resolved mirror port/{game,platform}, and excludes src/ + src mirror
    raw = [
        {
            "directory": str(ROOT),
            "file": "src/Player.cpp",
            "command": "clang++ -c src/Player.cpp -o Player.o",
        },
        {
            "directory": str(ROOT),
            "file": "local-data/port/mirror/Player.cpp",
            "command": "clang++ -c local-data/port/mirror/Player.cpp -o Player.o",
        },
        {
            "directory": str(ROOT),
            "file": "local-data/port/build/resolved/port/game/ce_playunit.cpp",
            "command": "clang++ -m32 -emit-llvm -include port/include/port.h -c local-data/port/build/resolved/port/game/ce_playunit.cpp -o ce_playunit.bc && python3 port/tools/qifist.py ce_playunit.bc",
        },
    ]
    cleaned = clean_ninja_compdb_entries(raw, ROOT)
    if len(cleaned) != 1 or cleaned[0]["canonical_rel"] != "port/game/ce_playunit.cpp":
        print(f"FAIL compdb cleaner self-test: {cleaned}", file=sys.stderr)
        return 1
    if "-emit-llvm" in cleaned[0]["arguments"] or "qifist.py" in " ".join(cleaned[0]["arguments"]):
        print(f"FAIL compdb cleaner kept qcxx tail: {cleaned[0]['arguments']}", file=sys.stderr)
        return 1

    # 3. Confirm clang-tidy ratchet rejects clang-analyzer-* and baseline overflow
    ok_base, _, _ = audit_clang_tidy_diagnostics(
        [("port/game/a.cpp", "10", "5", "warning", "div", "bugprone-integer-division")],
        baseline_max={"bugprone-integer-division": 1},
    )
    ok_ana, _, _ = audit_clang_tidy_diagnostics(
        [("port/game/a.cpp", "10", "5", "warning", "null", "clang-analyzer-core.NullDereference")],
        baseline_max={"bugprone-integer-division": 1},
    )
    ok_over, _, _ = audit_clang_tidy_diagnostics(
        [
            ("port/game/a.cpp", "10", "5", "warning", "div", "bugprone-integer-division"),
            ("port/game/a.cpp", "11", "5", "warning", "div", "bugprone-integer-division"),
        ],
        baseline_max={"bugprone-integer-division": 1},
    )
    if not ok_base or ok_ana or ok_over:
        print(f"FAIL clang-tidy ratchet self-test: base={ok_base} ana={ok_ana} over={ok_over}", file=sys.stderr)
        return 1

    # 4. Confirm tracked-file hygiene guard rejects retail assets/saves/objects/captures
    hyg = scan_tracked_hygiene(["port/game/ce_session.cpp", "data/level.aya", "BEA.exe", "shot.ppm", "save.bes"])
    if len(hyg) != 4:
        print(f"FAIL tracked-hygiene self-test: expected 4 findings, got {len(hyg)}", file=sys.stderr)
        return 1

    # 5. Confirm repo configs exist & parse cleanly
    if not (PORT / ".clang-tidy").is_file() or not (ROOT / "ruff.toml").is_file():
        print("FAIL missing port/.clang-tidy or ruff.toml", file=sys.stderr)
        return 1

    print("ok   ce_static_lint self-test passed (3-line qifist guard, resolved compdb cleaner, clang-tidy ratchet, tracked hygiene, configs)")
    return 0


def _normalize_files_arg(raw: str) -> str | None:
    """Normalize a repo-relative --files path, refusing absolute paths or '..' traversal."""
    s = raw.replace("\\", "/")
    while s.startswith("./"):
        s = s[2:]
    if not s or s.startswith("/") or ".." in Path(s).parts:
        return None
    return s


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--self-test", action="store_true", help="Run built-in linter self-tests")
    ap.add_argument("--ninja-file", type=Path, default=None, help="Optional port/build.py build.ninja for clang-tidy compdb")
    ap.add_argument("--files", nargs="+", default=None, help="Optional subset of port/{game,platform} C++ files for clang-tidy")
    ap.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 4), help="Parallel clang-tidy worker count")
    ap.add_argument("--require-external", action="store_true", help="Fail if ruff/shellcheck/clang-tidy are missing")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    if args.files and not args.ninja_file:
        print("FAIL [clang-tidy]: --files requires --ninja-file", file=sys.stderr)
        return 1

    normalized_files: set[str] | None = None
    if args.files:
        normalized_files = set()
        invalid_files: list[str] = []
        for raw_f in args.files:
            norm = _normalize_files_arg(raw_f)
            if norm is None:
                invalid_files.append(raw_f)
            else:
                normalized_files.add(norm)
        if invalid_files:
            print(
                f"FAIL [clang-tidy]: invalid --files path(s) (must be repo-relative without '..'): {', '.join(invalid_files)}",
                file=sys.stderr,
            )
            return 1

    total_errors = 0

    # 0. Tracked-file retail/binary/capture hygiene guard
    tracked_count, hyg_findings = run_tracked_hygiene_check(ROOT)
    if hyg_findings:
        total_errors += len(hyg_findings)
        for f in hyg_findings:
            print(f"FAIL [{f['rule']}] {f['file']}: {f['message']}", file=sys.stderr)
    elif tracked_count:
        print(f"ok   tracked-hygiene: 0 forbidden binary/retail/capture extensions across {tracked_count} tracked files")

    # 1. /QIfist byte-wrap guard
    q_findings = run_qifist_check(ROOT)
    if q_findings:
        total_errors += len(q_findings)
        for f in q_findings:
            print(f"FAIL [{f['rule']}] {f['file']}:{f['line']}: {f['message']}\n     {f['snippet']}", file=sys.stderr)
    else:
        print("ok   qifist-byte-wrap: 0 violations across port/game/ and port/ce-src/")

    # 2. Python AST check + optional ruff
    py_count, py_findings = run_python_ast_check(ROOT)
    if py_findings:
        total_errors += len(py_findings)
        for f in py_findings:
            print(f"FAIL [{f['rule']}] {f['file']}:{f['line']}: {f['message']}", file=sys.stderr)
    else:
        print(f"ok   python-ast: {py_count} scripts parsed cleanly")

    ruff_bin = shutil.which("ruff")
    if ruff_bin:
        ruff_targets = [d for d in ("port/tools", "tools") if (ROOT / d).is_dir()]
        r = subprocess.run([ruff_bin, "check", "--no-cache", *ruff_targets], cwd=ROOT, text=True, capture_output=True)
        if r.returncode != 0:
            total_errors += 1
            print(f"FAIL [ruff]:\n{r.stdout}{r.stderr}", file=sys.stderr)
        else:
            print("ok   ruff: 0 violations")
    else:
        msg = "ruff not installed (install via `pacman -S ruff` to enable)"
        if args.require_external:
            total_errors += 1
            print(f"FAIL [ruff] {msg}", file=sys.stderr)
        else:
            print(f"skip ruff: {msg}")

    # 3. Optional shellcheck
    sc_bin = shutil.which("shellcheck")
    scripts = discover_shell_scripts(ROOT)
    if sc_bin and scripts:
        r = subprocess.run(
            [sc_bin, "--severity=warning", "--external-sources", "--source-path=SCRIPTDIR", *[str(s) for s in scripts]],
            cwd=ROOT, text=True, capture_output=True,
        )
        if r.returncode != 0:
            total_errors += 1
            print(f"FAIL [shellcheck]:\n{r.stdout}{r.stderr}", file=sys.stderr)
        else:
            print(f"ok   shellcheck: {len(scripts)} scripts clean")
    elif not sc_bin:
        msg = f"shellcheck not installed ({len(scripts)} scripts discovered; install via `pacman -S shellcheck`)"
        if args.require_external:
            total_errors += 1
            print(f"FAIL [shellcheck] {msg}", file=sys.stderr)
        else:
            print(f"skip shellcheck: {msg}")

    # 4. Optional clang-tidy via Ninja compdb
    if args.ninja_file:
        ct_bin = find_clang_tidy(ROOT)
        ninja_bin = shutil.which("ninja")
        if not ct_bin or not ninja_bin:
            total_errors += 1
            print("FAIL [clang-tidy]: clang-tidy or ninja missing", file=sys.stderr)
        else:
            ninja_path = args.ninja_file.resolve()
            comp = subprocess.run([ninja_bin, "-f", str(ninja_path), "-t", "compdb", "qcxx", "pcxx", "cxx"],
                                  cwd=ninja_path.parent, text=True, capture_output=True)
            if comp.returncode != 0:
                total_errors += 1
                print(f"FAIL [clang-tidy] ninja compdb failed:\n{comp.stderr}", file=sys.stderr)
            else:
                cleaned = clean_ninja_compdb_entries(json.loads(comp.stdout), ROOT)
                missing_rels: list[str] = []
                if normalized_files is not None:
                    want = normalized_files
                    matched_rels = {e["canonical_rel"] for e in cleaned if e["canonical_rel"] in want}
                    missing_rels = sorted(want - matched_rels)
                    if missing_rels:
                        total_errors += 1
                        print(f"FAIL [clang-tidy]: requested --files not found in compdb: {', '.join(missing_rels)}", file=sys.stderr)
                        targets = []
                    else:
                        targets = [e["file"] for e in cleaned if e["canonical_rel"] in want]
                else:
                    targets = [e["file"] for e in cleaned]
                db_entries = [
                    {"directory": e["directory"], "file": e["file"], "arguments": e["arguments"]}
                    for e in cleaned
                ]
                with tempfile.TemporaryDirectory(prefix="ce-clang-tidy-") as td:
                    db_path = Path(td) / "compile_commands.json"
                    db_path.write_text(json.dumps(db_entries, indent=2), encoding="utf-8")
                    if targets:
                        def _run_tu(tu_path: str):
                            r = subprocess.run(
                                [ct_bin, f"-p={td}", f"--config-file={PORT / '.clang-tidy'}", tu_path],
                                cwd=ROOT, text=True, capture_output=True,
                            )
                            combined = (r.stdout or "") + "\n" + (r.stderr or "")
                            diags = []
                            for line in combined.splitlines():
                                m = _CLANG_TIDY_DIAG_RE.match(line)
                                if m:
                                    diags.append(m.groups())
                            return tu_path, r.returncode, diags, combined

                        all_diags: list[tuple[str, str, str, str, str, str]] = []
                        rc_failures: list[str] = []
                        workers = max(1, min(args.jobs, len(targets)))
                        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
                            for tu_path, rc, diags, combined in ex.map(_run_tu, targets):
                                all_diags.extend(diags)
                                if rc != 0:
                                    rc_failures.append(f"{tu_path}: clang-tidy exited with rc={rc}\n{combined[:800]}")
                        ok, failures, counts = audit_clang_tidy_diagnostics(all_diags)
                        failures = rc_failures + failures
                        if failures or not ok:
                            total_errors += 1
                            print("FAIL [clang-tidy]:\n" + "\n".join(failures[:50]), file=sys.stderr)
                        else:
                            print(f"ok   clang-tidy: {len(targets)} TUs clean (0 analyzer/errors, baseline ratchet {counts})")
                    elif not missing_rels:
                        total_errors += 1
                        print("FAIL [clang-tidy]: no matching port/{game,platform} units in compdb", file=sys.stderr)

    return 1 if total_errors else 0


if __name__ == "__main__":
    sys.exit(main())
