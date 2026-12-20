# Building Onslaught CE from Source

Status: active
Last updated: 2026-12-07
Summary: complete source-build guide, WSL2 setup, `port/ce-src/` layout, experimental `--with-network` / `--with-ice` builds, and local ICE review packages.

## Prerequisites and WSL2

The build runs on Linux (x86-64) and makes both programs from a Git checkout of this public repository. Use Python
3.12 or newer, Git, Ninja, Make, patch, pkgconf, Bison 3.6 or newer, and a host C/C++ compiler. Packaging additionally
uses curl and GNU binutils. No private checkout or maintainer setup script is required. Windows contributors can
use a Linux development environment to produce the Windows executable; native Windows play is a separate check.

On Windows, use [WSL2](https://learn.microsoft.com/en-us/windows/wsl/install) with an x86-64 Linux distribution.
Check `wsl --list --verbose` from Windows first. If it is missing, the owner can use `wsl --install`; enabling the
features needs administrator access and a restart, so the machine's owner must approve that step. Run the build commands below inside the Linux terminal and keep the checkout in
the [Linux filesystem](https://learn.microsoft.com/en-us/windows/wsl/filesystems), such as `~/src/onslaught-ce`,
rather than `/mnt/c`. Your installed game's read-only inputs can be reached on its mounted Windows drive through
`BEA_GAME_DIR`. Test the resulting Windows zip on Windows; WSL compilation or a Linux run does not prove native
Windows graphics, input or audio. The Linux build route is established; this WSL onboarding recipe has not been
run in the Windows test VM.

Compilation reads two files from your own licensed game: `data/MissionScripts/onsldef.msl` and
`data/MissionScripts/text/text.stf`, checked against `config/game-data.sha256`. Set `BEA_GAME_DIR` to the installation
root if it is not in Steam's default folder. The full installation is needed to play. Do not commit or share these files.

## No-game baseline checks

Start with a no-game baseline. These authored tooling checks need no game files and no dependency download, only the
programs listed above (the last compiles a small C driver with `cc`, or the compiler `CC` names). They are the whole
no-game baseline:

```sh
python3 port/tools/build_tests.py
python3 port/tools/deps_tests.py
python3 port/tools/package_readme_tests.py
python3 port/tools/manual_update_package_tests.py
```

## Pinned dependencies, compilation, and development packages

Prepare the pinned dependencies and compile:

```sh
python3 port/tools/deps.py build                   # the pinned toolchains, libraries and Linux sysroot, checked by SHA-256
python3 port/build.py --public --target linux --ce-version dev
python3 port/build.py --public --target windows --ce-version dev
```

The first dependency setup downloads roughly 3.2 GiB (an estimate; `port/deps.lock` records no sizes) before extraction
and compilation. Budget additional disk space for both toolchains and their build trees; elapsed time depends on your network and machine. Subsequent
builds reuse the ignored `local-data/port/` dependencies of your clone's main working tree, which every Git worktree of
that clone shares (or the folder `BEA_PORT_DATA` names).

After building both targets, stage a self-contained development package:

```sh
python3 port/tools/package.py dev
ce_dev_dir=$(mktemp -d "$PWD/local-data/port/dev-run.XXXXXX")
tar -xzf local-data/port/release/dev/onslaught-ce-dev-linux-i686.tar.gz -C "$ce_dev_dir"
```

The extracted `onslaught-ce-dev-linux-i686/onslaught-ce` launcher is the entry point. Use a separate absolute
`BEA_USER_DIR` for development careers and settings. The Windows zip is in the same release output directory.
Keep these local packages separate from installed releases; never publish a development package as an accepted release.
Follow [CONTRIBUTING.md](../CONTRIBUTING.md) to baseline, develop and submit a feature from your fork.

`--ce-version` sets the version the menu and `--version` show; without it the build calls itself
"vdev". It also sets the Windows launcher's file and product version strings. Their numeric fields use one to four
release-number parts, each from 0 to 65535; `-prerelease` and `+build` suffixes stay in the strings. Named development
builds such as `dev` use numeric 0.0.0.0. The game's `bea.exe` keeps its separate retail 1.0.0.0 resource.

`python3 port/tools/build_tests.py` checks launcher version parsing and resource linking without building the game.

After completing the Linux build, `python3 port/tools/audio_eof_tests.py` checks the actual Ogg reader and music
worker with generated audio and controlled buffer endpoints. It also needs a host `ffmpeg` command with the
`libvorbis` encoder; the pinned decoder-only FFmpeg libraries do not provide that command. This check does not
launch the game or open an audio device.

- `port/deps.lock` pins every downloaded input by URL and SHA-256.
- One input comes prebuilt: libvorbis, built with the game's original compiler. It is fetched from this repository's
  release assets, with its source and build script. The dependency setup downloads that prebuilt library; rebuilding
  it needs Wine and the pinned Visual C++ 6 toolchain, which this repository does not supply (`port/vorbis/README.md`).
- [port/README.md](../port/README.md) describes the build in detail: the compiler flags, the platform layer, and the
  materialized `port/ce-src/` overlays projected onto `src/`.

### Experimental network source builds

The default `--public` build defines `CE_NETWORK_OFF` and leaves networking out. Use a separate clean Git checkout
or worktree for each experimental flavour so its objects and build receipts stay together. Add `--with-network` to
the public build commands above for the experimental two-player Network Game page and direct-IP transport. Direct-IP
sessions contact the other player's UDP address; the game has no matchmaking server. The downloads have no network
game, so the player sections do not name one; in a network game of such a build the Dodge Button, the console, photo
mode and F12 screenshots, your own music, the end-of-level statistics and rumble are off, as they are in a recording,
and its HUD scales as it does in single-player levels.

The further `--with-ice` opt-in compiles the experimental relay client. Prepare the ordinary dependencies first, then
run these commands in that flavour's checkout, using the same dependency cache and the default pinned `sniper` profile:

```sh
CE_REVIEW_VERSION=0.0.0-ice-review
python3 port/tools/ice_deps.py build all
python3 port/build.py --public --with-network --with-ice --target all --ce-version "$CE_REVIEW_VERSION" -j 8
```

`port/ice-deps.lock` pins the libjuice archive and required MPL-2.0 relay-policy patch by URL and SHA-256. The optional
recipe builds a static client library; ordinary dependency setup does not fetch libjuice. See
[THIRD-PARTY.md](../THIRD-PARTY.md#only-in-an-explicit-ice-build) for its source and licence requirements.

An ICE-enabled build still uses direct-IP mode unless private relay directories are explicitly selected. Normal relay
mode contacts the supported `turn.cloudflare.com` UDP endpoints on ports 3478 or 443 from its protected grant; session
traffic follows the selected TURN relay. No relay grant is configured by the build, and no provider account, provider
key or TURN credentials are embedded. There is no automatic broker or cross-machine record delivery. The current
client uses UDP; it has no TURN-over-TCP/TLS fallback or credential renewal. **Windows ICE requests are refused before
private-directory I/O**; Windows direct-IP mode remains separate.
The [ICE bridge guide](../port/network/ICE-BRIDGE.md#experimental-game-caller) describes the directory selections, bounded
session lifetime and current acceptance limits; [relay access](../port/network/RELAY-ACCESS.md) describes the separate
operator setup. Building this flavour does not establish real-player or cross-machine gameplay acceptance.

### Local ICE review packages

Use a clean reviewed source commit, a separate flavour checkout and its own build outputs. Build against an isolated
read-only copy of your game data selected by `BEA_GAME_DIR`, with no game running. Both target builds must finish with
the same review version, ordinary SDL link receipts and the patched libjuice dependency/link receipts. Keep the pinned
compilers and default `sniper` profile; system-compiler, host-sysroot, `--test-automation` and `--commander-test` builds
cannot stand in for this profile. If dependencies are shared, prepare an owned `BEA_PORT_DATA` overlay rather than
changing inputs that another build uses.

After the commands above finish, choose a fresh ignored output directory for this one local review:

```sh
python3 port/tools/package.py "$CE_REVIEW_VERSION" --with-ice \
  --build local-data/port/build --out local-data/ice-review-package
```

This command checks both targets and creates a Linux tarball, Windows zip, FFmpeg source archive and unstripped
symbols in the selected output directory. The ICE packages carry the exact libjuice archive, patch, reconstruction
instructions and licence notices. Without `--with-ice`, an ICE binary is refused; `--test` is not allowed on this
route. Retain any partial output and the command transcript; use a new output directory for another separately
reviewed attempt.

These are local review artifacts: the example version has no public source tag or signed update feed. The command
does not run the game, sign a feed, upload or publish. Keep the archives out of the shared latest-release feed; it is
not an experimental update channel. Any later review run needs a fresh extraction, isolated user data and update
checks disabled using the [existing launcher controls](../README.md#updates-and-privacy). The Windows archive retains the runtime
ICE refusal.

Local creation does not clear an unpassed or held package check. Distribution additionally needs the exact flavour
rebuilt twice from its exported source in clean independent build roots, byte-identical complete archives, the
applicable package/source and platform gates, and real game-process acceptance for every advertised route. Default
flavour release checks do not certify an ICE build. This preparation path makes no package or gameplay acceptance
claim.

## Repository and `port/ce-src/` layout

This repository is generated: its `main` is written by an export from the maintainers' working source, so the source
folders below change only through that export (see [CONTRIBUTING.md](../CONTRIBUTING.md)).

The source has three parts:

- **The upstream GPL Onslaught source** ([stuart73/Onslaught](https://github.com/stuart73/Onslaught)).
- **A byte-matching decompilation** that reconstructs the PC code
  ([onslaught-decomp](https://github.com/dlprentice/onslaught-decomp)), which records its measured matching coverage
  and stated reconstruction limits. The native port uses a different compiler and replacement platform code.
- **A platform layer**: SDL3, with dxvk-native on Linux and the system's Direct3D 9 on Windows.

| Folder | What it holds |
| --- | --- |
| `src/` | the game's C++ source, from the decompilation of the original; its line counts are fixed because the game's own build depends on them |
| `linklib/` | provisional link-only definitions kept apart from `src/` (`linklib/aliases.tsv` is empty: 0 link aliases) |
| `port/` | the native port: `build.py`, the Linux and Windows platform layer, the launcher and updater, `port/ce-src/` materialized overlays projected onto a generated copy of `src/` (`#ifndef BEA_SEALED /* ce: NNNN */`), `port/game/` CE hooks (`docs/ce-hooks-api.md`), replacement libraries, and checks ([port/README.md](../port/README.md)) |
| `config/` | SHA-256 pins for inputs the build verifies: the two game files it reads and the original compiler's files used to rebuild one library |
| `docs/` | player guide (`PLAYER-GUIDE.md`), build guide (`BUILDING.md`), legacy migration guide (`MIGRATION-0.1.7.md`), mod author quickstart (`mod-author-quickstart.md`), and CE hook API reference (`ce-hooks-api.md`) |
| `LICENSES/` | the licence texts that [REUSE.toml](../REUSE.toml) names |

Top-level files: [CONTRIBUTING.md](../CONTRIBUTING.md), [CODE_OF_CONDUCT.md](../CODE_OF_CONDUCT.md),
[SECURITY.md](../SECURITY.md), [THIRD-PARTY.md](../THIRD-PARTY.md), [NOTICE](../NOTICE), [COPYING](../COPYING),
and [AGENTS.md](../AGENTS.md) (rules for automated agents).

Some comments and guides under `port/` and `src/` name files, notes and tools that live only in the maintainers' working
source and are not in this tree; [port/README.md](../port/README.md) says which.
