<!-- SPDX-License-Identifier: GPL-3.0-only -->
# CE Engine Hook API Reference

This document is the contributor reference for the Community Edition (CE) **compiled C++ engine hook layer** (`port/game/ce_hooks.h`, `port/game/ce_hooks.cpp`, `port/game/ce_hooks_dispatch.h`, `port/game/ce_hooks_check.cpp`).

> **Scope:** `ce_hooks` is a **compile-time C++ extension surface** for contributors building Onslaught CE from source. Runtime mods were retired in Onslaught CE v0.2.0 and moved to the upcoming 64-bit edition.

## 1. Versioning & Compatibility Contract

`port/game/ce_hooks.h` exposes explicit compile-time version macros:

```cpp
#define CE_HOOKS_API_VERSION_MAJOR 3u
#define CE_HOOKS_API_VERSION_MINOR 0u
#define CE_HOOKS_API_VERSION       ((CE_HOOKS_API_VERSION_MAJOR << 8) | CE_HOOKS_API_VERSION_MINOR)
#define CE_HOOKS_POINT_COUNT       25u
```

- **Major version (`CE_HOOKS_API_VERSION_MAJOR`)**: increments on breaking signature, struct layout, enum value, or dispatch-contract changes.
- **Minor version (`CE_HOOKS_API_VERSION_MINOR`)**: increments on backwards-compatible additions (new hook points or appended enum values).
- **Compile-time verification**: `port/game/ce_hooks.cpp` asserts `CE_HOOKS_API_VERSION` and `CE_HOOKS_POINT_COUNT`, keeping the header, dispatch table, and `port/ce-src/` overlay sites in sync.
- **Zero-overhead private builds**: when `CE_VERSION` is not defined, every `ce_hook_*` compiles to an empty/passthrough function (`ce_hook_key_capture` returns `false`, `ce_hook_command_push` returns `false`, `ce_hook_render_camera` returns `camera`, `ce_hook_hud_focus` returns `be`, `ce_hook_spawner_trigger` leaves `trigger->allow == true`).

## 2. Architecture & Invariants

Every engine touchpoint lives in a **numbered overlay block inside `port/ce-src/`** (`#ifndef BEA_SEALED /* ce: NNNN */`), calling a single `ce_hook_<name>(...)` entrypoint. Handler wiring lives in **one compiled static table** in `port/game/ce_hooks.cpp` — no runtime registration, no static initializer ordering bugs, and no link-order surprises.

### 2.1 `SIM` vs `RENDER` Write-Fence

Every hook point and every handler row carries a tag (`CE_HOOK_SIM` or `CE_HOOK_RENDER`):

- **`CE_HOOK_SIM`**: runs on the deterministic simulation or lifecycle cadence (identical across deterministic replays). Handlers may read and write game state.
- **`CE_HOOK_RENDER`**: runs at frame rate or presentation boundaries. Handlers may read game state and draw or answer UI input, and **must never mutate simulation state**.

