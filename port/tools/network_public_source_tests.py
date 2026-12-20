#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A --public build projects port/ce-src/ to exactly what non-network overlays alone produce.

build.py --public defines CE_NETWORK_OFF. Every network block listed in port/network/PATCHES.txt is inside CE_NETWORK_OFF guards
(an insertion in #ifndef, a rewrite in #ifdef old #else new #endif), so with the define set the network leaves the game's own code.
This suite builds the public source tree twice with build.py's own rules, once with all port/ce-src/ blocks and once with pure-network
blocks skipped, resolves CE_NETWORK_OFF conditionals as the preprocessor and build.resolve_network_off do for a default public build,
and requires every file to be byte-identical. The public replacements that carry guards (d3dapp.*) are checked against the hashes of
main's files. Mutants: a network line outside any guard, an unguarded rewrite and a lost original line must each be caught.
No game data, device or network is used; the retail include names come from the mirror rules (build.normalise).
"""
import hashlib
import re
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "port"))
import build  # noqa: E402

MANIFEST = ROOT / "port/network/PATCHES.txt"
# Reviewed public replacements that the network guards touch (updated for 0.1.17.10 bounded D3DERR_DEVICELOST recovery + %u Mb log fix).
MAIN_REPLACEMENTS = {
    "d3dapp.cpp": "9f55544dd75ba4106a82d2ab89407756439e12ebd24c2e62b596a5d1265d0bf4",
    "d3dapp.h": "cc0b7513d58804631fdc3ebce96864ba9d9087a48252ee28e4d1ec23a29c84f1",
}
CODE = (".c", ".cpp", ".h", ".hpp", ".inl", ".inc")
PUBLIC_GUARDED_IDS = frozenset((
    "0190", "0085", "0206", "0207", "0208", "0220", "0235", "0262",
    "0278", "0285", "0303", "0338", "0369", "0381", "0387", "0399",
))


def strip(text):
    """The text as a compiler with CE_NETWORK_OFF defined sees it."""
    return build.network_view(text, off=True)


def overlay_tree(dest, skip_pure_network=frozenset()):
    """build.build_mirror's src/ for a public build, without game data: public replacements + port/ce-src/ overlays."""
    build.SYSTEM_NAMES.update(build.system_header_names())
    files = build.tracked_sources()
    rel = [f.relative_to(ROOT) for f in files]
    for name in build.PUBLIC_REPLACEMENTS:
        if Path("src") / name not in rel and (build.PORT / "platform/public" / name).exists():
            files.append(build.PORT / "platform/public" / name)
            rel.append(Path("src") / name)
    rows = [l.split(maxsplit=1) for l in (ROOT / "config/game-data.sha256").read_text().splitlines() if l.strip()]
    mirror_root, mirror = dest, dest / "src"
    targets = [mirror_root / r for r in rel] + [mirror / r for _, r in rows] + [mirror / "data/NVShaderFragments.inc"]
    index = build.CaseIndex(targets)
    ce_src_dir = build.PORT / "ce-src"
    for src, r in zip(files, rel):
        is_overlay = False
        used_pub = False
        if r.parent == Path("src") and r.name in build.PUBLIC_REPLACEMENTS and (build.PORT / "platform/public" / r.name).exists():
            src = build.PORT / "platform/public" / r.name
            used_pub = True
        if not used_pub and r.parts[0] == "src":
            ov = ce_src_dir / r.relative_to("src")
            if ov.is_file():
                src = ov
                is_overlay = True
        raw = src.read_bytes()
        if src.suffix.lower() in CODE:
            text = raw.decode("latin-1")
            if is_overlay:
                if skip_pure_network:
                    # Skip only pure-network blocks (every ID of the block is in skip_pure_network);
                    # mixed blocks carry non-network code alongside guarded network hooks.
                    out_parts = []
                    lines = text.splitlines(keepends=True)
                    state, depth, use_sealed = 0, 0, False
                    for line in lines:
                        s = line.strip()
                        if state == 0:
                            m = build.CE_SRC_OPEN_RE.match(s)
                            if m:
                                bids = set(m.group(1).split())
                                use_sealed = bids <= skip_pure_network
                                state, depth = 1, 0
                                continue
                            out_parts.append(line)
                        elif state == 1:
                            pm = build.CE_SRC_PP_RE.match(line)
                            k = pm.group(1) if pm else None
                            if k in ("if", "ifdef", "ifndef"):
                                depth += 1
                            elif k == "else" and depth == 0:
                                state = 2
                                continue
                            elif k == "endif":
                                if depth == 0:
                                    state = 0
                                    continue
                                depth -= 1
                            if not use_sealed:
                                out_parts.append(line)
                        elif state == 2:
                            pm = build.CE_SRC_PP_RE.match(line)
                            k = pm.group(1) if pm else None
                            if k in ("if", "ifdef", "ifndef"):
                                depth += 1
                            elif k == "endif":
                                if depth == 0:
                                    state = 0
                                    continue
                                depth -= 1
                            if use_sealed:
                                out_parts.append(line)
                    text = "".join(out_parts)
                else:
                    text = build.project_ce_src(text, sealed=False, filename=str(src))
            raw = build.normalise(text, (mirror_root / r).parent, index, [mirror, mirror / "MissionScript"]).encode("latin-1")
        target = mirror_root / r
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(raw)
    return mirror


def differences(network_tree, main_tree):
    """Files whose resolved text is not main's."""
    bad = []
    for a in sorted(network_tree.rglob("*")):
        if not a.is_file():
            continue
        rel = a.relative_to(network_tree)
        b = main_tree / rel
        text = a.read_bytes().decode("latin-1")
        if a.suffix.lower() in CODE:
            text = strip(text)
        if not b.is_file():
            bad.append((str(rel), "exists only with the network overlays"))
            continue
        other = b.read_bytes().decode("latin-1")
        if b.suffix.lower() in CODE:
            other = strip(other)
        if text != other:
            bad.append((str(rel), "differs from main's after resolving CE_NETWORK_OFF"))
    for b in sorted(main_tree.rglob("*")):
        if b.is_file() and not (network_tree / b.relative_to(main_tree)).is_file():
            bad.append((str(b.relative_to(main_tree)), "exists only without the network overlays"))
    return bad


def main():
    ok = True

    def check(name, good):
        nonlocal ok
        print(("PASS " if good else "FAIL ") + name)
        ok &= bool(good)

    listed = [l.strip() for l in MANIFEST.read_text().splitlines() if l.strip() and not l.startswith("#")]
    listed_ids = frozenset(n[:4] for n in listed)
    all_block_ids = set()
    guard_block_ids = set()
    unguarded_pure_net = []
    for ov in sorted((build.PORT / "ce-src").rglob("*")):
        if not ov.is_file():
            continue
        text = ov.read_bytes().decode("latin-1")
        for bids, port_lines, sealed_lines, ln in build.ce_src_blocks(text):
            bs = set(bids)
            all_block_ids |= bs
            port_text = "".join(port_lines)
            sealed_text = "".join(sealed_lines)
            if "CE_NETWORK_OFF" in port_text:
                guard_block_ids |= bs
            if bs <= listed_ids and strip(port_text) != sealed_text:
                unguarded_pure_net.append(f"{ov.name}:{ln} {bids}")

    check("every listed network ID exists in port/ce-src/", listed_ids <= all_block_ids)
    check("public guarded IDs remain mandatory and disjoint from listed network IDs",
          PUBLIC_GUARDED_IDS <= all_block_ids and PUBLIC_GUARDED_IDS.isdisjoint(listed_ids))
    check("every pure-network block in port/ce-src/ resolves to its sealed lines under CE_NETWORK_OFF",
          not unguarded_pure_net)
    if unguarded_pure_net:
        print("   unguarded pure-network blocks:", unguarded_pure_net[:10])
    check("every block introducing CE_NETWORK_OFF carries a listed network or guarded public ID",
          all(bool(set(bids) & (listed_ids | PUBLIC_GUARDED_IDS))
              for ov in sorted((build.PORT / "ce-src").rglob("*")) if ov.is_file()
              for bids, port_lines, _, _ in build.ce_src_blocks(ov.read_bytes().decode("latin-1"))
              if "CE_NETWORK_OFF" in "".join(port_lines)))
    for name, digest in MAIN_REPLACEMENTS.items():
        text = (build.PORT / "platform/public" / name).read_bytes().decode("latin-1")
        check(f"public/{name} resolves to main's file", hashlib.sha256(strip(text).encode("latin-1")).hexdigest() == digest)
    (ROOT / "local-data").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ce-network-source-", dir=ROOT / "local-data") as tmp:
        tmp = Path(tmp)
        network = overlay_tree(tmp / "network")
        main_tree = overlay_tree(tmp / "main", skip_pure_network=listed_ids)
        bad = differences(network, main_tree)
        for rel, why in bad[:12]:
            print("  ", why + ":", rel)
        check("the resolved overlay source of a public build equals main's (%d files compared)" %
              sum(1 for f in network.rglob("*") if f.is_file()), not bad)
        game = network / "game.cpp"
        resolved_main = strip((main_tree / "game.cpp").read_bytes().decode("latin-1"))
        text = game.read_bytes().decode("latin-1")
        check("game.cpp resolves to main's before any mutation", strip(text) == resolved_main)
        guard = "#ifndef CE_NETWORK_OFF\n\tif (!CE_SessionBeforeUpdate()) return;"
        mutants = (
            ("a network line outside any guard", text.replace(guard, "\tif (!CE_SessionBeforeUpdate()) return;\n#ifndef CE_NETWORK_OFF", 1)),
            ("a guarded rewrite that lost its original line", re.sub(r"(#ifdef CE_NETWORK_OFF\n)[^\n]*\n", r"\1", text, count=1)),
            ("an extra line in main's text", text.replace("void CGame::Update()", "int stray;\nvoid CGame::Update()", 1)),
        )
        for label, mutated in mutants:
            check(f"mutant: {label} is caught", mutated != text and strip(mutated) != resolved_main)
        unresolved = (network / "game.cpp").read_bytes()
        for tree in (network, main_tree):
            build.resolve_network_off([f for f in tree.rglob("*") if f.is_file()])
        moved = [str(a.relative_to(network)) for a in sorted(network.rglob("*")) if a.is_file() and a.read_bytes() != (main_tree / a.relative_to(network)).read_bytes()]
        for name in moved[:12]:
            print("   differs after build.resolve_network_off:", name)
        check("the default build's mirror, resolved as build.py resolves it, is main's byte for byte (%d files compared)" %
              sum(1 for f in network.rglob("*") if f.is_file()), not moved)
        source = (build.PORT / "build.py").read_text()
        check("a default build resolves the mirror's guards and builds the port view, and build_mirror() by default leaves the network's hooks in",
              re.search(r"def build_mirror\(resolve_off=False\):", source) is not None
              and re.search(r"if resolve_off:\n\s+resolve_network_off\(", source[source.index("def build_mirror("):source.index("NVTRISTRIP =")]) is not None
              and re.search(r"build_mirror\(resolve_off=default_flavour\(\)\)", source) is not None
              and re.search(r"if default_flavour\(\):\n\s+if build_mirror is not _BUILD_MIRROR:\n\s+resolve_network_off\(sorted\(MIRROR_ROOT\.rglob\(\"\*\"\)\)\)\n\s+build_port_view\(\)", source) is not None)
        check("mutant: left unresolved (the preprocessor alone), game.cpp is not main's byte for byte",
              unresolved != (main_tree / "game.cpp").read_bytes() and unresolved.count(b"\n") > (main_tree / "game.cpp").read_bytes().count(b"\n"))
    print("network public-source controls: " + ("OK" if ok else "FAILED"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
