# Upgrading from Onslaught CE 0.1.0–0.1.7

Status: reference
Last updated: 2026-12-07
Summary: one-time manual migration from legacy Onslaught CE 0.1.0–0.1.7 launchers to the signed v2 updater (0.1.8 and later).

## Getting the latest version: one download by hand, then it updates itself

**Why by hand, this once?** The updater in Onslaught CE 0.1.0–0.1.6 tidied up at startup by deleting any folder next
to the game folder whose name started like it (for example `Onslaught CE.old-backup` beside `Onslaught CE`). We know
of no case where this deleted anything of a player's, but it could, so 0.1.7 switched updating off. 0.1.8 brings
updates back with a new updater that only ever touches its own two folders (`versions` inside the Onslaught CE folder
and `update-v2` in your user folder), never anything beside them; it checks every update's signature before using
it, and can go back to the previous version. Old launchers cannot reach it, so you
download the latest release yourself once; after that it updates itself.

From any earlier Onslaught CE (0.1.0 to 0.1.7):

1. **Close Onslaught CE.** Do not start the old version again (from 0.1.0–0.1.6, not even to check its version).
2. **Back up your careers and settings:** copy the folder `~/.local/share/onslaught-ce` (Linux) or
   `%APPDATA%\Onslaught CE` (Windows; paste that into the Explorer address bar) somewhere safe.
3. **Download** the latest package for your system from the
   [Releases page](https://github.com/dlprentice/onslaught-ce/releases).
4. **Extract it into a new, empty folder.** Do not extract it over the old one.
5. **Run** `onslaught-ce` (Linux) or `onslaught-ce.exe` (Windows) from the new folder. It finds your careers and
   settings by itself. Then point your shortcut at the new folder.

Keep the old folder and your backup until you are happy; never run the old launcher. If you set `BEA_USER_DIR` for
an earlier version, set it the same way for the new version. Anything unusual (a relative `BEA_USER_DIR`, data in
several places, folders you are unsure of): follow the
[detailed migration](#manual-migration-from-affected-launchers) below instead.

<a id="windows-upgrading-from-015"></a>

## Manual migration from affected launchers

The detailed version of [Getting the latest version](#getting-the-latest-version-one-download-by-hand-then-it-updates-itself), for unusual setups.

1. Close CE and its launcher. **Do not run the affected version again.** Do not rename or delete its program folder
   or any neighboring `<program folder>.old-*`, `.download-*` or `.unpack-*` paths. They may contain unrelated files
   or the only remaining copy of your data.
2. Locate **both launcher and game user-data folders** without starting the launcher. `BEA_USER_DIR` takes priority;
   otherwise the default is `$XDG_DATA_HOME/onslaught-ce` on Linux (`~/.local/share/onslaught-ce` when unset), or
   `%APPDATA%\Onslaught CE` on Windows. A relative `BEA_USER_DIR` can put launcher files and game user data in
   different locations. For example, the 0.1.6 Linux source indicates that a launch from a folder with
   `BEA_USER_DIR=user` would resolve launcher files in `user` there and game user data under `user/user`; Windows
   behavior has not been verified. Identify the actual locations from the old launch working directory and saved
   files; do not assume they are the same.
3. Copy **each whole data folder** to an independent backup outside the original game and all CE program and staging
   folders. Verify the copies and identify the locations containing your careers (`savegames`), settings (`ce.ini`)
   and recordings when present. Keep all originals and backups; if locations or conflicting files are unclear, do not
   merge or overwrite them, and seek help before choosing a working folder.
4. Choose the user folder the new version will use. If your data is in the default folder above (no `BEA_USER_DIR`) and step 3's
   backup is verified, the new version can use that folder as it is: leave `BEA_USER_DIR` unset. Otherwise (a custom or relative
   `BEA_USER_DIR`, or locations you are unsure of), prepare a separate working copy of the identified game user-data
   folder outside the original game and all old CE program and staging folders, and set `BEA_USER_DIR` to its absolute
   path for the successor. Preserve any separately located launcher settings and logs as well; do not assume copying
   the game folder restores them. Do not put saves into the new program folder.
5. Download the **latest** platform package and `ASSETS.txt` from that specific release, and [verify the package](PLAYER-GUIDE.md#verify-a-download-optional).
   Do not use 0.1.6 as an intermediate upgrade, and do not use an old launcher's automatic update path.
6. Extract the successor into a **new, empty folder writable by your account**, with no directory links/junctions
   in its path, separate from the original game and all old CE folders. Do not merge old executables or DLLs into it.
7. Run only the successor's `onslaught-ce` (Linux) or `onslaught-ce.exe` (Windows), using the same account and the
   user-folder choice from step 4. Check **Onslaught CE > About**, careers and settings, then update your shortcut.
   Keep your backup and uncertain old/staging paths. No administrator execution or disabled UAC is required.

Windows 0.1.5 also has a separate update-helper startup problem. The same manual procedure avoids invoking that
old helper. The embedded execution-level declaration in 0.1.6 does **not** fix the cleanup hazard above.
