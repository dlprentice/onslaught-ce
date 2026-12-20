# Onslaught CE Player Guide

Status: preview
Last updated: 2026-12-07
Summary: detailed guide to Onslaught CE features, controls, HUD & Video Options, audio, cheats, bonus levels, museum, mods, downloads, bug reporting, session recording, and faithfulness.

For quick installation, platform requirements, and source builds, see [README.md](../README.md) and [docs/BUILDING.md](BUILDING.md).
Upgrading from Onslaught CE 0.1.0–0.1.7? Follow [docs/MIGRATION-0.1.7.md](MIGRATION-0.1.7.md) before starting the old launcher.

## In the game

- **Main Menu > Onslaught CE (this source branch):** a page with **Bonus Levels**, **Extras**, **Mods**, **Catalogue**,
  **CE Settings**, **Cheats**, **Experimental Features**, **Help & Info**, **Report a Problem** and **Grand Museum**. Each row has a hint under the list.
  Optional rows are enabled by default and can be toggled in **Experimental Features** or `ce.ini`. The Options page is the original's.
- **Bonus Levels:** Aquila Prototype, Building Defence, Carrier Clash, Flagship Duel (1P and 2P), Living Sandbox (including Sanctuary Citadel) and Race Challenge 1 to 5 (each below). None of them
  advances career progress. A bonus level started here comes back to this list with its row highlighted.
