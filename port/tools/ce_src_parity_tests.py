#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Independent parity, grammar, hygiene, and negative-control gate for port/ce-src/.

Does NOT import port/build.py's projection parser: implements its own independent
stripper and checks four invariants:
  I1: Stripping #ifndef BEA_SEALED blocks from every tracked port/ce-src/<F>
      reproduces src/<F> byte-for-byte.
  I2: Grammar (balanced/unnested blocks, valid sorted 4-digit IDs, balanced
      preprocessor conditionals inside both branches, no synthetic #line and no
      new CE #line outside the two documented pre-existing lines, no block
      directive after a backslash line continuation).
  I3: Hygiene (BEA_SEALED absent from src/, linklib/, port/include/, flags.txt,
      and compiler -D flags; case-exact src/<F> counterpart for every overlay;
      zero src/data or NVShaderFragments.inc overlays; zero SPDX lines inside
      port/ce-src/; .gitattributes, REUSE.toml, and export_public.py guards).
  I4: Negative controls that MUST fail (1-byte sealed flip, dropped #endif,
      -DBEA_SEALED, orphan overlay, LF/CRLF mismatch, unbalanced branch #ifdef,
      directive after backslash continuation, SPDX line in overlay, new #line).
"""
from __future__ import annotations

from collections import Counter
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PORT = ROOT / "port"
CE_SRC = PORT / "ce-src"
SRC = ROOT / "src"

OPEN_RX = re.compile(r"^#ifndef BEA_SEALED /\* ce: ([0-9]{4}(?: [0-9]{4})*) \*/$")
PP_RX = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b")
LINE_DIRECTIVE_RX = re.compile(r"^[ \t]*#[ \t]*(?:line\b|[0-9]+\b)")
BLOCK_COMMENT_RX = re.compile(r"/\*.*?\*/", re.S)
SPDX_RX = re.compile(r"SPDX-(?:License-Identifier|FileCopyrightText)")
DEFINE_SEALED_RX = re.compile(r"(?:^|[\s'\"])[-/]D\s*BEA_SEALED\b")
SPLIT_DEFINE_SEALED_RX = re.compile(r"['\"][-/]D['\"]\s*,\s*['\"]BEA_SEALED(?:=[^'\"]*)?['\"]")

# Two pre-existing CE #line directives carried verbatim from patches 0213 and 0368 to preserve retail __LINE__ parity.
# Each entry maps (rel_path, normalized_directive) -> maximum allowed count per file.
ALLOWED_CE_LINE_DIRECTIVES = {
    ("PauseMenu.cpp", "#line 5"): 1,
    ("DXShadows.cpp", "#line 96"): 1,
}


def _git_ls_files(root: Path, *paths: str) -> list[str]:
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update(
        GIT_OPTIONAL_LOCKS="0",
        GIT_NO_LAZY_FETCH="1",
        GIT_CONFIG_NOSYSTEM="1",
        GIT_CONFIG_GLOBAL=os.devnull,
        GIT_LITERAL_PATHSPECS="1",
    )
    res = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z", "--", *paths],
        env=env,
        capture_output=True,
        check=True,
    )
    return [p for p in res.stdout.decode("utf-8").split("\0") if p]


def _ends_with_backslash(line: str) -> bool:
    s = line[:-1] if line.endswith("\n") else line
    if s.endswith("\r"):
        s = s[:-1]
    return s.endswith("\\")


def _logical_lines(lines: list[str]) -> list[tuple[int, str]]:
    """Collapse backslash line continuations into C preprocessor logical lines.

    Returns (1-based start offset within `lines`, logical_text) pairs.
    """
    out: list[tuple[int, str]] = []
    buf: list[str] = []
    start_idx = 0
    for idx, line in enumerate(lines, 1):
        if not buf:
            start_idx = idx
        if _ends_with_backslash(line):
            s = line[:-1] if line.endswith("\n") else line
            if s.endswith("\r"):
                s = s[:-1]
            buf.append(s[:-1])
        else:
            buf.append(line)
            out.append((start_idx, "".join(buf)))
            buf = []
    if buf:
        out.append((start_idx, "".join(buf)))
    return out


def _normalize_pp_line(line: str, *, in_block_comment: bool = False) -> tuple[str, bool]:
    """Strip C block comments (preserving multiline `/* ... */` state across logical lines) and normalize
    leading `%:` digraphs so obfuscated `#line` / `# N` directives (including `/* ...\\n */ #line 200`) are caught."""
    out: list[str] = []
    i = 0
    n = len(line)
    in_str: str | None = None
    in_bc = in_block_comment
    while i < n:
        ch = line[i]
        if in_bc:
            end = line.find("*/", i)
            if end < 0:
                out.append(" ")
                break
            out.append(" ")
            in_bc = False
            i = end + 2
        elif in_str:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(line[i + 1])
                i += 2
                continue
            if ch == in_str:
                in_str = None
            i += 1
        elif ch in ('"', "'"):
            in_str = ch
            out.append(ch)
            i += 1
        elif ch == "/" and i + 1 < n and line[i + 1] == "*":
            end = line.find("*/", i + 2)
            out.append(" ")
            if end < 0:
                in_bc = True
                break
            i = end + 2
        elif ch == "/" and i + 1 < n and line[i + 1] == "/":
            break
        else:
            out.append(ch)
            i += 1
    s = "".join(out)
    stripped = s.lstrip(" \t")
    if stripped.startswith("%:"):
        s = "#" + stripped[2:]
    return s, in_bc


def _normalized_logical_lines(lines: list[str]) -> list[tuple[int, str]]:
    out: list[tuple[int, str]] = []
    in_bc = False
    for idx, line in _logical_lines(lines):
        norm, in_bc = _normalize_pp_line(line, in_block_comment=in_bc)
        out.append((idx, norm))
    return out


def _canonical_line_directive_from_norm(norm: str) -> str | None:
    """Return normalized '#line ...' or '# <num> ...' from a comment-stripped logical line, else None."""
    if not LINE_DIRECTIVE_RX.match(norm):
        return None
    return re.sub(r"\s+", " ", norm.strip()).replace("# ", "#", 1) if re.match(r"^#\s+line\b", norm.strip()) else re.sub(r"\s+", " ", norm.strip())


def _canonical_line_directive(line: str) -> str | None:
    """Return normalized '#line ...' or '# <num> ...' if `line` is a line-control directive, else None."""
    norm, _ = _normalize_pp_line(line)
    return _canonical_line_directive_from_norm(norm)


def _check_branch_pp(lines: list[str], rel: str, start_line: int, branch_name: str) -> list[str]:
    errs: list[str] = []
    seen_else: list[bool] = []
    for idx, norm in _normalized_logical_lines(lines):
        m = PP_RX.match(norm)
        if not m:
            continue
        kw = m.group(1)
        if kw in ("if", "ifdef", "ifndef"):
            seen_else.append(False)
        elif kw == "elif":
            if not seen_else:
                errs.append(f"{rel}:{start_line}: unbalanced #elif in {branch_name} branch (offset {idx})")
            elif seen_else[-1]:
                errs.append(f"{rel}:{start_line}: #elif after #else in {branch_name} branch (offset {idx})")
        elif kw == "else":
            if not seen_else:
                errs.append(f"{rel}:{start_line}: unbalanced #else in {branch_name} branch (offset {idx})")
            elif seen_else[-1]:
                errs.append(f"{rel}:{start_line}: duplicate #else in {branch_name} branch (offset {idx})")
            else:
                seen_else[-1] = True
        elif kw == "endif":
            if not seen_else:
                errs.append(f"{rel}:{start_line}: unmatched #endif in {branch_name} branch (offset {idx})")
            else:
                seen_else.pop()
    if seen_else:
        errs.append(
            f"{rel}:{start_line}: unclosed preprocessor conditional in {branch_name} branch (depth={len(seen_else)})"
        )
    return errs


def independent_parse(raw: bytes, rel: str) -> tuple[bytes, bytes, list[tuple[tuple[str, ...], list[str], list[str], int]], list[str]]:
    """Independent BEA_SEALED parser/stripper (shares no code with port/build.py).

    Returns (sealed_bytes, port_bytes, blocks, grammar_errors).
    """
    text = raw.decode("latin-1")
    lines = text.splitlines(keepends=True)
    sealed_out: list[str] = []
    port_out: list[str] = []
    blocks: list[tuple[tuple[str, ...], list[str], list[str], int]] = []
    errors: list[str] = []

    state = 0  # 0=outside, 1=port, 2=sealed
    pp_depth = 0
    cur_ids: tuple[str, ...] = ()
    cur_port: list[str] = []
    cur_sealed: list[str] = []
    block_start = 0
    prev_line = ""

    for lineno, line in enumerate(lines, 1):
        stripped = line.rstrip("\r\n")
        if state == 0:
            m = OPEN_RX.match(stripped)
            if m:
                if _ends_with_backslash(prev_line):
                    errors.append(f"{rel}:{lineno}: block opening immediately follows backslash continuation")
                toks = m.group(1).split()
                if not toks or toks != sorted(set(toks)) or any(not (1 <= int(t) <= 999) for t in toks):
                    errors.append(f"{rel}:{lineno}: invalid or unsorted block IDs: {toks!r}")
                cur_ids = tuple(toks)
                cur_port = []
                cur_sealed = []
                block_start = lineno
                pp_depth = 0
                state = 1
                prev_line = line
                continue
            if "BEA_SEALED" in line:
                errors.append(f"{rel}:{lineno}: stray or malformed BEA_SEALED outside valid block header")
            sealed_out.append(line)
            port_out.append(line)
        elif state == 1:
            if OPEN_RX.match(stripped) or "BEA_SEALED" in line:
                errors.append(f"{rel}:{lineno}: nested or stray BEA_SEALED inside port branch")
            pm = PP_RX.match(line)
            kw = pm.group(1) if pm else None
            if kw in ("if", "ifdef", "ifndef"):
                pp_depth += 1
            elif kw == "else" and pp_depth == 0:
                if stripped != "#else":
                    errors.append(f"{rel}:{lineno}: malformed block #else: {stripped!r}")
                if cur_port and _ends_with_backslash(cur_port[-1]):
                    errors.append(f"{rel}:{lineno}: #else immediately follows backslash continuation")
                state = 2
                prev_line = line
                continue
            elif kw == "endif" and pp_depth == 0:
                if stripped != "#endif /* ce */":
                    errors.append(f"{rel}:{lineno}: malformed block #endif: {stripped!r}")
                if cur_port and _ends_with_backslash(cur_port[-1]):
                    errors.append(f"{rel}:{lineno}: #endif immediately follows backslash continuation")
                errors.extend(_check_branch_pp(cur_port, rel, block_start, "port"))
                blocks.append((cur_ids, cur_port, cur_sealed, block_start))
                state = 0
                prev_line = line
                continue
            elif kw == "endif":
                pp_depth -= 1
            cur_port.append(line)
            port_out.append(line)
        elif state == 2:
            if OPEN_RX.match(stripped) or "BEA_SEALED" in line:
                errors.append(f"{rel}:{lineno}: nested or stray BEA_SEALED inside sealed branch")
            pm = PP_RX.match(line)
            kw = pm.group(1) if pm else None
            if kw in ("if", "ifdef", "ifndef"):
                pp_depth += 1
            elif kw == "endif" and pp_depth == 0:
                if stripped != "#endif /* ce */":
                    errors.append(f"{rel}:{lineno}: malformed block #endif: {stripped!r}")
                if cur_sealed and _ends_with_backslash(cur_sealed[-1]):
                    errors.append(f"{rel}:{lineno}: #endif immediately follows backslash continuation")
                errors.extend(_check_branch_pp(cur_port, rel, block_start, "port"))
                errors.extend(_check_branch_pp(cur_sealed, rel, block_start, "sealed"))
                blocks.append((cur_ids, cur_port, cur_sealed, block_start))
                state = 0
                prev_line = line
                continue
            elif kw == "endif":
                pp_depth -= 1
            cur_sealed.append(line)
            sealed_out.append(line)
        prev_line = line

    if state != 0:
        errors.append(f"{rel}:{block_start}: unclosed BEA_SEALED block (state={state})")

    # Check #line / numeric `# N` directives inside CE port branches (on logical lines after stripping block comments & %: digraphs),
    # and reject no-op two-branch blocks where port and sealed branches are byte-identical.
    used_allowed: Counter[tuple[str, str]] = Counter()
    for _ids, plines, slines, bstart in blocks:
        if slines and plines == slines:
            errors.append(f"{rel}:{bstart}: identical #ifndef/#else branches in BEA_SEALED block (no-op overlay)")
        sealed_line_dirs = Counter(
            d for _, norm in _normalized_logical_lines(slines)
            if (d := _canonical_line_directive_from_norm(norm)) is not None
        )
        port_line_dirs = Counter(
            d for _, norm in _normalized_logical_lines(plines)
            if (d := _canonical_line_directive_from_norm(norm)) is not None
        )
        for s, count in port_line_dirs.items():
            extra = count - sealed_line_dirs.get(s, 0)
            if extra <= 0:
                continue
            key = (rel, s)
            if key not in ALLOWED_CE_LINE_DIRECTIVES:
                errors.append(f"{rel}:{bstart}: unexpected #line directive in CE branch: {s!r}")
            else:
                used_allowed[key] += extra
                if used_allowed[key] > ALLOWED_CE_LINE_DIRECTIVES[key]:
                    errors.append(
                        f"{rel}:{bstart}: duplicate allowed #line directive in CE branch: {s!r} "
                        f"({used_allowed[key]} > {ALLOWED_CE_LINE_DIRECTIVES[key]})"
                    )

    return "".join(sealed_out).encode("latin-1"), "".join(port_out).encode("latin-1"), blocks, errors


def check_overlay_file(overlay_bytes: bytes, sealed_src_bytes: bytes | None, rel: str) -> list[str]:
    """Validate one overlay file against I1 (byte-exact sealed parity), I2 (grammar), and per-file I3 (hygiene)."""
    errors: list[str] = []
    if rel.startswith("data/") or rel.lower().endswith("nvshaderfragments.inc"):
        errors.append(f"{rel}: retail data or NVShaderFragments.inc must never live in port/ce-src/")
    if SPDX_RX.search(overlay_bytes.decode("latin-1")):
        errors.append(f"{rel}: SPDX header line forbidden inside port/ce-src/ (shifts __LINE__)")
    if sealed_src_bytes is None:
        errors.append(f"{rel}: orphan overlay with no case-exact src/{rel} counterpart")
        return errors
    got_sealed, got_port, blocks, grammar_errors = independent_parse(overlay_bytes, rel)
    errors.extend(grammar_errors)
    if not blocks:
        errors.append(f"{rel}: overlay contains zero BEA_SEALED blocks (remove no-op copy)")
    if got_sealed != sealed_src_bytes:
        errors.append(
            f"{rel}: sealed projection differs from src/{rel} "
            f"(got {len(got_sealed)} bytes vs expected {len(sealed_src_bytes)} bytes)"
        )
    # Projection must never synthesize extra #line directives beyond what appears in overlay lines.
    raw_line_count = sum(
        1 for _, ln in _logical_lines(overlay_bytes.decode("latin-1").splitlines(keepends=True))
        if _canonical_line_directive(ln) is not None
    )
    port_line_count = sum(
        1 for _, ln in _logical_lines(got_port.decode("latin-1").splitlines(keepends=True))
        if _canonical_line_directive(ln) is not None
    )
    if port_line_count > raw_line_count:
        errors.append(f"{rel}: projection synthesized #line directives ({port_line_count} > {raw_line_count})")
    return errors


def check_flags_for_sealed_define(root: Path) -> list[str]:
    """I3: Ensure BEA_SEALED is never defined via -D//D or present in flags.txt, src/, linklib/, or port/include/."""
    errors: list[str] = []
    for folder in (root / "src", root / "linklib", root / "port/include"):
        if not folder.is_dir():
            continue
        for p in sorted(folder.rglob("*")):
            if p.is_file() and b"BEA_SEALED" in p.read_bytes():
                errors.append(f"{p.relative_to(root).as_posix()}: BEA_SEALED must not appear in sealed/include trees")
    port_dir = root / "port"
    flags_files: list[Path] = []
    if port_dir.is_dir():
        flags_files.extend(sorted(port_dir.rglob("flags.txt")))
    cfg_flags = root / "config" / "flags.txt"
    if cfg_flags.is_file():
        flags_files.append(cfg_flags)
    for flags_file in flags_files:
        if b"BEA_SEALED" in flags_file.read_bytes():
            errors.append(f"{flags_file.relative_to(root).as_posix()}: BEA_SEALED forbidden in flags.txt")
    build_py = port_dir / "build.py"
    if build_py.is_file():
        btext = build_py.read_text(encoding="utf-8", errors="replace")
        if DEFINE_SEALED_RX.search(btext) or SPLIT_DEFINE_SEALED_RX.search(btext):
            errors.append("port/build.py: -DBEA_SEALED define is forbidden")
    return errors


def _load_port_build_module():
    spec = importlib.util.spec_from_file_location("port_build_crosscheck", PORT / "build.py")
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class CeSrcParityTests(unittest.TestCase):
    def test_i1_i2_all_tracked_overlays_match_sealed_src_and_grammar(self) -> None:
        tracked_ce = _git_ls_files(ROOT, "port/ce-src")
        tracked_src = set(_git_ls_files(ROOT, "src"))
        disk_ce = sorted(
            p.relative_to(ROOT).as_posix() for p in CE_SRC.rglob("*") if p.is_file()
        )
        untracked = sorted(set(disk_ce) - set(tracked_ce))
        self.assertEqual(
            untracked,
            [],
            f"untracked overlay files under port/ce-src/ would be compiled by port/build.py: {untracked[:20]}",
        )
        self.assertGreaterEqual(len(tracked_ce), 150, f"expected >= 150 overlays, got {len(tracked_ce)}")
        failures: list[str] = []
        total_blocks = 0
        for ce_path in sorted(set(tracked_ce) | set(disk_ce)):
            rel = ce_path[len("port/ce-src/"):]
            src_rel = "src/" + rel
            sealed_bytes = (ROOT / src_rel).read_bytes() if src_rel in tracked_src and (ROOT / src_rel).is_file() else None
            ov_bytes = (ROOT / ce_path).read_bytes()
            errs = check_overlay_file(ov_bytes, sealed_bytes, rel)
            failures.extend(errs)
            if not errs:
                _, _, blocks, _ = independent_parse(ov_bytes, rel)
                total_blocks += len(blocks)
        self.assertEqual(failures, [], "\n".join(failures[:30]))
        self.assertGreater(total_blocks, 1000, f"expected > 1000 BEA_SEALED blocks, got {total_blocks}")

    def test_i5_independent_projection_agrees_with_port_build(self) -> None:
        """Cross-check that independent_parse() and port/build.py:project_ce_src() agree on both branches."""
        build_mod = _load_port_build_module()
        tracked_ce = _git_ls_files(ROOT, "port/ce-src")
        mismatches: list[str] = []
        for ce_path in tracked_ce:
            rel = ce_path[len("port/ce-src/"):]
            raw = (ROOT / ce_path).read_bytes()
            text = raw.decode("latin-1")
            got_sealed, got_port, _, errs = independent_parse(raw, rel)
            self.assertEqual(errs, [], f"{rel}: {errs}")
            build_sealed = build_mod.project_ce_src(text, sealed=True, filename=ce_path).encode("latin-1")
            build_port = build_mod.project_ce_src(text, sealed=False, filename=ce_path).encode("latin-1")
            if got_sealed != build_sealed:
                mismatches.append(f"{rel}: sealed projection disagrees with port/build.py")
            if got_port != build_port:
                mismatches.append(f"{rel}: port projection disagrees with port/build.py")
        self.assertEqual(mismatches, [], "\n".join(mismatches[:20]))

    def test_i3_hygiene_no_sealed_define_no_data_and_reuse_export_guards(self) -> None:
        self.assertEqual(check_flags_for_sealed_define(ROOT), [])
        # .gitattributes rule (present in private checkout)
        ga = ROOT / ".gitattributes"
        if ga.is_file():
            self.assertIn("port/ce-src/** -text -whitespace", ga.read_text(encoding="utf-8"))
        # REUSE.toml attribution (public/REUSE.toml in private checkout, REUSE.toml in public export)
        reuse_path = ROOT / "REUSE.toml"
        if not reuse_path.is_file():
            reuse_path = ROOT / "public" / "REUSE.toml"
        self.assertTrue(reuse_path.is_file(), "REUSE.toml missing")
        rt = reuse_path.read_text(encoding="utf-8")
        idx_star = rt.index('path = "**"')
        idx_ce = rt.index('path = "port/ce-src/**"')
        idx_ogg = rt.index('path = "port/ce-src/OggFileRead.cpp"')
        self.assertLess(idx_star, idx_ce, "port/ce-src/** must appear after ** in REUSE.toml")
        self.assertLess(idx_ce, idx_ogg, "port/ce-src/OggFileRead.cpp must appear after port/ce-src/** in REUSE.toml")
        self.assertIn("Stuart Gillam", rt[idx_ce:idx_ogg])
        self.assertIn("BSD-3-Clause", rt[idx_ogg:])
        # Export leak guard for Microsoft SDK samples
        export_py = ROOT / "tools" / "export_public.py"
        sdk_files = ("d3dapp.cpp", "DXFont.cpp")
        if export_py.is_file():
            et = export_py.read_text(encoding="utf-8")
            for name in sdk_files:
                self.assertIn(f'"port/ce-src/{name}"', et, f"export_public.py must exclude port/ce-src/{name}")
        else:
            for name in sdk_files:
                self.assertFalse((CE_SRC / name).exists(), f"public export must not contain port/ce-src/{name}")

    def test_i4_negative_controls_must_all_fail(self) -> None:
        base_src = b"int a = 1;\nint b = 2;\n"
        valid_ov = (
            b"int a = 1;\n"
            b"#ifndef BEA_SEALED /* ce: 0010 */\n"
            b"int b = 20;\n"
            b"#else\n"
            b"int b = 2;\n"
            b"#endif /* ce */\n"
        )
        self.assertEqual(check_overlay_file(valid_ov, base_src, "Sample.cpp"), [])

        # Control 1: 1-byte flip in sealed branch
        flipped = valid_ov.replace(b"int b = 2;\n", b"int b = 3;\n")
        errs = check_overlay_file(flipped, base_src, "Sample.cpp")
        self.assertTrue(any("sealed projection differs" in e for e in errs), errs)

        # Control 2: dropped #endif /* ce */
        dropped = valid_ov.replace(b"#endif /* ce */\n", b"")
        errs = check_overlay_file(dropped, base_src, "Sample.cpp")
        self.assertTrue(any("unclosed BEA_SEALED block" in e for e in errs), errs)

        # Control 3: -DBEA_SEALED or /DBEA_SEALED in port/**/flags.txt, config/flags.txt, or port/build.py (incl. split form)
        with tempfile.TemporaryDirectory(prefix="ce-src-ctrl-") as td:
            tr = Path(td)
            (tr / "port/d3dx").mkdir(parents=True)
            (tr / "port/d3dx/flags.txt").write_text("maths.cpp: -DBEA_SEALED=1\n", encoding="utf-8")
            errs = check_flags_for_sealed_define(tr)
            self.assertTrue(any("port/d3dx/flags.txt" in e for e in errs), errs)
            (tr / "port/d3dx/flags.txt").unlink()
            (tr / "config").mkdir(parents=True)
            (tr / "config/flags.txt").write_text("foo.cpp: /DBEA_SEALED\n", encoding="utf-8")
            errs = check_flags_for_sealed_define(tr)
            self.assertTrue(any("config/flags.txt" in e for e in errs), errs)
            (tr / "config/flags.txt").unlink()
            (tr / "port/build.py").write_text('COMMON = ["-O2", "-DBEA_SEALED"]\n', encoding="utf-8")
            errs = check_flags_for_sealed_define(tr)
            self.assertTrue(any("-DBEA_SEALED" in e for e in errs), errs)
            (tr / "port/build.py").write_text('COMMON = ["-O2", "-D", "BEA_SEALED"]\n', encoding="utf-8")
            errs = check_flags_for_sealed_define(tr)
            self.assertTrue(any("-DBEA_SEALED" in e for e in errs), errs)

        # Control 4: orphan overlay with no src/F counterpart
        errs = check_overlay_file(valid_ov, None, "Orphan.cpp")
        self.assertTrue(any("orphan overlay" in e for e in errs), errs)

        # Control 5: LF/CRLF mismatch in a sealed line
        crlf = valid_ov.replace(b"int b = 2;\n", b"int b = 2;\r\n")
        errs = check_overlay_file(crlf, base_src, "Sample.cpp")
        self.assertTrue(any("sealed projection differs" in e for e in errs), errs)

        # Control 6: unbalanced #ifdef inside a branch + stray #elif + duplicate #else + #elif after #else
        unbal = (
            b"int a = 1;\n"
            b"#ifndef BEA_SEALED /* ce: 0010 */\n"
            b"#ifdef CE_VERSION\n"
            b"int b = 20;\n"
            b"#else\n"
            b"int b = 2;\n"
            b"#endif /* ce */\n"
        )
        errs = check_overlay_file(unbal, base_src, "Sample.cpp")
        self.assertTrue(any("unclosed BEA_SEALED block" in e for e in errs), errs)

        stray_elif = (
            b"int a = 1;\n"
            b"#ifndef BEA_SEALED /* ce: 0010 */\n"
            b"#elif CE_VERSION\n"
            b"int b = 20;\n"
            b"#else\n"
            b"int b = 2;\n"
            b"#endif /* ce */\n"
        )
        errs = check_overlay_file(stray_elif, base_src, "Sample.cpp")
        self.assertTrue(any("unbalanced #elif in port branch" in e for e in errs), errs)

        dup_else = (
            b"int a = 1;\n"
            b"#ifndef BEA_SEALED /* ce: 0010 */\n"
            b"#ifdef CE_VERSION\n"
            b"int b = 20;\n"
            b"#else\n"
            b"int b = 21;\n"
            b"#else\n"
            b"int b = 22;\n"
            b"#endif\n"
            b"#else\n"
            b"int b = 2;\n"
            b"#endif /* ce */\n"
        )
        errs = check_overlay_file(dup_else, base_src, "Sample.cpp")
        self.assertTrue(any("duplicate #else in port branch" in e for e in errs), errs)

        elif_after_else = (
            b"int a = 1;\n"
            b"#ifndef BEA_SEALED /* ce: 0010 */\n"
            b"#ifdef CE_VERSION\n"
            b"int b = 20;\n"
            b"#else\n"
            b"int b = 21;\n"
            b"#elif OTHER\n"
            b"int b = 22;\n"
            b"#endif\n"
            b"#else\n"
            b"int b = 2;\n"
            b"#endif /* ce */\n"
        )
        errs = check_overlay_file(elif_after_else, base_src, "Sample.cpp")
        self.assertTrue(any("#elif after #else in port branch" in e for e in errs), errs)

        # Control 7: block directive immediately after backslash continuation
        bs_src = b"#define X \\\n    1\n"
        bs_ov = (
            b"#define X \\\n"
            b"#ifndef BEA_SEALED /* ce: 0010 */\n"
            b"    2\n"
            b"#else\n"
            b"    1\n"
            b"#endif /* ce */\n"
        )
        errs = check_overlay_file(bs_ov, bs_src, "Macro.h")
        self.assertTrue(any("backslash continuation" in e for e in errs), errs)

        # Control 8: SPDX header line inside an overlay
        spdx_ov = b"// SPDX-License-Identifier: GPL-3.0-only\n" + valid_ov
        errs = check_overlay_file(spdx_ov, base_src, "Sample.cpp")
        self.assertTrue(any("SPDX header" in e for e in errs), errs)

        # Control 9: new #line directive, backslash-spliced #line, and duplicate allowed #line inside CE blocks
        line_ov = valid_ov.replace(b"int b = 20;\n", b"#line 42\nint b = 20;\n")
        errs = check_overlay_file(line_ov, base_src, "Sample.cpp")
        self.assertTrue(any("#line directive" in e for e in errs), errs)

        spliced_line_ov = valid_ov.replace(b"int b = 20;\n", b"#\\\nline 42\nint b = 20;\n")
        errs = check_overlay_file(spliced_line_ov, base_src, "Sample.cpp")
        self.assertTrue(any("#line directive" in e for e in errs), errs)

        dup_allowed_line_ov = valid_ov.replace(b"int b = 20;\n", b"#line 5\n#line 5\nint b = 20;\n")
        errs = check_overlay_file(dup_allowed_line_ov, base_src, "PauseMenu.cpp")
        self.assertTrue(any("duplicate allowed #line directive" in e for e in errs), errs)

        # Control 10: obfuscated #line forms (#/**/line, %:line, /* */ #line, multiline /*\n*/ #line, numeric # 200) and identical branches
        for obf in (b"#/**/line 200\n", b"%:line 200\n", b"/* lead */ #line 200\n", b"/* multi\n */ #line 200\n", b'# 200 "Sample.cpp"\n'):
            obf_ov = valid_ov.replace(b"int b = 20;\n", obf + b"int b = 20;\n")
            errs = check_overlay_file(obf_ov, base_src, "Sample.cpp")
            self.assertTrue(any("#line directive" in e for e in errs), f"failed to catch {obf!r}: {errs}")

        ident_ov = valid_ov.replace(b"int b = 20;\n", b"int b = 2;\n")
        errs = check_overlay_file(ident_ov, base_src, "Sample.cpp")
        self.assertTrue(any("identical #ifndef/#else branches" in e for e in errs), errs)


if __name__ == "__main__":
    unittest.main()
