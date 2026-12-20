#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write, sign, and verify v2 update feeds (stable and canary; port/updater/UPDATER-V2.md).

    python3 port/tools/sign_update_v2.py VERSION [--channel stable|canary] [--dir DIR] [--tag TAG] [--key PEM]
    python3 port/tools/sign_update_v2.py --verify [VERSION] [--channel stable|canary] --dir DIR [--launcher PATH]

--key (or the environment variable ONSLAUGHT_CE_SIGNING_KEY) names the private key file; there is no default location.

Channels:
  stable (default):
    Writes ce-update-v2.json + ce-update-v2.json.sig into DIR (default local-data/port/release/VERSION).
    JSON schema is unchanged ({"format": "onslaught-ce-update-v2", "version", "packages"}, no "channel" key),
    signed with Ed25519 over b"onslaught-ce update feed v2\n" + exact feed bytes, as 128 lowercase hex digits.
    Version: 1 to 4 numeric parts (each 0..65535; if 4 parts, 4th part < 1000).
  canary:
    Writes ce-update-v2-canary.json + ce-update-v2-canary.json.sig into DIR.
    JSON carries "channel": "canary" alongside format/version/packages, signed with Ed25519 over
    b"onslaught-ce update feed v2 canary\n" + exact feed bytes, as 128 lowercase hex digits.
    Version: exactly 4 numeric parts S3.N (each 0..65535; 1000 <= N <= 65535).

It never writes latest.json (the 0.1.0-0.1.6 launchers' feed name) and refuses a DIR that holds one.
Canary signing also refuses a DIR holding ce-update-v2.json(.sig), and stable signing refuses a DIR holding
ce-update-v2-canary.json(.sig). Publishing any feed needs the maintainer's explicit decision (UPDATER-V2.md,
"Publishing"). The private key is read, never copied or printed, and must match the launcher's PUBLIC_KEY_HEX.
"""
import argparse
import hashlib
import json
import os
import re
import sys
from pathlib import Path

FORMAT = "onslaught-ce-update-v2"
DOMAIN = b"onslaught-ce update feed v2\n"
CANARY_DOMAIN = b"onslaught-ce update feed v2 canary\n"
FEED_NAME = "ce-update-v2.json"
CANARY_FEED_NAME = "ce-update-v2-canary.json"
CHANNELS = ("stable", "canary")
CANARY_PART4_MIN = 1000
VERSION_PART_MAX = 65535
REPO = "https://github.com/dlprentice/onslaught-ce/releases/download"
PLATFORMS = (("linux-i686", "tar.gz"), ("windows-i686", "zip"))
LAUNCHER = Path(__file__).resolve().parents[1] / "updater/ce_launch.c"


def channel_domain(channel: str) -> bytes:
    if channel == "stable":
        return DOMAIN
    if channel == "canary":
        return CANARY_DOMAIN
    raise ValueError(f"unsupported channel: {channel!r} (expected one of {CHANNELS})")


def channel_feed_name(channel: str) -> str:
    if channel == "stable":
        return FEED_NAME
    if channel == "canary":
        return CANARY_FEED_NAME
    raise ValueError(f"unsupported channel: {channel!r} (expected one of {CHANNELS})")


def parse_version(version: str) -> tuple[int, ...]:
    if not re.fullmatch(r"[0-9]{1,5}(\.[0-9]{1,5}){0,3}", version):
        raise ValueError("VERSION: one to four numeric parts (the launcher compares them numerically)")
    parts = tuple(int(p) for p in version.split("."))
    if any(p > VERSION_PART_MAX for p in parts):
        raise ValueError(f"VERSION: each numeric part must be <= {VERSION_PART_MAX}")
    return parts


def validate_channel_version(version: str, channel: str = "stable") -> tuple[int, ...]:
    parts = parse_version(version)
    if channel == "canary":
        if len(parts) != 4 or parts[3] < CANARY_PART4_MIN or parts[3] > VERSION_PART_MAX:
            raise ValueError(
                f"canary VERSION must be 4 numeric parts S3.N with {CANARY_PART4_MIN} <= N <= {VERSION_PART_MAX}"
            )
    elif channel == "stable":
        if len(parts) == 4 and parts[3] >= CANARY_PART4_MIN:
            raise ValueError(
                f"stable 4-part VERSION must keep 4th part < {CANARY_PART4_MIN} (1000..65535 is reserved for canary)"
            )
    else:
        raise ValueError(f"unsupported channel: {channel!r}")
    return parts


def embedded_public_key_hex(launcher: Path = LAUNCHER) -> str:
    m = re.search(r'PUBLIC_KEY_HEX\[\] = "([0-9a-f]{64})"', Path(launcher).read_text(encoding="utf-8"))
    if not m:
        raise ValueError(f"PUBLIC_KEY_HEX not found in {launcher}")
    return m.group(1)


def feed_bytes(version: str, packages: dict, *, channel: str = "stable") -> bytes:
    """packages: {platform: (url, sha256 hex, size)}. The exact bytes that are signed and published."""
    pkgs = {p: {"url": u, "sha256": h, "size": n} for p, (u, h, n) in packages.items()}
    if channel == "stable":
        feed = {"format": FORMAT, "version": version, "packages": pkgs}
    elif channel == "canary":
        feed = {"format": FORMAT, "channel": "canary", "version": version, "packages": pkgs}
    else:
        raise ValueError(f"unsupported channel: {channel!r}")
    return (json.dumps(feed, indent=1) + "\n").encode()


def sign(private_key, data: bytes, *, channel: str = "stable") -> bytes:
    """The .sig file's bytes for data, signed with a cryptography Ed25519PrivateKey."""
    return (private_key.sign(channel_domain(channel) + data).hex() + "\n").encode()


