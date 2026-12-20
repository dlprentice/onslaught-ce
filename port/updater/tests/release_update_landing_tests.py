#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Real-layout Linux and Windows update landing verification (port/updater/UPDATER-V2.md).

Verifies that updates actually land end-to-end on BOTH Linux and Windows (under Wine), including:
  1. Windows MAX_PATH member-length budget (<= 85 chars) so even older ANSI launchers in deep folders unpack cleanly.
  2. Multi-hop chained updates (prev -> mid -> target), atomic versions/state switch, base handoff (--version),
     old-version cleanup, and --rollback / forward-rollback recovery.
  3. Windows extended-length install paths beyond MAX_PATH exercising \\\\?\\\\ UTF-16 *W file I/O and CreateProcessW handoff.
  4. --verify-release starts from the previous signed release with just its launcher rebuilt from the
     public tag for a loopback test key. It installs the candidate archives unmodified and verifies
     handoff to the packaged launcher at the expected public commit. No production signing key is used.

Usage:
  python3 port/updater/tests/release_update_landing_tests.py [--platform linux|windows|all] [-v]
  python3 port/updater/tests/release_update_landing_tests.py --verify-release \\
      --prev-dir "$PREV_DIR" --prev-version "$PREV_VERSION" --version "$VER" --public-commit "$PUB" \\
      --linux-pkg "$OUT/onslaught-ce-$VER-linux-i686.tar.gz" \\
      --windows-pkg "$OUT/onslaught-ce-$VER-windows-i686.zip"
  Use the local public tag clone prepared for updater_v2_tests.py.
