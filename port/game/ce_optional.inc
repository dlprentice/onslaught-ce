// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_optional.inc: Single tracked X-macro registry of optional cross-module CE entry points.
//
// SAFETY (Windows MinGW/COFF weak-link rule):
//   NEVER include this file from a defining .cpp file to emit __attribute__((weak)) declarations!
//   On Windows COFF, a weak declaration visible in the defining translation unit turns the definition
//   weak and lets the linker silently resolve the feature to address 0. Include this ONLY from:
//     - asker-only dispatch files (e.g. port/game/ce_hooks.cpp, which defines none of these symbols),
//     - standalone host test stub archives (port/tools/tests/ce_weak_stubs.cpp),
//     - offline registry audits (port/tools/tests/ce_optional_dump.cpp -> windows_weak_link_tests.py).
//
// Macros (each defaults to empty if not defined before #include):
//   CE_OPTIONAL_HOOK(sym, ret, params, default_body, owner, win_req, reason)
//     Optional extern "C" hook handler weakly referenced by port/game/ce_hooks.cpp.
//   CE_OPTIONAL_SYMBOL(sym, ret, params, default_body, owner, win_req, reason)
//     Optional extern "C" cross-module query/hook weakly referenced outside ce_hooks.cpp.

#ifndef CE_OPTIONAL_HOOK
#define CE_OPTIONAL_HOOK(sym, ret, params, default_body, owner, win_req, reason)
#endif

#ifndef CE_OPTIONAL_SYMBOL
#define CE_OPTIONAL_SYMBOL(sym, ret, params, default_body, owner, win_req, reason)
#endif