def verify(public_key_hex: str, data: bytes, sig: bytes, *, channel: str = "stable",
           expected_version: str | None = None) -> dict:
    """Verify domain-separated Ed25519 signature and channel/version schema for a v2 feed."""
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey
    domain = channel_domain(channel)
    if not re.fullmatch(rb"[0-9a-f]{128}\n?", sig):
        raise ValueError("signature is not 128 lowercase hex digits (with optional trailing newline)")
    try:
        Ed25519PublicKey.from_public_bytes(bytes.fromhex(public_key_hex)).verify(
            bytes.fromhex(sig[:128].decode("ascii")), domain + data
        )
    except Exception as exc:
        raise ValueError(f"{channel} feed signature failed verification") from exc
    try:
        obj = json.loads(data.decode("ascii"))
    except Exception as exc:
        raise ValueError("feed is not valid ASCII JSON") from exc
    if not isinstance(obj, dict) or obj.get("format") != FORMAT:
        raise ValueError(f"feed format is not {FORMAT!r}")
    if channel == "stable":
        if "channel" in obj:
            raise ValueError("stable feed must not carry a 'channel' key")
    else:
        if obj.get("channel") != "canary":
            raise ValueError("canary feed must carry 'channel': 'canary'")
    version = obj.get("version")
    if not isinstance(version, str):
        raise ValueError("feed version must be a string")
    validate_channel_version(version, channel)
    if expected_version is not None and version != expected_version:
        raise ValueError(f"feed version {version!r} differs from expected {expected_version!r}")
    return obj


def main():
    from cryptography.hazmat.primitives import serialization
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("version", nargs="?")
    ap.add_argument("--channel", choices=CHANNELS, default="stable",
                    help="update channel to sign or verify (default: stable)")
    ap.add_argument("--dir", type=Path)
    ap.add_argument("--tag", help="the release tag the packages are attached to (default vVERSION)")
    ap.add_argument("--key", type=Path, default=os.environ.get("ONSLAUGHT_CE_SIGNING_KEY") or None,
                    help="the private key (PEM); default: the file the environment variable ONSLAUGHT_CE_SIGNING_KEY names")
    ap.add_argument("--launcher", type=Path, default=LAUNCHER,
                    help="launcher source carrying PUBLIC_KEY_HEX (default: port/updater/ce_launch.c)")
    ap.add_argument("--verify", action="store_true",
                    help="verify an existing feed and .sig in --dir against PUBLIC_KEY_HEX without reading a private key")
    a = ap.parse_args()

    feed_name = channel_feed_name(a.channel)
    if a.verify:
        if a.dir is None:
            if not a.version:
                sys.exit("--verify requires --dir DIR (or VERSION)")
            sys.path.insert(0, str(Path(__file__).resolve().parent))
            import deps  # noqa: E402
            d = deps.WORK / "release" / a.version
        else:
            d = a.dir
        try:
            embedded = embedded_public_key_hex(a.launcher)
            data = (d / feed_name).read_bytes()
            sig = (d / (feed_name + ".sig")).read_bytes()
            obj = verify(embedded, data, sig, channel=a.channel, expected_version=a.version)
        except (OSError, ValueError) as exc:
            sys.exit(str(exc))
        print(f"verified {a.channel} feed {d / feed_name} (v{obj['version']}, public key {embedded})")
        return

    if not a.version:
        sys.exit("VERSION is required when signing")
    if a.key is None:
        sys.exit("the private key file is not named: pass --key PEM or set ONSLAUGHT_CE_SIGNING_KEY")
    try:
        validate_channel_version(a.version, a.channel)
    except ValueError as exc:
        sys.exit(str(exc))
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import deps  # noqa: E402
    d = a.dir or deps.WORK / "release" / a.version
    if (d / "latest.json").exists() or (d / "latest.json.sig").exists():
        sys.exit(f"{d} holds latest.json: never publish the old feed name (UPDATER-V2.md); remove it from this folder first")
    other = FEED_NAME if a.channel == "canary" else CANARY_FEED_NAME
    if (d / other).exists() or (d / (other + ".sig")).exists():
        sys.exit(f"{d} holds {other}: keep stable and canary release folders separate")
    packages = {}
    for plat, ext in PLATFORMS:
        name = f"onslaught-ce-{a.version}-{plat}.{ext}"
        data = (d / name).read_bytes()
        packages[plat] = (f"{REPO}/{a.tag or 'v' + a.version}/{name}", hashlib.sha256(data).hexdigest(), len(data))
    data = feed_bytes(a.version, packages, channel=a.channel)
    key = serialization.load_pem_private_key(a.key.read_bytes(), None)
    pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex()
    embedded = embedded_public_key_hex(a.launcher)
    if pub != embedded:
        sys.exit("the key's public half differs from the launcher's PUBLIC_KEY_HEX")
    (d / feed_name).write_bytes(data)
    (d / (feed_name + ".sig")).write_bytes(sign(key, data, channel=a.channel))
    print(f"wrote {a.channel} feed {d / feed_name} and {feed_name}.sig (public key {pub}); publishing needs the maintainer's explicit decision")


if __name__ == "__main__":
    main()
