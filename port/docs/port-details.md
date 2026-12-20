<!-- SPDX-License-Identifier: GPL-3.0-only -->
# Native Port: Deep Subsystem & Historical Notes

Status: active reference for Onslaught CE v0.2.0 Lean LTS (split from [port/README.md](../README.md) to keep the top-level engineering guide concise)

### Upgrading from 0.1.0 to 0.1.6

Do not run released launchers 0.1.0 through 0.1.6 on either platform. Their source contains name-based startup
deletion of neighboring `<program folder>.old-*` paths; the shipped Linux 0.1.6 package has reproduced data deletion
and traversal through a matching directory link. Windows reparse behavior remains unmeasured. Disabling updates
does not disable startup cleanup. Predictable download/unpack names and unverified rollback paths are additional
reasons to avoid invoking an affected updater. The corrected successor is the latest release on the
[GitHub releases page](https://github.com/dlprentice/onslaught-ce/releases); 0.1.7 switched the old updater off, and 0.1.8 brought the v2 updater.

Migration must not start the old launcher. Preserve its entire program folder and uncertain neighboring
`.old-*`, `.download-*` and `.unpack-*` paths. A relative `BEA_USER_DIR` can put launcher and game user data in different
locations; identify and preserve both complete folders and verify independent backups, including careers. Use a
separate working copy of the identified game user-data folder outside the original game and CE program/staging folders
and set `BEA_USER_DIR` to its absolute path for the successor.
Keep originals and backups, check careers, and do not merge unclear or conflicting files.
Only then verify the latest release's download and extract it into a new,
empty, ordinary writable folder. Run that successor only; retain backups and uncertain old paths.

The complete steps live in the [0.1.0–0.1.7 manual migration guide](https://github.com/dlprentice/onslaught-ce/blob/main/docs/MIGRATION-0.1.7.md).
Windows 0.1.5's helper additionally hits installer detection in the measured ordinary session. Although 0.1.6 embeds
`asInvoker`, that declaration does not repair the cleanup hazard. Do not use administrator execution or disabled UAC
as migration workarounds, and do not use 0.1.6 as an intermediate release.

## Extras, Catalogue, and legacy `ce.ini` compatibility (v0.2.0 Lean LTS)

In Onslaught CE v0.2.0 Lean LTS, previous experimental prototypes (Network Game / Online Multiplayer, Map Editor, Grand Museum, Commander Mode, Play Any Unit, Carrier Clash / Living Sandbox, and Mods) have been retired from this 32-bit line and moved to the upcoming 64-bit edition. Release `v0.1.17.10` remains archived on GitHub for players who want those legacy prototypes.

- **User folders and legacy `ce.ini` keys:** Upgrading to v0.2.0 never deletes or modifies your existing `savegames/`, `mods/`, or `projects/` folders on disk. Any retired keys left in `ce.ini` (including an older `[Experimental]` section) are silently ignored.
- **Extras (`extras=1` by default, toggle in Onslaught CE > CE Settings):** Service Record (inspecting careers read-only, mission grades, kill counts, Saved Settings), Goodies Catalogue, Music Player (soundtrack and `music_dir` tracks), Lore library, and Career Backup / Restore as New. Choose **Back Up Career** in the selected Service Record to back up a career into an existing folder outside the game, its package, and your CE user folder (on Windows, use a local drive without mapped or linked folders). Your original career and existing backups stay in place.
- **Catalogue (`catalogue=1` by default, toggle in Onslaught CE > CE Settings):** Browse installed game models, live DDS texture previews, sound effects, and voice lines without modifying game files.
- **One-time graphics defaults migration:** On a fresh profile (or an older profile with no saved `extra_graphics` line), CE enables `extra_graphics=1` once and stamps `graphics_defaults_version=1` in `ce.ini`. Explicit `extra_graphics=0` opt-outs (including duplicate or malformed lines) are preserved and never overwritten.

## Frame-feel measurement

`BEA_PORT_FEEL_LOG=PATH` makes the game write a timestamped log of how it paced, ticked, moved its camera and answered input
(`platform/common/feel.h` lists every switch; `tools/feel_report.py LOG` reads it). It is off unless that variable is set, and then only
where the CE layer is admitted: never in a replay, a recording, probes or a virtual clock. It observes: the game's state is not
changed, the clock the game reads is not read, and the only thing it can do to timing is the optional display model
(`BEA_PORT_FEEL_PACE_HZ=N` makes Present return on a grid of N per second, as a vertical sync does, for machines whose offscreen route
has no display). A run on a player's own machine with the log on gives the numbers a person cannot see: the interval between Presents,
how many game updates fall in each, how the camera moved, and how long the main thread worked, with the Present call's own duration
showing whether the driver was holding the game back. `BEA_PORT_FEEL_SCRIPT=FILE` adds authored input on a wall-clock timeline (a
steady mouse stream, keys, a quit, and runs of consecutive frames saved as pictures) so that the time from an input to the frame that
shows it can be measured on a run nobody touches; the report gives, for each held key, how long the camera took to answer it, how
evenly it moved and how long it ran on after the key was let go. The numbers describe the game up to Present; the display, the
compositor and the driver's queue add the same after it for any variant compared. On Windows nothing has been run, and the log's last
flush is wired into the Linux exit paths only: a run that ends through `ExitProcess` can lose the last `BEA_PORT_FEEL_FLUSH_S`
seconds (default 30), so set it to a few seconds for a run that must keep its tail.
