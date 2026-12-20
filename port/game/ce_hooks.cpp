// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_hooks.cpp: the CE hook points (ce_hooks.h) and their one handler table. Every build compiles this file;
// without CE_VERSION each point is an empty function. With CE_VERSION each point runs the rows of its table by its
// dispatch (ce_hooks_dispatch.h): a row's slot orders it, a row runs only while its gate is open and its mode active, and
// the table is checked while compiling (CE_HOOK_CHECK) and by port/tools/ce_hooks_tests.py.
#if defined(CE_VERSION) && defined(PORT_H)
#include "common.h"
#include "Career.h"
#include "BattleEngine.h"
#endif
#include "ce_hooks.h"
#include "ce_hooks_dispatch.h"
#include <cstring>

#ifdef CE_VERSION

static_assert(CE_HOOKS_API_VERSION == 0x0300u, "ce_hooks.cpp matches CE_HOOKS_API_VERSION 3.0");
static_assert(CE_HOOKS_POINT_COUNT == 25u, "ce_hooks.cpp table count matches CE_HOOKS_POINT_COUNT");

typedef void (*CeHookVoidFn)();
typedef void (*CeHookExitFn)(CeHookExitSite site);
typedef void (*CeHookLevelBeginFn)(int level);
typedef void (*CeHookLevelEndFn)(int level, int quit);
typedef void (*CeHookCommandFn)(const CeHookCommand *command);
typedef void (*CeHookInputFn)(CController *controller, int pad);
typedef bool (*CeHookKeyFn)(unsigned char key, bool repeat);
typedef void (*CeHookViewFn)(CPlayer *player, int viewpoint);
typedef void (*CeHookMenuFn)(CeMenuEvent event, CeMenuPage *page);
typedef void (*CeHookSaveFn)(CeHookSaveTarget target, CCareer *career, char *dest, int size);
typedef void (*CeHookAudioFn)(CeHookAudioEvent event, unsigned bytes);
typedef CCamera *(*CeHookCameraFn)(CCamera *camera, int viewpoint, CPlayer *player);
typedef CBattleEngine *(*CeHookFocusFn)(CBattleEngine *be, CPlayer *player);
typedef void (*CeHookUnitSpawnFn)(CUnit *unit, CInitThing *init);
typedef void (*CeHookUnitDestroyedFn)(CUnit *unit);
typedef void (*CeHookSpawnerTriggerFn)(CeSpawnerTrigger *trigger);
typedef void (*CeHookWeaponFireFn)(CWeapon *weapon, CUnit *owner, CRound *round);
typedef void (*CeHookRenderPassFn)(const CeRenderPass *pass);
typedef bool (*CeHookWorldSourceFn)(CeWorldSourceReq *req);
typedef void (*CeHookProjectileInterceptFn)(CeProjectileIntercept *ev);
typedef void (*CeHookUnitDamageFn)(const CeUnitDamage *ev);
typedef void (*CeHookPlayerActFn)(uint32_t sim_tick);

// Handlers owned by port/game/ce_*.cpp and dispatched from the table below.
void			PortCeGamepadBeginCycle();									// ce_gamepad.cpp (tick_pre)
void			PortCePaletteClose();										// ce_palette.cpp (level_end)
void			PortCeConsoleLevelEnd();									// ce_palette.cpp (level_end)
void			PortCePhotoLevelEnd();										// ce_photo.cpp (level_end)
bool			PortCePhotoKey(unsigned key, bool repeat);					// ce_photo.cpp (key_capture)
bool			PortCePaletteSuppressDown(unsigned key);					// ce_palette.cpp (key_capture)
bool			PortCePaletteOpen(unsigned key, bool repeat);				// ce_palette.cpp (key_capture)
void			PortCeBonusFilterSave(CCareer *career, void *dest);			// ce_bonus.cpp (save_gate)

// Optional / loosely coupled handlers: weak references expanded strictly in this asker-only TU from
// port/game/ce_optional.inc (never included by defining .cpp files, so Windows COFF definitions stay strong).
// Full game builds always link strong definitions (checked by port/tools/windows_weak_link_tests.py).
#define CE_OPTIONAL_HOOK(sym, ret, params, default_body, owner, win_req, reason) \
	extern "C" ret sym params __attribute__((weak));
