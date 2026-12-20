# Native port (Linux and Windows)

Status: active (both targets build, link and run; measured scope and limits are summarized in the public CE README's Known limitations; native Windows acceptance uses a software-rendered VM, not physical-GPU validation)
Last updated: 2026-11-21
Summary: a second build of the decompilation's sources as native i686 Linux and Windows programs; layout, ownership,
commands and rules.

The port compiles the same `src/` the matching build compiles, with clang for i686 Linux and i686 Windows, against
Direct3D 9 (dxvk-native on Linux, the system's on Windows) and one SDL3 platform layer for the window, input and
audio. Retail data is read from the player's install; nothing retail is committed. The VC6 matching build is separate.
The [public decompilation](https://github.com/dlprentice/onslaught-decomp#reproducing-the-match) documents its pinned
inputs, measured matching coverage and stated reconstruction limits. The public CE README owns
the port's [known limitations](https://github.com/dlprentice/onslaught-ce#known-limitations) and
[public setup](https://github.com/dlprentice/onslaught-ce#building-from-source).

This guide follows the source branch. The published package is 0.1.13; upcoming releases follow an incremental
0.1.14–0.1.19 cadence leading up to 0.2.0, and newer native menus and opt-in prototypes described here are not yet in a
published release. Build support, isolated execution and ordinary player experience are
different checks. In particular, a Windows compile or Wine fixture does not demonstrate a native Windows UI,
and a Linux audio initialization check does not establish audible output.

    python3 port/tools/deps.py build     # pinned inputs, both targets, into local-data/port
    python3 port/build.py --public [--target linux|windows] [-k]   # the game: local-data/port/build/<target>/bea[.exe]

`-k` keeps the build going after errors (passed to ninja as `-k 0`) and prints a census of the error sites by message and
file; the full log is `local-data/port/build/<target>/last.log`.

Files this tree names but does not hold: comments and guides under `port/` and `src/` sometimes name `PLAN.md`,
`PARITY.md`, `tools/ce_frontend_tests.py` (a maintainer-only check that reads font source this tree leaves out), `tools/decomp.py`, `docs/release.md`, `tools/release_rc.py` and folders such as `tests/` and `probe/`. They
belong to the maintainers' working source, which this repository is generated from, and are not in this tree; the
[public decompilation](https://github.com/dlprentice/onslaught-decomp) is the public home of the matching tools.


## Guides in this folder

- This page: the build, the layout, the rules, the build/development variables, and the compile contract.
- [docs/port-details.md](docs/port-details.md): network Host/Join details, `[Experimental]` features, Commander isolation/match runs, frame-feel measurement, and 0.1.0–0.1.6 upgrade notes.
- [tools/INDEX.md](tools/INDEX.md): categorized map of `port/tools/` scripts and test drivers.
- [controller-input.md](controller-input.md): gamepads, flight sticks, hotplug, the Dodge Button and adjustable CE keyboard actions.
- [updater/README.md](updater/README.md): the launcher (finding the game, logs, Report a Problem);
  [updater/UPDATER-V2.md](updater/UPDATER-V2.md): the signed updater.
- The replacement libraries: [d3dx](d3dx/README.md), [bink](bink/README.md), [dsound](dsound/README.md) and
  [vorbis](vorbis/README.md).
- [PROJECTS.md](PROJECTS.md): linked mission projects (experimental).
- [recording-design.md](recording-design.md): a proposal for recording CE features; it is not implemented.
- The experimental ICE and relay work, none of it in a default build: [ICE-BUILD.md](ICE-BUILD.md),
  [network/ICE-BRIDGE.md](network/ICE-BRIDGE.md), [network/LIBJUICE-RELAY-POLICY.md](network/LIBJUICE-RELAY-POLICY.md),
  [network/RELAY-ACCESS.md](network/RELAY-ACCESS.md), [network/SIGNALING-SERVICE.md](network/SIGNALING-SERVICE.md),
  [network/ICE-PILOT-COURIER.md](network/ICE-PILOT-COURIER.md),
  [network/ICE-FLOW-INTEGRATION.md](network/ICE-FLOW-INTEGRATION.md) and
  [services/closed_signaling/README.md](services/closed_signaling/README.md).

Licence: GPL-3.0 (SPDX `GPL-3.0-only`), matching the upstream Onslaught source (GPL version 3,
no "or later" grant). The public NOTICE retains the source attribution; third-party inputs keep their own licences
(`deps.lock`).


## Public release

The port is released as [Onslaught CE](https://github.com/dlprentice/onslaught-ce), from an export of this source. Its
licence text is [COPYING](../COPYING) (GPL version 3).

The two commands below are the maintainers' release steps, not part of contributing. A contributor builds a test
package with the development steps in the README's
[Building from source](https://github.com/dlprentice/onslaught-ce#building-from-source) and does not publish one.

    python3 port/build.py --target all --public --ce-version X.Y   # the shippable build: no NvTriStrip, bundled libraries
    BEA_PRIVATE_PATHS=/first/folder:/second/folder python3 port/tools/package.py X.Y   # Linux tarball and Windows zip

The signed update feed comes from `port/tools/sign_update_v2.py`.

`--ce-version` names the version the game and launcher show ("Onslaught CE VX.Y"); without it the build is
"vdev". `package.py` scans every packaged binary for the builder's home folder, the checkout path and the account name
always, and for the colon-separated folders in `BEA_PRIVATE_PATHS` too. Left unset, folders outside the home and the
checkout (scratch space, external drives) are not scanned, so list them in `BEA_PRIVATE_PATHS` when building a release.

`--public` compiles `platform/public/`'s replacements in place of the files the public build must not ship and reports
"not shippable" for any still missing; `package.py` refuses such a build and any binary that still names a private
path. The launcher and updater, and what the signed feed holds, are in [updater/README.md](updater/README.md). No game
files are packaged: the launcher reads the player's own install. The launcher's updater is v2 ([updater/UPDATER-V2.md](updater/UPDATER-V2.md)): a
signed `ce-update-v2.json` feed, never `latest.json`, which launchers 0.1.0–0.1.6 fetch and which is never published
again (`tools/sign_release.py` is retired: running it only prints a refusal and exits). The v2 feed has been published with every release since 0.1.8. There is no telemetry.

The default `--public` build also defines `CE_NETWORK_OFF`: the network (Host / Join, the world and session layers, the lockstep Co-Op prototype) is compiled out until enabled explicitly with `--with-network`. build.py compiles none of its modules in the default flavour (`network_module`: `port/network/`, `game/ce_network_*.cpp`, `game/ce_netpages.cpp`, `platform/common/ce_netlobby.cpp` and `ce_netcode.cpp`, monocypher) and links no ENet; the shared SHA-256 used by mod checks is still compiled. The hooks the network added to shared files of the port are inside the same guards. Every network block inside `port/ce-src/` sits inside `CE_NETWORK_OFF` guards (an insertion in `#ifndef`, a rewrite in `#ifdef` original `#else` new `#endif`), so a default public build projects `port/ce-src/` over `src/` to exactly what main's non-network overlays alone produce: `tools/network_public_source_tests.py` builds both trees and requires them equal once the guards are resolved. `game/ce_network_boot.h`'s `CE_NETWORK_ENABLED` also hides the Network game entry and the `BEA_NET_*` roles in the modules a private build compiles (`tools/network_public_off_tests.py`). Private builds and `--test-automation` builds are unaffected.

`--public --with-network` is the same public build with the network compiled in (the experimental Co-Op build): it does not define `CE_NETWORK_OFF`, compiles the network modules, links ENet (`-lenet`, and `-lws2_32` on Windows) and writes `flavour.txt` (`public-network`) beside the objects, so that `tools/package.py` carries ENet's licence file and notice row and refuses a package whose build folder and program disagree (ENet in the default flavour, none in this one). It is refused without `--public` (non-`--public` developer builds already include networking) and with `--test-automation`. Its objects differ from the default public build's: build it in a separate worktree. The default `--public` build is unchanged by it.

The default public build (no `--with-network`) is intended to compile the same source as the selected CE hub. Byte-identical output on a newly composed head still requires a clean build comparison; source checks alone do not establish it. Every difference the network made to a file of main is inside a `CE_NETWORK_OFF` guard, and the default build compiles main's text itself, not the guarded file: the preprocessor would skip the network's lines but still count them, which moves every `__LINE__` (the game's `new` passes one to the allocator), every line table, and with them the PDB GUID that the linker derives from the unstripped image and that the stripped `bea.exe` still carries. So `build.py` resolves the guards of the mirror (`resolve_network_off`) and compiles a copy of the port's code with them resolved (`build_port_view`, under `build/resolved/port`, mapped to `.` in the debug names and `__FILE__`), and the network's directory and the tools are not in that copy. To show it on a build, make the default flavour of this tree and of main in two worktrees with the same `--ce-version` and compare them object by object and program by program (`llvm-strip --strip-all` is what the packager does to `bea`); golden tapes replayed with probes at every Present remain the check that nothing else moved.


> Upgrade notes for 0.1.0–0.1.6 live in [docs/port-details.md](docs/port-details.md#upgrading-from-010-to-016).

## Network game & experimental features

The default `--public` build compiles out networking (`CE_NETWORK_OFF`); opt-in prototypes (`[Experimental]` in `ce.ini`), Host/Join networking (`--public --with-network`), frame-feel measurement, and Commander live-view/match run notes are documented in [docs/port-details.md](docs/port-details.md).

## Layout and owners

| Path | What |
|---|---|
| `deps.lock`, `tools/` | pinned third-party inputs and their builds into `local-data/port/`; isolated run and check tools |
| `build.py` | the port build (ninja): flags, include overlay, mirror + `ce-src/` projection, link |
| `include/` | Win32, DirectSound, DirectInput, mmsystem and VC6 CRT shims over dxvk-native's headers |
| `platform/` | `common/` (both targets: `ce.cpp` lazily-latched `CeRunContext` & `ce_record_mode.h`, the SDL3 window and message pump, DirectInput 8, the Direct3D 9 hooks, clocks, registry, NvTriStrip bridge), `linux/` (Win32 over POSIX and SDL3, paths, entry point), `windows/` (file overlay, clocks) |
| `aliases.tsv` | linklib/aliases.tsv's second names in the Itanium ABI, the C++ name-mangling scheme of the Linux and MinGW toolchains (applied with `--defsym` on Linux and `/alternatename` on Windows; currently empty — 0 aliases needed) |
| `game/` | CE gameplay additions and integration code (`ce_hooks.cpp` ordered hook table, `ce_policy.h` capability/career admissions, `ce_optional.inc` optional cross-module X-macro registry) |
| `platform/public/` | public replacements for excluded SDK/framework components |
| `ce-src/` | materialized CE overlay copies of modified `src/` files (`#ifndef BEA_SEALED /* ce: ... */` blocks, projected into the mirror; checked by `tools/ce_src_parity_tests.py`) |
| `d3dx/` | `include/` (d3dx9*.h, dxerr9.h) and `src/`: maths, zlib-wrapped DDS loader, vs/ps 1.x assembler, DXGetErrorString9 (its tests are maintainer-only) |

## Rules

- `src/` line counts never change (`__LINE__` strings and `.bss` creation order depend on them). Propose source changes
  through [CE contribution guide](https://github.com/dlprentice/onslaught-ce/blob/main/CONTRIBUTING.md); maintainers run the matching check in their working source. That tool
  is not part of the CE export. The separate [public decompilation](https://github.com/dlprentice/onslaught-decomp)
  documents its own function-check setup. CE behavior changes normally belong in `game/`, platform code or `ce-src/` overlays.
- Pinned dependency builds go to the ignored `local-data/port/` of your clone's main working tree, which every Git
  worktree of that clone shares (or to the folder `BEA_PORT_DATA` names). The first setup
  downloads roughly 3.2 GiB before extraction and builds (an estimate: `deps.lock` records no sizes). What derives
  from a checkout's own `src/` (the mirror, objects, probe output) goes to that checkout's ignored `local-data/port/`.
- Dependency cache identity: the SDL receipt in a dependency cache records the normalized AST SHA-256 of
  `tools/deps.py` (`python_ast_sha256` in `sdl_expected`), with comments and docstrings stripped. Editing comments or
  docstrings never invalidates the cache; editing executable logic does. `tools/deps_tests.py` pins the AST hash
  (`RECIPE_FILE_SHA256`); change recipe logic only together with a deliberate cache rebuild, then replace the constant.
  The optional ICE library receipt (`tools/ice_deps.py`) and link receipt (`build.py`) remain hashed separately.

## Environment variables

The variables a player sets are in the [README](https://github.com/dlprentice/onslaught-ce) (`BEA_GAME_DIR`,
`BEA_USER_DIR` and the settings it lists). Build and development variables:

| Variable | Used by | Meaning |
| --- | --- | --- |
| `BEA_PORT_DATA` | `tools/deps.py`, `build.py` | where the pinned dependencies are built and cached (default `local-data/port` in the clone's main working tree) |
| `BEA_PORT_SYSROOT` | `tools/deps.py`, `build.py` | `sniper` (the default, an old-glibc sysroot for the Linux build) or `host` |
| `BEA_GAME_DIR` | the build and many checks | the game installation whose two build inputs `config/game-data.sha256` pins |
| `BEA_PRIVATE_PATHS` | `tools/package.py` | colon-separated folders to scan packaged binaries for, besides the home folder and the clone; a maintainer's release step |
| `BEA_VC6` | `vorbis/build.py` | the pinned Visual C++ 6 toolchain, only to regenerate the prebuilt libvorbis, which needs Wine and a toolchain this repository does not supply |
| `BEA_PORT_TAPE`, `BEA_PORT_RECORD`, `BEA_PORT_CLOCK`, `BEA_AUDIO_MONITOR` | the launcher and the checks | replay, recording, virtual clock and audio-monitor controls ([updater/README.md](updater/README.md), [dsound/README.md](dsound/README.md)); developer switches, not player settings |

Other `BEA_PORT_*` names appear in individual checks and `ce-src/` overlays; the file that reads one is the place that describes it.

## New-profile video defaults (`ce.ini`)

On a fresh profile CE writes `full_unit_models=1`, `full_tree_models=0`, `terrain_detail_distance=1`, `anisotropic_filtering=16`, `water_reflection_res=512`, `dynamic_shadow_res=128` and `extra_graphics=1` to `ce.ini` once (and starts anti-aliasing at up to 4x MSAA, or the highest lower level the device lists); a valid line already there is a saved choice and is kept. `extra_graphics=1` asks for the extra graphical features, which come on only where the device passes the capability test; `extra_graphics=0` keeps them off. The CE Settings row Dodge Button is the `dodge_button` key (on by default; `dodge_button=0` turns it off).


## Compile contract

`build.py` applies the flags below to both targets: Linux `--target=i686-pc-linux-gnu` and Windows
`--target=i686-w64-mingw32` (llvm-mingw), both clang. Every game translation unit (`src/`, compiled from its generated
mirror, and the hooks in `port/game/`) gets `-fms-extensions -fno-strict-aliasing -fwrapv -malign-double -mms-bitfields
-fshort-wchar`, and then one of two flag classes. Five files in `port/game/` (the standalone host-buffer units that `build.py` lists in `HOST_BUFFER_GAME_MODULES`:
`ce_network_boot_authority.cpp`, `ce_network_invitation.cpp`, `ce_project.cpp`, `ce_museum_visit.cpp` and
`ce_museum_visit_generate.cpp`) are the exception: `build.py` compiles them as port code, below. The two network ones are
compiled only with `--with-network` in the public build; `ce_museum_visit_generate.cpp` also takes `-iquote` for the mirror,
which answers its quoted includes and nothing else.

- **x87 class** (game sources, the generated mirror, and port code whose results must match the VC6 build, such as
  d3dx's `maths_x87.cpp`): `-std=gnu++14 -Wno-c++11-narrowing -Wno-reserved-user-defined-literal` (C: `-std=gnu99`; port
  code uses `-std=gnu++17`, below) `-mno-sse -mfpmath=387`. clang 22's i686 default does float maths in SSE, and
  `-mfpmath=387` is refused while SSE is on (measured). These files never include SDL headers. C++11 or later is forced
  by dxvk-native's headers (`constexpr` GUID helpers in `windows_base.h`); the two warning switches keep VC6-era forms
  compiling (HRESULT `case` labels above 0x7fffffff, `"text"MACRO`), measured on a probe TU that also showed x87-only
  code.
- **platform class** (`platform/`, anything that includes SDL): `-std=gnu++17`, the target's default SSE.

Port code (everything outside the game hooks in `port/game/`, plus the five files named above) compiles as
`-std=gnu++17` with the list above minus `-malign-double`. Its per-file flags come from the `flags.txt` files
(`file: -flags`) of `port/d3dx/`, `port/bink/` and `port/network/`, appended after the class flags (`build.py` also
reads one for `port/dsound/`, which has none): `maths.cpp` and `texture.cpp` take `-msse -mfpmath=sse`, where retail
d3dx9's SSE path is what players got, and `bink.cpp` and `native_posix_stat.cpp` take `-mno-ms-bitfields`
(`native_posix_stat.cpp` writes the native Linux stat layout). Other d3dx files keep the x87 switches, and the rest of
`dsound`, `bink`, `network` and `platform/` take the target's default SSE. The plain C files that `build.py` compiles
as port code (`vorbis/vc6crt.c`, `updater/sha256.c`, the pinned Monocypher source and the marker sources of the
optional ICE and native-signaling builds) use `-std=gnu99 -O2 -w` and none of the switches above.

The include order is `port/d3dx/include`, `port/include`, then dxvk-native's `usr/include/dxvk` (Linux) or llvm-mingw's
MinGW headers (Windows), so the port's d3dx and shim headers win. dxvk-native (Linux only) defines `WINAPI`,
`STDMETHODCALLTYPE` and `__stdcall` empty and `LONG`/`HRESULT` as `int32_t`. D3DX types keep the SDK layout
(`D3DXMATRIX` derives from `D3DMATRIX`; game code reads `.m` and `_11`). `-fshort-wchar` gives a 2-byte `WCHAR` on
Linux, as on Windows; no D3D9 entry point the game calls takes one.
