# Onslaught CE

Status: preview. From 0.1.8 on it updates itself; from 0.1.7 or earlier, follow the [0.1.0–0.1.7 manual migration guide](docs/MIGRATION-0.1.7.md).
Last updated: 2026-12-07
Summary: the native Linux and Windows port of *Battle Engine Aquila* — quick start, platform support, feature highlights, bug reporting, source build quick-start, licence, and related projects.

Onslaught CE is a native port of *Battle Engine Aquila* (Lost Toys, 2003) for Linux (i686) and Windows (i686), built
from the game's source code. **You need your own copy of the game.**

This README tracks the source branch; the published preview release line is **0.1.17.x** (see
[Releases](https://github.com/dlprentice/onslaught-ce/releases) for the latest download and per-version release notes).
Experimental features are enabled by default in current preview builds and can be toggled in
**Onslaught CE → Experimental Features** or `ce.ini`. Onslaught CE is an unofficial fan project and is not affiliated
with or endorsed by the game's developer, publisher, or rights holders.

**Questions, feedback, or bug reports?** Start a thread in
[Discussions](https://github.com/dlprentice/onslaught-ce/discussions) or open an issue via
[Report a problem](#f9-bug-clips-and-report-a-problem) (see [CONTRIBUTING.md](CONTRIBUTING.md) for the canonical map of
where work goes across all Onslaught repositories).

## Documentation

- **Players:** [Quick start](#quick-start), [Platform support](#platform-support), [Feature highlights](#feature-highlights),
  [Updates and privacy](#updates-and-privacy), [F9 bug clips & Report a problem](#f9-bug-clips-and-report-a-problem),
  [Known limitations](#known-limitations), and the full [Player Guide](docs/PLAYER-GUIDE.md) (controls, HUD & Video
  Options, audio, cheats, bonus levels, museum, catalogue, mods, download verification, session recording, and faithfulness).
- **Upgrading from 0.1.0–0.1.7?** Read [docs/MIGRATION-0.1.7.md](docs/MIGRATION-0.1.7.md) first (do not start an old
  0.1.0–0.1.6 launcher).
- **Modders & contributors:** [Mod Author Quickstart](docs/mod-author-quickstart.md),
  [Mod Loader Specification](port/MODS.md), [CE Engine Hook API](docs/ce-hooks-api.md),
  [Building from source](#building-from-source) ([full build guide](docs/BUILDING.md)),
  [port/README.md](port/README.md), and [CONTRIBUTING.md](CONTRIBUTING.md).

## Quick start

1. Download the package for your system from [Releases](https://github.com/dlprentice/onslaught-ce/releases) and extract
   it into a **new, empty, ordinary folder**, separate from your original game install and any old CE folder.
2. Run `onslaught-ce` (Linux) or `onslaught-ce.exe` (Windows).
3. The launcher finds your Steam copy of *Battle Engine Aquila* automatically, or asks once where it is (`BEA_GAME_DIR`
   overrides the game folder).

Careers and settings stay separate from the original game:
- **Linux:** `$XDG_DATA_HOME/onslaught-ce` (default `~/.local/share/onslaught-ce`)
- **Windows:** `%APPDATA%\Onslaught CE`
- Override with an absolute, separate `BEA_USER_DIR` (never the game folder or a symlink). Keep backups of your careers
  before moving or uninstalling.

> **Upgrading from 0.1.0–0.1.7?** Old 0.1.0–0.1.6 launchers have a startup cleanup hazard and cannot reach the signed v2
> updater. **Do not start the old launcher** — follow [docs/MIGRATION-0.1.7.md](docs/MIGRATION-0.1.7.md) for the one-time
> manual upgrade.

## Platform support

- **Linux (i686):** bundles dxvk-native, SDL3, libxkbcommon, and FFmpeg shared libraries. Requires **glibc 2.29+** and a
  **32-bit Vulkan 1.3 driver** (`VK_KHR_load_store_op_none`, `VK_KHR_maintenance5`, `VK_KHR_maintenance6`, 256-byte push
  constants), plus 32-bit system libraries (`zlib`, X11/Wayland) and optional `zenity` / `curl`. A startup preflight lists
  any missing packages (`BEA_SKIP_PREFLIGHT=1` skips it). See [Player Guide — Linux](docs/PLAYER-GUIDE.md#linux) for
  Arch, Debian/Ubuntu, Fedora, Steam Deck/SteamOS, and optional `ASSETS.txt` checksum verification.
- **Windows (i686):** requires **Windows 10 or newer** (1903+ for non-system-codepage folder paths). The zip bundles
  `onslaught-ce.exe`, `bea.exe`, and SDL3/FFmpeg/zlib DLLs. Executables are unsigned (SmartScreen: **More info → Run
  anyway**). Windows builds have been checked under Wine and a software-rendered Windows 11 VM; physical Windows GPU
  testing remains open.

## Feature highlights

Everything CE adds is under **Main Menu → Onslaught CE** (optional rows can be toggled in **Experimental Features** or
`ce.ini`; faithful recordings and replays turn the CE layer off):

- **Widescreen & Video Options:** desktop resolution, 16:9+ 3D viewport with centred 4:3 menus, scaled HUD with 4:3 or
  corner layout, live Windowed/Fullscreen switching without restarting, High-detail units and Extended terrain detail
  with an 8 MiB terrain reserve, and optional Sharper Text.
- **Bonus Levels:** Aquila Prototype (level 201), Building Defence (2P split-screen level 856), Carrier Clash, Flagship
  Duel (1P and 2P), Living Sandbox (including Sanctuary Citadel), and Race Challenge 1–5 — none alters career progress.
- **Controls & QoL:** single-press Dodge Button (Left Ctrl + move, or gamepad B + stick), gamepad and flight-stick
  defaults ([port/controller-input.md](port/controller-input.md)), pause-safe atomic career saves, End-of-Level Stats,
  controller rumble, custom `.ogg` music playlists, Cheats toggles, and the restored single-player developer console (`` ` ``).
- **Photo Mode & Extras:** HUD-free Photo Mode (`F11` or Pause Menu), PNG screenshots (`F12`), Service Record, Goodies
  Catalogue, Music Player, Lore, Career Backup/Restore, and installed asset **Catalogue** browsing.
- **Mods (experimental):** schema-1 user-folder mods for replacement assets, world bodies, and custom multiplayer level
  archives (`bea --check-mods`), plus `port/tools/mods.py` and the [Mod Author Quickstart](docs/mod-author-quickstart.md).
- **In-progress prototypes:** Commander live view (`M`) & paused tactical map (`V`), Take Unit (`E`), Map Editor
  (`F5`/`F6` draft preview), and walkable Grand Museum (all career-fenced).

See [docs/PLAYER-GUIDE.md](docs/PLAYER-GUIDE.md) for complete usage, controls, settings, and faithfulness details.

## Updates and privacy

From 0.1.8 onward, the launcher checks the signed `ce-update-v2.json` feed at start, verifies the Ed25519 signature and
package SHA-256, and asks before installing into `versions/` inside your Onslaught CE folder (leaving everything beside
it untouched). Use `--rollback` to revert to the previous version, `--update-only` to check without launching, or turn
checks off via **CE Settings → Check for Updates at Start** (`update_check=0` in `ce.ini`), `--no-update-check`, or
`BEA_NO_UPDATE_CHECK=1`. Legacy `latest.json` feeds are never published and `--apply` is refused.

**There is no telemetry.** Only the optional update check and user-initiated **Report a Problem** touch the network.

## F9 bug clips and Report a problem

- **F9 Bug-Clip Recorder:** press **F9** during ordinary CE play (front end, gameplay, or Map Editor) to capture up to
  60 seconds (or 64 MiB) of 20 FPS MJPEG video and 44.1 kHz stereo audio plus a scrubbed diagnostic `.txt` report,
  packaged into a single GitHub-ready `.zip` in `<user folder>/clips/` (`onslaught-ce-clip-YYYYMMDD-HHMMSS.zip`). Press
  **F9** again to stop early. Drag the `.zip` straight into a GitHub issue.
- **Report a Problem:** choose **Onslaught CE → Report a Problem** in the Main Menu or run `onslaught-ce --report`
  (`onslaught-ce.exe --report`). It opens a pre-filled GitHub issue in your browser (nothing is posted until you submit)
  and prints your log folder (`onslaught-ce.log`, `onslaught-ce.old.log`, or `onslaught-ce.concurrent-*.log`).
- **Session Recording:** run `onslaught-ce --record` (CE session) or `onslaught-ce --record-faithful` (4:3 parity
  recording) to save `.tape`/`.tape.json` pairs in `<user folder>/tapes/`. Never attach raw `.tape`/`.tape.json` files
  publicly — mention in the issue that a recording exists so a maintainer can agree a safe transfer route.

Full instructions live in [Player Guide — Report a problem](docs/PLAYER-GUIDE.md#report-a-problem).

## Known limitations

- Default public builds do not offer Internet multiplayer; explicit opt-in network/ICE builds include experimental 2 to 4 player co-op and versus play. Additional HUD options remain planned.
- Windows checks cover Wine and a software-rendered Windows 11 VM, not physical Windows GPUs; Windows mods have been
  exercised under Wine while physical Windows NTFS acceptance remains open.
- Linux requires glibc 2.29+ and a 32-bit Vulkan 1.3 driver with dxvk 3.1's extensions; audio backend initialization alone
  does not prove audible playback, and only virtual gamepads/flight sticks have been tested.
- Commander, Take Unit, Grand Museum, and Map Editor are incomplete prototypes still under active development.
- v0.1.17.10 is the final 32-bit release for Experimental modes (Museum, Map Editor, Commander, Play Any Unit, Living Sandbox, Carrier Clash, Flagship Duel, and Mods); they retire in v0.2.0 and are planned for the upcoming 64-bit edition.
- Released launchers 0.1.0–0.1.6 contain a startup cleanup hazard — never run them ([docs/MIGRATION-0.1.7.md](docs/MIGRATION-0.1.7.md)).

See [Player Guide — Known limitations](docs/PLAYER-GUIDE.md#known-limitations) and the latest
[release notes](https://github.com/dlprentice/onslaught-ce/releases/latest) for the full list and measured faithfulness data.

## Building from source

Builds run on Linux x86-64 (or **WSL2** on Windows) and produce both Linux and Windows targets using Python 3.12+, Git,
Ninja, Make, patch, pkgconf, Bison 3.6+, and a host C/C++ compiler. Compilation reads two files from your own licensed
copy of the game (`data/MissionScripts/onsldef.msl` and `data/MissionScripts/text/text.stf`, verified against
`config/game-data.sha256`; set `BEA_GAME_DIR` if not in Steam's default path).

```sh
# 1. No-game baseline checks (no game files or dependency download needed)
python3 port/tools/build_tests.py
python3 port/tools/deps_tests.py
python3 port/tools/package_readme_tests.py
python3 port/tools/manual_update_package_tests.py

# 2. Fetch/build pinned dependencies (~3.2 GiB) and compile both targets
python3 port/tools/deps.py build
python3 port/build.py --public --target linux --ce-version dev
python3 port/build.py --public --target windows --ce-version dev

# 3. Stage local development packages
python3 port/tools/package.py dev
```

See **[docs/BUILDING.md](docs/BUILDING.md)** for WSL2 onboarding, `port/ce-src/` and repository layout, `--ce-version`,
`audio_eof_tests.py`, experimental `--with-network` / `--with-ice` source builds, and local ICE review packages.
See [port/README.md](port/README.md) for compiler flags and subsystem ownership, and [CONTRIBUTING.md](CONTRIBUTING.md)
for how pull requests are reviewed and imported.

## Licence

Onslaught CE is licensed under **GPL-3.0-only** ([COPYING](COPYING), [NOTICE](NOTICE), [REUSE.toml](REUSE.toml)),
matching the upstream Onslaught GPLv3 release (no "or later" grant). Third-party components keep their own licences
([THIRD-PARTY.md](THIRD-PARTY.md)); FFmpeg ships as replaceable shared libraries with its source tarball attached to
each release. The public graphics host is the GPL-3.0-only implementation in `port/platform/public/d3dapp.cpp` and `.h`.
Game data is not part of this project and is not covered by its licence.

## Related projects

- [onslaught-decomp](https://github.com/dlprentice/onslaught-decomp): byte-matching PC decompilation of *Battle Engine
  Aquila* (5,449/5,449 public functions, 0 object-byte concessions, 0 link aliases) and matching tools.
- [onslaught-preservation](https://github.com/dlprentice/onslaught-preservation): documentation of the game's file
  formats, saves, mechanics, levels, engine, and history.
- [onslaught-toolkit](https://github.com/dlprentice/onslaught-toolkit): offline Python format decoders, content
  catalogue (`tools/content_catalog.py`), world mod staging, and lore datasets.
- [onslaught-godot](https://github.com/dlprentice/onslaught-godot): Godot 4.8 C# rebuild (**paused / frozen for later**
  while Onslaught CE settles).
- [stuart73/Onslaught](https://github.com/stuart73/Onslaught): Stuart Gillam's upstream GPL release of the game's source.

See [CONTRIBUTING.md](CONTRIBUTING.md) for the canonical cross-repository contribution map, [SECURITY.md](SECURITY.md)
for private vulnerability reporting, and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) for community guidelines.

## Credits and special thanks

- **Lost Toys**, for the original game, and **Stuart Gillam**, for his help, insight, and guidance.
- **Jeppi**, **BermudaMaster**, and every early tester, contributor, and *Battle Engine Aquila* community preservationist.

The **Onslaught CE → Special Thanks** menu carries these acknowledgements in-game; the original game's **Credits** remain separate.