#include "ce_optional.inc"
#undef CE_OPTIONAL_HOOK
#undef CE_OPTIONAL_SYMBOL

static void CeHookGamepadBeginCycle() { PortCeGamepadBeginCycle(); }
static void CeHookPaletteLevelEnd(int, int) { PortCePaletteClose(); }
static void CeHookConsoleLevelEnd(int, int) { PortCeConsoleLevelEnd(); }
static void CeHookPhotoLevelEnd(int, int) { PortCePhotoLevelEnd(); }
static bool CeHookPhotoKey(unsigned char key, bool repeat) { return PortCePhotoKey(key, repeat); }
static bool CeHookPaletteSuppressDown(unsigned char key, bool) { return PortCePaletteSuppressDown(key); }
static bool CeHookPaletteOpen(unsigned char key, bool repeat) { return PortCePaletteOpen(key, repeat); }
template <class T, decltype(sizeof(T)) = sizeof(T)>
static constexpr int CeHookCompleteSize(int) { return (int)sizeof(T); }
template <class T>
static constexpr int CeHookCompleteSize(...) { return 0; }
static constexpr int CeHookMinCareerSize() { return CeHookCompleteSize<CCareer>(0); }

template <class T>
static constexpr auto CeHookHasGetPlayer(int) -> decltype(static_cast<T *>(nullptr)->GetPlayer(), true) { return true; }
template <class T>
static constexpr bool CeHookHasGetPlayer(...) { return false; }

template <class T>
static auto CeHookHasPlayerImpl(T *be, int) -> decltype(be->GetPlayer(), bool())
{
	return be->GetPlayer() != nullptr;
}
template <class T>
static bool CeHookHasPlayerImpl(T *, ...)
{
	return true;
}
static bool CeHookBattleEngineHasPlayer(CBattleEngine *be)
{
	return be && CeHookHasPlayerImpl<CBattleEngine>(be, 0);
}

#ifdef PORT_H
static_assert(CeHookMinCareerSize() == (int)sizeof(CCareer), "save_gate bounds guard must see sizeof(CCareer) in game builds");
static_assert(CeHookHasGetPlayer<CBattleEngine>(0), "hud_focus guard must see CBattleEngine::GetPlayer() in game builds");
#endif

static bool CeHookSaveCareerValid(CeHookSaveTarget target, CCareer *career, const char *dest, int size)
{
	const int minSize = CeHookMinCareerSize();
	return target == CE_SAVE_CAREER && career != nullptr && dest != nullptr && size > 0 && size >= minSize;
}

static void CeHookCareerSnapshotSave(CeHookSaveTarget target, CCareer *career, char *dest, int size)
{
	if (!CeHookSaveCareerValid(target, career, dest, size))
		return;
	if (CeCareerSnapshotOwner() == CE_MODE_BONUS_LEVEL)
		PortCeBonusFilterSave(career, dest);
}
static void CeHookMuspellCockpitLevelEnd(int, int)
{
	if (PortCeMuspellCockpitLevelEnd)
		PortCeMuspellCockpitLevelEnd();
}