Enforcement is two-layered:
1. **Compile time**: `CE_HOOK_CHECK` statically rejects any row whose `SIM`/`RENDER` tag disagrees with its point's tag, any duplicate or non-ascending slot number, or any missing `CE_HOOK_END` sentinel.
2. **Test-build runtime guard (`CE_TEST_BUILD`)**: `port/game/ce_hooks_check.cpp` hashes a non-mutating simulation digest (`EVENT_MANAGER.GetTime()`, CRT RNG state/call count, `WORLD.GetThingNB().Size()`, `WORLD.GetUnitNB().Size()`, and every player's Battle Engine position) immediately before and after every `CE_HOOK_RENDER` handler, exiting with status `70` on any drift. Public non-test builds compile the guard away completely.

> **Worker-thread exception (`audio_clock`)**: `audio_clock` may execute on the music streaming worker thread. `static_assert(CeHookWorkerSafe(kAudioClock))` enforces `CE_GATE_VERSION` and `CE_MODE_NONE` only, and skips the simulation-digest guard.

### 2.2 Gates and Mode Scoping

Each table row declares:
- **Slot (`int`)**: strictly ascending within a point (leave gaps like `10, 20, 30` so future handlers can insert cleanly without renumbering).
- **Gate (`CeHookGate`)**:
  - `CE_GATE_VERSION`: active in every `CE_VERSION` build.
  - `CE_GATE_LAYER`: active only while `PortCeLayer()` is true — automatically disabled during faithful replays, faithful recordings (`--record-faithful`), probes, and determinism sweeps (`BEA_PORT_CLOCK`, `BEA_PORT_TAPE`, `BEA_PORT_PROBES`, `BEA_PORT_RECORD` without `BEA_PORT_RECORD_CE=1`), while staying enabled for ordinary CE recordings (`--record`, which sets `BEA_PORT_RECORD_CE=1`). **Use `CE_GATE_LAYER` for all gameplay/feature hooks that must never perturb faithful replay parity.**
  - **`PortCeSimulationAllowed()` (`port/platform/common/ce.cpp`) & `OrdinaryPlay()` (`port/game/ce_dodge_assist.cpp`)**: simulation-altering CE fixes such as `ce: 0410` and `ce: 0451` gate on `PortCeSimulationAllowed()`, which stays `false` under any recording, replay, tape, clock, probe, lockstep, or demo/attract mode (`-playabledemo`, `-autoconfigtest`, `-recorddemo`, `-playbackdemo`, `-stresstest`, `-attractmode`) — even if `BEA_PORT_CE_LAYER=1` is forced for visual overlays. Input-level assists that also run in ordinary CE recordings (`--record`) use `OrdinaryPlay()`, which mirrors those fences while honoring `BEA_PORT_RECORD_CE=1` only outside faithful runs and demos.
- **Mode (`CeMode`, `port/game/ce_modes.h`)**: `CE_MODE_NONE` (always open) or a specific exclusive mode (`CE_MODE_BONUS_LEVEL`).

### 2.3 Dispatch Modes (`port/game/ce_hooks_dispatch.h`)

| Dispatch | Behavior |
|---|---|
| `ORDERED_BROADCAST` | Runs every open row in ascending slot order. |
| `FIRST_MATCH` | Runs open rows in order and stops at the first handler returning `true`. |
| `POSITIONAL_INSERT` | Runs open rows in order; each row supplies a target index resolved via `CeHookPlace(count, position)` (`-1` or past end appends). |
| `FILTER` | Runs open rows in order over shared mutable state (`char *dest` or `CeSpawnerTrigger *`); each handler sees earlier handlers' modifications. |
| `COMMAND_APPLY` | Drains `CeHookCommandQueue` (capacity 64, queued via `ce_hook_command_push`, `kind != 0`), oldest first, broadcasting each command to open rows and clearing the queue. |
| `OVERRIDE_CHAIN` | Runs every open row in **ascending slot order**, passing each returned value into the next handler (`value = fn(value, ...)`). Returning the input argument is a clean passthrough; when multiple handlers override the value, **last-writer-wins** applies unless the later handler explicitly yields on prior overrides. |

## 3. Complete Hook Point Reference (25 Points)

| # | Point | Tag | Dispatch | CE Block | Engine Site(s) | Signature |
|---|---|---|---|---|---|---|
| 1 | `boot` | `SIM` | `ORDERED_BROADCAST` | `0301` | `ltshell.cpp` `WinMain` (after `MEM_MANAGER.Init`, before options read) | `void ce_hook_boot()` |
| 2 | `exit` | `SIM` | `ORDERED_BROADCAST` | `0302` | `ltshell.cpp` `PCLTShell::MainLoop` (`CE_EXIT_SHELL`) & `ExitCode` (`CE_EXIT_ATEXIT`) | `void ce_hook_exit(CeHookExitSite site)` |
| 3 | `level_begin` | `SIM` | `ORDERED_BROADCAST` | `0303` | `game.cpp` `CGame::RestartLoopRunLevel` (after demo wait, before pre-run ticks) | `void ce_hook_level_begin(int level)` |
| 4 | `level_end` | `SIM` | `ORDERED_BROADCAST` | `0304` | `game.cpp` `CGame::ShutdownRestartLoop` (before resources are freed; may run twice on load failure) | `void ce_hook_level_end(int level, int quit)` |
| 5 | `tick_pre` | `SIM` | `ORDERED_BROADCAST` | `0305` | `game.cpp` `CGame::Update` (after early returns; includes paused & pre-run ticks) | `void ce_hook_tick_pre()` |
| 6 | `tick_post` | `SIM` | `COMMAND_APPLY` | `0306` | `game.cpp` `CGame::Update` (end of update; drains `ce_hook_command_push` queue) | `void ce_hook_tick_post()` |
| 7 | `input_actions` | `SIM` | `ORDERED_BROADCAST` | `0307` | `Controller.cpp` `CController::DoMappings` (after bindings, before recording) | `void ce_hook_input_actions(CController *controller, int pad)` |
| 8 | `key_capture` | `RENDER` | `FIRST_MATCH` | `0308` | `ltshell.cpp` `PCLTShell::MsgProc` (`WM_KEYDOWN`, before keytrap/binds) | `bool ce_hook_key_capture(unsigned char key, bool repeat)` |
| 9 | `draw_world` | `RENDER` | `ORDERED_BROADCAST` | `0309` | `DXEngine.cpp` `draw_fairly_late_stuff` (after world matrices saved, before cockpit/screen FX) | `void ce_hook_draw_world(CPlayer *player, int viewpoint)` |
| 10 | `draw_hud` | `RENDER` | `ORDERED_BROADCAST` | `0310` | `Hud.cpp` `CHud::RenderOverlayForViewpoint` (end, over retail HUD) | `void ce_hook_draw_hud(CPlayer *player, int viewpoint)` |
| 11 | `draw_overlay` | `RENDER` | `ORDERED_BROADCAST` | `0311` | `DXEngine.cpp` `CDXEngine::PostRender` (after CE overlays, before `EndScene`) | `void ce_hook_draw_overlay()` |
| 12 | `menu_rows` | `RENDER` | `POSITIONAL_INSERT` | `0312` | `FrontEnd.cpp` `CFrontEnd::Init`, `PauseMenu.cpp` `CPauseMenu::CPauseMenu` (x2) | `void ce_hook_menu_rows(CeMenuEvent event, CeMenuPage *page)` |
| 13 | `save_gate` | `SIM` | `FILTER` | `0313` | `Career.cpp` `CCareer::Save`, `FEPOptions.cpp` `CFEPOptions::WriteDefaultOptionsFile` | `void ce_hook_save_gate(CeHookSaveTarget target, CCareer *career, char *dest, int size)` |
| 14 | `audio_clock` | `RENDER` | `ORDERED_BROADCAST` | `0314` | `PCMusicStream.cpp` `MusicStreamHandle` & `GetMusicStreamFinished` | `void ce_hook_audio_clock(CeHookAudioEvent event, unsigned bytes)` |
| 15 | `render_camera` | `SIM` | `OVERRIDE_CHAIN` | `0315` | `engine.cpp` `CEngine::SetViewpoint` (before viewport copy) | `CCamera *ce_hook_render_camera(int viewpoint, CCamera *camera, CPlayer *player)` |
| 16 | `hud_focus` | `RENDER` | `OVERRIDE_CHAIN` | `0360` | `Hud.cpp` `CHud::RenderOverlayForViewpoint` (after `player->GetBattleEngine()`, before `mBattleEngine = be`) | `CBattleEngine *ce_hook_hud_focus(CPlayer *player, CBattleEngine *be)` |
| 17 | `unit_spawn` | `SIM` | `ORDERED_BROADCAST` | `0361` | `Unit.cpp` `CUnit::Init` (end, after `WORLD.mSet20`/`mSet30` insertion & `UNIT_EVENT_4003`) | `void ce_hook_unit_spawn(CUnit *unit, CInitThing *init)` |
| 18 | `unit_destroyed` | `SIM` | `ORDERED_BROADCAST` | `0362` | `Unit.cpp` `CUnit::StartDieProcess` & `BattleEngine.cpp` `CBattleEngine::StartDieProcess` (before `return TRUE`) | `void ce_hook_unit_destroyed(CUnit *unit)` |
| 19 | `spawner_trigger` | `SIM` | `FILTER` | `0363` | `SpawnerThng.cpp` `CSpawnerThing::Unknown4e3370` & `CSpawner::DoSpawn` (before spawn) | `void ce_hook_spawner_trigger(CeSpawnerTrigger *trigger)` |
| 20 | `weapon_fire` | `SIM` | `ORDERED_BROADCAST` | `0364` | `weapon.cpp` `CWeapon::SpawnRound` (immediately after `round->Init(&init)`) | `void ce_hook_weapon_fire(CWeapon *weapon, CUnit *owner, CRound *round)` |
| 21 | `render_pass` | `RENDER` | `ORDERED_BROADCAST` | `0365` | `DXEngine.cpp` `CDXEngine::Render` (`CE_RENDER_PASS_PRE_WORLD` after `SetViewport`; `CE_RENDER_PASS_POST_WORLD` after `draw_fairly_late_stuff`) | `void ce_hook_render_pass(const CeRenderPass *pass)` |
| 22 | `world_source` | `SIM` | `FIRST_MATCH` | `0393` | `ResourceAccumulator.cpp` `CResourceAccumulator::ReadResources` & `world.cpp` `CWorld::Load` | `bool ce_hook_world_source(CeWorldSourceReq *req)` |
| 23 | `projectile_intercept` | `SIM` | `FILTER` | `0394` | `Round.cpp` `CRound::Move` (x2), `CRound::HandleEvent` (x2), `CRound::DeclareOnGround` | `void ce_hook_projectile_intercept(CeProjectileIntercept *ev)` |
| 24 | `unit_damage` | `SIM` | `ORDERED_BROADCAST` | `0395` | `Unit.cpp` `CUnit::Damage` (before `mSegments`) & `BattleEngine.cpp` `CBattleEngine::Damage` (pre-shield `rawAmount`) | `void ce_hook_unit_damage(const CeUnitDamage *ev)` |
| 25 | `player_act` | `SIM` | `ORDERED_BROADCAST` | `0396` | `game.cpp` `CGame::Update` (unpaused `GAME_STATE_PLAYING`, after human controller flush, before `EVENT_MANAGER.Flush`) | `void ce_hook_player_act(uint32_t sim_tick)` |

### 3.1 Registered Built-in Handlers (25 Hook Points)

The compiled dispatch table in `port/game/ce_hooks.cpp` wires the following built-in CE handlers (9 rows across 4 active hook points; 21 points are currently open for extension):

| Point | Slot | Handler Name | Tag | Gate | Mode | Owner Module |
|---|---|---|---|---|---|---|
| `boot` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `exit` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `level_begin` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `level_end` | `10` | `palette_close` | `SIM` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_palette.cpp` |
| `level_end` | `20` | `console_level_end` | `SIM` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_palette.cpp` |
| `level_end` | `30` | `photo_level_end` | `SIM` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_photo.cpp` |
| `level_end` | `90` | `muspell_cockpit_level_end` | `SIM` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_muspell_cockpit.cpp` |
| `tick_pre` | `10` | `gamepad_cycle` | `SIM` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_gamepad.cpp` |
| `tick_post` | — | *(open — drains `ce_hook_command_push` queue)* | `SIM` | — | — | — |
| `input_actions` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `key_capture` | `10` | `photo_key` | `RENDER` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_photo.cpp` |
| `key_capture` | `20` | `palette_suppress_down` | `RENDER` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_palette.cpp` |
| `key_capture` | `30` | `palette_open` | `RENDER` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_palette.cpp` |
| `draw_world` | — | *(open — no built-in rows)* | `RENDER` | — | — | — |
| `draw_hud` | — | *(open — no built-in rows)* | `RENDER` | — | — | — |
| `draw_overlay` | — | *(open — no built-in rows)* | `RENDER` | — | — | — |
| `menu_rows` | — | *(open — no built-in rows)* | `RENDER` | — | — | — |
| `save_gate` | `10` | `career_snapshot_save` | `SIM` | `CE_GATE_VERSION` | `CE_MODE_NONE` | `port/game/ce_modes.cpp` / `port/game/ce_hooks.cpp` |
| `audio_clock` | — | *(open — worker-thread-safe rows only)* | `RENDER` | — | — | — |
| `render_camera` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `hud_focus` | — | *(open — no built-in rows)* | `RENDER` | — | — | — |
| `unit_spawn` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `unit_destroyed` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `spawner_trigger` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `weapon_fire` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `render_pass` | — | *(open — no built-in rows)* | `RENDER` | — | — | — |
| `world_source` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `projectile_intercept` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `unit_damage` | — | *(open — no built-in rows)* | `SIM` | — | — | — |
| `player_act` | — | *(open — no built-in rows)* | `SIM` | — | — | — |

> **Why certain direct CE call sites intentionally remain outside the 25-point table:** A few core CE seams sit at specialized simulation, resource-loading, or render-stage boundaries that do not map cleanly onto the 25 generic hook points (for example, `PortCeBonusBuildingDefenceLevel` in `Map.cpp` runs during terrain/water deserialization before level ticks begin, `PortCeDodgeAssistFilter` / `PortCeDodgeAssistEnd` run inside `CController` action mapping behind `OrdinaryPlay()`, and `PortCeMuspellCockpitBegin` / `PortCeMuspellCockpitEnd` bracket `CDXCockpit::Render()` to scope the P2 Muspell texture swap and LIFO restore). Keeping those call sites direct preserves exact write-fence, draw-order, and faithful-replay invariants.

### 3.2 New Data Payloads (v2.0)

#### `CeSpawnerTrigger` (`spawner_trigger`)
```cpp
enum CeSpawnerKind { CE_SPAWNER_MONITOR = 0, CE_SPAWNER_ACTOR = 1 };
struct CeSpawnerTrigger
{
    CeSpawnerKind  kind;
    CSpawner      *spawner;     // non-NULL for CE_SPAWNER_MONITOR (factory/unit spawner)
    CSpawnerThing *actor;       // non-NULL for CE_SPAWNER_ACTOR (map-placed spawner)
    CUnit         *owner;       // factory/carrier unit for CE_SPAWNER_MONITOR, else NULL
    const char    *unit_name;   // unit class name about to spawn
    int            squad_size;  // squad wave size
    int            allegiance;  // EAllegiance value
    bool           allow;       // initialized true; clear to veto cleanly
};
```
- When a handler sets `trigger->allow = false`:
  - `CSpawner::DoSpawn` returns `FALSE` without creating a squad or consuming wave count; the monitor retries on its normal schedule.
  - `CSpawnerThing::Unknown4e3370` skips `SpawnThingByName` while still rescheduling event `3000` (`+0.1s`), so lifting a veto later cleanly resumes spawning.

#### `CeRenderPass` (`render_pass`)
```cpp
enum CeRenderPassStage { CE_RENDER_PASS_PRE_WORLD = 0, CE_RENDER_PASS_POST_WORLD = 1 };
struct CeRenderPass
{
    CeRenderPassStage stage;
    int               viewpoint;
    CPlayer          *player;
    CCamera          *camera;
    bool              mirror_pass;
};
```
- Fires twice per `CDXEngine::Render(viewpoint)` call (including mirror reflection passes, distinguishable via `pass->mirror_pass`).
- `CE_RENDER_PASS_PRE_WORLD` runs immediately after `PLATFORM.SetViewport(&mViewport[mCurrentViewpoint])`, before lights, sky, landscape, and things.
- `CE_RENDER_PASS_POST_WORLD` runs immediately after `draw_fairly_late_stuff` (and therefore after `SCREENFX.Render()`, which alters D3D9 matrices/states), before `PLATFORM.EndScene()`. Handlers drawing 3D world geometry in `POST_WORLD` must restore world/view/projection matrices from `ENGINE.mWorldMatrices[pass->viewpoint]`, `ENGINE.mViewMatrices[pass->viewpoint]`, and `ENGINE.mProjectionMatrices[pass->viewpoint]` (or use `draw_world` instead, which runs right after those matrices are backed up and before cockpit/screen FX).

#### `hud_focus` Details
- Wired immediately after `CBattleEngine *be = player->GetBattleEngine();` inside `CHud::RenderOverlayForViewpoint`.
- Returning `be` unchanged preserves exact retail HUD rendering. Returning a different non-dying `CBattleEngine *` redirects the entire HUD pass (`mBattleEngine`, weapons, gauges, radar, target markers) to display that Battle Engine's state without modifying `CPlayer::mBattleEngine`.
- Returning `NULL` cleanly suppresses the HUD pass for that viewpoint (`if ((!be) || be->IsDying()) return;`).
- **Preconditions & split-screen caveat:**
  - Any non-`NULL` `CBattleEngine *` returned by a handler **must** have a non-`NULL` `be->GetPlayer()`, because retail HUD helpers dereference `mBattleEngine->GetPlayer()`. As a defensive backstop, `ce_hook_hud_focus` checks `focused->GetPlayer()` in game builds and falls back cleanly to the incoming `be` (or `NULL` if `be` itself has no player) whenever a handler returns a headless engine.
  - In split-screen (`GAME.GetNPlayers() > 1`), retail `CHud` and `CCompass` anchor widgets and buffers off `mBattleEngine->GetPlayer()->GetNumber() == 1`. Redirecting a split-screen viewpoint to a Battle Engine whose player number differs from `player->GetNumber()` shifts compass/gauge coordinates into the opposite split half; split-screen handlers should only redirect to Battle Engines with a matching `GetPlayer()->GetNumber()`.
  - Because `hud_focus` is tagged `CE_HOOK_RENDER`, handlers must remain strictly read-only — in particular, never iterate `WORLD.GetUnitNB()` via `.First()/.Next()` (which mutates its shared intrusive cursor `mIterator`); always use stack-local `ListIterator<CUnit>`.

## 4. `save_gate` Composition & Mode-Exclusivity Contract

`save_gate` uses `CE_DISPATCH_FILTER`, running open handlers in table order over the same serialized buffer `dest`:

- **Incremental mutations** (modifying individual fields in `dest`) compose freely across multiple active handlers.
- **Whole-copy snapshot replacements** (`memcpy(dest, &snapshot, sizeof(CCareer))`) overwrite prior handlers' changes; only one whole-copy owner may be active during a save.
- **Single whole-copy owner (`kSaveGate` slot `10`, `career_snapshot_save`)**: `port/game/ce_modes.cpp` holds the single `CeCareerSnapshotOwner` slot (`CeCareerSnapshotAcquire` / `Read` / `Release`). Every career-fenced world-owner mode (`CE_MODE_BONUS_LEVEL`) acquires its snapshot only while active, and releases it automatically in `CeModeEnd`. Slot `10` validates `target == CE_SAVE_CAREER`, non-NULL `career`/`dest`, and `size >= (int)sizeof(CCareer)`, then dispatches exclusively to the single active owner.
- Higher `kSaveGate` slots (`>= 20`) are strictly for incremental field filters; never register a second whole-copy replacement handler.

## 5. Practical Examples

### 5.1 Gating Factory Waves (`spawner_trigger`)
```cpp
static void CapEnemySquads(CeSpawnerTrigger *trigger)
{
    if (!trigger->allow)
        return; // already vetoed by an earlier handler
    if (trigger->allegiance == kMuspellAllegiance && WORLD.GetUnitNB().Size() >= 250)
        trigger->allow = false;
}
```
Table row (in `kSpawnerTrigger`, `port/game/ce_hooks.cpp`):
```cpp
{10, "cap_enemy_squads", CE_HOOK_SIM, CE_GATE_LAYER, CE_MODE_NONE, CapEnemySquads},
```

### 5.2 Tracking Spawns, Weapon Fire & Losses (`unit_spawn`, `weapon_fire`, `unit_destroyed`)
```cpp
static void OnUnitSpawn(CUnit *unit, CInitThing *)
{
    if (unit && unit->IsA(THING_TYPE_BATTLE_ENGINE))
        TrackBattleEngine(static_cast<CBattleEngine *>(unit));
}
static void OnWeaponFire(CWeapon *, CUnit *owner, CRound *)
{
    if (owner && owner->IsA(THING_TYPE_BATTLE_ENGINE))
        IncrementShotsFired(owner);
}
static void OnUnitDestroyed(CUnit *unit)
{
    UnregisterTrackedUnit(unit);
}
```

### 5.3 Redirecting HUD Telemetry (`hud_focus`) & Drawing Scene Overlays (`render_pass`)
```cpp
static CBattleEngine *FocusSpectatedBe(CBattleEngine *be, CPlayer *player)
{
    CBattleEngine *spectated = GetSpectatedBattleEngine(player);
    return (spectated && !spectated->IsDying()) ? spectated : be;
}
static void DrawTacticalPass(const CeRenderPass *pass)
{
    if (pass->mirror_pass || pass->stage != CE_RENDER_PASS_POST_WORLD)
        return;
    DrawWorldGridOverlay(pass->viewpoint, pass->camera);
}
```

## 6. Contributor Checklist: Adding a Hook Point or Handler

1. **Adding a handler to an existing point**:
   - Declare the handler in `port/game/ce_hooks.cpp` (register optional cross-module weak symbols in `port/game/ce_optional.inc` rather than ad-hoc weak declarations, and never include `ce_optional.inc` in the defining `.cpp` file so Windows COFF symbols stay strong).
   - Add a row in the point's `k<Point>[]` array with an ascending slot, matching `CE_HOOK_SIM`/`CE_HOOK_RENDER` tag, and `CE_GATE_LAYER` unless the feature must run in faithful replays. Gate any simulation-altering behavior on `PortCeSimulationAllowed()`.
2. **Adding a new hook point**:
   - Bump `CE_HOOKS_API_VERSION_MINOR` (or `MAJOR` if breaking) and `CE_HOOKS_POINT_COUNT` in `port/game/ce_hooks.h`.
   - Add the declaration to `port/game/ce_hooks.h`, both CE and private definitions + table + `CE_HOOK_CHECK` to `port/game/ce_hooks.cpp`, and the inert host stub to `port/game/ce_hooks_host_stubs.h`.
   - Edit the target file's materialized overlay in `port/ce-src/<File>.cpp` (copying from `src/<File>.cpp` if not yet present), wrapping the hook call in `#ifndef BEA_SEALED /* ce: 08XX */ ... #endif` (use block IDs in the `0800–0899` public PR range; never add SPDX headers inside `port/ce-src/`).
   - Verify a clean build and zero static-analysis diagnostics before opening a PR:
     ```bash
     python3 port/build.py --public
     python3 port/tools/ce_static_lint.py
     ```