"""
import argparse
import hashlib
import http.server
import importlib.util
import io
import json
import os
import re
import shutil
import socketserver
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
PORT_DIR = HERE.parents[1]
ROOT_DIR = PORT_DIR.parent
DOMAIN = b"onslaught-ce update feed v2\n"
WINDOWS_MAX_MEMBER_LEN = 85

GAME_SH = '#!/bin/sh\necho "stand-in game {version}"\nexit 0\n'
GAME_C = r'''#include <stdio.h>
int main(void) { puts("stand-in game {version}"); return 0; }
'''


def load_port_modules():
    for p in (str(PORT_DIR), str(PORT_DIR / "tools")):
        if p not in sys.path:
            sys.path.insert(0, p)
    import build  # noqa: E402
    import deps  # noqa: E402
    spec = importlib.util.spec_from_file_location("ce_package", PORT_DIR / "tools/package.py")
    package = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(package)
    return build, deps, package


def make_test_key():
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    priv = Ed25519PrivateKey.generate()
    pub = priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex()
    return priv, pub


class LoopbackFeedServer:
    def __init__(self, www: Path, priv):
        self.www = www
        self.priv = priv
        www.mkdir(parents=True, exist_ok=True)

        class QuietHandler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *a, **kw):
                super().__init__(*a, directory=str(www), **kw)

            def log_message(self, *a):
                pass

        socketserver.TCPServer.allow_reuse_address = True
        self.httpd = socketserver.TCPServer(("127.0.0.1", 0), QuietHandler)
        self.port = self.httpd.server_address[1]
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    def publish(self, version: str, plat_name: str, pkg_path: Path):
        data = pkg_path.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        print(f"[feed] {pkg_path.name} {digest}")
        dst = self.www / pkg_path.name
        if dst != pkg_path:
            dst.write_bytes(data)
        feed = json.dumps({
            "format": "onslaught-ce-update-v2",
            "version": version,
            "packages": {
                plat_name: {
                    "url": f"http://127.0.0.1:{self.port}/{pkg_path.name}",
                    "sha256": digest,
                    "size": len(data),
                }
            },
        }, indent=2).encode() + b"\n"
        sig = (self.priv.sign(DOMAIN + feed).hex() + "\n").encode()
        (self.www / "ce-update-v2.json").write_bytes(feed)
        (self.www / "ce-update-v2.json.sig").write_bytes(sig)
        return f"http://127.0.0.1:{self.port}/ce-update-v2.json"

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()


def check_windows_zip_budget(zip_path: Path, version: str):
    top = f"onslaught-ce-{version}-windows-i686"
    with zipfile.ZipFile(zip_path, "r") as z:
        infos = z.infolist()
        if not infos:
            raise AssertionError(f"{zip_path}: empty zip")
        too_long = [i.filename for i in infos if len(i.filename) > WINDOWS_MAX_MEMBER_LEN]
        if too_long:
            raise AssertionError(f"{zip_path}: member exceeds {WINDOWS_MAX_MEMBER_LEN}-char MAX_PATH budget: {too_long}")
        bad_top = [i.filename for i in infos if not (i.filename == top or i.filename.startswith(top + "/"))]
        if bad_top:
            raise AssertionError(f"{zip_path}: member outside expected top folder {top}: {bad_top[:5]}")
        names = {i.filename for i in infos}
        for req in (f"{top}/onslaught-ce.exe", f"{top}/bea.exe", f"{top}/SDL3.dll", f"{top}/libz.dll"):
            if req not in names:
                raise AssertionError(f"{zip_path}: missing required file {req}")
        return len(infos), max(len(i.filename) for i in infos)


def check_linux_tar_layout(tar_path: Path, version: str):
    top = f"onslaught-ce-{version}-linux-i686"
    with tarfile.open(tar_path, "r:gz") as t:
        members = t.getmembers()
        if not members:
            raise AssertionError(f"{tar_path}: empty tar.gz")
        bad_top = [m.name for m in members if not (m.name == top or m.name.startswith(top + "/"))]
        if bad_top:
            raise AssertionError(f"{tar_path}: member outside expected top folder {top}: {bad_top[:5]}")
        names = {m.name for m in members}
        for req in (f"{top}/onslaught-ce", f"{top}/onslaught-ce-launch", f"{top}/bea", f"{top}/preflight.sh"):
            if req not in names:
                raise AssertionError(f"{tar_path}: missing required file {req}")
        return len(members), max(len(m.name) for m in members)


def clean_headless_env():
    env = os.environ.copy()
    for key in (
        "DISPLAY", "WAYLAND_DISPLAY",
        "BEA_NO_UPDATE_CHECK", "BEA_CE_NO_HANDOFF", "BEA_PORT_TAPE", "BEA_PORT_RECORD",
        "BEA_CE_LOG_CONTINUE", "BEA_CE_JUST_UPDATED", "BEA_GAME_DIR", "BEA_USER_DIR",
        "BEA_UPDATE_V2_FEED", "BEA_UPDATE_ANSWER",
    ):
        env.pop(key, None)
    env["WINEDEBUG"] = "-all"
    env["BEA_SKIP_PREFLIGHT"] = "1"
    return env


def init_wineprefix(wineprefix: Path):
    wineprefix.mkdir(parents=True, exist_ok=True)
    env = clean_headless_env()
    env["WINEPREFIX"] = str(wineprefix)
    subprocess.run(["wineboot", "-i"], env=env, stdin=subprocess.DEVNULL,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    subprocess.run(["wineserver", "-w"], env=env, stdin=subprocess.DEVNULL,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)


def stop_wineprefix(wineprefix: Path):
    if not wineprefix.exists():
        return
    env = clean_headless_env()
    env["WINEPREFIX"] = str(wineprefix)
    for args in (["wineserver", "-k"], ["wineserver", "-w"]):
        try:
            subprocess.run(args, env=env, stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
        except Exception:
            pass


def check_version(command, env, version, commit=None, *, test_build=False):
    result = subprocess.run([*command, "--version"], env=env, stdin=subprocess.DEVNULL,
                            capture_output=True, text=True, timeout=120)
    expected = f"Onslaught CE V{version}"
    if commit:
        expected += f", build {commit[:12]}" + (" [CE-UPDATER-TEST-BUILD]" if test_build else "")
    actual = result.stdout.strip()
    matches = actual == expected if commit else expected in actual
    if result.returncode or not matches:
        raise AssertionError(f"{command}: expected {expected!r}, got {actual!r}, rc={result.returncode} {result.stderr}")
    if commit:
        print(f"[version] {actual}")


def check_rollback_pair(command, env, steps, previous, public_commit):
    """Switch back to the preceding install, then return to the exact same update."""
    if len(steps) > 1:
        earlier = (steps[-2][0], None)
    elif previous:
        earlier = previous
    else:
        raise ValueError("a single update needs the base version for rollback")
    for (version, commit), test_build in ((earlier, True), ((steps[-1][0], public_commit), False)):
        result = subprocess.run([*command, "--rollback"], env=env, stdin=subprocess.DEVNULL,
                                capture_output=True, text=True, timeout=120)
        if result.returncode:
            raise AssertionError(f"{command}: rollback to {version}: rc={result.returncode} {result.stderr}")
        check_version(command, env, version, commit, test_build=test_build)
        print(f"[rollback] restored {version}")


def run_linux_landing_cycle(work: Path, server: LoopbackFeedServer, base_dir: Path, steps: list[tuple[str, Path]],
                            *, previous=None, public_commit=None):
    user_dir = work / "linux-user"
    user_dir.mkdir(parents=True, exist_ok=True)
    env = clean_headless_env()
    env["BEA_USER_DIR"] = str(user_dir)
    env["BEA_UPDATE_ANSWER"] = "update"
    launcher = base_dir / "onslaught-ce"
    if previous:
        check_version([str(launcher)], env, *previous, test_build=True)

    for version, pkg in steps:
        feed = server.publish(version, "linux-i686", pkg)
        step_env = dict(env, BEA_UPDATE_V2_FEED=feed)
        r = subprocess.run([str(launcher), "--update-only"], env=step_env, capture_output=True, text=True, timeout=120)
        if r.returncode != 0:
            log = (user_dir / "onslaught-ce.log").read_text(errors="replace") if (user_dir / "onslaught-ce.log").exists() else ""
            raise AssertionError(f"Linux update to {version} failed (rc={r.returncode}):\nstderr:\n{r.stderr}\nlog:\n{log}")
        check_version([str(launcher)], env, version, public_commit)

    check_rollback_pair([str(launcher)], env, steps, previous, public_commit)


def run_windows_landing_cycle(work: Path, wineprefix: Path, server: LoopbackFeedServer, label: str,
                              base_dir: Path, steps: list[tuple[str, Path]], *, previous=None, public_commit=None):
    user_dir = work / f"win-user-{label}"
    user_dir.mkdir(parents=True, exist_ok=True)
    env = clean_headless_env()
    env["WINEPREFIX"] = str(wineprefix)
    env["BEA_USER_DIR"] = "Z:" + str(user_dir).replace("/", "\\")
    env["BEA_UPDATE_ANSWER"] = "update"
    launcher = base_dir / "onslaught-ce.exe"
    if previous:
        check_version(["wine", str(launcher)], env, *previous, test_build=True)

    for version, pkg in steps:
        feed = server.publish(version, "windows-i686", pkg)
        step_env = dict(env, BEA_UPDATE_V2_FEED=feed)
        r = subprocess.run(["wine", str(launcher), "--update-only"], env=step_env, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=180)
        if r.returncode != 0:
            log = (user_dir / "onslaught-ce.log").read_text(errors="replace") if (user_dir / "onslaught-ce.log").exists() else ""
            raise AssertionError(f"Windows ({label}) update to {version} failed (rc={r.returncode}):\nstderr:\n{r.stderr}\nlog:\n{log}")
        check_version(["wine", str(launcher)], env, version, public_commit)

    check_rollback_pair(["wine", str(launcher)], env, steps, previous, public_commit)


def wine_path_length(path: Path) -> int:
    """Measure the guest Z: path in UTF-16 code units, excluding the terminator."""
    return len(("Z:" + str(path).replace("/", "\\")).encode("utf-16-le")) // 2


def check_deep_install(base_dir: Path) -> int:
    # Entry names vary with the version. Measure files that actually landed
    # inside the package, excluding the updater's own lock and state files.
    files = (base_dir / "versions").glob("v*/onslaught-ce-*/**/*")
    longest = max((wine_path_length(p) for p in files if p.is_file()), default=0)
    if longest <= 260:
        raise AssertionError(f"no installed package file exceeded MAX_PATH (longest path: {longest})")
    return longest


def make_deep_windows_dir(work: Path, target_win_len: int = 166) -> Path:
    """Build a directory whose Z:\\... Windows path length lands near target_win_len so
    unpacked files exceed MAX_PATH (260) while the launcher exe itself stays < 260."""
    cur = work
    segments = ["Profiles", "PlayerWithLongWindowsName", "OneDrive", "Documents", "Games", "BattleEngineAquila"]
    for seg in segments:
        cand = cur / seg
        if wine_path_length(cand) + 13 > target_win_len:
            break
        cur = cand
    cur_len = wine_path_length(cur)
    need = max(1, target_win_len - cur_len - 1)
    leaf = ("onslaught-ce-install-" + "x" * need)[:need]
    return cur / leaf


def previous_installations(work, args, build, defines):
    """Keep the old wrapper and libraries. Rebuild only the old launcher with a disposable trust root."""
    import sign_update_v2 as signer

    version = args.prev_version
    prev = signer.validate_channel_version(version)
    new = signer.validate_channel_version(args.version)
    if not (0, 1, 8, 0) <= prev + (0,) * (4 - len(prev)) < new + (0,) * (4 - len(new)):
        raise ValueError("select a previous stable v2 release from 0.1.8 onwards and a newer candidate")
    folder = args.prev_dir
    repo = Path(os.environ.get("BEA_UPDATER_PUBLIC_REPO", ROOT_DIR / "local-data/updater-v2-tests/onslaught-ce.git"))

    def resolve(ref):
        return subprocess.check_output(["git", "-C", str(repo), "rev-parse", "--verify",
                                        f"{ref}^{{commit}}"], text=True).strip()

    # The launcher reports the first 12 digits. Require them to resolve to this exact staged commit.
    if resolve(args.public_commit[:12]) != args.public_commit:
        raise ValueError("the candidate build ID differs from the staged public commit")
    commit = resolve(f"refs/tags/v{version}")
    prev_launcher = subprocess.check_output(
        ["git", "-C", str(repo), "show", f"{commit}:port/updater/ce_launch.c"], text=True)
    m = re.search(r'PUBLIC_KEY_HEX\[\] = "([0-9a-f]{64})"', prev_launcher)
    if not m:
        raise ValueError(f"v{version} launcher lacks PUBLIC_KEY_HEX")
    cand_key = signer.embedded_public_key_hex()
    if m.group(1) != cand_key:
        raise ValueError(f"candidate PUBLIC_KEY_HEX ({cand_key}) differs from installed v{version} ({m.group(1)})")
    print(f"[key] candidate PUBLIC_KEY_HEX matches v{version}: {cand_key}")
    feed = signer.verify(m.group(1), (folder / signer.FEED_NAME).read_bytes(),
                         (folder / (signer.FEED_NAME + ".sig")).read_bytes(), expected_version=version)
    root = work / "previous"
    port = root / "port"
    subprocess.run(["git", "clone", "-q", "--local", "--shared", "--no-checkout", str(repo), str(root)], check=True)
    subprocess.run(["git", "sparse-checkout", "set", "--no-cone", "/port/updater/", "/port/platform/windows/",
                    "/port/platform/common/ce_win_reparse.h"], cwd=root, check=True)
    subprocess.run(["git", "switch", "-q", "--detach", commit], cwd=root, check=True)
    print(f"[source] v{version} {commit} -> v{args.version} {args.public_commit}")

    bases = {}
    # Use the current pinned compiler and dependency checks with the tagged sources and Windows resources.
    with patch.multiple(build, ROOT=root, PORT=port, RESOURCE=port / "platform/windows/utf8.rc"):
        for platform, ext in signer.PLATFORMS:
            target = platform.split("-")[0]
            if args.platform not in (target, "all"):
                continue
            top = f"onslaught-ce-{version}-{platform}"
            archive = folder / f"{top}.{ext}"
            record = feed["packages"][platform]
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            if digest != record["sha256"] or archive.stat().st_size != record["size"]:
                raise ValueError(f"{archive}: differs from the signed previous release")
            print(f"[base] {archive.name} {digest}")
            if target == "linux":
                check_linux_tar_layout(archive, version)
                shutil.unpack_archive(archive, work, filter="data")
            else:
                check_windows_zip_budget(archive, version)
                shutil.unpack_archive(archive, work)
            base = work / top
            launcher = base / ("onslaught-ce-launch" if target == "linux" else "onslaught-ce.exe")
            rebuilt = work / "build" / launcher.name
            if build.build_launcher(target, version, rebuilt, defines) != 0:
                raise AssertionError(f"failed to build the v{version} {target} test launcher")
            rebuilt.replace(launcher)
            bases[target] = base
    return bases, (version, commit)


def verify_real_release(args):
    build, _, _ = load_port_modules()
    linux_pkg = Path(args.linux_pkg).resolve()
    windows_pkg = Path(args.windows_pkg).resolve()
    version = args.version
    l_count, l_max = check_linux_tar_layout(linux_pkg, version)
    w_count, w_max = check_windows_zip_budget(windows_pkg, version)
    print(f"[audit] Linux release tar.gz: {l_count} entries, max member len={l_max}")
    print(f"[audit] Windows release zip:  {w_count} entries, max member len={w_max} (budget <= {WINDOWS_MAX_MEMBER_LEN})")

    priv, pub = make_test_key()
    defines = ["-DCE_UPDATER_TESTING", f'-DCE_UPDATER_TEST_KEY="{pub}"']
    with tempfile.TemporaryDirectory(prefix="ce-release-landing-") as tmp:
        work = Path(tmp)
        bases, previous = previous_installations(work, args, build, defines)
        wineprefix = work / "wineprefix"
        server = LoopbackFeedServer(work / "www", priv)
        try:
            if "linux" in bases:
                run_linux_landing_cycle(work, server, bases["linux"], [(version, linux_pkg)],
                                        previous=previous, public_commit=args.public_commit)
                print("[pass] Linux release update, handoff, rollback and return")
            if "windows" in bases:
                if not shutil.which("wine"):
                    raise AssertionError("wine is required to verify Windows release updates")
                init_wineprefix(wineprefix)
                short = bases["windows"]
                deep = make_deep_windows_dir(work)
                if not 155 <= wine_path_length(deep) <= 170:
                    raise AssertionError(f"expected deep dir in [155, 170], got {wine_path_length(deep)}")
                shutil.copytree(short, deep)
                for label, directory in (("short", short), ("deep", deep)):
                    run_windows_landing_cycle(work, wineprefix, server, label, directory, [(version, windows_pkg)],
                                              previous=previous, public_commit=args.public_commit)
                    if label == "deep":
                        print(f"[audit] longest installed Windows path {check_deep_install(deep)} UTF-16 units")
                    print(f"[pass] Windows ({label}) release update, handoff, rollback and return")
        finally:
            stop_wineprefix(wineprefix)
            server.close()


PLATFORM_ARG = "all"


class ReleaseUpdateLandingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build, cls.deps, cls.package = load_port_modules()
        cls.priv, cls.pub = make_test_key()
        cls.defines = ["-DCE_UPDATER_TESTING", f'-DCE_UPDATER_TEST_KEY="{cls.pub}"']
        cls.versions = ("0.1.17.3", "0.1.17.4", "0.1.17.5")
        cls.tmp = tempfile.TemporaryDirectory(prefix="ce-landing-suite-")
        cls.work = Path(cls.tmp.name)
        cls.server = LoopbackFeedServer(cls.work / "www", cls.priv)

    @classmethod
    def tearDownClass(cls):
        stop_wineprefix(cls.work / "suite-wineprefix")
        cls.server.close()
        cls.tmp.cleanup()

    def test_linux_full_layout_chained_update_handoff_and_rollback(self):
        if PLATFORM_ARG not in ("linux", "all"):
            self.skipTest("linux not selected")
        launchers = {}
        pkgs = {}
        sdl_so = (self.deps.PREFIX / "lib/libSDL3.so.0").resolve().read_bytes()
        for v in self.versions:
            exe = self.work / f"build/linux/{v}/onslaught-ce-launch"
            self.assertEqual(self.build.build_launcher("linux", v, exe, self.defines), 0)
            launchers[v] = exe
            top = f"onslaught-ce-{v}-linux-i686"
            files = {
                f"{top}/onslaught-ce": (self.package.LAUNCHER.encode(), 0o755),
                f"{top}/preflight.sh": (b"#!/bin/sh\nexit 0\n", 0o755),
                f"{top}/onslaught-ce-launch": (exe.read_bytes(), 0o755),
                f"{top}/bea": (GAME_SH.replace("{version}", v).encode(), 0o755),
                f"{top}/lib/libSDL3.so.0": (sdl_so, 0o755),
                f"{top}/source/libjuice.tar.gz": (b"placeholder-source\n", 0o644),
                f"{top}/licenses/MinGW-w64-runtime-COPYING.txt": (b"licence\n", 0o644),
                f"{top}/README.txt": (f"Onslaught CE V{v}\n".encode(), 0o644),
            }
            pkg = self.work / f"pkgs/{top}.tar.gz"
            pkg.parent.mkdir(parents=True, exist_ok=True)
            with tarfile.open(pkg, "w:gz", format=tarfile.GNU_FORMAT) as t:
                for name, (data, mode) in sorted(files.items()):
                    ti = tarfile.TarInfo(name)
                    ti.size, ti.mode, ti.mtime = len(data), mode, 0
                    t.addfile(ti, io.BytesIO(data))
            check_linux_tar_layout(pkg, v)
            pkgs[v] = pkg

        base = self.work / "suite-linux-install"
        (base / "lib").mkdir(parents=True)
        (base / "onslaught-ce").write_bytes(self.package.LAUNCHER.encode())
        (base / "onslaught-ce").chmod(0o755)
        (base / "preflight.sh").write_bytes(b"#!/bin/sh\nexit 0\n")
        (base / "preflight.sh").chmod(0o755)
        shutil.copy2(launchers[self.versions[0]], base / "onslaught-ce-launch")
        (base / "onslaught-ce-launch").chmod(0o755)
        (base / "bea").write_bytes(GAME_SH.replace("{version}", self.versions[0]).encode())
        (base / "bea").chmod(0o755)
        (base / "lib/libSDL3.so.0").write_bytes(sdl_so)

        run_linux_landing_cycle(self.work, self.server, base,
                                [(self.versions[1], pkgs[self.versions[1]]),
                                 (self.versions[2], pkgs[self.versions[2]])])

    def test_windows_full_layout_short_and_long_path_update_handoff_and_rollback(self):
        if PLATFORM_ARG not in ("windows", "all"):
            self.skipTest("windows not selected")
        if not shutil.which("wine"):
            self.skipTest("wine not available")
        sdl_dll = (self.deps.PREFIX_WIN / "bin/SDL3.dll").read_bytes()
        zlib_dll = (self.deps.PREFIX_WIN / "bin/libz.dll").read_bytes()
        cc = str(self.deps.DATA / "llvm-mingw/bin/i686-w64-mingw32-clang")
        launchers = {}
        pkgs = {}
        for v in self.versions:
            bdir = self.work / f"build/windows/{v}"
            bdir.mkdir(parents=True, exist_ok=True)
            exe = bdir / "onslaught-ce.exe"
            self.assertEqual(self.build.build_launcher("windows", v, exe, self.defines), 0)
            launchers[v] = exe
            game = bdir / "bea.exe"
            (bdir / "bea.c").write_text(GAME_C.replace("{version}", v))
            subprocess.run([cc, "-O1", str(bdir / "bea.c"), "-o", str(game)], check=True)
            top = f"onslaught-ce-{v}-windows-i686"
            files = {
                f"{top}/onslaught-ce.exe": (exe.read_bytes(), 0o755),
                f"{top}/bea.exe": (game.read_bytes(), 0o755),
                f"{top}/SDL3.dll": (sdl_dll, 0o644),
                f"{top}/libz.dll": (zlib_dll, 0o644),
                f"{top}/source/libjuice.tar.gz": (b"placeholder-source\n", 0o644),
                f"{top}/source/libjuice-build-receipt.json": (b"{}\n", 0o644),
                f"{top}/licenses/MinGW-w64-runtime-COPYING.txt": (b"licence\n", 0o644),
                f"{top}/NATIVE-SIGNALING-SOURCE-NOTICE.txt": (b"notice\n", 0o644),
                f"{top}/README.txt": (f"Onslaught CE V{v}\n".encode(), 0o644),
            }
            pkg = self.work / f"pkgs/{top}.zip"
            pkg.parent.mkdir(parents=True, exist_ok=True)
            with zipfile.ZipFile(pkg, "w", compression=zipfile.ZIP_DEFLATED) as z:
                for name, (data, mode) in sorted(files.items()):
                    zi = zipfile.ZipInfo(name)
                    zi.compress_type = zipfile.ZIP_DEFLATED
                    zi.external_attr = mode << 16
                    z.writestr(zi, data)
            check_windows_zip_budget(pkg, v)
            pkgs[v] = pkg

        wineprefix = self.work / "suite-wineprefix"
        init_wineprefix(wineprefix)

        def populate_base(dst: Path):
            dst.mkdir(parents=True, exist_ok=True)
            shutil.copy2(launchers[self.versions[0]], dst / "onslaught-ce.exe")
            shutil.copy2(self.work / f"build/windows/{self.versions[0]}/bea.exe", dst / "bea.exe")
            (dst / "SDL3.dll").write_bytes(sdl_dll)
            (dst / "libz.dll").write_bytes(zlib_dll)

        # 1. Standard short path: chained 0.1.17.3 -> 0.1.17.4 -> 0.1.17.5 + rollback
        short_dir = self.work / "suite-win-short"
        populate_base(short_dir)
        run_windows_landing_cycle(self.work, wineprefix, self.server, "suite-short", short_dir,
                                  [(self.versions[1], pkgs[self.versions[1]]),
                                   (self.versions[2], pkgs[self.versions[2]])])

        # 2. Deep Windows path (~166 chars): exe stays < 260 (launchable without LongPathsEnabled), while
        # unpacked files exceed MAX_PATH, directly exercising \\?\ *W unpacking + CreateProcessW handoff.
        deep_dir = make_deep_windows_dir(self.work)
        win_len = wine_path_length(deep_dir)
        self.assertGreaterEqual(win_len, 155)
        self.assertLessEqual(win_len, 170)
        populate_base(deep_dir)
        run_windows_landing_cycle(self.work, wineprefix, self.server, "suite-deep", deep_dir,
                                  [(self.versions[2], pkgs[self.versions[2]])], previous=(self.versions[0], None))
        check_deep_install(deep_dir)


def main():
    global PLATFORM_ARG
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--platform", default="all", choices=["linux", "windows", "all"])
    ap.add_argument("--verify-release", action="store_true")
    ap.add_argument("--linux-pkg", help="Path to built release linux-i686.tar.gz (--verify-release)")
    ap.add_argument("--windows-pkg", help="Path to built release windows-i686.zip (--verify-release)")
    ap.add_argument("--prev-dir", type=Path, help="previous release folder with both archives and signed v2 feed")
    ap.add_argument("--prev-version", help="previous public version")
    ap.add_argument("--version", help="candidate version")
    ap.add_argument("--public-commit", help="full public commit of the candidate launchers")
    args, rest = ap.parse_known_args()
    PLATFORM_ARG = args.platform
    if args.verify_release:
        if rest or not all((args.linux_pkg, args.windows_pkg, args.prev_dir, args.prev_version, args.version)):
            ap.error("--verify-release requires --linux-pkg, --windows-pkg, --prev-dir, --prev-version and --version")
        if not re.fullmatch(r"[0-9a-f]{40}", args.public_commit or ""):
            ap.error("--verify-release requires the candidate's exact --public-commit")
        verify_real_release(args)
        return
    unittest.main(argv=[sys.argv[0]] + rest)


if __name__ == "__main__":
    main()
