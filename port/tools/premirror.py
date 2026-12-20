#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A generated mirror in a scratch folder of the caller's choosing, optionally omitting CE overlay blocks from a number upward.

    python3 port/tools/premirror.py OUT                # the full mirror: every port/ce-src/ overlay projected
    python3 port/tools/premirror.py OUT --below 74     # blocks numbered 0074 and above are left out

Suites that need a mirror starting from sealed or earlier-block text build theirs with scratch_mirror(), so nobody needs a
hand-made one. It runs port/build.py's own mirror builder with only its output folder and projection filter changed;
port/build.py's default mirror is untouched. BEA_GAME_DIR must name the game data the build pins (config/game-data.sha256).
"""
import argparse
import re
import sys
from pathlib import Path

PORT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PORT))
import build  # noqa: E402


def scratch_mirror(out, below=None):
    """Build the mirror under OUT (OUT/src and OUT/linklib) and return OUT/src; CE blocks numbered BELOW and above are skipped."""
    out = Path(out)
    real_project = build.project_ce_src

    def filtered_project(text, *, sealed=False, skip_ids=frozenset(), filename="<ce-src>"):
        if below is None or sealed:
            return real_project(text, sealed=sealed, skip_ids=skip_ids, filename=filename)
        if below == 0:
            return real_project(text, sealed=True, filename=filename)
        blocks = [set(m.group(1).split()) for m in re.finditer(r"^#ifndef BEA_SEALED /\* ce: ([0-9 ]+) \*/$", text, re.M)]
        all_ids = set().union(*blocks) if blocks else set()
        keep = {i for i in all_ids if int(i) < below}
        changed = True
        while changed:
            changed = False
            for b in blocks:
                if (b & keep) and not (b <= keep):
                    keep |= b
                    changed = True
        skip = frozenset(skip_ids) | frozenset(all_ids - keep)
        return real_project(text, sealed=False, skip_ids=skip, filename=filename)

    saved = build.MIRROR_ROOT, build.MIRROR, build.project_ce_src
    build.MIRROR_ROOT, build.MIRROR, build.project_ce_src = out, out / "src", filtered_project
    try:
        build.build_mirror()
    finally:
        build.MIRROR_ROOT, build.MIRROR, build.project_ce_src = saved
    return out / "src"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", type=Path, help="the folder to build the mirror in (created)")
    ap.add_argument("--below", type=int, help="leave out overlay blocks numbered this and above")
    args = ap.parse_args()
    print("mirror", scratch_mirror(args.out, args.below))


if __name__ == "__main__":
    main()