// ---- the table: per point, its handlers in the order they run ----
// A row: {slot, "name", CE_HOOK_SIM or CE_HOOK_RENDER, CE_GATE_VERSION or CE_GATE_LAYER, CE_MODE_..., function},
// slots ascending (leave gaps, 10 20 30, so a later handler can go between two).
static constexpr CeHookRow<CeHookVoidFn> kBoot[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kBoot, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "boot");
static constexpr CeHookRow<CeHookExitFn> kExit[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kExit, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "exit");
static constexpr CeHookRow<CeHookLevelBeginFn> kLevelBegin[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kLevelBegin, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "level_begin");
static constexpr CeHookRow<CeHookLevelEndFn> kLevelEnd[] = {
	{10, "palette_close", CE_HOOK_SIM, CE_GATE_VERSION, CE_MODE_NONE, CeHookPaletteLevelEnd},
	{20, "console_level_end", CE_HOOK_SIM, CE_GATE_VERSION, CE_MODE_NONE, CeHookConsoleLevelEnd},
	{30, "photo_level_end", CE_HOOK_SIM, CE_GATE_VERSION, CE_MODE_NONE, CeHookPhotoLevelEnd},
	{90, "muspell_cockpit_level_end", CE_HOOK_SIM, CE_GATE_VERSION, CE_MODE_NONE, CeHookMuspellCockpitLevelEnd},
	CE_HOOK_END
};
CE_HOOK_CHECK(kLevelEnd, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "level_end");
static constexpr CeHookRow<CeHookVoidFn> kTickPre[] = {
	{10, "gamepad_cycle", CE_HOOK_SIM, CE_GATE_VERSION, CE_MODE_NONE, CeHookGamepadBeginCycle},
	CE_HOOK_END
};
CE_HOOK_CHECK(kTickPre, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "tick_pre");
static constexpr CeHookRow<CeHookCommandFn> kTickPost[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kTickPost, CE_HOOK_SIM, CE_DISPATCH_COMMAND_APPLY, "tick_post");
// input_actions broadcasts: each handler adds its own actions to the controller in table order, after the bindings
// (today: the gamepad's extras, then the Dodge taps); none stops another, and an action already set stays set.
static constexpr CeHookRow<CeHookInputFn> kInputActions[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kInputActions, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "input_actions");
static constexpr CeHookRow<CeHookKeyFn> kKeyCapture[] = {
	{10, "photo_key", CE_HOOK_RENDER, CE_GATE_VERSION, CE_MODE_NONE, CeHookPhotoKey},
	{20, "palette_suppress_down", CE_HOOK_RENDER, CE_GATE_VERSION, CE_MODE_NONE, CeHookPaletteSuppressDown},
	{30, "palette_open", CE_HOOK_RENDER, CE_GATE_VERSION, CE_MODE_NONE, CeHookPaletteOpen},
	CE_HOOK_END
};
CE_HOOK_CHECK(kKeyCapture, CE_HOOK_RENDER, CE_DISPATCH_FIRST_MATCH, "key_capture");
static constexpr CeHookRow<CeHookViewFn> kDrawWorld[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kDrawWorld, CE_HOOK_RENDER, CE_DISPATCH_ORDERED_BROADCAST, "draw_world");
static constexpr CeHookRow<CeHookViewFn> kDrawHud[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kDrawHud, CE_HOOK_RENDER, CE_DISPATCH_ORDERED_BROADCAST, "draw_hud");
static constexpr CeHookRow<CeHookVoidFn> kDrawOverlay[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kDrawOverlay, CE_HOOK_RENDER, CE_DISPATCH_ORDERED_BROADCAST, "draw_overlay");
static constexpr CeHookRow<CeHookMenuFn> kMenuRows[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kMenuRows, CE_HOOK_RENDER, CE_DISPATCH_POSITIONAL_INSERT, "menu_rows");
// save_gate: slot 10 is the sole whole-copy career snapshot owner (CeCareerSnapshotOwner in ce_modes.h/.cpp).
// Higher slots (>= 20) are reserved for incremental field filters that compose freely over the snapshot copy.
static constexpr CeHookRow<CeHookSaveFn> kSaveGate[] = {
	{10, "career_snapshot_save", CE_HOOK_SIM, CE_GATE_VERSION, CE_MODE_NONE, CeHookCareerSnapshotSave},
	CE_HOOK_END
};
CE_HOOK_CHECK(kSaveGate, CE_HOOK_SIM, CE_DISPATCH_FILTER, "save_gate");
static constexpr CeHookRow<CeHookAudioFn> kAudioClock[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kAudioClock, CE_HOOK_RENDER, CE_DISPATCH_ORDERED_BROADCAST, "audio_clock");
static_assert(CeHookWorkerSafe(kAudioClock), "audio_clock: a handler may run on the music worker thread: CE_GATE_VERSION and CE_MODE_NONE only");
static constexpr CeHookRow<CeHookCameraFn> kRenderCamera[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kRenderCamera, CE_HOOK_SIM, CE_DISPATCH_OVERRIDE_CHAIN, "render_camera");
// hud_focus chains like render_camera: each handler may answer another Battle Engine for the HUD to read, and the last
// open one decides (the HUD shows one machine; a FIRST_MATCH would need a "no answer" value the game does not have).
static constexpr CeHookRow<CeHookFocusFn> kHudFocus[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kHudFocus, CE_HOOK_RENDER, CE_DISPATCH_OVERRIDE_CHAIN, "hud_focus");
static constexpr CeHookRow<CeHookUnitSpawnFn> kUnitSpawn[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kUnitSpawn, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "unit_spawn");
static constexpr CeHookRow<CeHookUnitDestroyedFn> kUnitDestroyed[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kUnitDestroyed, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "unit_destroyed");
static constexpr CeHookRow<CeHookSpawnerTriggerFn> kSpawnerTrigger[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kSpawnerTrigger, CE_HOOK_SIM, CE_DISPATCH_FILTER, "spawner_trigger");
static constexpr CeHookRow<CeHookWeaponFireFn> kWeaponFire[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kWeaponFire, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "weapon_fire");
static constexpr CeHookRow<CeHookRenderPassFn> kRenderPass[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kRenderPass, CE_HOOK_RENDER, CE_DISPATCH_ORDERED_BROADCAST, "render_pass");
static constexpr CeHookRow<CeHookWorldSourceFn> kWorldSource[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kWorldSource, CE_HOOK_SIM, CE_DISPATCH_FIRST_MATCH, "world_source");
static constexpr CeHookRow<CeHookProjectileInterceptFn> kProjectileIntercept[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kProjectileIntercept, CE_HOOK_SIM, CE_DISPATCH_FILTER, "projectile_intercept");
static constexpr CeHookRow<CeHookUnitDamageFn> kUnitDamage[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kUnitDamage, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "unit_damage");
static constexpr CeHookRow<CeHookPlayerActFn> kPlayerAct[] = {
	CE_HOOK_END
};
CE_HOOK_CHECK(kPlayerAct, CE_HOOK_SIM, CE_DISPATCH_ORDERED_BROADCAST, "player_act");
// ---- end of the table ----