// ---- Optional CE hook handlers (asked by port/game/ce_hooks.cpp) ----
CE_OPTIONAL_HOOK(PortCePlayUnitDrawWorld, void, (int viewpoint), {}, "port/game/ce_playunit_render.cpp", 1, "play-unit world render hook")
CE_OPTIONAL_HOOK(PortCeMultiBeLevelBegin, void, (int level), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE level-begin hook")
CE_OPTIONAL_HOOK(PortCeMultiBeLevelEnd, void, (int level, int quit), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE level-end hook")
CE_OPTIONAL_HOOK(PortCeMultiBeTickPre, void, (), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE pre-tick hook")
CE_OPTIONAL_HOOK(PortCeMultiBeRenderCamera, CCamera *, (CCamera *camera, int viewpoint, CPlayer *player), { return camera; }, "port/game/ce_multibe.cpp", 0, "Multi-BE camera hook")
CE_OPTIONAL_HOOK(PortCeMultiBeHudFocus, CBattleEngine *, (CBattleEngine *be, CPlayer *player), { return be; }, "port/game/ce_multibe.cpp", 0, "Multi-BE HUD focus hook")
CE_OPTIONAL_HOOK(PortCeMultiBeDrawHud, void, (CPlayer *player, int viewpoint), {}, "port/game/ce_multibe.cpp", 1, "Multi-BE HUD overlay hook")
CE_OPTIONAL_HOOK(PortCeMultiBeMenuRows, void, (CeMenuEvent event, CeMenuPage *page), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE menu rows hook")
CE_OPTIONAL_HOOK(PortCeMultiBeUnitSpawn, void, (CUnit *unit, CInitThing *init), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE unit-spawn hook")
CE_OPTIONAL_HOOK(PortCeMultiBeUnitDestroyed, void, (CUnit *unit), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE unit-destroyed hook")
CE_OPTIONAL_HOOK(PortCeMultiBeWeaponFire, void, (CWeapon *weapon, CUnit *owner, CRound *round), {}, "port/game/ce_multibe.cpp", 0, "Multi-BE weapon-fire hook")
CE_OPTIONAL_HOOK(PortCeEntityHandlesUnitSpawn, void, (CUnit *unit, CInitThing *init), {}, "port/game/ce_entity_handles.cpp", 0, "entity-handles unit-spawn hook")
CE_OPTIONAL_HOOK(PortCeEntityHandlesUnitDestroyed, void, (CUnit *unit), {}, "port/game/ce_entity_handles.cpp", 0, "entity-handles unit-destroyed hook")
CE_OPTIONAL_HOOK(PortCeEntityHandlesLevelEnd, void, (int level, int quit), {}, "port/game/ce_entity_handles.cpp", 0, "entity-handles level-end hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashLevelBegin, void, (int level), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash level-begin hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashLevelEnd, void, (int level, int quit), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash level-end hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashTickPre, void, (), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash pre-tick hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashDrawHud, void, (CPlayer *player, int viewpoint), {}, "port/game/ce_carrier_clash.cpp", 1, "Carrier Clash HUD overlay hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashDrawOverlay, void, (void), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash overlay hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashUnitSpawn, void, (CUnit *unit, CInitThing *init), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash unit-spawn hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashUnitDestroyed, void, (CUnit *unit), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash unit-destroyed hook")
CE_OPTIONAL_HOOK(PortCeCarrierClashFilterSave, void, (CCareer *career, void *dest), {}, "port/game/ce_carrier_clash.cpp", 0, "Carrier Clash save-gate filter hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxLevelBegin, void, (int level), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox level-begin hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxLevelEnd, void, (int level, int quit), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox level-end hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxTickPre, void, (), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox pre-tick hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxDrawWorld, void, (CPlayer *player, int viewpoint), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox world render hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxDrawHud, void, (CPlayer *player, int viewpoint), {}, "port/game/ce_sandbox_director.cpp", 1, "Living Sandbox HUD overlay hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxKey, bool, (unsigned char key, bool repeat), { return false; }, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox key-capture hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxUnitSpawn, void, (CUnit *unit, CInitThing *init), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox unit-spawn hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxUnitDestroyed, void, (CUnit *unit), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox unit-destroyed hook")
CE_OPTIONAL_HOOK(PortCeLivingSandboxFilterSave, void, (CCareer *career, void *dest), {}, "port/game/ce_sandbox_director.cpp", 0, "Living Sandbox save-gate filter hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelLevelBegin, void, (int level), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel level-begin hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelLevelEnd, void, (int level, int quit), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel level-end hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelTickPre, void, (), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel pre-tick hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelDrawHud, void, (CPlayer *player, int viewpoint), {}, "port/game/ce_flagship_duel.cpp", 1, "Flagship Duel HUD overlay hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelDrawOverlay, void, (void), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel overlay hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelUnitSpawn, void, (CUnit *unit, CInitThing *init), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel unit-spawn hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelUnitDestroyed, void, (CUnit *unit), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel unit-destroyed hook")
CE_OPTIONAL_HOOK(PortCeFlagshipDuelFilterSave, void, (CCareer *career, void *dest), {}, "port/game/ce_flagship_duel.cpp", 0, "Flagship Duel save-gate filter hook")
CE_OPTIONAL_HOOK(PortCeMuspellCockpitLevelEnd, void, (void), {}, "port/game/ce_muspell_cockpit.cpp", 0, "Muspell cockpit level-end hook")
CE_OPTIONAL_HOOK(PortCeWorldProviderHandleSource, bool, (CeWorldSourceReq *req), { return false; }, "port/game/ce_world_provider.cpp", 0, "world-source provider hook")
CE_OPTIONAL_HOOK(PortCeSanctuaryProjectileIntercept, void, (CeProjectileIntercept *ev), {}, "port/game/ce_sanctuary_citadel.cpp", 0, "Sanctuary projectile-intercept hook")
CE_OPTIONAL_HOOK(PortCePlayerHooksAct, void, (uint32_t sim_tick), {}, "port/game/ce_player_hooks.cpp", 0, "player-hooks act hook")
CE_OPTIONAL_HOOK(PortCePlayerHooksLevelReset, void, (void), {}, "port/game/ce_player_hooks.cpp", 0, "player-hooks level-reset hook")
CE_OPTIONAL_HOOK(PortCeAiStrategistShutdown, void, (void), {}, "port/game/ai/ce_ai_strategist_l3.cpp", 0, "AI strategist shutdown hook")

// ---- Optional cross-module symbols (weakly queried outside ce_hooks.cpp) ----
CE_OPTIONAL_SYMBOL(PortCeEditorActive, bool, (void), { return false; }, "port/game/ce_editor.cpp", 1, "the save fence asks it: no career write during a map editor session")
CE_OPTIONAL_SYMBOL(PortCeMuseumVisitActive, bool, (void), { return false; }, "port/game/ce_museum_visit.cpp", 1, "the save fence asks it: no career write during a museum visit")
CE_OPTIONAL_SYMBOL(PortCeMuseumActive, bool, (void), { return false; }, "port/game/ce_museum.cpp", 1, "museum runtime presence gate")
CE_OPTIONAL_SYMBOL(PortCeMuseumMusicDuck, long, (void), { return 0; }, "port/game/ce_museum_cinema.inc", 1, "patch 0258 asks it: the museum cinema ducks hall music while a film plays")
CE_OPTIONAL_SYMBOL(PortBinkHasSound, int, (HBINK bink), { return 0; }, "port/bink/bink.cpp", 1, "the museum cinema asks it: duck music to silence under a film with audio, bed without")
CE_OPTIONAL_SYMBOL(PortBinkPause, int, (HBINK bink, int pause), { return 0; }, "port/bink/bink.cpp", 1, "the museum cinema calls it: hold film sound and clock while the game is paused")
CE_OPTIONAL_SYMBOL(PortCeCmdWorldViewToken, uint64_t, (void), { return 0u; }, "port/game/ce_cmdmap.cpp", 1, "the world view asks it for the commander's picture")
CE_OPTIONAL_SYMBOL(PortCeEditorWorldViewToken, uint64_t, (void), { return 0u; }, "port/game/ce_editor.cpp", 1, "the world view asks it for the editor's picture; the editor calls it directly")
CE_OPTIONAL_SYMBOL(PortFeelOn, int, (void), { return 0; }, "port/platform/common/feel.cpp", 1, "the platform layer asks it before every frame-feel call")
CE_OPTIONAL_SYMBOL(PortCeSoundBeforeReinit, void, (void), {}, "port/game/ce_museum_audio_kiosk.cpp", 1, "audio reinit hook quiesces CE audio/video streams before DeviceShutdown")
CE_OPTIONAL_SYMBOL(PortCePlayUnitAimPoint, bool, (const CUnit *u, FVector *out), { return false; }, "port/game/ce_playunit.cpp", 1, "play-unit turret pitch hook for WarspiteDome and attached child turrets")
CE_OPTIONAL_SYMBOL(PortCePlayUnitOwnsInfantry, bool, (const CUnit *u), { return false; }, "port/game/ce_playunit.cpp", 1, "play-unit infantry strafe ownership hook in Infantry.cpp")
CE_OPTIONAL_SYMBOL(PortCeEditorSkipHeavyPasses, bool, (void), { return false; }, "port/game/ce_editor.cpp", 1, "map editor paused heavy-pass suppression hook in DXShadows/DXWater")
