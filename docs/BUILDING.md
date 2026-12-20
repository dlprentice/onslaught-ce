# Building Onslaught CE from Source

Status: active
Last updated: 2026-12-07
Summary: complete source-build guide, WSL2 setup, `port/ce-src/` layout, and local development packages.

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

## No-game static check

Start with the static source and hygiene check. It needs no game files and no dependency download, only Python 3.12+:

```sh
python3 port/tools/ce_static_lint.py
```

The internal regression test suites live in the maintainers' working checkout and run during PR intake and release
qualification; public source exports carry only the build, packaging, and lint tooling needed to compile and verify
Onslaught CE cleanly.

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

- `port/deps.lock` pins every downloaded input by URL and SHA-256.
- One input comes prebuilt: libvorbis, built with the game's original compiler. It is fetched from this repository's
  release assets, with its source and build script. The dependency setup downloads that prebuilt library; rebuilding
  it needs Wine and the pinned Visual C++ 6 toolchain, which this repository does not supply (`port/vorbis/README.md`).
- [port/README.md](../port/README.md) describes the build in detail: the compiler flags, the platform layer, and the
  materialized `port/ce-src/` overlays projected onto `src/`.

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
| `docs/` | player guide (`PLAYER-GUIDE.md`), build guide (`BUILDING.md`), legacy migration guide (`MIGRATION-0.1.7.md`), and CE hook API reference (`ce-hooks-api.md`) |
| `LICENSES/` | the licence texts that [REUSE.toml](../REUSE.toml) names |

Top-level files: [CONTRIBUTING.md](../CONTRIBUTING.md), [CODE_OF_CONDUCT.md](../CODE_OF_CONDUCT.md),
[SECURITY.md](../SECURITY.md), [THIRD-PARTY.md](../THIRD-PARTY.md), [NOTICE](../NOTICE), [COPYING](../COPYING),
and [AGENTS.md](../AGENTS.md) (rules for automated agents).

Some comments and guides under `port/` and `src/` name files, notes and tools that live only in the maintainers' working
source and are not in this tree; [port/README.md](../port/README.md) says which.
