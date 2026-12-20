#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build the native port of src/ for Linux i686 and Windows i686 (port/README.md, port/PLAN.md).

    python3 port/build.py [--target linux|windows|all] [--public] [--syntax] [-k] [-j N] [FILE ...]

1. Mirror: src/'s tracked files are copied into local-data/port/mirror with two mechanical, line-preserving rewrites
   (include names: `\\` becomes `/`, quoted names take the case of the file they find, angle names are lowercased),
   with port/ce-src/ overlays projected over sealed src/ before normalisation. The mirror and the build live in this checkout's local-data/port. The game data files src/ includes (config/game-data.sha256) come
   from the player's install (BEA_GAME_DIR, default the Steam folder), hash-checked. NVShaderFragments.inc, which the
   matching build writes from the retail executable's .data and no code reads, is zero-filled here.
2. Compile: a ninja file per target in local-data/port/build/<target>, every game translation unit in the x87 class
   with port/include/port.h forced in. --syntax checks without writing objects. FILE limits to those sources.
-k keeps going after errors and prints a census of the diagnostics.
"""
import argparse
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from collections import Counter
from contextlib import nullcontext
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "tools"))
import deps  # noqa: E402
import ice_deps  # noqa: E402
import network_source_id  # noqa: E402

PORT = deps.PORT
ROOT = PORT.parent                        # this checkout (worktree), whose src/ is ported
SRC = ROOT / "src"
MIRROR_ROOT = deps.WORK / "mirror"
MIRROR = MIRROR_ROOT / "src"              # src/ mirrored; linklib/ beside it, so its "..\src\" includes resolve
BUILD = deps.WORK / "build"
GAME = Path(os.environ.get("BEA_GAME_DIR", Path.home() / ".local/share/Steam/steamapps/common/Battle Engine Aquila"))
NV_FRAGMENTS_SIZE = 0x63C108 - 0x634550   # tools/decomp.py SPECIMEN_DATA

# C++ only: VC6's template lookup (unqualified names in dependent bases, Array.h) needs -fms-compatibility, which stops
# clang defining __GNUC__ that glibc's and MinGW's headers test, so its usual values are restored. The C files (data
# only) keep plain C, where -fms-compatibility would also drop __STDC__.
MSCXX = ["-fms-compatibility", "-fms-compatibility-version=19.20",
         "-D__GNUC__=4", "-D__GNUC_MINOR__=2", "-D__GNUC_PATCHLEVEL__=1", "-D__GNUC_STDC_INLINE__=1"]
# glibc 2.31's sys/cdefs.h (the old-glibc sysroot, deps.py SYSROOT) refuses __GNUC__ without __STDC__ ("You need a ISO C
# conforming compiler"), a check later glibc dropped; no other header the build reads tests __STDC__ (only zconf.h, which
# also accepts __cplusplus), so defining it changes nothing else.
if deps.SYSROOT:
    MSCXX.append("-D__STDC__=1")
# -fno-autolink: the sources' #pragma comment(lib, ...) (d3dx8, nvtristrip, imagehlp) name libraries the port replaces.
# -fno-sized-deallocation: VC6's delete is operator delete(void *), the game's own (port.h, PORT_ARRAY_FORMS).
COMMON = ["-fms-extensions", "-fno-autolink", "-fno-sized-deallocation", "-fno-strict-aliasing", "-fwrapv", "-malign-double", "-mms-bitfields", "-fshort-wchar",
          "-g", "-O2", "-Wno-pragma-pack", "-Wno-c++11-narrowing", "-Wno-reserved-user-defined-literal",
          "-Wno-microsoft", "-Wno-address-of-temporary", "-Wno-writable-strings", "-Wno-invalid-offsetof", "-ferror-limit=50"]
PORT_WARN_COMMON = ["-Wall", "-Wextra", "-Wformat=2", "-Wuninitialized",
                    "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-format-nonliteral"]
X87 = ["-mno-sse", "-mfpmath=387"]
# Linux: wchar_t is 2 bytes (-fshort-wchar) but glibc's wide functions take 4-byte units, and LLVM turns a wide-string
# loop into a call to them (the loop-idiom pass made port_wcslen call glibc's wcslen: the tutorial's first message got
# 8,053 characters and never ended). These are not library calls the port may use.
NO_WIDE_LIBCALLS = ["-fno-builtin-" + f for f in ("wcslen", "wcscmp", "wcsncmp", "wcschr", "wcscpy", "wcsncpy", "wcscat",
                                                  "wmemcmp", "wmemchr", "wmemcpy", "wmemmove", "wmemset")]
# VC6 at /O2 computes these as inline x87 instructions (port/platform/common/x87math.cpp). Game files call them as
# functions, renamed in their objects to the port's x87 versions (GAME_MATH); clang must not fold, shrink or inline
# them on its own.
X87_MATH = ["sin", "cos", "tan", "atan", "atan2", "sqrt", "exp", "log", "log10", "asin", "acos"]
GAME_MATH = {f + suffix: f"bea_x87_{f}{suffix}" for f in X87_MATH for suffix in ("", "f")}
NO_MATH_BUILTINS = ["-fno-builtin-" + f for f in GAME_MATH]
# The Linux target compiles with the pinned LLVM release (deps.lock "llvm", unpacked by `deps.py toolchain`), never the
# system clang: the system's 22.1.8 -> 23.1.3 upgrade (2026-10-20) changed the game's behaviour (port/PARITY.md, Compiler).
LINUX_LLVM = deps.DATA / "llvm/bin"
LINUX_CLANG_VERSION = "clang version 22.1.8"
TARGETS = {
    # BEA_PORT_SYSROOT=sniper adds the old-glibc sysroot (deps.py, SYSROOT) to every compile and link.
    "linux": dict(cxx=[str(LINUX_LLVM / "clang++"), "--target=i686-pc-linux-gnu"] + deps.sysroot_flags() + NO_WIDE_LIBCALLS,
                  cc=[str(LINUX_LLVM / "clang"), "--target=i686-pc-linux-gnu"] + deps.sysroot_flags() + NO_WIDE_LIBCALLS,
                  includes=[PORT / "include/linux", deps.DATA / "dxvk-native/usr/include/dxvk"]),
    "windows": dict(cxx=[str(deps.DATA / "llvm-mingw/bin/i686-w64-mingw32-clang++")],
                    cc=[str(deps.DATA / "llvm-mingw/bin/i686-w64-mingw32-clang")],
                    includes=[PORT / "include/windows"]),
}

def system_header_names():
    """Lower-cased name -> real name of every header in the port's and the targets' include directories."""
    names = {}
    dirs = [PORT / "include", PORT / "d3dx/include", PORT / "include/linux", PORT / "include/windows",
            deps.DATA / "dxvk-native/usr/include/dxvk", deps.DATA / "llvm-mingw/generic-w64-mingw32/include"]
    for d in dirs:
        if d.is_dir():
            for f in d.iterdir():
                names.setdefault(f.name.lower(), f.name)
    return names


SYSTEM_NAMES = {}
INCLUDE = re.compile(r'^(\s*#\s*include\s*)([<"])([^>"]+)([>"])', re.M)


def tracked_sources():
    """src/'s and linklib/'s tracked files (linklib/ holds the link-only definitions whose owner is still open)."""
    # Match the source-identity helper's explicit-root index authority. A caller's alternate index or
    # worktree must not select different compiler inputs from those bound into network compatibility.
    env = {key: value for key, value in os.environ.items() if not key.startswith("GIT_")}
    env.update(GIT_OPTIONAL_LOCKS="0", GIT_NO_LAZY_FETCH="1", GIT_CONFIG_NOSYSTEM="1",
               GIT_CONFIG_GLOBAL=os.devnull, GIT_LITERAL_PATHSPECS="1")
    out = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z", "src", "linklib"],
                         env=env, capture_output=True, check=True).stdout
    return [ROOT / p for p in out.decode().split("\0") if p]


class CaseIndex:
    """Case-insensitive lookup of mirror paths."""

    def __init__(self, files):
        self.by_lower = {}
        for f in files:
            self.by_lower.setdefault(str(f).lower(), f)

    def find(self, path: Path):
        return self.by_lower.get(str(os.path.normpath(path)).lower())


def normalise(text, here: Path, index: CaseIndex, search):
    def fix(m):
        lead, open_, name, close = m.groups()
        name = name.replace("\\", "/")
        if open_ == "<":
            return f"{lead}<{name.lower()}>"
        for base in [here] + search:
            hit = index.find(base / name)
            if hit is not None:
                rel = os.path.relpath(hit, here) if base == here else os.path.relpath(hit, base)
                return f'{lead}"{rel}"'
        # Not a game file: take the case of the system or port header it names ("Vfw.h" is vfw.h).
        return f'{lead}"{SYSTEM_NAMES.get(name.lower(), name)}"'
    return INCLUDE.sub(fix, text)


def write_if_changed(path: Path, data: bytes):
    if not path.exists() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


# The switches that make a program a test build, never to be shipped, by the define each adds: test probes, proof switches and god mode
# (--commander-test, --play-unit-test) or a loader that releases keep off (--mods-windows-test).
TEST_BUILD_SWITCHES = (("-DCE_COMMANDER_TEST", "commander-test"), ("-DCE_PLAYUNIT_TEST", "play-unit-test"),
                       ("-DPORT_MODS_WINDOWS_ON", "mods-windows-test"), ("-DCE_MARKER_TEST", "marker-test"),
                       ("-DCE_LOCKSTEP_FENCE_CONTROL", "lockstep-fence-control"),
                       ("-DCE_NET_TEST_AUTOMATION", "test-automation"))


def test_build_switches(defines) -> list:
    """The test switches among a build's defines, by their command-line names."""
    return [name for define, name in TEST_BUILD_SWITCHES if any(flag.startswith(define) for flag in defines)]


def flavour_marker(existing: str, word: str, mark=(), clear=(), switches=()) -> bytes:
    """The text of the build folder's flavour.txt, which the packager reads: the flavour word on the first line, then a line
    "test-build TARGET: SWITCH ..." for each target whose program was last built with a test switch, so that package.py can refuse it
    (a test build's flavour word is the release's own). `existing` is the file's text so far: a target neither marked nor cleared now
    keeps its line, because its program is still the one that earlier build made. `mark` are the targets about to be built with
    `switches`; `clear` are targets whose build without a test switch has just succeeded. A test line this cannot read is kept as it is."""
    kept, unread = {}, []
    for line in existing.splitlines()[1:]:
        found = re.fullmatch(r"test-build (linux|windows): ([a-z]+(?:-[a-z]+)*(?: [a-z]+(?:-[a-z]+)*)*)", line)
        if found:
            kept[found.group(1)] = found.group(2)
        elif line.strip():
            unread.append(line)
    for target in mark:
        kept[target] = " ".join(switches)
    for target in clear:
        kept.pop(target, None)
    return "".join([word + "\n"] + [f"test-build {target}: {kept[target]}\n" for target in ("linux", "windows") if target in kept] +
                   [line + "\n" for line in unread]).encode()