static CeHookCommandQueue gCommands;
static uint32_t gCeGameplaySimTick = 0u;

uint32_t CeHooksStepGameplayTick(void) { return ++gCeGameplaySimTick; }

void ce_hook_boot() { CeHookBroadcast("boot", kBoot); }
void ce_hook_exit(CeHookExitSite site) { CeHookBroadcast("exit", kExit, site); }
void ce_hook_level_begin(int level) { gCommands.count = 0; gCeGameplaySimTick = 0u; CeHookBroadcast("level_begin", kLevelBegin, level); }
void ce_hook_level_end(int level, int quit) { gCommands.count = 0; gCeGameplaySimTick = 0u; CeHookBroadcast("level_end", kLevelEnd, level, quit); }
void ce_hook_tick_pre() { CeHookBroadcast("tick_pre", kTickPre); }
void ce_hook_tick_post() { CeHookApply("tick_post", kTickPost, &gCommands); }
bool ce_hook_command_push(const CeHookCommand &command) { return gCommands.Push(command); }
void ce_hook_input_actions(CController *controller, int pad) { CeHookBroadcast("input_actions", kInputActions, controller, pad); }
bool ce_hook_key_capture(unsigned char key, bool repeat) { return CeHookFirstMatch("key_capture", kKeyCapture, key, repeat); }
void ce_hook_draw_world(CPlayer *player, int viewpoint) { CeHookBroadcast("draw_world", kDrawWorld, player, viewpoint); }
void ce_hook_draw_hud(CPlayer *player, int viewpoint) { CeHookBroadcast("draw_hud", kDrawHud, player, viewpoint); }
void ce_hook_draw_overlay() { CeHookBroadcast("draw_overlay", kDrawOverlay); }
void ce_hook_menu_rows(CeMenuEvent event, CeMenuPage *page) { if (!page) return; CeHookBroadcast("menu_rows", kMenuRows, event, page); }
void ce_hook_save_gate(CeHookSaveTarget target, CCareer *career, char *dest, int size) { CeHookFilter("save_gate", kSaveGate, target, career, dest, size); }
void ce_hook_audio_clock(CeHookAudioEvent event, unsigned bytes)
{
	// no gate, no mode and no guard: audio_clock rows are CE_GATE_VERSION and CE_MODE_NONE (CeHookWorkerSafe), and the
	// handler may be on the music worker thread, where the guard's digest of the simulation must not be read
	for (const auto *r = kAudioClock; r->name; ++r)
		r->fn(event, bytes);
}
CCamera *ce_hook_render_camera(int viewpoint, CCamera *camera, CPlayer *player) { return CeHookOverride("render_camera", kRenderCamera, camera, viewpoint, player); }
CBattleEngine *ce_hook_hud_focus(CPlayer *player, CBattleEngine *be)
{
	CBattleEngine *focused = CeHookOverride("hud_focus", kHudFocus, be, player);
	if (focused && !CeHookBattleEngineHasPlayer(focused))
		return (be && CeHookBattleEngineHasPlayer(be)) ? be : nullptr;
	return focused;
}
void ce_hook_unit_spawn(CUnit *unit, CInitThing *init) { CeHookBroadcast("unit_spawn", kUnitSpawn, unit, init); }
void ce_hook_unit_destroyed(CUnit *unit) { CeHookBroadcast("unit_destroyed", kUnitDestroyed, unit); }
void ce_hook_spawner_trigger(CeSpawnerTrigger *trigger) { if (!trigger) return; CeHookFilter("spawner_trigger", kSpawnerTrigger, trigger); }
void ce_hook_weapon_fire(CWeapon *weapon, CUnit *owner, CRound *round) { CeHookBroadcast("weapon_fire", kWeaponFire, weapon, owner, round); }
void ce_hook_render_pass(const CeRenderPass *pass) { if (!pass) return; CeHookBroadcast("render_pass", kRenderPass, pass); }
bool ce_hook_world_source(CeWorldSourceReq *req) { if (!req) return false; return CeHookFirstMatch("world_source", kWorldSource, req); }
void ce_hook_projectile_intercept(CeProjectileIntercept *ev) { if (!ev) return; CeHookFilter("projectile_intercept", kProjectileIntercept, ev); }
void ce_hook_unit_damage(const CeUnitDamage *ev) { if (!ev) return; CeHookBroadcast("unit_damage", kUnitDamage, ev); }
void ce_hook_player_act(uint32_t sim_tick) { CeHookBroadcast("player_act", kPlayerAct, sim_tick); }