- **CE Settings:** a list of choices, each written to `ce.ini` in your user folder when you make it. The page stays available
  in ordinary CE session recordings (`--record`) and is hidden in faithful recordings (`--record-faithful`) and faithful replays.
  - Rows: **HUD Size** and **HUD Layout** (the HUD on a wide screen, see
    [Screen modes and widescreen](#screen-modes-and-widescreen)), **Sharper Text** (experimental), **End-of-Level Stats**,
    **Controller Rumble**, **Dodge Button** (see [Dodging](#dodging)), **Developer Information**, **Your Music** (shows the
    folder `ce.ini` sets: see **Your own music** below), **Music Order**, **Console Text**, **Check for Updates at Start** and
    **Session Recording** (see [Help make Onslaught CE more faithful](#help-make-onslaught-ce-more-faithful)).
  - Choosing: Select opens a row's list of choices, and so do Left and Right, which also move to the choice before or
    after; in the list they move as Up and Down do. Nothing is written until Select picks a choice other than the one
    shown, and Escape closes the list unchanged.
  - When a change applies: the row's hint says. It is from the next level for the two HUD rows and Dodge Button, the next
    time the console opens for Console Text (the developer text keeps its colour until the next start),
    otherwise the next time you start the game.
  - If `ce.ini` cannot be written, a message says so and the row keeps its old choice. A `ce.ini` you have made read-only is
    never replaced (0.1.13 on Linux did replace it): the rows keep their choices, and the launcher's **Skip this version** and
    **Turn recording off** say that the choice could not be saved and ask again the next time you start.
- **Unfinished features:** they are listed, enabled by default, under `[Experimental]` in `ce.ini` and toggleable in
  **Onslaught CE → Experimental Features**; some are still in progress and liable to change.
  A line you set in an earlier version is kept, but what it turns on has changed: with `commander=1` from 0.1.13,
  **Commander** (M by default) now opens a live view for ordering squads. The battle keeps running while your Battle
  Engine stands without your control and the HUD is hidden. Press Commander again or Escape to close it. Press V for the paused
  tactical map (enabled by default; `commander_tactical_map=0` turns it off). See the
  [adjustable controls](../port/controller-input.md#adjustable-keyboard-actions-development-build). With
  `museum=1`, a Museum Prototype visit is kept out of your career: nothing is saved during it, so with a named career the
  game's save error message appears each time you leave its Pause Menu. Nothing is wrong: the career is as it was when the
  visit ends.
- **Help & Info:** Controls & Tips (dodge, zoom, Photo Mode and screenshots, the console and the free camera), What's Coming (planned features and their current limits; its entries do not start those features),
  Updates (whether CE Settings has update checks on, how to roll back, where `ce.ini` is), About Onslaught CE (version, licence
  and links) and Special Thanks.
- **Aquila Prototype:** level 201, the original's playable-demo level, which the full game never offers. It does
  not advance career progress and returns to the Bonus Levels list. Settings can still be saved, including into a
  career file.
- **Building Defence:** a two-player Co-Op map (level 856) that the original's Multiplayer page leaves out: together,
  defend the island's buildings against the landing craft. The original ships this scenario twice, as levels 856 and 858,
  which are the same map, so the list has one entry. Both players share this PC, in split screen, as in the original's
  multiplayer: each picks a Battle Engine on the Multiplayer start page; player 2 uses the second set of keys in
  Controller Options, or a second gamepad. Like the other bonus levels it does not advance career progress and comes
  back to the Bonus Levels list; settings can still be saved.
- **Race Challenge 1 to 5:** the original's five single-player time trials (levels 901 to 905): three laps against the
  clock in the Racer Battle Engine. The original opens them from the Goodies screen, in the five cells that follow the
  first eight of its top row: Race Challenge 1 once you have a grade of C or better in 26 campaign levels, and each
  later race when the one before it is finished fast enough (under 145, 195, 150 and 105 seconds for races 1 to 4; the
  fifth opens nothing more). The Unlock All Goodies cheat opens all five at once (see [Cheats](#cheats)). Those routes
  save your career as the original does. The five rows on the Bonus Levels list start the races with none of that.
  Like the other bonus levels, a race does not advance career progress; when it ends (finished, lost or quit from the
  Pause Menu) nothing is saved and you are back on the Bonus Levels list, with that race highlighted. Settings can still
  be saved during play, including into a career file; bonus-level progress is left out.
- **Cheats:** the original game's cheats as On/Off switches, on the Onslaught CE page; see [Cheats](#cheats).
- **The console:** the original's developer console, back for single-player levels; press the `` ` `` (grave) key, left of 1 on a US
  keyboard. See [The console](#the-console).
- **Controllers:** gamepads and flight sticks have menu controls and default play controls for single-player levels, local two-player
  split screen (one pad for each player) and bonus Co-Op when joystick bindings have not been customized. Controllers
  can be plugged in while the game runs; for two players, plug both in before starting. See
  [port/controller-input.md](../port/controller-input.md).
- **Keyboard:** the port releases held keys on focus loss and attempts to repair delayed releases. Typed characters
  come from key presses rather than a desktop input method; letter and digit keys use their physical positions across
  keyboard layouts. For the walker's special move, see [Dodging](#dodging).
- **Alt-Tab and minimizing:** CE holds the game clock while it waits for a minimized window, helping avoid a fast-forward when you return (the original can do that on a fast PC;
  `BEA_PORT_MINIMIZED_CLOCK=run` brings that back for comparison). This adjustment is off during recordings and replays.
- **A quiet console:** the developers' messages are hidden unless `BEA_PORT_VERBOSE=1` is set.
- **A log file** for reports in your user folder, **F9 bug clips** and **session recording** (all below).

### Dodging

In Walker mode, with your Battle Engine on the ground and not already dodging, the original dodge is a double tap of the
strafe keys. With the default US keyboard bindings:

- **Dodge right:** tap **A**, then **D**.
- **Dodge left:** tap **D**, then **A**.

**Dodge Button.** Hold the **Dodge modifier** (default **Left Ctrl**) and press one movement control: **W** forward,
**S** back, **A** left or **D** right on the default keyboard layout. Use your own movement bindings if you changed them.
On a gamepad hold **B** (the right face button on an Xbox-style pad) and push the left stick fully in one direction.
The movement control or the modifier can come first; a diagonal does not start a new dodge. To change the modifier,
pause and open **Controller Options → Dodge modifier**, then press a free key; Escape cancels. The game makes the two taps itself,
and the dodge is the original one: the same speed, length and cost. For the instant it takes, about 0.15 seconds (three of the
game's twenty updates a second), your inputs on that movement axis are held back so that they cannot spoil it. If you pushed the same
direction just before (0.1 to 0.2 seconds earlier), the first tap waits a moment, because the game would otherwise dash the other
way. For the next dodge, let go and press again, or
change direction with the button still held; a press made early in a dodge (it lasts about three quarters of a second) is
dropped, one made in its last 0.35 seconds follows it at once. A key or button you have bound to a control of your own is not
used, and flight sticks have no Dodge Button. It is on by default (**Dodge Button: On** on CE Settings, `dodge_button=0` in
`ce.ini` turns it off, from the next level), and it is off in faithful recordings (`--record-faithful`), faithful replays and in demos. The
double tap below works as before, with it on or off.

Try releasing the first key before pressing the other. Aim for about 0.15 game seconds between presses: with the
default timing, the second press must be more than 0.1 and less than 0.2 game seconds after the first. Too fast or
too slow will not trigger a dodge. If you changed the bindings or use a different keyboard layout, check the
left and right movement inputs in **Controller Options** and use those instead.

In eligible ordinary single-player levels, the English tutorial can show a contextual dodge cue when the radio message starts.
The cue is off during faithful recordings (`--record-faithful`) and faithful replays; use this guide while recording faithfully. The same keyboard sequence and
timing apply.

### Zooming

With the default mouse binding, scroll the wheel down to zoom in and up to zoom out. With the default gamepad
bindings in eligible ordinary play, the right bumper zooms in and the left bumper zooms out. You can change the
bindings in **Controller Options**. Manual zoom only works with weapons that support it; some weapons zoom while
charging instead. The English tutorial can show a zoom cue in eligible ordinary single-player levels, but not in faithful recordings
(`--record-faithful`) or faithful replays.

### Cheats

Onslaught CE > Cheats, in the Main Menu, turns the original game's cheats on and off. They are kept in `ce.ini` in your user folder and apply
to every career. Typing a code into a career's name works too, as in the original. The Cheats page's switches are off
in faithful recordings (`--record-faithful`) and faithful replays; a code typed into a career's name still works then, as in the
original.

| Cheat | Original code | What it does |
| --- | --- | --- |
| Unlock All Levels | TURKEY | Every level shows as open on the Select Level screen. Your career's real progress is not changed. In the console it also allows `map`, `win` and `lose`. |
| Unlock All Goodies | MALLOY | Every goodie on the Goodies screen is open. Nothing is written to your career. |
| Goodie Hints | latête | The Goodies screen shows the available unlock hints. While it is on, goodies cannot be opened, even with Unlock All Goodies. |
| God Mode Option | Maladim | Adds **God** to Controller Options (in the Pause Menu, applying at once, and in Options, from the next level). God on: no damage and energy that never runs out. Set this way it is kept in `ce.ini`, not in your career. Turning the cheat off ends god mode. |
| Free Camera | Aurore | In a level, **F** detaches the camera so you can fly around the battle. In the console it also allows `camera` and the remote camera. |

These are default keyboard bindings. In ordinary play, Space changes the Battle Engine
between walker and aircraft. F toggles Free Camera when its cheat is enabled. With the defaults, use the arrow
keys to look around in Free Camera; ordinary mouse-look does not turn that camera.

Free Camera controls:

- **F**: free camera on or off. Off returns to your previous view.
- **W / S**: fly forward and back, in the direction you are looking.
- **A / D**: slide left and right.
- **Arrow keys**: turn left and right, look up and down. There is no up or down key and no speed key: look up or
  down, then fly, at one fixed speed.
- **Esc**: freeze or unfreeze the battle without a menu. The camera still flies while the battle is frozen, so you can
  line up a screenshot. With Photo Mode (F11) the view is clear of the HUD, and F12 saves it.

The battle keeps going while you look around unless you freeze it, and your Battle Engine can be hit.

The cheats themselves write nothing to your career (only the end-of-level statistics read the original's count of
god-mode uses, to show "CHEATER!"). A level you finish with their help, including one ended with the console's `win`,
counts like any other: a win opens the next levels, earns its goodies and records its grade (a level's grade is only
ever raised, never lowered). A code in a career's name works when the name contains it exactly, including latête on Linux
and Windows.

### The console

The original game has a developer console that the PC release never showed. Onslaught CE brings it back for single-player levels:
press the `` ` `` (grave) key, left of 1 on a US keyboard, during a level. It drops down over the top of the screen, as a
dark panel with the game's own log (what it loaded, and what commands print), and takes a command line. It never runs
the original's command interpreter: it has its own list of commands, and never runs script files or key binds (so an
`autoexec.con` in the game folder is ignored).

- **Keys:** Enter runs the line, Tab completes a command name, Up and Down recall earlier lines, PgUp and PgDn scroll
  the log, Esc or the grave key closes the console. The game does not pause for it. A line holds up to 63 printable
  characters; anything longer, or a character the console cannot take, is refused rather than cut.
- **Always available:** `help` (and `help <command>`), `version`, `status`, `showvars`, `show <variable>`,
  `set <variable> <value>` (views, weather, hit-flash colours and the console's own `cg_consolealpha`, each checked
  against its range), `cg_whatami` (graphics card), `listatmospherics`, `navmapon` and `navmapoff` (the landscape's
  navigation map), `setgammabias <0 to 0.005>` (full screen only), `fmv_play` (lists the game's films: the cutscenes
  1-33, `GILL_M_on_a_fork` and `UsTheMovie` play from the Goodies screen, `ltlogo` and `openingfmv` when the game
  starts; none plays during a battle), `playsound <name>` (a sound the level has
  already loaded) and `splitscreen horizontal|vertical` (for the next two-player game).
- **Developer information:** `devstats` (or `devstats on`/`off`) shows the original developers' information text in
  the top left: level, game time, event-list size and events processed, thing count, frame rate, health, energy and
  score (or "GOD mode Score") and the Aug bar, and the game's own DEFAULT heap use. It is the text the developer build
  drew; the PC release never showed it. The TEXDATA and VBDATA heap lines of the original are left out: the PC game has
  no such heaps. **Developer Information** on CE Settings (`dev_stats=1` in `ce.ini`) turns it on in every level; `devstats` changes it until the
  level ends. It is pale yellow as in the original, or green with **Console Text: Green** (`console_theme=green`), and only reads the game.
- **Your music:** `music` says what your playlist holds and plays; `music adddir <folder>` adds a folder of your own
  tracks (the rest of the line is the folder, spaces included); `music playtype single|linear|random`; `music next`
  skips to your next track; `music clear` goes back to the game's music. These are the original's playlist commands
  (`m_adddir`, `m_playtype`), which the PC release never registered. They last for the session; `ce.ini` keeps the
  settings (below).
- **Photo Mode:** `photo` (or `photo on`/`off`) hides the HUD for pictures, as F11 does, and closes the console; F12
  saves a screenshot (below).
- **With Free Camera on:** `camera` (as the F key), `remotecameraon` (views from whatever is under the crosshair) and
  `remotecameraoff`.
- **With Unlock All Levels on:** `map <level>` (leaves this level for another campaign level), `win` and `lose`. A win
  from the console counts in your career like any other win.
- **Put back at the end of each level:** every variable `set` changed, the navigation map, the gamma bias and the
  remote camera.
- **Not available:** `exec`, `bind`, `memstats`, `dumpmem`, `dumptextures` and the original's other developer
  commands that write files or run scripts; `quit` points you at the Pause Menu. The console is closed in multiplayer,
  in demos, and in faithful recordings (`--record-faithful`) and faithful replays.
- **Console Text: Green** on CE Settings (`console_theme=green` in `ce.ini`) draws the text in green, from the next time the console
  opens (the console reads the line each time it opens). This is an Onslaught CE choice: nothing shows that the original's console was green.

### Photo Mode, screenshots and F9 bug clips

- **F11** (or the console's `photo`, `photo on`/`off`) hides the HUD for pictures: the cockpit, the HUD and its radio
  messages, the battle line and the developer information. Menus, the Pause Menu, the message log and the end-of-level
  screens are still drawn, since they take your input. F11 again, or the end of the level, brings everything back. It
  needs no cheat: it only hides drawing, and the battle plays out as it would without it. To fly the camera around the
  battle, and to freeze it while you frame a shot (Esc), use the Free Camera cheat (above) with it.
- **F12** saves what is on screen as a PNG in the `screenshots` folder of your user folder, named by the date and time
  (`onslaught-ce-20261029-153012.png`, then `-2`, `-3` ... in the same second). It never replaces a file. A note at the
  bottom of the screen says it was saved; the note is never in the picture. The folder holds up to 2000 files: move
  some out when it says it is full.
- **F9 (Bug-Clip Recorder):** press **F9** in ordinary CE play (front end, gameplay, or Map Editor) to capture up to
  60 seconds (or 64 MiB) of 20 FPS MJPEG video and 44.1 kHz stereo game audio together with a scrubbed diagnostic `.txt`
  report (`ce.ini` and recent `onslaught-ce.log` tail with account names and home paths scrubbed). Press **F9** again to
  stop early. Both files are automatically packaged into a single GitHub-ready `.zip` in `<user folder>/clips/`
  (`onslaught-ce-clip-YYYYMMDD-HHMMSS.zip`) that you can drag straight into a GitHub issue. Off during faithful
  recordings (`--record-faithful`) and replays.
- **Photo Mode in the Pause Menu:** in a single-player level the Pause Menu has a **Photo Mode** row, between the
  options rows and Retry, so a gamepad can reach it. Choosing it closes the menu, resumes the battle and turns photo
  mode on, as F11 does, and writes nothing (not a career, not your settings). While Photo Mode is on the row reads
  **End Photo Mode**: open the Pause Menu again and choose it to bring everything back. In multiplayer, a demo, a
  faithful recording (`--record-faithful`) or a faithful replay the row is not drawn and cannot be chosen.
- F11 and F12 work in single-player levels, but not in faithful recordings (`--record-faithful`), faithful replays, multiplayer
  or a demo. A key-capturing menu or the console can take these keys first. Photo Mode is tested on Linux;
  Windows testing of it is limited (see the release notes).

### Your own music, end-of-level statistics and rumble

Three things the original team built that the PC release left switched off. Each is an Onslaught CE option, a row of CE Settings or
a line in `ce.ini` in your user folder, and none of them is ever on in faithful recordings (`--record-faithful`), faithful replays or in a
demo.

- **Your own music** (`music_dir`, `music_playtype`): `music_dir=` the full path of a folder of `.ogg` tracks plays
  them in place of the level music (the front end and the credits keep the game's own). `music_playtype=linear` (the
  default) plays them in name order and round again, `random` shuffles them, `single` plays one and then stays quiet
  until the next level's music. **Music Order** on CE Settings sets `music_playtype` (In Order, Shuffle, One Track); **Your Music** there
  shows the folder's name, or Off, and when chosen says the folder `ce.ini` sets (the last 57 characters of a long one; the game's font
  has no backslash and no tilde, so a Windows path is drawn with forward slashes and, on Linux, a leading `~/` as your home folder), which tracks
  can play, and that this part of the guide says how to change it: the folder itself is set in `ce.ini`, because the page cannot take
  a path. The page reads only
  `ce.ini` and does not look in the folder; the log says how many tracks the game found there. A track must be Ogg Vorbis, stereo, 44100 Hz (the one format the game's music player
  plays; others are left out and counted in the log), with a full path of at most 255 bytes. Up to 256 tracks are used
  from the folder, which is read, never written; subfolders are not searched. On Linux `~/` is your home folder. The
  game pauses for about three seconds between tracks, as it does between its own. The console's `music` commands
  change it for the session.
- **End-of-level statistics** (**End-of-Level Stats** on CE Settings, `debrief_stats`; on unless set to 0): the victory and defeat screens list your mission
  time, time in jet and Walker mode, rounds fired, accuracy (once you have fired) and damage taken, in the original's
  own words and layout, and "CHEATER!" in red when god mode was on. The game kept counting these; the PC release left
  the panel commented out.
- **Gamepad rumble** (**Controller Rumble** on CE Settings, `rumble`; on unless set to 0): CE requests a rumble when your Battle Engine is hit or shaken
  by its own weapons, with the effect present in the upstream PC source (the released game's rumble call was empty): full
  strength for a quarter of a second. Gamepads only; flight sticks do not rumble. Player 1's request goes to the first
  controller slot and player 2's to the second. Custom Controller Options bindings do not change which slot is used.
  It needs a controller with rumble motors; nobody has tested how it feels on one yet.

## Screen modes and widescreen

Onslaught CE starts at your desktop's resolution, and Video Options lists your monitor's sizes, widescreen ones
included. On a widescreen monitor the 3D view shows more to the sides (the original's vertical view is kept); the menus,
loading pictures and films keep their original 4:3 shape, centred with black bars. To get the original's 4:3-only list
and 640 x 480 start back, set `BEA_PORT_WIDESCREEN=0`. The Pause Menu, the message and briefing logs and the end-of-level menus read the mouse inside that
centred picture too, so the pointer and the items under it agree at any window size, and a click acts on the item it was made on even when the pointer had not moved first.

In eligible ordinary single-player levels with widescreen modes enabled, the HUD (radar, portrait, messages, compass,
reticle, and the markers it draws on targets and objectives) scales up when the screen is wider than 640 and taller
than 480 pixels, keeping the size it has at 640 x 480 relative to the screen: at 3840 x 2160 it is 4.5 times as large.
Each marker grows about its own target. Choose **HUD Size: Original** on CE Settings (`hud_scale=0` in `ce.ini`) for the
original's fixed-size HUD, from the next level on (a `hud_scale` line written into `ce.ini` by hand is read once, when your
first level starts: restart the game after changing it); or set `BEA_PORT_HUD_SCALE=0`, which also keeps the corner groups
below in the 4:3 columns. A `BEA_PORT_HUD_SCALE` that is set and not empty decides the size instead of `ce.ini`: a value that
starts with 0 (`0`, `00`, `05` ...) gives the original's, with the corner groups in the 4:3 columns, and any other value the
larger HUD; the HUD Size row still shows what `ce.ini` says. Scaling is off in faithful recordings (`--record-faithful`), faithful replays, in split-screen
multiplayer, and when `BEA_PORT_WIDESCREEN=0`. The developer text (`devstats`) is not part of
this: it grows with the window, as the CE console does, whatever `hud_scale` or `BEA_PORT_HUD_SCALE` says.

In the same play the HUD's corner groups (the target panel, objectives, radar, weapon and ammunition readouts and the
radio portrait) sit in the corners of the screen, where the original's HUD sits at 4:3, while the radio messages,
warnings, compass and reticle stay in the middle. On a very wide screen the corners are far apart: choose **HUD Layout: 4:3 Columns** on CE Settings
(`hud_anchor=0` in `ce.ini`) to keep them in the columns a 4:3 picture would have, as `BEA_PORT_HUD_SCALE=0` does. Split screen keeps the 4:3 columns.

Sharper text is off by default: the menus' and HUD's text keeps the original's soft look, as the rest of the picture
does. Choose **Sharper Text: Yes** on CE Settings (`sharp_ui=1` in `ce.ini`) to turn it on from the next start: with widescreen modes enabled on a non-4:3 picture, bitmap text
drawn at least twice its original size horizontally or vertically (for example, menu text at 1920 x 1080) can use a
sharper copy of the game's letters, so it can look crisp instead of soft; the letters keep their shapes, sizes and
places. The text is then deliberately sharper than the original's soft pixels and looks brighter. A font's sharper copy
is made the first time it is used, which can pause the game for a moment (about a tenth of a second). In ordinary use
it does not apply in faithful recordings (`--record-faithful`), faithful replays, on 4:3 screens or when `BEA_PORT_WIDESCREEN=0`.

For testers: to try a screen size your monitor does not offer, set `BEA_PORT_WIDE_TEST=WIDTHxHEIGHT` and start with
the same size, for example `BEA_PORT_WIDE_TEST=2560x1440 onslaught-ce -- -res 2560 1440`. The game then treats it as
an available widescreen mode. A valid test switch forces widescreen modes on even during recording or replay and when
`BEA_PORT_WIDESCREEN=0`; unset it before making a faithful reference tape.

Faithful recordings (`--record-faithful`) and faithful replays use the original 4:3 behaviour, while CE session recordings (`--record`) keep widescreen enabled. The original game shares one random number source
between visual effects and play, so a wider view can change the details of a fight; that is expected.

### Video Options: new-profile defaults, Window mode and Extended terrain

**A new profile starts at the best the game offers, except one costly row.** The first time you start with no saved options of your own (a new install,
or a profile that only has the old game folder's file), Video Options (Main Menu > Options > Video Options) starts every quality row at its highest choice (except 3D distant trees, below),
**anti-aliasing at up to 4x MSAA (or the highest lower level your graphics device lists)**, and **extra graphical features On** where your device passes the capability test.
**High-detail units** starts at **Yes** so unit models keep full detail at range, while **3D distant trees** starts at **No** (opt-in to replace distant billboard trees with full 3D models).
Full 3D trees can be costly on forest maps: on a laptop with an RTX 4060, level 200 fell from 383 to 67 frames a second with the same terrain setting.
**Terrain detail distance** starts at **Extended**: it keeps finer ground detail up to twice as far away. The visible range and fog stay the same.
Choose **Normal** for the original terrain detail. Anything you have saved before is kept as it was: the new defaults apply once, to a
profile that has no options of its own, and every row can be changed afterwards. The adapter name and the long choices on the page now fit the screen.

**Windowed or Fullscreen without a restart.** In Video Options, including from a paused game, choose a **Window mode** and press **Apply**.
This switches the running game and saves your choice for the next start. **Screen mode** selects the resolution; **Video adapter** selects the graphics device.
If Window mode says **not changed**, the game kept its previous mode. **Not saved** means the switch worked for this session only.
If the row says **restart the game**, restart to recover the display or input. Window mode is off in faithful recordings (`--record-faithful`) and faithful replays.
Live switching has been tested on Linux. The Windows build includes the same control. A 0.1.14 candidate switched both ways in a
software-rendered Windows VM; the switch in this version has not been verified on Windows or on a physical monitor.

**Extended terrain and its reserve.** Finer detail on distant ground can need more memory. When you first use Extended in a level, CE sets
aside a small reserve of extra terrain memory (8 MiB at most across all three terrain tiers, used only after the original pools run out).
The one-player levels we measured (levels 100 and 200) ran without a failed terrain request, and so did **two-player split screen** in the runs made,
where the frame rate with the reserve was within the variation between runs.
These are counts of memory requests on Linux: nobody has compared how the terrain looks or moves in split screen over a longer game, and none of it has run on Windows. If the reserve cannot be made, the row says
**Extended (using Normal)** and the game uses the original terrain detail. You can always choose **Normal**. The figures for the costs of these choices are in the [release notes](https://github.com/dlprentice/onslaught-ce/releases).

## Catalogue

In this source branch, open **Onslaught CE → Catalogue**, then **Models** or **Textures**, to browse the files
available in your installed game. Choose an item for its details; texture entries also have a preview. Model
entries show information, not a playable unit or a new 3D model viewer. Browsing does not modify the game files.

Choose **Find by name**, type part of a filename and choose **Find**. The filter ignores letter case and remembers
a separate query for Models and Textures. Escape cancels the text edit; **Clear filter** on the results page shows
all entries again. A search with no matches stays on the results page so you can change or clear it. The text field
currently accepts up to 32 ASCII characters.

The native Linux menu has been exercised. Windows compilation checks do not demonstrate the Windows menu or
its text entry. Catalogue browsing uses your installed resources; it does not download or redistribute them.

## Mods (experimental)

Onslaught CE can read replacement game files, such as textures, from mods on Linux and Windows. For a step-by-step
authoring workflow, see [docs/mod-author-quickstart.md](mod-author-quickstart.md) and the loader specification in
[port/MODS.md](../port/MODS.md).

This is an early test of the feature: a mod can replace files the game already has, supply a level's world file and
add the archive of a multiplayer level the game has none for (both below). **Onslaught CE → Mods** is enabled by default
(toggleable in **Onslaught CE → Experimental Features** or via `mods_menu=0`) and lists installed mods so you can enable,
disable and order them. Changes apply when you next start the game. Windows mods have been exercised under Wine;
physical Windows NTFS acceptance remains open.

- A mod is a folder in the `mods` folder of your user folder: `~/.local/share/onslaught-ce/mods/<id>` on Linux or
  `%APPDATA%\Onslaught CE\mods\<id>` on Windows.
  It holds a `mod.json` and the replacement files at the paths the game
  uses, for example `data/resources/dxtntextures/meshtex%BE_texA.tga(0)A1R5G5B5.aya`.
- You can also edit the list by hand: with the game closed, back up `ce.ini` and add one line naming the mods in order: `mods=first-mod,second-mod`.
  When two mods replace the same file, the later one wins. Remove an id (or the line) to turn a mod off.
- Nothing in the game folder or in a mod's folder is ever changed. A file you put in your user folder yourself still
  wins over a mod.
- Every file is checked when the game starts: `mod.json` must list it with its size and SHA-256, it must be inside the
  mod's folder (no links), and it must replace a file the game has (or be a world file or a level archive, below). A mod
  with any problem is not loaded at all, and the log says why. The log also names each active mod and every file it
  replaces or adds, and notes the first time the game reads each one.
- To check mods without playing, run the game program in the Onslaught CE folder with `--check-mods`: `./bea --check-mods`
  checks the mods `ce.ini` enables, `./bea --check-mods first-mod` the ones you name. It runs the same checks the game runs
  when it starts and prints every problem on its own line (`refused <id>: <reason>`; where the game stops at a mod's
  first problem, this goes on to the end of the mod), then `result: <n> passed, <m> refused`, counting mods. It changes no file, not even
  to create the user folder, contacts nothing and opens no window; it exits with status 0 when nothing was refused and 1
  otherwise. It reads the same folders the game does: set `BEA_GAME_DIR` (and `BEA_USER_DIR`, if you use one) as the
  launcher would. Run `bea` itself rather than the launcher, which writes its log and may check for an update. On
  Windows, `bea.exe --check-mods` runs the same manifest and path checks against `%APPDATA%\Onslaught CE\mods`.
- A mod can also supply a level's world: `data/worlds/world100.wrd` (three digits, the level number) listed like any other
  file. The game then reads that world body instead of the one inside the level's archive. A level's own world and its base
  world are separate files (`world001.wrd` is the base world of level 100), and a mod may supply either or both. Careers
  remember which buildings of a base world are still standing, so edit a base world by adding things at the end, not by
  moving or removing the ones it has. If a world file changes after the game has started (an editor saving it, say), the
  game loads that level's own world instead, and the log says so.
- A mod can also add the archive of a multiplayer level that the game has none for: `data/resources/888_res_PC.aya`
  (three digits, from 850 to 899; the game's own multiplayer levels are 850 to 866). The archive holds a level's terrain,
  its texture and model lists and its world. An archive the game already has is replaced (not added), and goes through
  the same structural archive walk below (at most 8 MiB packed and 32 MiB unpacked), relaxing only the lower bound on
  inline-mesh runtime IDs so shipped retail IDs (0–29999) remain admitted while corrupt or oversized replacements are
  refused cleanly. Nothing in the game
  starts an added level by itself, and an older Onslaught CE refuses the whole mod, so give such a mod a `ce_min` (below)
  of the first version that can load it. Because there is no original to compare with, an added archive is checked more
  closely when the game starts: at most 8 MiB packed and 32 MiB unpacked, the standard first chunks (each once), every
  chunk inside the file, texture entries of exactly the size the game reads and model entries of at least that size (a model
  that names its own file is exactly that size plus 317 bytes for each model chained to it), and exactly one world chunk,
  last, laid out as the game's own are: the archive's own level number, then the base world if it has one, then the world,
  each of at most 4 MiB. One model entry may name no file: it holds the model itself after its fixed bytes, and is
  checked the way the game reads a model, with every count, size and index in it bounded. It must be built like the
  game's own models, though not held to every detail of them: no cutscene sequences, at most 32 textures and 32
  animations, each animation's first and last frame a frame of every part, its frame scaler the last frame less the
  first (or, going forward, one more) and its rate (the share of it played each game tick) from 0 to 1, parts numbered
  in order and linked as the game's are (a part's parent comes before it and is the part that lists it as a child, its
  children come after it, no part is listed as a child twice, and no part is more than 32 levels below the top),
  each part's stored poses as the game's own models hold them (one, or one for each frame, and left out exactly where
  a part takes its position or turn from its parent, which only a part with a parent may do),
  vertices of 36 bytes in at most 12 pieces, skeleton parts of at most 19 bones whose
  vertices of 48 bytes name those bones, and camera parts with a field of view for each frame. Models chained to it are
  accepted, up to 16 in all, when each follows the one before it as the game's own chained models do and has as many
  animations as the first; a second such entry is refused.
  The log says which check refused it.
- A mod's files are read by the game itself. The checks above cover where a file is and what it contains at the byte
  level, not what a texture, archive or world inside it does, so install mods only from people you trust.
- Mods are always off whenever a run is meant to be reproducible or shared, so those stay the same for everyone: replays and recordings (and the developer settings behind them: a deterministic clock, input tapes, probes, pilots and autopilot) and, in an experimental network source build, network play (host, join or handoff). A test that should load a mod must run live on the real clock.

`mod.json` looks like this (`id` is the folder's name; optional `ce_min` and `ce_max`, such as `"0.2"`, limit
the Onslaught CE versions it loads in):

```json
{"schema": 1, "id": "red-aquila", "name": "Red Aquila", "version": "1.0", "author": "you",
 "description": "A red battle engine.",
 "files": [{"path": "data/resources/dxtntextures/meshtex%BE_texA.tga(0)A1R5G5B5.aya",
            "size": 146214, "sha256": "<64 hexadecimal digits>"}]}
```

`port/tools/mods.py` in the source scaffolds starter mods (`new`), writes a new `mod.json` for a mod folder (`manifest`),
and packs and unpacks the game's `.aya` files (`pack`, `unpack`); outputs must be new names outside the selected game
folder. Set `--game` when using a non-default game folder. The tool cannot enable mods or edit `ce.ini`. These output
operations currently need Linux directory handles, reject links and conservatively refuse alternate mounts of the game's
filesystem; an interrupted write may leave an incomplete new file. A texture `.aya` holds a DDS image. A texture may be
larger than the original (twice the size has been tested), but its unpacked file must stay under 5 MiB, the game's
limit for one texture.

## You need your own copy of the game

No game files are included. You need your own copy of *Battle Engine Aquila* for PC, for example from Steam.

- Onslaught CE runs from its own folder and reads the game's data from your installation. Its default user folder
  keeps careers and settings separate from that installation.
- The `onslaught-ce` launcher finds Steam installs automatically. On Linux it looks in Steam library folders and in
  native, `~/.steam` and Flatpak Steam installs. On Windows it uses Steam's library folders and the registry. If it
  can't find an install, it asks you once to pick the game folder. To choose the folder yourself, set `BEA_GAME_DIR`.
- Saves and settings are stored in:
  - Linux: `$XDG_DATA_HOME/onslaught-ce`, or `~/.local/share/onslaught-ce` when unset
  - Windows: `%APPDATA%\Onslaught CE`

`BEA_USER_DIR` overrides that location. Use a separate ordinary directory, not the game folder or a link into it.
The settings writer refuses linked parent paths; the Linux save writer also refuses linked and hard-linked write
targets. These checks do not make arbitrary redirected folders safe on every platform. Original-install careers
remain available in the load menu, with a CE career of the same on-disk name taking precedence. On Linux, if a name
has both an older one-byte spelling and a UTF-8 spelling, the older spelling can be selected even when it is in the
original folder. Keep both files and seek help before overwriting either one.

**How a career is saved (0.1.10 and later).** A career, and `defaultoptions.bea`, is written to a temporary file in the same
folder, flushed to disk and read back; only then is it moved over the old file in one step. A save that fails part-way leaves
the previous file as it was. Saving over a name that already exists asks once: Yes writes your new career into the Onslaught CE
folder (also when the name belongs to a career in the original game's `savegames` folder, which is never written), No changes
nothing. If the game or the computer stops in the middle of a save, a hidden temporary file named `.ce-write-<number>-<number>`
(on Windows with `.tmp` added) can be left in the `savegames` folder. It is not a career and the game does not list it; you may
delete it. From 0.1.11, two of the game's automatic saves say so when they fail: after the Pause Menu's Continue the game's own save error
message ("An error occurred during saving." in English, and in the language you chose) appears for a few seconds at the bottom of
the screen, and after a language change in the front end it appears in the usual message box. The career you had is unchanged. Its other automatic saves of
settings (leaving the Options page, after loading a career, a display reset) stay quiet. Faithful recordings (`--record-faithful`) and faithful replays show neither.

On Linux, a career filename whose in-game name exceeds 31 16-bit units is omitted from the list because it cannot fit
the game's name field. The game emits a name-free diagnostic once, normally captured in a launcher log; it does not
show an on-screen warning. This check does not change the file. If a career is missing, keep its file and ask for help
before changing it.

Close the game and launcher before editing `ce.ini` or changing it through another tool. Concurrent settings changes
can overwrite one another.

**Supported edition.** The launcher accepts an install whose two mission data files match the SHA-256 hashes in
`config/game-data.sha256`, which come from the Steam edition. Other editions can have different files and may be
refused with "not a supported Battle Engine Aquila install" (the launcher says which file and why). If yours is
refused, please [open an issue](https://github.com/dlprentice/onslaught-ce/issues) naming the edition and that message.

## Download and install

Download the latest release from [Releases](https://github.com/dlprentice/onslaught-ce/releases).
If you have Onslaught CE 0.1.0–0.1.7, read [docs/MIGRATION-0.1.7.md](MIGRATION-0.1.7.md) first.

### Verify a download (optional)

Download `ASSETS.txt` from the same release into the folder containing your package. It lists the SHA-256,
byte size and name of each downloadable file except itself and `RC-REPORT.txt`; releases before 0.1.2 omit the size. It is not directly a `sha256sum --check` file.
Both files are written by the maintainers' release process, whose tooling is not in this repository: `ASSETS.txt`
is the checksum list, and `RC-REPORT.txt` is that release's own check report, which you do not need to play.
In Bash on Linux, this command handles either form and checks just the package you name (change `package` to your
download's filename). A successful check prints that filename followed by `OK` and exits zero. A missing entry,
missing file, malformed list or changed download fails the check.

```bash
package=onslaught-ce-linux-i686.tar.gz   # or onslaught-ce-X.Y.Z-linux-i686.tar.gz
set -o pipefail
awk -v package="$package" '
  /^[[:space:]]*$/ || /^Onslaught CE / || /^Source: / { next }
  length($1) == 64 && $1 ~ /^[0-9a-f]+$/ && (NF == 2 || (NF == 3 && $2 ~ /^[0-9]+$/)) {
    if (seen[$NF]++) exit 1
    if ($NF == package) { found++; print $1 "  " $NF }
    next
  }
  { exit 1 }
  END { if (found != 1) exit 1 }
' ASSETS.txt | sha256sum --check --strict -
```

### Linux

1. Extract the tarball and run the `onslaught-ce` launcher.
2. The tarball bundles dxvk-native, SDL3, libxkbcommon and the FFmpeg shared libraries.
3. It needs **glibc 2.29 or newer** (`ldd --version` shows yours) and a **32-bit Vulkan 1.3 driver** that offers what
   its graphics layer (dxvk 3.1) requires: among other extensions `VK_KHR_load_store_op_none`, `VK_KHR_maintenance5`
   and `VK_KHR_maintenance6`. It also requires 256 bytes of push constants when DXVK's descriptor-heap path is not
   enabled; extension presence alone does not establish that path is usable. On older distributions the graphics
   driver, not glibc, is what stops it. Found on test systems: the Mesa drivers of Ubuntu 22.04 (23.2) and Debian 12 (22.3) do not have
   those extensions (Debian 12 has Mesa 25.0 in `bookworm-backports`), and Fedora 40's Intel driver (Mesa 24.1) offers
   only 128 bytes of push constants and is refused, while its software driver (lavapipe, the same Mesa) is accepted.
   AMD (RADV) and NVIDIA drivers have not been tried on those distributions. The preflight check below says when your
   glibc is too old or your 32-bit driver lacks the Vulkan version or those extensions (it cannot see the push-constant
   size).
4. Your system must provide these 32-bit libraries:
   - glibc, libgcc and libstdc++
   - zlib
   - the Vulkan loader and a 32-bit Vulkan driver (above)
   - the X11 or Wayland client libraries; libXrandr (X11) and libdecor (Wayland) are optional: the preflight only notes
     a missing one (SDL works without libXrandr, with fewer display features; without libdecor the windows have no title
     bar on some desktops)
   - `zenity` (any architecture), which shows the launcher's questions (the update offer, the game folder, session
     recording); without it the launcher uses SDL's own dialog, or asks on the terminal if no dialog works
   - `curl` (any architecture), which the launcher runs to check for and download updates; without it no update is
     found and the game still starts
5. A preflight check lists any missing 32-bit system libraries, with their pacman and apt package names. Set
   `BEA_SKIP_PREFLIGHT=1` to start without it.

The 32-bit libraries by distribution family (plus your GPU's 32-bit Vulkan driver):

- **Arch and derivatives** (enable the `multilib` repository in `/etc/pacman.conf` first; tested):

  ```sh
  sudo pacman -S --needed lib32-glibc lib32-gcc-libs lib32-zlib lib32-vulkan-icd-loader lib32-libx11 lib32-libxext lib32-libxrandr lib32-wayland zenity
  sudo pacman -S --needed lib32-vulkan-radeon     # or lib32-vulkan-intel, or lib32-nvidia-utils
  ```

- **Debian and Ubuntu** (Ubuntu 24.04, or Debian 12 with Mesa from backports:
  `sudo apt install -t bookworm-backports mesa-vulkan-drivers:i386`; the Mesa of Ubuntu 22.04 and stock Debian 12 is
  too old):

  ```sh
  sudo dpkg --add-architecture i386 && sudo apt update
  sudo apt install libc6:i386 libstdc++6:i386 libgcc-s1:i386 zlib1g:i386 libvulkan1:i386 libx11-6:i386 libxext6:i386 \
      libxrandr2:i386 libwayland-client0:i386 libwayland-cursor0:i386 zenity mesa-vulkan-drivers:i386   # NVIDIA: the driver's i386 libraries
  ```

- **Fedora** (Fedora 40's Intel driver, Mesa 24.1, is refused for its push-constant size; other Fedora releases and
  drivers have not been tried):

  ```sh
  sudo dnf install glibc.i686 libstdc++.i686 libgcc.i686 zlib-ng-compat.i686 vulkan-loader.i686 libX11.i686 libXext.i686 \
      libXrandr.i686 libwayland-client.i686 libwayland-cursor.i686 zenity mesa-vulkan-drivers.i686     # NVIDIA: the driver's i686 libraries
  ```

- **Steam Deck and SteamOS** (untested): add `onslaught-ce` to Steam as a non-Steam game and set its compatibility tool
  to "Steam Linux Runtime 3.0 (sniper)"; that container supplies the 32-bit libraries and the Deck's driver. The game
  ran in that container on a desktop PC, started directly from the container's own launch script. Starting it as a
  Steam shortcut with that compatibility tool has not been tried, on a Deck or anywhere else.

### Windows

The Windows build has been checked under Wine on Linux and on a Windows 11 virtual machine using Microsoft's
software renderer. It has not yet been tested on a Windows PC with a real graphics card and its driver. Please
report any problems; see Known limitations and the release notes for the routes checked.

1. Extract the zip and run the `onslaught-ce.exe` launcher. The zip also contains `bea.exe` and the SDL3, FFmpeg and
   zlib DLLs.
2. You need Windows 10 or newer. User and game folders whose names have
   characters outside your Windows language's character set work from Windows 10 version 1903 on (the UTF-8 setting
   the programs use is ignored by earlier versions).
3. The executable is unsigned, so SmartScreen may show a warning. Choose **More info**, then **Run anyway**.

## Update, move and uninstall

- **Update:** from 0.1.8 on, the launcher updates itself ([Updates and privacy](../README.md#updates-and-privacy)). From 0.1.0–0.1.7,
  install the latest release by hand once ([docs/MIGRATION-0.1.7.md](MIGRATION-0.1.7.md)); never
  start an old launcher to reach its updater.
- **Move:** the program folder can live anywhere; move it as a whole (with its `versions` folder) while the game is
  closed. The launcher remembers your game folder in
  `ce.ini` (`gamedir`); if the game moves, it logs why the remembered folder no longer works and searches again, or
  set `BEA_GAME_DIR` to the new folder.
- **Uninstall:** first make and verify a recovery copy of the user folder, including any custom `BEA_USER_DIR`.
  It may be inside a program folder if you chose that location. Then delete the program folder. Before deleting an
  old 0.1.0–0.1.6 folder, look at any neighboring `.old-*`, `.download-*` and `.unpack-*` folders yourself: they may
  hold things of yours; never use the old launcher's cleanup.

## Report a problem

1. In 0.1.7 or later, choose **Onslaught CE > Report a Problem** in the Main Menu, or run `onslaught-ce --report`
   (Windows: `onslaught-ce.exe --report`, from a Command Prompt in the program folder or a shortcut with `--report`
   added). Do not start a 0.1.0–0.1.6 launcher to report a problem, by either route; use the
   [Issues](https://github.com/dlprentice/onslaught-ce/issues) page instead and give the version you downloaded.
   Report a Problem opens a new issue on this repository in your browser, already filled in with your version and
   system (which GitHub sees in the page's address), and prints the folder that holds your log. Nothing is posted
   until you submit the issue. You can also open an issue on the Issues page yourself.
2. Say what happened and how to make it happen again.
3. Attach the affected run's log from your user folder (`$XDG_DATA_HOME/onslaught-ce` when `XDG_DATA_HOME` is set
   and nonempty, otherwise `~/.local/share/onslaught-ce` on Linux; `%APPDATA%\Onslaught CE` on Windows). The usual
   file is `onslaught-ce.log`. If you ran multiple copies at once, the affected run may instead be in
   `onslaught-ce.concurrent-1.log` or `onslaught-ce.concurrent-2.log`. Check the start time in the log to find the
   affected run and save it promptly; later starts can replace log files. In ordinary, unrecorded play it includes
   the launcher and game identities, the game executable's SHA-256, graphics and audio configuration, every display
   (size, refresh rate, scaling, which one the game used),
   the keyboards, mice, controllers and audio playback devices by the names your system gives them, the Onslaught CE
   settings in use, level and player-mode changes, window focus changes, music/film requests and results, and counted
   audio submission errors. Events carry elapsed milliseconds and a Present
   number. These details help distinguish a mixed installation, a device failure and the order of playback requests;
   successful requests do not prove what reached your speakers. Screenshots and recordings are still useful.
   `onslaught-ce.old.log`, when present, holds the previous primary log. Each stops at 4 MB, and repeated diagnostic
   events have their own limits.
   Home paths and account-name path components are shortened; look the file over before sharing it. It needs no
   administrator access, records no microphone audio and is never uploaded automatically. You can also share the
   file directly with someone helping you. Faithful recordings (`--record-faithful`) and replays omit the detailed ordinary-play events; CE session recordings (`--record`) keep session diagnostics active.
4. If you captured a bug clip with **F9**, drag its single `.zip` from `<user folder>/clips/` straight into the GitHub
   issue box (it bundles the `.avi` video and scrubbed `.txt` report).
5. If you recorded the session (below), mention that a recording is available. Do not attach the raw `.tape` or `.tape.json`
   to a public issue: they can contain typed text and careers. Say in your issue that a recording
   exists and attach nothing; a maintainer will agree an evidence route with you there.

If you set `BEA_USER_DIR` to a folder, look for the log in that folder instead. Logs can include local paths,
user names and device details; review them before sharing publicly, while keeping the details needed to diagnose the
problem.

## Help make Onslaught CE more faithful

We compare faithful recordings with the original and reproduce CE bugs from CE session recordings, because recordings of real play find differences our own test runs miss.

- Record one CE session with `onslaught-ce --record`, or every session with **Onslaught CE > CE Settings > Session
  Recording** in the Main Menu. That starts the next time you start Onslaught CE (quit the game, then start it again); it puts
  `record_sessions=1` in `ce.ini` in your user folder. For a faithful 4:3 parity recording without the CE layer, run
  `onslaught-ce --record-faithful`. While `record_sessions=1` is on, each start asks whether to record: **Turn
  recording off** there (or starting with `onslaught-ce --no-record`) turns it off again.
- By default, recording targets 30 frames a second for play and uses the replay clock. Its menus take the keyboard
  and mouse, and you can type a career's name. Direct gamepad and flight-stick input is disabled during recording and
  replay because the tape does not record it; use the keyboard and mouse. An older tape made with live controller
  input cannot recover that input and may replay differently. With `--record` (or `record_sessions=1`), Onslaught CE
  features, widescreen, HUD scaling, session logs, and the Onslaught CE menu stay on (mods remain off for
  reproducibility). With `--record-faithful`, the screen is the original 4:3 (no widescreen), the menus are the
  original's (no Onslaught CE menu and no Cheats page, and only cheats typed into a career's name work), and CE
  additions (the larger HUD, the command panel, tutorial cues, and saved Window mode) are off. By default the game tries
  to play sound through the audio monitor when a device is available. The [dodging instructions](#dodging) above remain
  available in this guide.
- Each completed session is saved in the `tapes` folder of your user folder as
  `YYYYMMDD-HHMMSS-PID-SERIAL.tape` and a `.tape.json` beside it. The final tape appears when the recording closes
  successfully. A failed or interrupted capture may leave an `.incomplete` file; it is not a completed recording.
  Keep it for diagnosis rather than replaying it. The launcher reports that the recording failed. Earlier recordings
  are never replaced.
  The tape records key presses and releases, typed text, mouse movement and buttons, their frame numbers, and the
  game's rendering size for menu mouse input. The `.json` includes the CE version and build, platform and OS, date and
  time, clock, frame rate, audio-monitor setting, `ce_features` flag, game arguments, and encoded copies of retail
  start files (options, registry, saved careers) plus, for CE recordings, a filtered safe subset of `ce.ini`
  gameplay/UI settings (local paths, endpoints, and private keys are stripped). Session recording does not capture
  video, game audio or microphone audio (use **F9** for video+audio bug clips). Both files can still contain personal
  information (such as typed text or career names); review them before sharing.
- Start a report with what differed from the original and roughly when. Do not upload a raw `.tape`/`.tape.json` zip
  publicly: encoded user files can include saves and private information. Say in the issue that the recording exists and
  attach nothing; a maintainer will agree an evidence route with you there (see [CONTRIBUTING.md](../CONTRIBUTING.md)).

## How faithful is it?

The port is compared with the original game using recorded replays under a virtual clock. Selected state fields are
checked at specified frames, often every 50 frames on standard levels and every frame on selected recorded sessions.
Some original-game references also synchronize music or voice loading for the comparison.

**Standard test levels (an earlier 0.1.5 candidate).** The available sampled state agreed with the retained original-game references for
levels 100, 200, 400, 521 and 611 through 10,000 frames, and level 860 through 3,250 frames. Missing player
state after death is unavailable evidence, not a match. Beyond frame 3,250, level 860's original-game recordings
disagreed with each other. The earlier level-200 health and level-860 energy differences were corrected in that
candidate; this does not prove all gameplay, pictures or sound are identical. Later development comparisons use
additional references and cover more frames; the release notes describe the checks for each published version.

**Historical 60-level sweep.** This sweep played the first ~3,000 frames (about 1 min 40 s) of 60 levels with one generic input
recording. 30 of those levels have original-game recordings to compare against:

- 20 matched the recorded fields at the sampled frames.
- 2 had small differences at the time: levels 322 and 431.
- 8 have original-game recordings that disagree with each other, so they can't decide a match.

Those 30 levels were replayed again on the 0.1 build itself; the sweep is not a claim about later releases. Replays run
in faithful mode (4:3, no CE menus or cheat switches).

**Earlier interactive check:** the front end, creating, loading and saving careers, options, videos and the tutorial
through its third zone. Complete tutorial parity with the original remains open.

**Recorded session check:** Onslaught CE 0.1.9 for Linux replayed a player-recorded Level 100 tutorial session through
its win and debrief. This covers one recorded route; it does not establish complete parity with the original.

## Known limitations

- Released launchers 0.1.0–0.1.6 contain the [startup cleanup hazard](MIGRATION-0.1.7.md); do not run them.
  Install the latest release by hand once ([docs/MIGRATION-0.1.7.md](MIGRATION-0.1.7.md)).
  Windows 0.1.5 also has an update-helper startup failure. Neither disabling updates nor installing 0.1.6 solves the cleanup risk.
- Windows checks cover Wine and one Windows 11 virtual machine using Microsoft's software renderer, not a PC with
  a real graphics card. The [release notes](https://github.com/dlprentice/onslaught-ce/releases/latest) describe the
  routes tested for each version and its known limitations. Ordinary play does not hang at the idle title screen when films are disabled (fixed in 0.1.4);
  faithful replay retains retail behavior there. A default-fullscreen mouse hit-area mismatch and a recovery problem after minimize/focus changes, both
  reproduced in the Windows 11 virtual machine, are corrected (0.1.5). The player's AMD graphics setup remains untested.
  Please report problems with the log.
- The Windows executable is unsigned, so SmartScreen may warn you (see above).
- On Linux you need glibc 2.29 or newer and a 32-bit Vulkan 1.3 graphics driver with dxvk's required extensions (see
  Linux above). It was run in Ubuntu 24.04 and Debian 12 (with backported Mesa) systems and in the Steam Linux
  Runtime 3.0 container, all with test drivers and no window; nobody has played it on those systems or on a Steam
  Deck, and the Steam shortcut route for the Deck (above) has not been tried. Those runs used a 0.1.3 candidate build,
  not the released packages. An asset-decompression buffer overrun and an audio-file cleanup defect reproduced in a
  Fedora 40 file system with the software driver (lavapipe) are corrected (0.1.5). Bounded level-entry
  and shutdown checks pass there; this is not a full-playthrough or hardware-driver validation.
- One effect depends on leftover memory rather than on the game: a walking unit's foot-landing flags are never given
  a starting value by the original game's code, so whether its first landing makes a stomp explosion depends on what
  that memory held before. This can differ between builds and between machines: level 521's replay shuts down one
  more explosion on 0.1.3 than on 0.1.2, and nothing else the replay compares (positions, health, random numbers,
  scores) differs. A recording that reaches such a landing may play back slightly differently on another version or
  machine.
- Recording and replay were compared using an isolated native PipeWire null sink as well as silent audio;
  the tested tape, mixed audio and saved bytes agree. Ordinary-clock music transitions and clean shutdown were
  also exercised. These checks do not validate a physical audio device, listening quality or every race schedule.
  Music starts that could survive a stop request are corrected (0.1.5). Menu music that played twice, reported on
  Windows after a sound option (quality, hardware sound, device or 3D sound) had been changed, is corrected (0.1.12).
  A Linux build can start silently when its selected audio backend cannot load, even with Sound and Music on.
  Backend initialization alone does not prove audible playback; include the launch log when reporting silence.
- Videos are decoded with FFmpeg's Bink decoders. Compared with the game's own Bink decoder under Wine, 333 of the
  48,627 frames of its 66 videos differ byte for byte, in five videos. The video sound has no listening check, and its
  timing against the picture is not checked.
- Complete tutorial parity with the original has not yet been established.
- Gamepad and flight-stick defaults cover menus, single-player levels and bonus Co-Op ([how](../port/controller-input.md)); only
  virtual devices have been tested so far.
- Widescreen play is not compared with the original (the original has no widescreen); faithful recordings (`--record-faithful`) and faithful replays use 4:3.
- Default public builds do not offer Internet multiplayer; explicit opt-in network/ICE builds include experimental 2 to 4 player co-op and versus play. Additional HUD options remain planned.
  Mods work on Linux and Windows ([Mods (experimental)](#mods-experimental)); Windows mods have been exercised under Wine while physical Windows NTFS acceptance remains open.
- The native prototypes remain incomplete. Commander has squad selection and orders, but the intended native-model
  RTS view, individual-unit and structure workflows are not complete. Taking a friendly unit is not a finished
  first-person infantry mode: camera and weapon presentation still need work. The Museum has a walkable room and
  a film screen, with reported close-up exhibit disappearance and scene-composition defects. The editor can move
  existing objects and play a draft with F5/F6, but a player-start workflow and reported interaction lag remain
  unresolved. These limits do not remove the existing draft, save and preview controls.
- On Windows, 0.1.12 could select the wrong pause-menu item at some display sizes and could leave the system
  cursor visible in fullscreen. 0.1.13 changes both. The pointer fix was checked on Linux (1920x1080 and 1024x768)
  and in a Windows 11 virtual machine, and the fullscreen cursor fix in that virtual machine; neither has been seen on
  a physical Windows PC with its own graphics driver. If you still see either, include your display settings and log
  in your report.
- Reports of layered or stuttering music and map-edge artifacts still need retesting on the affected Windows
  hardware. An AMD-specific cause has not been confirmed.