def write_flavour_marker(word=None, mark=(), clear=(), switches=()):
    path = BUILD / "flavour.txt"
    existing = path.read_text() if path.exists() else ""
    write_if_changed(path, flavour_marker(existing, word or (existing.splitlines() or ["public"])[0], mark, clear, switches))


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _mirror_stamp_matches(stamp_path: Path, manifest: str) -> bool:
    if not stamp_path.is_file() or not MIRROR_ROOT.is_dir():
        return False
    try:
        stamp = json.loads(stamp_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    if stamp.get("manifest") != manifest:
        return False
    expected = stamp.get("files")
    if not isinstance(expected, dict):
        return False
    actual = {}
    for p in MIRROR_ROOT.rglob("*"):
        if p.is_file():
            st = p.stat()
            actual[p.relative_to(MIRROR_ROOT).as_posix()] = [st.st_size, st.st_mtime_ns]
    return actual == expected



CE_SRC_OPEN_RE = re.compile(r"^#ifndef BEA_SEALED /\* ce: ([0-9]{4}(?: [0-9]{4})*) \*/$")
CE_SRC_PP_RE = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b")


def _normalize_skip_ids(skip) -> frozenset[str]:
    ids = set()
    for item in skip:
        s = str(item)
        m = re.match(r"^([0-9]{4})(?:\b|-)", s)
        if m:
            ids.add(m.group(1))
    return frozenset(ids)


def ce_src_blocks(text: str):
    """Yield (ids_tuple, port_lines, sealed_lines, start_line) for every BEA_SEALED block in a port/ce-src/ file."""
    state = 0
    pp_depth = 0
    ids = ()
    port_lines, sealed_lines = [], []
    start_line = 0
    for lineno, line in enumerate(text.splitlines(keepends=True), 1):
        s = line.strip()
        if state == 0:
            m = CE_SRC_OPEN_RE.match(s)
            if m:
                state = 1
                pp_depth = 0
                ids = tuple(m.group(1).split())
                port_lines, sealed_lines = [], []
                start_line = lineno
                continue
            if "BEA_SEALED" in line:
                raise RuntimeError(f"malformed BEA_SEALED line at line {lineno}: {line!r}")
        elif state == 1:
            if CE_SRC_OPEN_RE.match(s):
                raise RuntimeError(f"nested BEA_SEALED block at line {lineno}")
            pm = CE_SRC_PP_RE.match(line)
            k = pm.group(1) if pm else None
            if k in ("if", "ifdef", "ifndef"):
                pp_depth += 1
            elif k == "else" and pp_depth == 0:
                if s != "#else":
                    raise RuntimeError(f"unexpected #else form at line {lineno}: {line!r}")
                state = 2
                continue
            elif k == "endif":
                if pp_depth == 0:
                    if s != "#endif /* ce */":
                        raise RuntimeError(f"unexpected #endif at line {lineno}: {line!r}")
                    yield ids, port_lines, sealed_lines, start_line
                    state = 0
                    continue
                pp_depth -= 1
            port_lines.append(line)
        elif state == 2:
            if CE_SRC_OPEN_RE.match(s):
                raise RuntimeError(f"nested BEA_SEALED block at line {lineno}")
            pm = CE_SRC_PP_RE.match(line)
            k = pm.group(1) if pm else None
            if k in ("if", "ifdef", "ifndef"):
                pp_depth += 1
            elif k == "endif":
                if pp_depth == 0:
                    if s != "#endif /* ce */":
                        raise RuntimeError(f"unexpected #endif at line {lineno}: {line!r}")
                    yield ids, port_lines, sealed_lines, start_line
                    state = 0
                    continue
                pp_depth -= 1
            sealed_lines.append(line)
    if state != 0:
        raise RuntimeError(f"unclosed BEA_SEALED block starting at line {start_line}")


def project_ce_src(text: str, *, sealed: bool = False, skip_ids: frozenset[str] = frozenset(), filename: str = "<ce-src>") -> str:
    """Project a port/ce-src/ overlay file by resolving its #ifndef BEA_SEALED blocks without emitting #line."""
    out = []
    state = 0
    pp_depth = 0
    use_sealed = False
    start_line = 0
    for lineno, line in enumerate(text.splitlines(keepends=True), 1):
        s = line.strip()
        if state == 0:
            m = CE_SRC_OPEN_RE.match(s)
            if m:
                block_ids = set(m.group(1).split())
                if sealed:
                    use_sealed = True
                elif not skip_ids:
                    use_sealed = False
                else:
                    hit = block_ids & skip_ids
                    if not hit:
                        use_sealed = False
                    elif block_ids <= skip_ids:
                        use_sealed = True
                    else:
                        raise RuntimeError(
                            f"{filename}:{lineno}: partial overlap skipping {sorted(hit)} in block {sorted(block_ids)}"
                        )
                state = 1
                pp_depth = 0
                start_line = lineno
                continue
            if "BEA_SEALED" in line:
                raise RuntimeError(f"{filename}:{lineno}: malformed BEA_SEALED line: {line!r}")
            out.append(line)
        elif state == 1:
            if CE_SRC_OPEN_RE.match(s):
                raise RuntimeError(f"{filename}:{lineno}: nested BEA_SEALED block")
            pm = CE_SRC_PP_RE.match(line)
            k = pm.group(1) if pm else None
            if k in ("if", "ifdef", "ifndef"):
                pp_depth += 1
            elif k == "else" and pp_depth == 0:
                if s != "#else":
                    raise RuntimeError(f"{filename}:{lineno}: unexpected #else form: {line!r}")
                state = 2
                continue
            elif k == "endif":
                if pp_depth == 0:
                    if s != "#endif /* ce */":
                        raise RuntimeError(f"{filename}:{lineno}: unexpected #endif: {line!r}")
                    state = 0
                    continue
                pp_depth -= 1
            if not use_sealed:
                out.append(line)
        elif state == 2:
            if CE_SRC_OPEN_RE.match(s):
                raise RuntimeError(f"{filename}:{lineno}: nested BEA_SEALED block")
            pm = CE_SRC_PP_RE.match(line)
            k = pm.group(1) if pm else None
            if k in ("if", "ifdef", "ifndef"):
                pp_depth += 1
            elif k == "endif":
                if pp_depth == 0:
                    if s != "#endif /* ce */":
                        raise RuntimeError(f"{filename}:{lineno}: unexpected #endif: {line!r}")
                    state = 0
                    continue
                pp_depth -= 1
            if use_sealed:
                out.append(line)
    if state != 0:
        raise RuntimeError(f"{filename}:{start_line}: unclosed BEA_SEALED block")
    return "".join(out)


def build_mirror(resolve_off=False):
    SYSTEM_NAMES.update(system_header_names())
    files = tracked_sources()
    rel = [f.relative_to(ROOT) for f in files]            # src/... and linklib/...
    use_public_host = PUBLIC or TEST_AUTOMATION
    if use_public_host:
        # A checkout without the replaced files (the public export leaves them out) still gets the replacements, under
        # the same src/ names, so includes and the object list resolve.
        for name in PUBLIC_REPLACEMENTS:
            if Path("src") / name not in rel and (PORT / "platform/public" / name).exists():
                files.append(PORT / "platform/public" / name)
                rel.append(Path("src") / name)
    data_rows = [l.split(maxsplit=1) for l in (ROOT / "config/game-data.sha256").read_text().splitlines() if l.strip()]
    ce_src_dir = PORT / "ce-src"
    resolved_sources = []
    unreplaced = []
    h = hashlib.sha256()
    h.update(f"mirror-v2\0{int(use_public_host)}\0{int(resolve_off)}\0{NV_FRAGMENTS_SIZE}\0".encode())
    for k, v in sorted(SYSTEM_NAMES.items()):
        h.update(f"sys:{k}={v}\0".encode())
    for src, r in zip(files, rel):
        is_overlay = False
        used_public_replacement = False
        if use_public_host and r.parent == Path("src") and r.name in PUBLIC_REPLACEMENTS:
            if (PORT / "platform/public" / r.name).exists():
                src = PORT / "platform/public" / r.name    # the public build's own version (PUBLIC_REPLACEMENTS)
                used_public_replacement = True
            else:
                unreplaced.append(r.name)
        if not used_public_replacement and r.parts[0] == "src":
            overlay = ce_src_dir / r.relative_to("src")
            if overlay.is_file():
                src = overlay
                is_overlay = True
        raw = src.read_bytes()
        resolved_sources.append((src, r, raw, is_overlay))
        tag = "ce-src" if is_overlay else "src"
        h.update(f"{tag}:{r.as_posix()}={_sha256_bytes(raw)}\0".encode())
    data_blobs = []
    for digest, r in data_rows:
        source = GAME / r
        if not source.is_file():
            source = next((p for p in GAME.rglob("*") if str(p.relative_to(GAME)).lower() == r.lower()), source)
        blob = source.read_bytes()
        if _sha256_bytes(blob) != digest:
            raise SystemExit(f"{source}: differs from config/game-data.sha256 (set BEA_GAME_DIR to the game's folder)")
        data_blobs.append((r, blob))
        h.update(f"data:{r}={digest}\0".encode())
    manifest = h.hexdigest()
    stamp_path = MIRROR_ROOT.parent / f".{MIRROR_ROOT.name}.stamp.json"
    if _mirror_stamp_matches(stamp_path, manifest):
        if PUBLIC and unreplaced:
            print(f"build: --public without replacements for {', '.join(unreplaced)}: not shippable", file=sys.stderr)
        return [MIRROR_ROOT / r for r in rel if r.suffix.lower() in (".c", ".cpp")]

    # Stage projected, normalised (and, for default public builds, CE_NETWORK_OFF-resolved) files outside MIRROR_ROOT,
    # then sync only bytes that actually changed. That keeps unchanged files' mtimes stable across builds.
    stage_root = MIRROR_ROOT.parent / f".{MIRROR_ROOT.name}.stage"
    if stage_root.exists():
        shutil.rmtree(stage_root)
    stage_src = stage_root / "src"
    stage_targets = [stage_root / r for r in rel] + [stage_src / r for _, r in data_rows] + [stage_src / "data/NVShaderFragments.inc"]
    index = CaseIndex(stage_targets)
    search = [stage_src, stage_src / "MissionScript"]
    try:
        for src, r, raw, is_overlay in resolved_sources:
            if src.suffix.lower() in (".c", ".cpp", ".h", ".inc", ".hpp"):
                text = raw.decode("latin-1")
                if is_overlay:
                    text = project_ce_src(text, sealed=False, filename=str(src))
                raw = normalise(text, (stage_root / r).parent, index, search).encode("latin-1")
            dst = stage_root / r
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(raw)
        for r, blob in data_blobs:
            dst = stage_src / r
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(blob)
        nv = stage_src / "data/NVShaderFragments.inc"
        nv.parent.mkdir(parents=True, exist_ok=True)
        nv.write_bytes((",\n".join(", ".join(["0x00"] * 16) for _ in range(NV_FRAGMENTS_SIZE // 16)) + "\n").encode())
        if resolve_off:
            resolve_network_off(sorted(stage_root.rglob("*")))
        if PUBLIC:
            # package.py refuses a build that still compiled a file the public build must replace.
            if unreplaced:
                print(f"build: --public without replacements for {', '.join(unreplaced)}: not shippable", file=sys.stderr)
            (stage_root / "public-unreplaced.txt").write_bytes("".join(n + "\n" for n in unreplaced).encode())
        staged = {p.relative_to(stage_root): p for p in sorted(stage_root.rglob("*")) if p.is_file()}
        for rel_p, staged_p in staged.items():
            write_if_changed(MIRROR_ROOT / rel_p, staged_p.read_bytes())
        # Files no longer in src/ leave the mirror.
        keep = {MIRROR_ROOT / rel_p for rel_p in staged}
        if MIRROR_ROOT.is_dir():
            for p in sorted(MIRROR_ROOT.rglob("*"), reverse=True):
                if p.is_file() and p not in keep:
                    p.unlink()
        file_stats = {}
        for rel_p in staged:
            st = (MIRROR_ROOT / rel_p).stat()
            file_stats[rel_p.as_posix()] = [st.st_size, st.st_mtime_ns]
        stamp_tmp = stamp_path.with_suffix(".tmp")
        stamp_tmp.parent.mkdir(parents=True, exist_ok=True)
        stamp_tmp.write_text(json.dumps({"manifest": manifest, "files": file_stats}, sort_keys=True), encoding="utf-8")
        stamp_tmp.replace(stamp_path)
    finally:
        if stage_root.exists():
            shutil.rmtree(stage_root)
    return [MIRROR_ROOT / r for r in rel if r.suffix.lower() in (".c", ".cpp")]


_BUILD_MIRROR = build_mirror


NVTRISTRIP = "NvTriStrip-c40ad04c7fec77be6af9d4ebc0c64da80241984f/NvTriStrip"


def module_flags(module):
    """port/<module>/flags.txt: `file: -flags` lines appended to that file's compile; '#' lines are comments."""
    flags = {}
    f = PORT / module / "flags.txt"
    if f.exists():
        for line in f.read_text().splitlines():
            if line.strip() and not line.lstrip().startswith("#") and ":" in line:
                name, extra = line.split(":", 1)
                flags[name.strip()] = extra.strip()
    return flags


def network_view(text, off=False):
    """The text with its CE_NETWORK_OFF conditionals resolved: off=True as a --public build sees it (the network's hooks gone, the
    original code kept), off=False as a build with the network sees it. Other conditionals are left alone. Tests read patched source
    through this when they look for the text a hook produces."""
    out, stack = [], []        # None: an ordinary conditional; [kept]: a CE_NETWORK_OFF one
    for line in text.split("\n"):
        s = line.strip()
        if re.match(r"#\s*ifndef\s+CE_NETWORK_OFF\b", s):
            stack.append([not off])
            continue
        if re.match(r"#\s*ifdef\s+CE_NETWORK_OFF\b", s):
            stack.append([off])
            continue
        if re.match(r"#\s*if", s):
            stack.append(None)
        elif re.match(r"#\s*else\b", s) and stack and stack[-1] is not None:
            stack[-1][0] = not stack[-1][0]
            continue
        elif re.match(r"#\s*endif\b", s) and stack:
            if stack.pop() is not None:
                continue
        if all(e is None or e[0] for e in stack):
            out.append(line)
    if stack:
        raise ValueError("unbalanced conditionals")
    return "\n".join(out)


NETWORK_CODE = (".c", ".cpp", ".h", ".hpp", ".inl", ".inc")


def resolve_network_off(paths):
    """The default public build (no network): each of these mirror files that holds a CE_NETWORK_OFF conditional is rewritten with it resolved
    (network_view, off=True), so the compiler is given main's text itself, line for line. Defining CE_NETWORK_OFF alone would leave the
    network's guarded lines in the file: the preprocessor skips them but still counts them, which moves every __LINE__ after a hook (the
    game's new(...) passes one to the allocator) and every line table in the debug information."""
    for path in paths:
        if path.suffix.lower() not in NETWORK_CODE or not path.is_file():
            continue
        raw = path.read_bytes()
        if b"CE_NETWORK_OFF" in raw:
            write_if_changed(path, network_view(raw.decode("latin-1"), off=True).encode("latin-1"))


RESOLVED = BUILD / "resolved"
VIEW = RESOLVED / "port"       # a default public build's copy of the port's code (build_port_view)
VIEW_SKIPPED = {"tools", "tests", "network", "nettest-kit", "patches", "deps-patches", "ce-src"}


def default_flavour():
    """build.py --public without --with-network: the build that must be main's (nothing of the network in it)."""
    return PUBLIC and not WITH_NETWORK


def build_port_view():
    """The default public build compiles a copy of the port's code with its CE_NETWORK_OFF conditionals resolved, under RESOLVED/port: every
    file holds main's text line for line, which the preprocessor alone cannot give (it skips the network's lines but still counts them: every
    __LINE__ after a hook and every line table in the debug information moves, and so does the linker's hash of the image that the stripped
    program still carries). Files that hold no conditional are copied as they are. RESOLVED is mapped to "." like the checkout, and last in
    the list, because the compiler's debug-information map takes the last entry that matches (the checkout's own entry would rename the view's
    include directories in the line tables), so __FILE__ and the debug names read as the original files'. The network's own directory and the tools are not copied: a
    default build that reached for one would not find it."""
    keep = set()
    for path in sorted(PORT.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in NETWORK_CODE:
            continue
        rel = path.relative_to(PORT)
        if set(rel.parts[:-1]) & VIEW_SKIPPED:
            continue
        raw = path.read_bytes()
        if b"CE_NETWORK_OFF" in raw:
            raw = network_view(raw.decode("latin-1"), off=True).encode("latin-1")
        write_if_changed(VIEW / rel, raw)
        keep.add(VIEW / rel)
    for stale in sorted(VIEW.rglob("*"), reverse=True):
        if stale.is_file() and stale not in keep:
            stale.unlink()


def cc_path(path):
    """A port file or include directory as the compiler is given it: in a default public build the copy under VIEW."""
    path = Path(path)
    if default_flavour() and path.is_relative_to(PORT) and not (set(path.relative_to(PORT).parts) & VIEW_SKIPPED):
        return VIEW / path.relative_to(PORT)
    return path


def _mirror_index():
    SYSTEM_NAMES.update(system_header_names())
    rows = [l.split(maxsplit=1) for l in (ROOT / "config/game-data.sha256").read_text().splitlines() if l.strip()]
    targets = ([MIRROR_ROOT / f.relative_to(ROOT) for f in tracked_sources()] + [MIRROR / r for _, r in rows] +
               [MIRROR / "data/NVShaderFragments.inc"])
    return CaseIndex(targets), [MIRROR, MIRROR / "MissionScript"]


def mirror_text(name, root=ROOT):
    """root's src/NAME as the mirror holds it before any overlay: include names and their case normalised as build_mirror does."""
    index, search = _mirror_index()
    raw = (Path(root) / "src" / name).read_bytes().decode("latin-1")
    return normalise(raw, (MIRROR / name).parent, index, search).encode("latin-1")


def _normalize_id_arg(block_id) -> frozenset[str]:
    if isinstance(block_id, (str, Path)):
        return _normalize_skip_ids((block_id,))
    return _normalize_skip_ids(block_id)


def overlay_id_closure(block_id, names=None, root=ROOT) -> frozenset[str]:
    """Transitive closure of 4-digit block IDs sharing any BEA_SEALED block with block_id (optionally within names)."""
    want = set(_normalize_id_arg(block_id))
    ce_src_dir = Path(root) / "port/ce-src"
    if not ce_src_dir.is_dir():
        return frozenset(want)
    paths = [ce_src_dir / n for n in names if (ce_src_dir / n).is_file()] if names is not None else [p for p in sorted(ce_src_dir.rglob("*")) if p.is_file()]
    block_sets = []
    for path in paths:
        raw = path.read_bytes().decode("latin-1")
        for ids, _, _, _ in ce_src_blocks(raw):
            block_sets.append(set(ids))
    changed = True
    while changed:
        changed = False
        for s in block_sets:
            if (s & want) and not (s <= want):
                want |= s
                changed = True
    return frozenset(want)


def overlay_ids(root=ROOT) -> list[str]:
    """Sorted unique 4-digit CE block IDs present across root/port/ce-src/."""
    ce_src_dir = Path(root) / "port/ce-src"
    ids = set()
    if ce_src_dir.is_dir():
        for path in sorted(ce_src_dir.rglob("*")):
            if not path.is_file():
                continue
            raw = path.read_bytes().decode("latin-1")
            for block_ids, _, _, _ in ce_src_blocks(raw):
                ids.update(block_ids)
    return sorted(ids)


def overlay_blocks(block_id, root=ROOT) -> list[tuple[str, tuple[str, ...], list[str], list[str], int]]:
    """Return [(rel_posix, ids, port_lines, sealed_lines, start_line), ...] for every block in port/ce-src/ matching block_id."""
    want = _normalize_id_arg(block_id)
    if not want:
        raise ValueError(f"no 4-digit CE block ID in {block_id!r}")
    ce_src_dir = Path(root) / "port/ce-src"
    found = []
    if ce_src_dir.is_dir():
        for path in sorted(ce_src_dir.rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(ce_src_dir).as_posix()
            raw = path.read_bytes().decode("latin-1")
            for ids, port_lines, sealed_lines, start_line in ce_src_blocks(raw):
                if want & set(ids):
                    found.append((rel, ids, port_lines, sealed_lines, start_line))
    return found


def overlay_files_for_id(block_id, root=ROOT) -> list[Path]:
    """Sorted port/ce-src/ Paths containing at least one BEA_SEALED block matching block_id."""
    ce_src_dir = Path(root) / "port/ce-src"
    rels = sorted({rel for rel, _, _, _, _ in overlay_blocks(block_id, root=root)})
    return [ce_src_dir / rel for rel in rels]


def overlay_blocks_text(block_id, root=ROOT) -> str:
    """Concatenated port-side lines of every BEA_SEALED block matching block_id across port/ce-src/."""
    return "".join("".join(port_lines) for _, _, port_lines, _, _ in overlay_blocks(block_id, root=root))


def overlay_diff_text(block_id, root=ROOT) -> str:
    """Unified-diff-style rendering of every BEA_SEALED block matching block_id across port/ce-src/."""
    by_file: dict[str, list[tuple[tuple[str, ...], list[str], list[str], int]]] = {}
    for rel, ids, port_lines, sealed_lines, start_line in overlay_blocks(block_id, root=root):
        by_file.setdefault(rel, []).append((ids, port_lines, sealed_lines, start_line))
    out = []
    for rel, blocks in by_file.items():
        out.append(f"--- a/{rel}\n+++ b/{rel}\n")
        for ids, port_lines, sealed_lines, start_line in blocks:
            out.append(f"@@ -{start_line},{len(sealed_lines)} +{start_line},{len(port_lines)} @@ /* ce: {' '.join(ids)} */\n")
            for line in sealed_lines:
                out.append("-" + line + ("" if line.endswith("\n") else "\n"))
            for line in port_lines:
                out.append("+" + line + ("" if line.endswith("\n") else "\n"))
    return "".join(out)


def overlay_sha256(block_id=None, root=ROOT) -> dict[str, str]:
    """{rel_from_root: sha256} for port/ce-src/ files matching block_id (or all port/ce-src/ files when block_id is None)."""
    root_path = Path(root)
    if block_id is None:
        ce_src_dir = root_path / "port/ce-src"
        paths = [p for p in sorted(ce_src_dir.rglob("*")) if p.is_file()] if ce_src_dir.is_dir() else []
    else:
        paths = overlay_files_for_id(block_id, root=root_path)
    return {p.relative_to(root_path).as_posix(): _sha256_bytes(p.read_bytes()) for p in paths}


def overlay_file_sha256(names, root=ROOT) -> dict[str, str]:
    """{rel_from_root: sha256} for each source NAME, hashing port/ce-src/NAME if overlaid else src/NAME."""
    root_path = Path(root)
    out = {}
    for name in names:
        overlay = root_path / "port/ce-src" / name
        target = overlay if overlay.is_file() else (root_path / "src" / name)
        out[target.relative_to(root_path).as_posix()] = _sha256_bytes(target.read_bytes())
    return out


def patched_text(names, skip=(), network=None, *, root=ROOT, sealed=False, only=None):
    """{name: text} of src/NAME in the mirror's form with its port/ce-src/ overlay projected (skip: block/patch IDs left out;
    only: if given, project only blocks matching those IDs and leave all other blocks sealed).
    network None leaves the CE_NETWORK_OFF conditionals in; False resolves them as a --public build sees the text, True as a build
    with the network sees it (network_view). Raises RuntimeError on partial overlap when skipping an ID inside a multi-ID block."""
    names = list(names)
    skip_ids = _normalize_skip_ids(skip)
    only_ids = _normalize_id_arg(only) if only is not None else None
    index, search = _mirror_index()
    root_path = Path(root)
    ce_src_dir = root_path / "port/ce-src"
    texts = {}
    for name in names:
        overlay = ce_src_dir / name
        if overlay.is_file():
            raw = overlay.read_bytes().decode("latin-1")
            eff_skip = skip_ids
            if only_ids is not None:
                file_ids = {i for b_ids, _, _, _ in ce_src_blocks(raw) for i in b_ids}
                eff_skip = skip_ids | (file_ids - only_ids)
            projected = project_ce_src(raw, sealed=sealed, skip_ids=eff_skip, filename=str(overlay))
            texts[name] = normalise(projected, (MIRROR / name).parent, index, search)
        else:
            raw = (root_path / "src" / name).read_bytes().decode("latin-1")
            texts[name] = normalise(raw, (MIRROR / name).parent, index, search)
    return texts if network is None else {name: network_view(text, off=not network) for name, text in texts.items()}


def network_module(source):
    """The files that exist only for the network (their callers' hooks are guarded by CE_NETWORK_OFF)."""
    path = Path(source)
    return (path.parent == PORT / "network" or path.name in ("monocypher.c", "monocypher-ed25519.c", "ce_netlobby.cpp", "ce_netcode.cpp",
                                                           "ce_netpages.cpp", "ce_map_preview.cpp", "typeinfo_bridge.cpp", "private_ui_input.cpp")
            or (path.parent == PORT / "game" and (path.name.startswith("ce_network_") or path.name.startswith("ce_online_"))))


ICE_BINARY_TAG = "CE-NET-FEATURE:ICE-LIBJUICE:1"
NATIVE_SIGNALING_TAG = "CE-NATIVE-SIGNALING-V1"
NATIVE_SIGNALING_SOURCES = frozenset(("signaling_provider.cpp", "signaling_https.cpp", "online_lobby_client.cpp"))
ONLINE_SIGNALING_GAME_MODULES = frozenset(("ce_online_service.cpp",))
TEXT_CHAT_SOURCES = ("text_chat.cpp", "text_chat_owner.cpp", "media_profile.cpp")


def ice_marker_source():
    """A loadable feature tag retained by the compiler and an explicit linker root, including under LTO/strip."""
    source = BUILD / "ice-feature.c"
    write_if_changed(source, ('__attribute__((used)) const char ce_network_ice_feature_marker[] = "' +
                             ICE_BINARY_TAG + '";\n').encode("ascii"))
    return source


def native_signaling_marker_source():
    """Only the explicit profile gets this retained, loadable binary tag."""
    source = BUILD / "native-signaling-feature.c"
    write_if_changed(source, ('__attribute__((used)) const char ce_network_native_signaling_feature_marker[] = "' +
                             NATIVE_SIGNALING_TAG + '";\n').encode("ascii"))
    return source


def native_signaling_backend(target):
    return {"linux": "libcurl-gnutls", "windows": "winhttp"}[target]


def native_signaling_dependency(target):
    """Use only the existing pinned SDK/import library; never a host curl fallback."""
    if target == "linux":
        if deps.SYSROOT_NAME != "sniper" or deps.SYSROOT is None:
            raise SystemExit("native signaling requires the pinned sniper SDK for Linux")
        base = deps.SYSROOT
        path = base / "usr/lib/i386-linux-gnu/libcurl-gnutls.so"
    elif target == "windows":
        base = deps.DATA / "llvm-mingw"
        path = base / "i686-w64-mingw32/lib/libwinhttp.a"
    else:
        raise ValueError("unsupported native signaling target")
    if not path.is_file() or not path.resolve().is_relative_to(base.resolve()):
        raise SystemExit("native signaling pinned HTTPS dependency is unavailable")
    return path


def stage_native_signaling_libs():
    """Stage the pinned non-system sniper SDK TLS/curl runtime libraries into BUILD/linux/lib
    with DT_RUNPATH=$ORIGIN so direct runs of local-data/port/build/linux/bea resolve libcurl-gnutls.so.4
    and its transitive dependencies via $ORIGIN/lib without LD_LIBRARY_PATH."""
    import package
    import package_signaling_inputs
    pins = package_signaling_inputs.load_manifest()
    lib_dir = BUILD / "linux/lib"
    lib_dir.mkdir(parents=True, exist_ok=True)
    for row in pins["libraries"]:
        src = deps.SYSROOT / row["path"]
        data = package.set_elf32_runpath(package_signaling_inputs.read_pinned(src, row))
        dst = lib_dir / row["soname"]
        if not dst.is_file() or dst.read_bytes() != data:
            deps.write_cache_file(dst, data)
            dst.chmod(0o755)


def write_deps_record(target):
    """Record, privately (local-data only, never packaged), the dependency root this build read and the receipt of each
    library it linked from there. A build never falls back to another root: every receipt named here must lie inside
    deps.DATA, or the build stops; tools that take a build (the private-kit packager, the integrator's flavour builds)
    refuse one whose record names a root other than the one they declare."""
    def digest(path):
        with Path(path).open("rb") as stream:
            return hashlib.file_digest(stream, "sha256").hexdigest()
    root = Path(deps.DATA).resolve()
    receipts = {"sdl3": deps.sdl_prefix(target) / ".bea-sdl3-build.json"}
    if WITH_ICE:
        receipts["libjuice"] = ice_deps.prefix(target) / ".bea-ice-build.json"
    libraries = {}
    for name, path in receipts.items():
        real = Path(path).resolve()
        if not real.is_file():
            raise SystemExit(f"{path}: the {name} receipt is missing from the dependency root {root}; nothing else is used")
        if root not in real.parents:
            raise SystemExit(f"{name}: its receipt {real} lies outside the dependency root {root}; nothing else is used")
        libraries[name] = dict(receipt=str(real), sha256=digest(real))
    record = dict(schema=1, target=target, dependency_root=str(root),
                  root_from="BEA_PORT_DATA" if os.environ.get("BEA_PORT_DATA") else "default", fallback=None,
                  libraries=libraries)
    deps.write_cache_file(BUILD / target / ".bea-deps.private.json", (json.dumps(record, sort_keys=True, indent=1) + "\n").encode())


def write_ice_link_receipt(target):
    """Record the successful optional game/launcher link without private paths or repository identifiers."""
    if not (PUBLIC and WITH_NETWORK and WITH_ICE):
        raise ValueError("an ICE link receipt requires the public network ICE profile")
    library = ice_deps.require(target)
    row, install = ice_deps.pin(), ice_deps.prefix(target)

    def digest(path):
        with Path(path).open("rb") as stream:
            return hashlib.file_digest(stream, "sha256").hexdigest()

    def artifact(name):
        path = BUILD / target / name
        return dict(name=name, size=path.stat().st_size, sha256=digest(path))

    game = "bea.exe" if target == "windows" else "bea"
    launcher = "onslaught-ce.exe" if target == "windows" else "onslaught-ce-launch"
    game_bytes = (BUILD / target / game).read_bytes()
    if ICE_BINARY_TAG.encode("ascii") + b"\0" not in game_bytes:
        raise SystemExit("optional ICE game is missing its retained feature marker")
    native_marker = NATIVE_SIGNALING_TAG.encode("ascii") + b"\0" in game_bytes
    if native_marker != WITH_NATIVE_SIGNALING:
        raise SystemExit("native signaling game marker does not match the requested profile")
    del game_bytes
    dependency = json.loads(deps.read_cache_file(install / ".bea-ice-build.json"))
    receipt = dict(schema=2, target=target, profile="public-network-ice", source_id=NETWORK_SOURCE_ID,
                   source_patches=dependency["source_patches"], source_tree_sha256=dependency["source_tree_sha256"],
                   build_recipe_sha256=digest(Path(__file__)), marker=ICE_BINARY_TAG,
                   system_clang=SYSTEM_CLANG, sysroot_name=deps.SYSROOT_NAME,
                   test_build=bool(test_build_switches(CE_DEFINES)) or TEST_KIT,
                   with_text_chat=WITH_TEXT_CHAT,
                   online_lobby_url=ONLINE_LOBBY_URL,
                   libjuice=dict(name=row["name"], version=row["version"], licence=row["licence"],
                                 source_sha256=row["sha"], source_url=row["url"],
                                 build_receipt_sha256=digest(install / ".bea-ice-build.json"),
                                 static_library_sha256=digest(library),
                                 header_sha256=digest(install / "include/juice/juice.h"),
                                 licence_text_sha256=digest(install / "licenses/MPL-2.0.txt")),
                   binaries=dict(game=artifact(game), launcher=artifact(launcher)))
    if WITH_NATIVE_SIGNALING:
        receipt["native_signaling"] = dict(enabled=True, marker=NATIVE_SIGNALING_TAG,
                                           https_backend=native_signaling_backend(target))
    deps.write_cache_file(BUILD / target / ".bea-ice-link.json",
                          (json.dumps(receipt, sort_keys=True) + "\n").encode())


def port_sources(target):
    """(source, rule, extra flags) for the port's own code and third-party sources linked into the program."""
    out = [(s, "dcxx", module_flags("d3dx").get(s.name, "")) for s in sorted((PORT / "d3dx/src").glob("*.cpp"))]
    # The modules port/dsound and port/bink replace the platform's stand-ins once they hold sources.
    replaced = {name for module, name in (("dsound", "dsound.cpp"), ("bink", "bink.cpp"))
                if any((PORT / module).glob("*.cpp"))}
    for module in ("dsound", "bink"):
        flags = module_flags(module)
        out += [(s, "pcxx", flags.get(s.name, "")) for s in sorted((PORT / module).glob("*.cpp"))]
    # Transport initialization remains explicit. Its buffers use the host allocator, not the game's private heap.
    mc = deps.SRC / "monocypher-4.0.2/src"
    if not (mc / "monocypher.c").is_file():
        deps.unpack(deps.lock()["monocypher"], deps.SRC)
    # Native OS ABI bridges override only their own layout flags; shared network structures keep pcxx's ABI.
    network_flags = module_flags("network")
    ice_include = f" -I{ice_deps.prefix(target) / 'include'}" if WITH_ICE else ""
    out += [(s, "pcxx", f"-I{mc}" + ice_include + network_identity_flag(s) + " " + network_flags.get(s.name, ""))
            for s in sorted((PORT / "network").glob("*.cpp"))
            if WITH_NATIVE_SIGNALING or s.name not in NATIVE_SIGNALING_SOURCES]
    if WITH_TEXT_CHAT:
        out += [(PORT / "network/optional" / name, "pcxx", f"-I{mc} -I{PORT / 'network'}" + ice_include)
                for name in TEXT_CHAT_SOURCES]
    out += [(mc / "monocypher.c", "pcc", "-w")]
    out += [(mc / "optional/monocypher-ed25519.c", "pcc", f"-w -I{mc}")]
    for d in ("common", target):
        out += [(s, "pcxx", network_identity_flag(s).strip()) for s in sorted((PORT / "platform" / d).glob("*.cpp"))
                if not (d == "common" and s.name in replaced)]
    # Game-object hooks keep the game's flags and allocator renames. HOST_BUFFER_GAME_MODULES (below) are the standalone
    # units beside them that own host STL buffers and native handles: they are compiled as port code and never see those renames.
    # The chat overlay, the network mission's ring and the co-op start's waiting screen are game-object hooks that also handle SDL events; the Windows
    # toolchain has no SDL of its own.
    game_extra = {name: f"-I{cc_path(deps.PREFIX_WIN / 'include')}" for name in ("ce_network_chat_ui.cpp", "ce_network_ring.cpp", "ce_network_wait.cpp", "ce_map_preview.cpp")} \
        if target == "windows" else {}
    # The museum's room writer takes two class identifiers from the game's oids.h, a header that holds only an enumeration.
    # -iquote lets the mirror answer quoted includes and nothing else: as -I it would also stand before the system directories
    # for every <angle> include of the standard library.
    online_extra = f"-I{mc} -I{PORT / 'network'}" + ice_include
    if ONLINE_LOBBY_URL:
        online_extra += f" '-DCE_ONLINE_LOBBY_DEFAULT_URL=\"{ONLINE_LOBBY_URL}\"'"
    host_extra = {
        "ce_museum_visit_generate.cpp": f"-iquote{MIRROR}",
        "ce_online_match.cpp": f"-I{PORT / 'network'}",
        "ce_online_service.cpp": online_extra,
        "ce_online_ui_bridge.cpp": f"-I{PORT / 'game'}",
    }
    out += [(s, 'pcxx' if s.name in HOST_BUFFER_GAME_MODULES else 'qcxx', host_extra.get(s.name, game_extra.get(s.name, "")))
            for s in sorted((PORT / "game").glob("*.cpp"))
            if WITH_NATIVE_SIGNALING or s.name not in ONLINE_SIGNALING_GAME_MODULES]
    if (PORT / "game/ai").is_dir():
        out += [(s, 'pcxx' if s.name in HOST_BUFFER_GAME_MODULES else 'qcxx', host_extra.get(s.name, f"-I{cc_path(PORT / 'game')}"))
                for s in sorted((PORT / "game/ai").glob("*.cpp"))]
    # The test kit's own files (any port file named *testkit*) are compiled only by --test-kit. Every other object is the same
    # compile as the candidate's: the kit reaches the game through testhooks.h and the features' plain accessors, so no
    # production file is compiled differently (the object receipt, write_object_receipt, shows it).
    if not TEST_KIT:
        out = [o for o in out if "testkit" not in Path(str(o[0])).name and Path(str(o[0])).name != "ce_test_bench.cpp"]
    if PUBLIC:
        # The default public build has no network (CE_NETWORK_OFF, defined below): none of its modules or hooks are compiled.
        # --with-network leaves those modules and hooks in, as a private build has them.
        if not WITH_NETWORK:
            out = [o for o in out if not network_module(o[0])]
            out = [(cc_path(src), rule, extra) for src, rule, extra in out]
        # The public build (--public): no NvTriStrip (its repository states no licence, port/PLAN.md). With retail data
        # the game never strips at run time; the stub refuses the raw-mesh path instead (port/platform/public).
        out = [o for o in out if o[0].name != "nvtristrip_bridge.cpp"]
        out += [(PORT / "platform/public/nvtristrip_public.cpp", "pcxx", "")]
    else:
        nvt = deps.DATA / "src" / NVTRISTRIP
        if not nvt.is_dir():
            deps.unpack(deps.lock()["NvTriStrip"], deps.DATA / "src")
        # NvTriStrip's own build compiles these two (VertexCache.h defines its class inline; VertexCache.cpp repeats it).
        out += [(nvt / "src" / n, "pcxx", "-w") for n in ("NvTriStrip.cpp", "NvTriStripObjects.cpp")]
    # The C runtime that the VC6-built libvorbis/libogg 1.0 objects call (port/vorbis).
    out += [(PORT / "vorbis/vc6crt.c", "pcc", "")]
    # SHA-256 for the mod checks (platform/common/mods.cpp) and, in a build with the network, the join code and handoff
    # (platform/common/ce_netcode.cpp): the launcher's own implementation, compiled once for both.
    out += [(PORT / "updater/sha256.c", "pcc", "")]
    if WITH_ICE:
        out += [(ice_marker_source(), "pcc", "")]
    if WITH_NATIVE_SIGNALING:
        out += [(native_signaling_marker_source(), "pcc", "")]
    return out


def vorbis_lib(target):
    """Retail's decoder: libvorbis/libogg 1.0 compiled by the pinned VC6 (port/vorbis/build.py; README there)."""
    lib = ROOT / "local-data/port/vorbis/lib" / target / "libvorbis_vc6.a"
    if not lib.is_file():
        # Building it needs the pinned VC6, which is not redistributable; the same library, built by port/vorbis/build.py
        # and pinned by SHA-256 in deps.lock, is fetched from the release assets instead.
        row = deps.lock()[f"libvorbis_vc6-{target}"]
        deps.fetch({row["name"]: row})
        lib.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(row["file"], lib)
    return lib


def link_flags(target):
    aliases = [l.split("\t")[:2] for l in (PORT / "aliases.tsv").read_text().splitlines()
               if l.strip() and not l.startswith("#")]
    # Private builds may use static archives. Public links name the validated shared inputs explicitly, so a missing
    # import library/shared object cannot silently select a static archive from a later -L directory.
    ffmpeg = ""
    if any((PORT / "bink").glob("*.cpp")):
        ffmpeg = " ".join(shlex.quote(str(path)) for path in deps.require_ffmpeg_shared(target)) if (PUBLIC or TEST_AUTOMATION) else "-lavformat -lavcodec -lavutil"
    if target == "windows":
        # COFF's weak alias (/alternatename); i686 MinGW symbols carry a leading underscore.
        defsyms = " ".join(f"-Wl,-Xlink=-alternatename:_{a}=_{b}" for a, b in aliases)
    else:
        defsyms = " ".join(f"-Wl,--defsym={a}={b}" for a, b in aliases)
    network = ("-lenet " if target == "linux" else "-lenet -lws2_32 -lbcrypt ") if network_compiled_in() else ""
    if WITH_ICE:
        # Name the verified static archive explicitly: a host library cannot satisfy a missing optional input.
        network += shlex.quote(str(ice_deps.require(target))) + " " + ("-lbcrypt " if target == "windows" else "")
        network += "-Wl,--undefined=" + ("_" if target == "windows" else "") + "ce_network_ice_feature_marker "
    if WITH_NATIVE_SIGNALING:
        dependency = native_signaling_dependency(target)
        # Link the checked file itself: an earlier -L prefix must not replace it.
        network += shlex.quote(str(dependency)) + " "
        network += "-Wl,--undefined=" + ("_" if target == "windows" else "") + "ce_network_native_signaling_feature_marker "
    if target == "linux":
        dxvk = deps.DATA / "dxvk-native/usr/lib32"
        lib = deps.PREFIX / "lib"
        # The public build finds its bundled libraries beside it ($ORIGIN/lib; ninja's $$ and the shell's quotes keep it).
        rpath = "'$$ORIGIN/lib'" if PUBLIC else f"{lib}:{dxvk}"
        lld = "".join(f + " " for f in deps.sysroot_link_flags())
        return (f"-m32 {lld}{defsyms} -L{lib} -L{dxvk} -Wl,-rpath,{rpath} -no-pie -ldxvk_d3d9 -lSDL3 {vorbis_lib(target)} -lz "
                f"{ffmpeg} {network}-lpthread -ldl -lm")
    lib = deps.PREFIX_WIN / "lib"
    return (f"-mwindows -Wl,--no-insert-timestamp {defsyms} -L{lib} -lSDL3 {vorbis_lib(target)} -lz {ffmpeg} {'-lbcrypt ' if ffmpeg or not PUBLIC else ''}"
            f"-ld3d9 -ldxguid -luuid -lwinmm -lgdi32 -luser32 {network}"
            "-ladvapi32 -lversion -lcomdlg32 -lvfw32 -lole32 -static-libstdc++ -static-libgcc")


# VC6 gave the game its own operator new/delete per translation unit (`static inline`, MemoryManager.h), so game code
# allocated from the game's heap while NvTriStrip, the STL and the runtime used the C runtime's. C++ has no per-file
# operator new; after compiling, each game object's references and definitions are renamed to these private names,
# which reproduces that split exactly. (Global replacements were exported and interposed on C++ libraries.)
# The C runtime's rand/srand as retail's LIBCMT computes them (platform/common/crtrand.cpp) and fopen/fclose as its static
# stream table behaves (crtfile.cpp: a second fclose returns EOF), for game objects only. Game code opens files through
# port.h's fopen -> port_fopen, so port_fopen is renamed too, or no game stream reaches the table.
GAME_CRT = {"rand": "bea_crt_rand", "srand": "bea_crt_srand", "fopen": "bea_crt_fopen", "port_fopen": "bea_crt_port_fopen",
            "fclose": "bea_crt_fclose"}
GAME_ALLOCATOR = {"_Znwj": "bea_game_new", "_Znaj": "bea_game_new_array", "_ZdlPv": "bea_game_delete",
                  "_ZdaPv": "bea_game_delete_array"}
# The port/game units compiled as port code (pcxx), not with the game's flags and renames (qcxx). Each owns host STL buffers, exceptions
# or native handles, so the operator new its containers instantiate must stay the host's: the game rule renames it to the game's private
# allocator, which only a translation unit that includes MemoryManager.h defines, and the link then finds no definition. The museum's
# room writer and cache provider are two of them; its engine adapter (ce_museum_visit_engine.cpp) reads game objects and keeps the game
# rule. Only plain records and callbacks cross between them, and ce_museum_visit.h asserts their layout under both rules.
HOST_BUFFER_GAME_MODULES = frozenset(("ce_network_boot_authority.cpp", "ce_network_invitation.cpp", "ce_project.cpp",
                                      "ce_museum_visit.cpp", "ce_museum_visit_generate.cpp", "ce_asset_catalog.cpp", "ce_catalogue_menu.cpp", "ce_catalogue_sounds.cpp",
                                      "ce_online_match.cpp", "ce_online_service.cpp", "ce_online_ui_bridge.cpp",
                                      "ce_ai_strategist_l3.cpp"))


def network_compiled_in():
    """The network's modules, hooks and libraries belong to this build: every private build, and the public build made with --with-network. The default
    public build has none of it (CE_NETWORK_OFF)."""
    return not PUBLIC or WITH_NETWORK


def objcopy(target):
    if target == "windows":
        return str(deps.DATA / "llvm-mingw/bin/llvm-objcopy")
    return "llvm-objcopy" if SYSTEM_CLANG else str(LINUX_LLVM / "llvm-objcopy")


SYSTEM_CLANG = False
PUBLIC = False
WITH_NETWORK = False  # build.py --public --with-network: the public build with the network compiled in (the experimental co-op build)
WITH_ICE = False  # explicit --public --with-network --with-ice only; never an ordinary dependency or package
WITH_NATIVE_SIGNALING = False  # explicit HTTPS profile layered on the optional public network ICE build
WITH_TEXT_CHAT = False  # optional bounded network text transport and UI; never part of the default build
ONLINE_LOBBY_URL = ""  # optional build-time default https:// origin for Online Multiplayer lobbies (overridable via ce.ini lobby_url)
NETWORK_SOURCE_ID = None
TEST_AUTOMATION = False  # build.py --test-automation (private network test builds; never with --public)
TEST_KIT = False  # build.py --test-kit: the test kit's own files are compiled in (Linux; port/journeys/README.md)
CE_DEFINES = []   # the public build's CE_VERSION (game files: the CE layer of patch 0037; unset in private builds)
# The public build replaces these src/ files (derived from Microsoft's DirectX SDK samples, which cannot ship) with the
# port's own versions in port/platform/public/, same names and interfaces, compiled as game files; public builds take
# PUBLIC_REPLACEMENTS ahead of any port/ce-src/ overlay (such as DXFont.cpp or d3dapp.cpp).
PUBLIC_REPLACEMENTS = ("wavread.cpp", "WavRead.h", "dxutil.cpp", "d3dutil.cpp", "DXFont.cpp", "d3dapp.cpp", "d3dapp.h")


def configure_network_identity():
    """Bind the fixed public-source profile; other builds remain usable offline, with networking refused."""
    global NETWORK_SOURCE_ID
    NETWORK_SOURCE_ID = None
    if (PUBLIC or TEST_AUTOMATION) and not SYSTEM_CLANG and deps.SYSROOT_NAME == "sniper":
        identity = (network_source_id.compute_source_id(ROOT, with_ice=True) if WITH_ICE else
                    network_source_id.compute_source_id(ROOT))
        if not re.fullmatch(r"[0-9a-f]{64}", identity):
            raise ValueError("network source identity must be a SHA-256 hex digest")
        if TEST_AUTOMATION:
            # A test-automation build admits only its own kind: never a public or release build of the same source.
            identity = hashlib.sha256(b"CE_NET_TEST_AUTOMATION\0" + identity.encode()).hexdigest()
        NETWORK_SOURCE_ID = identity


def network_identity_flag(source):
    # Only the owning translation units consume the ID (the content admission, and the lobby's build check,
    # platform/common/ce_netlobby.cpp). Updating it need not rebuild unrelated game objects.
    if source.name in ("compatibility.cpp", "ce_netlobby.cpp") and NETWORK_SOURCE_ID is not None:
        return f" '-DCE_NETWORK_SIMULATION_ID=\"{NETWORK_SOURCE_ID}\"'"
    return ""


def use_system_clang():
    """The cross-compiler check: the Linux target with the system's clang, objcopy and whatever version it is."""
    global SYSTEM_CLANG
    SYSTEM_CLANG = True
    t = TARGETS["linux"]
    t["cxx"][0], t["cc"][0] = "clang++", "clang"


def check_compiler(target):
    """Fail fast unless the Linux target's compiler is the pinned release."""
    if target != "linux":
        return
    if SYSTEM_CLANG:
        first = subprocess.run(["clang++", "--version"], capture_output=True, text=True, check=True).stdout.splitlines()[0]
        print(f"build: Linux target with the system compiler ({first}), not the pinned {LINUX_CLANG_VERSION}", flush=True)
        return
    clang = TARGETS["linux"]["cxx"][0]
    try:
        first = subprocess.run([clang, "--version"], capture_output=True, text=True, check=True).stdout.splitlines()[0]
    except (OSError, subprocess.CalledProcessError, IndexError) as e:
        raise SystemExit(f"{clang}: not usable ({e}); run python3 port/tools/deps.py toolchain")
    if not first.startswith(LINUX_CLANG_VERSION):
        raise SystemExit(f"{clang} reports '{first}', not the pinned {LINUX_CLANG_VERSION}")


def allocator_syms(target, out):
    """The --redefine-syms file for game objects: the allocator and the x87 maths (i686 MinGW symbols carry a leading
    underscore)."""
    prefix = "_" if target == "windows" else ""
    path = out / "game-allocator.syms"
    renames = {**GAME_ALLOCATOR, **GAME_MATH, **GAME_CRT}
    write_if_changed(path, "".join(f"{prefix}{a} {prefix}{b}\n" for a, b in renames.items()).encode())
    return path


def ninja_file(target, sources, syntax, link, sdl_marker=None):
    t = TARGETS[target]
    out = BUILD / target
    dxvk_inc = deps.DATA / "dxvk-native/usr/include/dxvk"
    own_inc = [cc_path(p) for p in [PORT / "d3dx/include", PORT / "include", PORT / "game"] +
               [d for d in t["includes"] if d != dxvk_inc]]
    sys_inc = ([cc_path(dxvk_inc)] if dxvk_inc in t["includes"] else []) + [MIRROR, MIRROR / "MissionScript"]
    incflags = " ".join([*(f"-I{p}" for p in own_inc), *(f"-isystem {p}" for p in sys_inc)])
    common = " ".join(COMMON + X87 + NO_MATH_BUILTINS + CE_DEFINES) + f" -include {cc_path(PORT / 'include/port.h')} {incflags}"
    mode = "-fsyntax-only" if syntax else "-c -o $out"
    out.mkdir(parents=True, exist_ok=True)
    rename = "" if syntax else f" && {objcopy(target)} --redefine-syms={allocator_syms(target, out)} $out"
    sdl = deps.PREFIX if target == "linux" else deps.PREFIX_WIN
    # The port's own code: C++17, struct layout and 2-byte wchar_t as the game (shared structures have one layout).
    port_own_inc = [cc_path(p) for p in [PORT / "d3dx/include", PORT / "include"] +
                    [d for d in t["includes"] if d != dxvk_inc]]
    port_sys_inc = [cc_path(p) for p in ([dxvk_inc] if dxvk_inc in t["includes"] else []) +
                    [sdl / "include", deps.DATA / "src" / NVTRISTRIP / "include", deps.DATA / "src" / NVTRISTRIP / "src"]]
    portinc = " ".join([*(f"-I{p}" for p in port_own_inc), *(f"-isystem {p}" for p in port_sys_inc)])
    # (No -malign-double: libstdc++'s <cmath> rejects it, and no structure shared with the game holds a double.)
    layout = "-DNOMINMAX -fms-extensions -fno-autolink -fno-strict-aliasing -fwrapv -mms-bitfields -fshort-wchar -g -O2"
    port_warn = " ".join(PORT_WARN_COMMON + (["-Wno-microsoft-exception-spec"] if target == "windows" else []))
    pcc_warn = " ".join(PORT_WARN_COMMON)
    lines = [f"builddir = {out}", f"cxx = {' '.join(t['cxx'])}", f"cc = {' '.join(t['cc'])}",
             f"rule cxx\n  command = $cxx -std=gnu++14 {" ".join(MSCXX)} {common} $extra -MD -MF $out.d {mode} $in{rename} && touch $out\n"
             "  depfile = $out.d\n  deps = gcc\n  description = C++ $in",
             # /QIfist (tools/qifist.py): unoptimised IR, float-to-integer conversions rounded as fistp does, then
             # optimised and compiled. Every game C++ file but cframetimer.cpp, which retail built without /QIfist.
             f"rule qcxx\n  command = $cxx -std=gnu++14 {" ".join(MSCXX)} {common} $extra -MD -MF $out.d -S -emit-llvm "
             f"-Xclang -disable-llvm-passes -o $out.ll $in && {sys.executable} {PORT / 'tools/qifist.py'} $out.ll > /dev/null "
             f"&& $cxx {' '.join(COMMON + X87)} -w -c -o $out $out.ll{rename} && rm -f $out.ll\n"
             "  depfile = $out.d\n  deps = gcc\n  description = C++ /QIfist $in",
             f"rule cc\n  command = $cc -std=gnu99 {common} -w -MD -MF $out.d {mode} $in && touch $out\n"
             "  depfile = $out.d\n  deps = gcc\n  description = C $in",
             # (d3dx takes none of CE_DEFINES but the network's: its Windows texture loader holds a guarded hook)
             f"rule dcxx\n  command = $cxx -std=gnu++17 {layout} {port_warn} {' '.join(X87)} {' '.join(d for d in CE_DEFINES if d.startswith('-DCE_NETWORK_OFF'))} "
             f"$extra {portinc} -MD -MF $out.d -c -o $out $in\n"
             "  depfile = $out.d\n  deps = gcc\n  description = D3DX $in",
             f"rule pcxx\n  command = $cxx -std=gnu++17 {layout} {port_warn} {' '.join(CE_DEFINES)} $extra {portinc} -MD -MF $out.d -c -o $out $in\n"
             "  depfile = $out.d\n  deps = gcc\n  description = PORT $in",
             f"rule pcc\n  command = $cc -std=gnu99 -O2 {pcc_warn} $extra -MD -MF $out.d -c -o $out $in\n"
             "  depfile = $out.d\n  deps = gcc\n  description = PORT $in",
             f"rule link\n  command = $cxx -o $out @$out.rsp {link_flags(target)}\n  rspfile = $out.rsp\n"
             "  rspfile_content = $in\n  description = LINK $out"]
    if target == "windows":
        # the application manifest (UTF-8 active code page) as a resource object: RESOURCE below
        lines.append(f"rule res\n  command = {WINDRES} --target=pe-i386 -I {PORT / 'platform/windows'} -O coff $in -o $out\n"
                     "  description = RC $in")
    suffix = ".chk" if syntax else ".o"
    objs = []
    for s in sources:
        obj = out / (str(s.relative_to(MIRROR_ROOT)) + suffix)
        objs.append(obj)
        rule = "cc" if s.suffix.lower() == ".c" else "cxx" if syntax or s.name.lower() == "cframetimer.cpp" else "qcxx"
        # The rename list is an input of every renamed object: a changed list must recompile them (the command line
        # names only its path, so ninja would otherwise keep objects renamed by the old list).
        implicit = [] if syntax or rule == "cc" else [allocator_syms(target, out)]
        if rule == "qcxx":
            implicit.append(PORT / "tools/qifist.py")
        if sdl_marker:
            implicit.append(sdl_marker)
        renamed = " | " + " ".join(map(str, implicit)) if implicit else ""
        is_public_repl = ((PUBLIC or TEST_AUTOMATION) and s.parent == MIRROR_ROOT / "src" and s.name in PUBLIC_REPLACEMENTS
                          and (PORT / "platform/public" / s.name).exists())
        src_in = s
        if is_public_repl:
            # Stage outside mirror/src/ so retail headers resolve via -isystem (zero retail header noise)
            # while authored port/platform/public/ files receive full port_warn and clang-tidy checks.
            src_in = out / "public-src" / s.name
            write_if_changed(src_in, s.read_bytes())
        src_extra = port_warn if is_public_repl else "-w"
        lines.append(f"build {obj}: {rule} {src_in}{renamed}" + (f"\n  extra = {src_extra}" if rule in ("cxx", "qcxx") else ""))
    if link and not syntax:
        for s, rule, extra in port_sources(target):
            if s.is_relative_to(PORT):
                where = s.relative_to(PORT)				# platform/common/clock.cpp and platform/windows/clock.cpp
            elif s.is_relative_to(VIEW):
                where = s.relative_to(VIEW)				# a default build's copy of the port file (build_port_view): the same object name
            else:
                where = Path("third-party") / s.name
            obj = out / "port" / (str(where) + ".o")
            objs.append(obj)
            port_implicit = []
            if rule in ("cxx", "qcxx"):
                port_implicit.append(allocator_syms(target, out))
            if rule == "qcxx":
                port_implicit.append(PORT / "tools/qifist.py")
            if sdl_marker:
                port_implicit.append(sdl_marker)
            port_deps = " | " + " ".join(map(str, port_implicit)) if port_implicit else ""
            edge_extra = f"{port_warn} {extra}".strip() if rule in ("cxx", "qcxx") else extra
            lines.append(f"build {obj}: {rule} {s}{port_deps}" +
                         (f"\n  extra = {edge_extra}" if edge_extra else ""))
        if target == "windows":
            res = out / "port/platform/windows/utf8.rc.o"
            objs.append(res)
            lines.append(f"build {res}: res {RESOURCE} | {RESOURCE.with_name('utf8.manifest')}")
            # bea.exe's version resource (WinMain reads it; platform/windows/version.rc), not the launcher's.
            ver = out / "port/platform/windows/version.rc.o"
            objs.append(ver)
            lines.append(f"build {ver}: res {RESOURCE.with_name('version.rc')}")
        exe = out / ("bea" if target == "linux" else "bea.exe")
        link_inputs = ([sdl_marker] if sdl_marker else []) + ([ice_deps.require(target)] if WITH_ICE else [])
        if WITH_NATIVE_SIGNALING:
            link_inputs.append(native_signaling_dependency(target))
        lines.append(f"build {exe}: link {' '.join(str(o) for o in objs)}" +
                     (" | " + " ".join(map(str, link_inputs)) if link_inputs else ""))
    out.mkdir(parents=True, exist_ok=True)
    path = out / ("syntax.ninja" if syntax else "build.ninja")
    write_if_changed(path, ("\n".join(lines) + "\n").encode())
    return path


def census(log: str):
    errors = re.findall(r"^(\S+?):(\d+):\d+: (?:fatal )?error: (.*)$", log, re.M)
    sites = {(f, l, m) for f, l, m in errors}
    kinds = Counter(re.sub(r"'[^']*'", "'X'", m) for _, _, m in sites)
    files = Counter(os.path.basename(f) for f, _, _ in sites)
    print(f"census: {len(sites)} unique error sites")
    for k, n in kinds.most_common(40):
        print(f"  {n:5d}  {k}")
    print("  files:", ", ".join(f"{f} {n}" for f, n in files.most_common(25)))


def select_sources(sources, requested):
    """Resolve positional source names without silently dropping requests."""
    if not requested:
        return sources
    requested_names = [(name, name.lower().replace("\\", "/").removeprefix("src/"))
                       for name in requested]
    available = [(source, str(source.relative_to(MIRROR) if source.is_relative_to(MIRROR)
                              else source.relative_to(MIRROR_ROOT)).lower())
                 for source in sources]
    matched = {normalized for _, normalized in available}
    missing = [name for name, normalized in requested_names if normalized not in matched]
    if missing:
        raise ValueError("source selectors did not match compiled sources: " + ", ".join(missing))
    wanted = {normalized for _, normalized in requested_names}
    return [source for source, normalized in available if normalized in wanted]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--target", default="linux", choices=["linux", "windows", "all"])
    ap.add_argument("--syntax", action="store_true")
    ap.add_argument("-k", action="store_true")
    ap.add_argument("-j", type=int, default=os.cpu_count())
    ap.add_argument("--system-clang", action="store_true",
                    help="Linux only: compile with the system clang instead of the pinned release (the cross-compiler check;\n                    use a separate worktree, as its objects differ)")
    ap.add_argument("--public", action="store_true",
                    help="the public build: NvTriStrip compiled out (port/platform/public); use a separate worktree, as its\n"
                         "objects differ")
    ap.add_argument("--ce-version", default="dev", help="the public build's version (Onslaught CE VX.Y; the release tag)")
    ap.add_argument("--with-network", action="store_true",
                    help="with --public: the public build with the network compiled in (Host / Join and the lockstep co-op, experimental); the\n"
                         "default public build has none of it; use a separate worktree, as its objects differ")
    ap.add_argument("--with-ice", action="store_true",
                    help="with --public --with-network: compile the optional ICE session bridge; requires ice_deps.py build;\n"
                         "use a separate worktree; packaging requires package.py --with-ice and exact build receipts")
    ap.add_argument("--with-native-signaling", action="store_true",
                    help="with --public --with-network --with-ice: compile the optional native HTTPS signaling client;\n"
                         "does not select a provider or load credentials; packaging requires separate explicit opt-in")
    ap.add_argument("--with-text-chat", action="store_true",
                    help="with networking compiled in: compile the optional bounded in-game text chat")
    ap.add_argument("--online-lobby-url", default="",
                    help="with --with-native-signaling: default https:// origin for Online Multiplayer lobbies (overridable via ce.ini lobby_url)")
    ap.add_argument("--test-automation", action="store_true",
                    help="private network test build only: authored BEA_PORT_FAKE_KEYS/FAKE_CLICK input counts as idle at\n"
                         "network admission (CE_NET_TEST_AUTOMATION); refused with --public")
    ap.add_argument("--commander-test", action="store_true",
                    help="adds the commander mode's test machinery (an order tape, a probe, a proof switch and diagnostics) to a build: for tests, never shipped;\n"
                         "use a separate worktree, as its objects differ")
    ap.add_argument("--play-unit-test", action="store_true",
                    help="adds the play-as-a-unit option's test machinery (a probe, a proof switch, god mode for the Battle Engine and a control) to a build: for tests, never shipped;\n"
                         "use a separate worktree, as its objects differ")
    ap.add_argument("--marker-test", action="store_true",
                    help="the faithfulness gate's marker sweep (port/tools/marker_sweep.py): BEA_PORT_MARKER_STACK=B fills the dead stack below each game\n"
                         "update with the byte B, so a value the simulation reads without writing differs between two markers; for tests, never shipped;\n"
                         "use a separate worktree, as its objects differ")
    ap.add_argument("--mods-windows-test", action="store_true",
                    help="the Windows build with the mod loader switched ON (PORT_MODS_WINDOWS_ON): for the gate's mods cases and the Wine tests, never shipped while mods are\n"
                         "off on Windows; use a separate worktree, as its objects differ")
    ap.add_argument("--lockstep-fence-control", action="store_true",
                    help="with networking: the co-op tick fence does NOT put components back between ticks (the negative control of\n"
                         "lockstep_fence_pair_tests.py: such a pair must go out of step); a test build, never shipped; use a separate worktree")
    ap.add_argument("--test-kit", action="store_true",
                    help="adds the test kit's verb channel (CE_TEST_KIT: journeys driven by named steps, port/journeys/README.md) to a\n"
                         "Linux build, public or with the network: for the journey runner's twin of a candidate, never shipped (package.py\n"
                         "refuses a binary that carries it); use a separate worktree, as its objects differ")
    ap.add_argument("files", nargs="*")
    a = ap.parse_args()
    if a.with_native_signaling and not (a.public and a.with_network and a.with_ice):
        raise SystemExit("--with-native-signaling requires --public --with-network --with-ice")
    if a.with_network and not a.public:
        raise SystemExit("--with-network is for the public build: a private build has the network already")
    if a.with_ice and not (a.public and a.with_network):
        raise SystemExit("--with-ice requires --public --with-network")
    if a.test_kit:
        if a.target != "linux":
            raise SystemExit("--test-kit is for Linux builds")
        global TEST_KIT
        TEST_KIT = True
    if a.test_automation:
        if a.public:
            raise SystemExit("--test-automation is for private network test builds; it cannot be combined with --public")
        if not re.fullmatch(r"[0-9A-Za-z.+-]+", a.ce_version):
            raise SystemExit(f"--ce-version {a.ce_version!r}: letters, digits and . + - only")
        global TEST_AUTOMATION
        TEST_AUTOMATION = True
        CE_DEFINES.append("-DCE_NET_TEST_AUTOMATION=1")
        CE_DEFINES.append(f"'-DCE_VERSION=\"{a.ce_version}-test-automation\"'")
        CE_DEFINES.append("-DBEA_PUBLIC_GRAPHICS_HOST=1")
    if a.system_clang:
        use_system_clang()
    if a.public:
        global PUBLIC
        PUBLIC = True
        if not re.fullmatch(r"[0-9A-Za-z.+-]+", a.ce_version):
            raise SystemExit(f"--ce-version {a.ce_version!r}: letters, digits and . + - only")
        if a.target in ("windows", "all"):
            try:
                launcher_version_words(a.ce_version)
            except ValueError as error:
                raise SystemExit(f"--ce-version {a.ce_version!r}: {error}") from error
        CE_DEFINES.append(f"'-DCE_VERSION=\"{a.ce_version}\"'")
        CE_DEFINES.append("-DBEA_PUBLIC_GRAPHICS_HOST=1")
        # The network (Host / Join, the engineering session, the lockstep co-op) is compiled out of the default public build:
        # CE_NETWORK_OFF removes its hooks from the game's own code and port_sources leaves out its modules (network_module).
        # --with-network is the build that offers them.
        if a.with_network:
            global WITH_NETWORK
            WITH_NETWORK = True
        else:
            CE_DEFINES.append("-DCE_NETWORK_OFF=1")
        if a.with_ice:
            global WITH_ICE
            WITH_ICE = True
            CE_DEFINES.extend(["-DCE_NETWORK_ICE=1", "-DJUICE_STATIC=1"])
        if a.with_native_signaling:
            global WITH_NATIVE_SIGNALING
            WITH_NATIVE_SIGNALING = True
            CE_DEFINES.append("-DCE_NETWORK_SIGNALING=1")
        # No machine paths in the shipped binary (__FILE__ in assertions and logs, debug information): this checkout,
        # its mirror and build, and the shared dependency directory become relative names.
        maps = [f"-ffile-prefix-map={p}={n}" for p, n in ((MIRROR_ROOT, "mirror"), (BUILD, "build"), (deps.DATA, "deps"),
                                                           (ROOT, "."), (RESOLVED, "."), *deps.real_prefix_maps())]
        for t in TARGETS.values():
            t["cxx"] += maps
            t["cc"] += maps
    if a.online_lobby_url:
        if not WITH_NATIVE_SIGNALING:
            raise SystemExit("--online-lobby-url requires --with-native-signaling")
        url = a.online_lobby_url.rstrip("/")
        if not re.fullmatch(r"https://[A-Za-z0-9.-]+(?::[0-9]{1,5})?", url):
            raise SystemExit("--online-lobby-url must be an https:// origin without path or query")
        global ONLINE_LOBBY_URL
        ONLINE_LOBBY_URL = url
    if a.commander_test:
        CE_DEFINES.append("-DCE_COMMANDER_TEST=1")
    if a.play_unit_test:
        CE_DEFINES.append("-DCE_PLAYUNIT_TEST=1")
    if a.mods_windows_test:
        CE_DEFINES.append("-DPORT_MODS_WINDOWS_ON=1")
    if a.marker_test:
        CE_DEFINES.append("-DCE_MARKER_TEST=1")
    if a.lockstep_fence_control:
        if not network_compiled_in():
            raise SystemExit("--lockstep-fence-control requires networking compiled in")
        CE_DEFINES.append("-DCE_LOCKSTEP_FENCE_CONTROL=1")
    if test_build_switches(CE_DEFINES):
        CE_DEFINES.append("-DCE_TEST_BUILD=1")    # any test switch: the CE hook points' handler guard (port/game/ce_hooks_dispatch.h)
    if a.with_text_chat:
        if not network_compiled_in():
            raise SystemExit("--with-text-chat requires networking compiled in")
        global WITH_TEXT_CHAT
        WITH_TEXT_CHAT = True
        CE_DEFINES.append("-DCE_NETWORK_TEXT=1")
    if WITH_NATIVE_SIGNALING:
        for target in (["linux", "windows"] if a.target == "all" else [a.target]):
            native_signaling_dependency(target)
    sources = build_mirror(resolve_off=default_flavour()) if build_mirror is _BUILD_MIRROR else build_mirror()
    if default_flavour():
        if build_mirror is not _BUILD_MIRROR:
            resolve_network_off(sorted(MIRROR_ROOT.rglob("*")))
        build_port_view()
    if network_compiled_in():
        configure_network_identity()
    else:
        global NETWORK_SOURCE_ID
        NETWORK_SOURCE_ID = None
    # --test-kit has no define (no production file is compiled differently); it is recorded by name
    switches = test_build_switches(CE_DEFINES) + (["test-kit"] if TEST_KIT else [])
    if PUBLIC and not a.syntax and not a.files:
        # which public flavour this build folder holds: the packager reads it to carry (or refuse) ENet's licence and notice, and to
        # refuse a program built with a test switch. A test switch is recorded before the build starts (a build that fails part way may
        # already have replaced objects) and taken off only when that target's build without one has succeeded (below).
        write_flavour_marker("public-network-ice" if WITH_ICE else "public-network" if WITH_NETWORK else "public",
                             mark=(["linux", "windows"] if a.target == "all" else [a.target]) if switches else (), switches=switches)
    elif TEST_AUTOMATION and not a.syntax and not a.files:
        # Never leave a stale public flavour.txt in a shared build folder: mark every built target as test-automation.
        write_flavour_marker("test-automation",
                             mark=["linux", "windows"] if a.target == "all" else [a.target], switches=switches)
    try:
        sources = select_sources(sources, a.files)
    except ValueError as error:
        ap.error(str(error))
    rc = 0
    for target in (["linux", "windows"] if a.target == "all" else [a.target]):
        check_compiler(target)
        full_public = PUBLIC and not a.syntax and not a.files
        with deps.sdl_install_lock(target) if full_public else nullcontext(), \
             ice_deps.install_lock(target) if WITH_ICE else nullcontext():
            marker = None
            if full_public:
                deps.require_sdl_receipt(target)
                marker = BUILD / target / ".sdl3-input.sha256"
                deps.write_cache_if_changed(marker, (deps.sdl_receipt_sha256(target) + "\n").encode())
                deps.write_cache_file(BUILD / target / ".bea-sdl3-link.json", b'{"status":"incomplete"}\n')
                if WITH_ICE:
                    deps.write_cache_file(BUILD / target / ".bea-ice-link.json", b'{"status":"incomplete"}\n')
            nf = ninja_file(target, sources, a.syntax, link=not a.files, sdl_marker=marker)
            r = subprocess.run(["ninja", "-f", str(nf), "-j", str(a.j)] + (["-k", "0"] if a.k else []),
                               capture_output=a.k, text=True)
            if a.k:
                log = r.stdout + r.stderr
                (BUILD / target / "last.log").write_text(log)
                print(f"{target}: ninja exit {r.returncode}; log {BUILD / target / 'last.log'}")
                census(log)
                if r.returncode and not re.search(r"^\S+?:\d+:\d+: (?:fatal )?error:", log, re.M):
                    # A link or ninja failure has no compiler error site; show it rather than a clean census.
                    print("build failed outside the compiler:\n" + "\n".join(
                        l for l in log.strip().splitlines() if "error" in l and "LNK4217" not in l)[-2000:])
            rc = rc or r.returncode
            if full_public and r.returncode == 0 and not switches:
                write_flavour_marker(clear=[target])		# this target's program is no test build (any longer)
            if full_public and r.returncode == 0:
                if target == "linux" and WITH_NATIVE_SIGNALING:
                    stage_native_signaling_libs()
                launcher_rc = build_launcher(target, a.ce_version)
                rc = rc or launcher_rc
                if launcher_rc == 0:
                    receipt = deps.sdl_link_receipt(BUILD, target)
                    deps.write_cache_file(BUILD / target / ".bea-sdl3-link.json",
                                          (json.dumps(receipt, sort_keys=True) + "\n").encode())
                    if WITH_ICE:
                        write_ice_link_receipt(target)
                    write_deps_record(target)
                    write_object_receipt(target, nf)
    return rc


def write_object_receipt(target, ninja):
    """.bea-objects.json beside the program: the sha256 of every object this build's ninja file names (not other objects left
    in the folder by an earlier build), and whether it was a --test-kit build. port/tools/journey.py compares a test-kit twin's
    receipt with the candidate's: every object but the kit's own files must be the same compile."""
    objects = {}
    for line in Path(ninja).read_text().splitlines():
        found = re.match(r"build (\S+\.o):", line)
        if found:
            path = Path(found.group(1).replace("$ ", " ").replace("$:", ":"))
            path = path if path.is_absolute() else BUILD / target / path
            if path.is_file():
                objects[str(path.relative_to(BUILD / target))] = hashlib.sha256(path.read_bytes()).hexdigest()
    receipt = {"schema": 1, "test_kit": TEST_KIT, "objects": dict(sorted(objects.items()))}
    deps.write_cache_file(BUILD / target / ".bea-objects.json", (json.dumps(receipt, indent=0) + "\n").encode())


def source_commit():
    """The launcher's build name for logs, session tapes and problem reports: this checkout's commit (12 digits), with
    +dirty when tracked files differ from it; "unknown" outside a Git checkout."""
    r = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--short=12", "HEAD"], capture_output=True, text=True)
    if r.returncode or not r.stdout.strip():
        return "unknown"
    dirty = subprocess.run(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"],
                           capture_output=True, text=True).stdout.strip()
    return r.stdout.strip() + ("+dirty" if dirty else "")


# Both Windows programs embed one application manifest (port/platform/windows/utf8.manifest): activeCodePage UTF-8,
# so the A functions (the game's file and folder calls, the launcher's environment and paths) take UTF-8 and any
# user or game folder name works, as on Linux. windres writes no time stamp (deterministic).
RESOURCE = PORT / "platform/windows/utf8.rc"
WINDRES = deps.DATA / "llvm-mingw/bin/i686-w64-mingw32-windres"


def manifest_object(out: Path) -> Path:
    """utf8.rc compiled to out (for the launcher; bea.exe's comes from its ninja file)."""
    out.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(WINDRES), "--target=pe-i386", "-I", str(PORT / "platform/windows"), "-O", "coff", str(RESOURCE),
                    "-o", str(out)], check=True)
    return out


def launcher_version_words(version: str) -> tuple[int, int, int, int]:
    """Windows fixed file version: the numeric release core, zero-padded; named development builds use zero.
    The full label, including prerelease/build suffixes, remains in the resource's FileVersion/ProductVersion strings.
    Reject numeric versions that cannot fit four WORDs instead of truncating or wrapping them."""
    if re.fullmatch(r"[A-Za-z][0-9A-Za-z.+-]*", version):
        return (0, 0, 0, 0)
    match = re.fullmatch(r"([0-9]+(?:\.[0-9]+){0,3})(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?"
                         r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?", version)
    if not match:
        raise ValueError("use a named development build or one to four numeric parts with an optional -prerelease/+build")
    parts = [part.lstrip("0") or "0" for part in match[1].split(".")]
    if any(len(part) > 5 or int(part) > 65535 for part in parts):
        raise ValueError("Windows file-version parts must be between 0 and 65535")
    return tuple([int(part) for part in parts] + [0] * (4 - len(parts)))


def launcher_version_object(out: Path, version: str) -> Path:
    """The launcher's own CE version resource; bea.exe keeps its separate retail 1.0.0.0 resource."""
    words = ",".join(map(str, launcher_version_words(version)))
    out.parent.mkdir(parents=True, exist_ok=True)
    # A generated header preserves the quoted label through windres's preprocessor invocation.
    (out.parent / "launcher-version.h").write_text(f'#define CE_VERSION_WORDS {words}\n#define CE_VERSION_TEXT "{version}"\n')
    subprocess.run([str(WINDRES), "--target=pe-i386", "-O", "coff", "-I", str(out.parent),
                    str(RESOURCE.with_name("launcher-version.rc")),
                    "-o", str(out)], check=True)
    return out


def build_launcher(target, version, out=None, defines=()):
    with deps.sdl_install_lock(target):
        deps.require_sdl_receipt(target)
        return _build_launcher(target, version, out, defines)


def _build_launcher(target, version, out=None, defines=()):
    """The public launcher: game-folder discovery, logging and the signed v2 updater (port/updater/UPDATER-V2.md). It
    links SDL3 (dialogs), Monocypher (Ed25519) and zlib (unpacking), and on Windows WinHTTP and BCrypt. Linux:
    build/linux/onslaught-ce-launch; Windows: build/windows/onslaught-ce.exe. `out` and `defines` are for the updater
    tests' builds only (CE_UPDATER_TESTING with a test key); package.py refuses such a launcher."""
    mc = deps.SRC / "monocypher-4.0.2/src"
    if not mc.is_dir():
        deps.unpack(deps.lock()["monocypher"], deps.SRC)
    src = [PORT / "updater/ce_launch.c", PORT / "updater/sha256.c", mc / "monocypher.c", mc / "optional/monocypher-ed25519.c"]
    flags = ["-std=gnu11", "-O2", "-Wall", f'-DCE_VERSION="{version}"', f'-DCE_COMMIT="{source_commit()}"', f"-I{mc}",
             f"-I{mc / 'optional'}", f"-I{PORT / 'updater'}"] + list(defines)
    if target == "linux":
        out = out or BUILD / "linux/onslaught-ce-launch"
        cmd = TARGETS["linux"]["cc"] + ["-m32"] + flags + [f"-I{deps.PREFIX / 'include'}"] + [str(s) for s in src] + \
              [f"-L{deps.PREFIX / 'lib'}", "-lSDL3", "-lz", "-Wl,-rpath,$ORIGIN/lib", "-o", str(out)] + \
              deps.sysroot_link_flags()
    else:
        out = out or BUILD / "windows/onslaught-ce.exe"
        res = manifest_object(Path(out).parent / "launcher-utf8.rc.o")
        ver = launcher_version_object(Path(out).parent / "launcher-version.rc.o", version)
        cmd = TARGETS["windows"]["cc"] + ["-mwindows"] + flags + [f"-I{deps.PREFIX_WIN / 'include'}"] + [str(s) for s in src] + [str(res), str(ver)] + \
              [f"-L{deps.PREFIX_WIN / 'lib'}", "-lSDL3", "-lz", "-lwinhttp", "-lbcrypt", "-ladvapi32", "-lshell32",
               "-static-libgcc", "-Wl,--no-insert-timestamp", "-o", str(out)]
    Path(out).parent.mkdir(parents=True, exist_ok=True)
    r = subprocess.run(cmd)
    print(f"{target}: launcher {'built' if r.returncode == 0 else 'FAILED'}")
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