extern "C" {
void PortCeCrispFontsDeleteDeviceObjects(void) __attribute__((weak));
void PortCeCataloguePreviewDeleteDeviceObjects(void) __attribute__((weak));

void PortCeDeleteGpuCaches(void)
{
	if (PortCeCrispFontsDeleteDeviceObjects) PortCeCrispFontsDeleteDeviceObjects();
	if (PortCeCataloguePreviewDeleteDeviceObjects) PortCeCataloguePreviewDeleteDeviceObjects();
}
}

#else	// no CE_VERSION: a private build has no CE layer; every point is inert

void ce_hook_boot() {}
void ce_hook_exit(CeHookExitSite) {}
void ce_hook_level_begin(int) {}
void ce_hook_level_end(int, int) {}
void ce_hook_tick_pre() {}
void ce_hook_tick_post() {}
bool ce_hook_command_push(const CeHookCommand &) { return false; }
void ce_hook_input_actions(CController *, int) {}
bool ce_hook_key_capture(unsigned char, bool) { return false; }
void ce_hook_draw_world(CPlayer *, int) {}
void ce_hook_draw_hud(CPlayer *, int) {}
void ce_hook_draw_overlay() {}
void ce_hook_menu_rows(CeMenuEvent, CeMenuPage *) {}
void ce_hook_save_gate(CeHookSaveTarget, CCareer *, char *, int) {}
void ce_hook_audio_clock(CeHookAudioEvent, unsigned) {}
CCamera *ce_hook_render_camera(int, CCamera *camera, CPlayer *) { return camera; }
CBattleEngine *ce_hook_hud_focus(CPlayer *, CBattleEngine *be) { return be; }
void ce_hook_unit_spawn(CUnit *, CInitThing *) {}
void ce_hook_unit_destroyed(CUnit *) {}
void ce_hook_spawner_trigger(CeSpawnerTrigger *) {}
void ce_hook_weapon_fire(CWeapon *, CUnit *, CRound *) {}
void ce_hook_render_pass(const CeRenderPass *) {}
bool ce_hook_world_source(CeWorldSourceReq *) { return false; }
void ce_hook_projectile_intercept(CeProjectileIntercept *) {}
void ce_hook_unit_damage(const CeUnitDamage *) {}
uint32_t CeHooksStepGameplayTick(void) { return 0u; }
void ce_hook_player_act(uint32_t) {}

#endif
