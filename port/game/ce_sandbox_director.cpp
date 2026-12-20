// SPDX-License-Identifier: GPL-3.0-only
// Standalone clean-room Living Sandbox (512 m Combined-Arms Persistent Battle
// Director) engine wiring, 2 Hz host-driven director, P0 Citadel respawn +
// Play-Any-Unit stasis protection, 9-slice Tug-of-War HUD, ce_hooks integration,
// and optional Sanctuary Citadel seam.
#ifdef CE_VERSION

#include "common.h"
#include "Career.h"
#include "frontend.h"
#include "game.h"
#include "GameInterface.h"
#include "PauseMenu.h"
#include "world.h"
#include "map.h"
#include "eventmanager.h"
#include "unit.h"
#include "squad.h"
#include "InitThing.h"
#include "WorldPhysicsManager.h"
#include "DXMemoryManager.h"
#include "Platform.h"
#include "ltshell.h"
#include "renderinfo.h"
#include "engine.h"
#include "Camera.h"
#include "BattleEngine.h"
#include "player.h"
#include "ce_sandbox_director.h"
#include "ce_sandbox_telemetry.h"
#include "ce_entity_handles.h"
#include "ce_modes.h"
#include "ce_photo.h"
#include "../platform/common/portlog.h"

#if __has_include("ce_sanctuary_citadel.h")
#include "ce_sanctuary_citadel.h"
#endif

#include <cmath>
#include <cstdio>
#include <cstring>

extern bool gMirrorPass;
bool PortCeMenus();
bool PortCeLayer();
bool PortCeAuthoringSessionAllowed() noexcept;
bool PortCeCmdMapOpen() __attribute__((weak));
extern "C" bool PortCeMuseumActive(void) __attribute__((weak));
extern "C" bool PortCeMuseumVisitActive(void) __attribute__((weak));
extern "C" bool PortCeEditorActive(void) __attribute__((weak));
extern "C" bool PortCeCarrierClashActive(void) __attribute__((weak));
extern "C" bool PortCeFlagshipDuelActive(void) __attribute__((weak));
extern "C" int PortCePlayUnitShowsBattleline(int viewpoint) __attribute__((weak));
extern "C" int PortCePlayUnitOwnsPilot(int player) __attribute__((weak));
extern "C" int PortCePlayUnitIsDriven(const void *unit) __attribute__((weak));
extern "C" void *PortCePlayUnitControlled(void) __attribute__((weak));
extern "C" uint64_t PortCeD3dDeviceGeneration(void) __attribute__((weak));
// The Commander may answer this itself (a live order on the squad); absent, the
// director goes by what PortCeSandboxSquadPlayerOrder was last told.
extern "C" int PortCeCmdSquadHasPlayerOrder(const void *squad) __attribute__((weak));
extern "C" int PortCeSandboxActiveEventPoolCapacity(void);

namespace {

struct ActorWaterAccess : public CActor {
	static void ClearInWater(CActor *a) {
		if (a) static_cast<ActorWaterAccess *>(a)->mLastTimeInWater = -1000.0f;
	}
};

CeSandboxDirector gDirector;
CeSandboxPlatoonRegistry gPlatoons;
// Render-side clocks of the strip (never read by the simulation): one 0.4 s
// pulse per capture pip, restarted when the director reports the node flipped.
uint32_t gPipFlipSeen[CeSandboxWorld::kCaptureNodeCount];
float gPipPulseSec[CeSandboxWorld::kCaptureNodeCount];
bool gPipFlipPrimed = false;
bool gArmed = false;
bool gLoadRefused = false;
bool gPendingNotice = false;
const char *gMessage = "Living Sandbox could not be started. Your career is unchanged.";
const char *gNotice = NULL;

unsigned char gCareerSnapshot[sizeof(CCareer)];
bool gCareerSnapshotHeld = false;
bool gP0StasisApplied = false;
float gRespawnShieldRemainSec = 0.0f;
float gLastRecallEventTime = -1000.0f;
float gDirectorTickAccumSec = 0.0f;

// Sandbox Toybox palette, sim-tick action queue & 15-second onboarding strip state.
bool gToyboxOpen = false;
int gToyboxSelected = 0;
float gOnboardRemainSec = 0.0f;
bool gOnboardingShownOnce = false;
float gWorldAnimTime = 0.0f;
constexpr unsigned kMaxPendingToybox = 8u;
int gPendingToyboxActions[kMaxPendingToybox] = {};
unsigned gPendingToyboxCount = 0u;
bool gPendingContinueEndless = false;
unsigned gNavalToyboxSeq = 0u;

void ClearPendingToyboxActions() {
	gPendingToyboxCount = 0u;
	gPendingContinueEndless = false;
}

void QueueToyboxAction(int action) {
	if (gPendingToyboxCount < kMaxPendingToybox) {
		gPendingToyboxActions[gPendingToyboxCount++] = action;
	}
}

// Precomputed 64-segment terrain-hugging 28m ring heights per capture node
// (computed once at LevelBegin; zero per-frame HeightAt calls in render loop).
constexpr unsigned kBeaconRingSegs = 64u;
struct BeaconRingCache {
	bool ready;
	float centerZ[CeSandboxWorld::kCaptureNodeCount];
	float ringX[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float ringY[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float ringZ[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float innerX[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float innerY[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float innerZ[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float outerX[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float outerY[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
	float outerZ[CeSandboxWorld::kCaptureNodeCount][kBeaconRingSegs + 1u];
};
BeaconRingCache gBeaconCache = {};

struct CeSbWorldVertex {
	float x, y, z;
	DWORD color;
};

IDirect3DStateBlock9 *gBeaconStateBlock = NULL;
IDirect3DDevice9 *gBeaconStateDevice = NULL;
uint64_t gBeaconStateGen = 0u;

void ReleaseBeaconStateBlock() {
	if (gBeaconStateBlock) {
		gBeaconStateBlock->Release();
		gBeaconStateBlock = NULL;
	}
	gBeaconStateDevice = NULL;
	gBeaconStateGen = 0u;
}

IDirect3DStateBlock9 *EnsureBeaconStateBlock(IDirect3DDevice9 *dev) {
	if (!dev) return NULL;
	const uint64_t gen = PortCeD3dDeviceGeneration ? PortCeD3dDeviceGeneration() : 0u;
	if (gBeaconStateBlock && (gBeaconStateDevice != dev || gBeaconStateGen != gen)) {
		ReleaseBeaconStateBlock();
	}
	if (!gBeaconStateBlock) {
		if (SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &gBeaconStateBlock)) && gBeaconStateBlock) {
			gBeaconStateDevice = dev;
			gBeaconStateGen = gen;
		}
	}
	return gBeaconStateBlock;
}

void BuildBeaconRingCache() {
	const float capR = gDirector.Config().captureRadius;
	const float rIn = capR - 1.2f;
	const float rOut = capR + 0.4f;
	const float step = 6.283185307f / static_cast<float>(kBeaconRingSegs);
	for (unsigned n = 0; n < CeSandboxWorld::kCaptureNodeCount; ++n) {
		const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(n);
		gBeaconCache.centerZ[n] = CeSandboxWorld::HeightAt(ns.x, ns.y);
		for (unsigned i = 0; i <= kBeaconRingSegs; ++i) {
			const float a = static_cast<float>(i % kBeaconRingSegs) * step;
			const float ca = std::cos(a);
			const float sa = std::sin(a);
			const float mx = ns.x + ca * capR;
			const float my = ns.y + sa * capR;
			const float ix = ns.x + ca * rIn;
			const float iy = ns.y + sa * rIn;
			const float ox = ns.x + ca * rOut;
			const float oy = ns.y + sa * rOut;
			gBeaconCache.ringX[n][i] = mx;
			gBeaconCache.ringY[n][i] = my;
			gBeaconCache.ringZ[n][i] = CeSandboxWorld::HeightAt(mx, my);
			gBeaconCache.innerX[n][i] = ix;
			gBeaconCache.innerY[n][i] = iy;
			gBeaconCache.innerZ[n][i] = CeSandboxWorld::HeightAt(ix, iy);
			gBeaconCache.outerX[n][i] = ox;
			gBeaconCache.outerY[n][i] = oy;
			gBeaconCache.outerZ[n][i] = CeSandboxWorld::HeightAt(ox, oy);
		}
	}
	gBeaconCache.ready = true;
}

bool IsP0DrivingOtherUnit() {
	if (PortCePlayUnitControlled && PortCePlayUnitControlled() != NULL) return true;
	return (PortCePlayUnitShowsBattleline && PortCePlayUnitShowsBattleline(0) != 0) ||
	       (PortCePlayUnitOwnsPilot && PortCePlayUnitOwnsPilot(0) != 0);
}

// Resolves the live driven unit safely via WORLD.GetUnitNB() (never dereferencing a
// raw pointer without confirming membership in the live unit list).
CUnit *ResolveLiveDrivenUnit() {
	void *ctrlPtr = PortCePlayUnitControlled ? PortCePlayUnitControlled() : NULL;
	if (!ctrlPtr && !PortCePlayUnitIsDriven) return NULL;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *u = it.First(); u; u = it.Next()) {
		if (!u || u->IsA(THING_TYPE_COMPONENT) || u->IsDying() || u->IsShuttingDown()) continue;
		if ((ctrlPtr && static_cast<void *>(u) == ctrlPtr) ||
		    (PortCePlayUnitIsDriven && PortCePlayUnitIsDriven(u) != 0)) {
			return u;
		}
	}
	return NULL;
}

void ReadPlayerPosAndForward(float &outX, float &outY, float &outZ, float &outFwdX, float &outFwdY) {
	outX = CeSandboxWorld::kPlayerSpawnX;
	outY = CeSandboxWorld::kPlayerSpawnY;
	outZ = CeSandboxWorld::kPlayerSpawnZ;
	outFwdX = 0.707f;
	outFwdY = 0.707f;
	CUnit *active = ResolveLiveDrivenUnit();
	if (!active) {
		CPlayer *p0 = GAME.GetPlayer(0);
		active = p0 ? static_cast<CUnit *>(p0->GetBattleEngine()) : NULL;
	}
	if (active) {
		const FVector pos = active->GetPos();
		outX = pos.X;
		outY = pos.Y;
		outZ = pos.Z;
		const FVector fwd = active->GetOrientation() * FVector(0.0f, 1.0f, 0.0f);
		if (fwd.X * fwd.X + fwd.Y * fwd.Y > 1e-4f) {
			outFwdX = fwd.X;
			outFwdY = fwd.Y;
		}
	}
	if (CCamera *cam = ENGINE.GetCameraForViewpoint(0)) {
		const FVector cfwd = cam->GetOrientation() * FVector(0.0f, 1.0f, 0.0f);
		if (cfwd.X * cfwd.X + cfwd.Y * cfwd.Y > 1e-4f) {
			outFwdX = cfwd.X;
			outFwdY = cfwd.Y;
		}
	}
}

float ComputeSandboxUiScale(float vh) {
	const float hudScale = vh / 480.0f;
	return (hudScale >= 0.85f && hudScale <= 4.5f) ? hudScale : (hudScale < 0.85f ? 0.85f : 4.5f);
}

struct CeSbQuadVertex {
	float x, y, z, rhw;
	DWORD color;
};

void CaptureCareerSnapshot() {
	std::memcpy((void *)gCareerSnapshot, (const void *)&CAREER, sizeof(CCareer));
	gCareerSnapshotHeld = true;
}

void ClearCareerSnapshot() {
	gCareerSnapshotHeld = false;
}

void SetRefusal(const char *msg) {
	gMessage = (msg && msg[0]) ? msg : "Living Sandbox could not be started. Your career is unchanged.";
}

bool CanBeginSession() {
	if (!PortCeMenus() || !PortCeLayer()) return false;
	if (!FRONTEND.IsRunning()) return false;
	if (!PortCeAuthoringSessionAllowed()) return false;
	if (gArmed) return false;
	if (PortCeMuseumActive && PortCeMuseumActive()) return false;
	if (PortCeMuseumVisitActive && PortCeMuseumVisitActive()) return false;
	if (PortCeEditorActive && PortCeEditorActive()) return false;
	if (PortCeCarrierClashActive && PortCeCarrierClashActive()) return false;
	if (PortCeFlagshipDuelActive && PortCeFlagshipDuelActive()) return false;
	return true;
}

CeSandboxDirectorConfig BuildRuntimeConfig() {
	CMemoryHeap *thingHeap = MEM_MANAGER.GetThingHeap();
	const bool expanded = thingHeap && (thingHeap->GetSize() >= 12u * 1024u * 1024u);
	return CeSandboxDefaultConfig(expanded);
}

void ReadViewEyeAndAim(float &eyeX, float &eyeY, float &eyeZ,
                       float &aimX, float &aimY, float &aimZ) {
	eyeX = CeSandboxWorld::kPlayerSpawnX;
	eyeY = CeSandboxWorld::kPlayerSpawnY;
	eyeZ = CeSandboxWorld::kPlayerSpawnZ - 2.0f;
	aimX = 0.707f;
	aimY = 0.707f;
	aimZ = 0.0f;

	CCamera *cam = ENGINE.GetCameraForViewpoint(0);
	if (cam) {
		const FVector pos = cam->GetPos();
		const FVector fwd = cam->GetOrientation() * FVector(0.0f, 1.0f, 0.0f);
		eyeX = pos.X;
		eyeY = pos.Y;
		eyeZ = pos.Z;
		aimX = fwd.X;
		aimY = fwd.Y;
		aimZ = fwd.Z;
		return;
	}
	CPlayer *p0 = GAME.GetPlayer(0);
	CBattleEngine *be = p0 ? p0->GetBattleEngine() : NULL;
	if (be) {
		const FVector pos = be->GetPos();
		const FVector fwd = be->GetOrientation() * FVector(0.0f, 1.0f, 0.0f);
		eyeX = pos.X;
		eyeY = pos.Y;
		eyeZ = pos.Z - 2.0f;
		aimX = fwd.X;
		aimY = fwd.Y;
		aimZ = fwd.Z;
	}
}

void RecallP0ToFrontlineNode(CBattleEngine *be) {
	if (!be) return;
	const FVector prevPos = be->GetPos();
	float rx = CeSandboxWorld::kPlayerSpawnX;
	float ry = CeSandboxWorld::kPlayerSpawnY;
	float rz = CeSandboxWorld::kPlayerSpawnZ;
	float ryaw = CeSandboxWorld::kPlayerSpawnYaw;
	const char *nodeName = "FORSETI FORWARD";
	gDirector.ChoosePlayerRespawnPoint(prevPos.X, prevPos.Y, rx, ry, rz, ryaw, &nodeName);

	const float maxLife = be->GetMaxLife();
	if (maxLife > 0.0f) be->mLife = maxLife;
	if (be->mMaxShields > 0.0f) be->mShields = be->mMaxShields;
	const float maxEnergy = be->GetMaxEnergy();
	if (maxEnergy > 0.0f) be->mEnergy = maxEnergy;
	be->Rearm(1.0f);
	be->SetVelocity(FVector(0.0f, 0.0f, 0.0f));
	const EBattleEngineState st = be->GetState();
	const bool inJet = (st == BATTLE_ENGINE_STATE_JET);
	// Z points DOWN: give Jet mode 2.5 m pad clearance and morph back into Walker cleanly.
	const float padZ = inJet ? (rz - 2.5f) : rz;
	const FVector padPos(rx, ry, padZ);
	be->Teleport(padPos);
	FMatrix padOri;
	padOri.MakeRotationYawF(ryaw);
	be->TeleportOrientation(padOri);
	be->CeResetPoseForRecall(ryaw);
	ActorWaterAccess::ClearInWater(be);
	gLastRecallEventTime = EVENT_MANAGER.GetTime();
	gRespawnShieldRemainSec = 3.0f;
	be->SetVulnerable(FALSE);
	if (st == BATTLE_ENGINE_STATE_JET) {
		be->Morph();
	}
	gDirector.RecordPlayerRecall(nodeName);
}

void UpdateP0SurvivalAndStasis() {
	CPlayer *p0 = GAME.GetPlayer(0);
	CBattleEngine *be = p0 ? p0->GetBattleEngine() : NULL;
	if (!be) return;

	// Deep-water CBattleEngine::DeclareInWater() calls SUPERTYPE::DeclareInWater()
	// after StartDieProcess() -> PortCeLivingSandboxRescuePlayer() returns, stamping
	// mLastTimeInWater onto the already-rescued BE on the respawn pad. Clear that
	// stale timestamp while dry on land so water recall never fires multiple times.
	const float now = EVENT_MANAGER.GetTime();
	const bool recentlyRecalled = (gLastRecallEventTime > -999.0f &&
	                               now >= gLastRecallEventTime &&
	                               (now - gLastRecallEventTime) < 0.35f);
	if (recentlyRecalled && be->IsInWater() && be->GetPos().Z < MAP.GetWaterLevel() - 1.0f) {
		ActorWaterAccess::ClearInWater(be);
	}

	const bool drivingOther = IsP0DrivingOtherUnit();
	const FVector bePos = be->GetPos();
	const float groundZ = CeSandboxWorld::HeightAt(bePos.X, bePos.Y);
	// Recall for water ONLY in genuine deep water, never shallow shoreline edges.
	const bool genuineDeepWater = (be->IsInWater() != FALSE) &&
	                              (bePos.Z > MAP.GetWaterLevel() + 0.6f ||
	                               groundZ > CeSandboxWorld::kWaterLevel + 1.5f);

	CeSandboxPlayerStatus st = {};
	st.alive = !be->IsDying() && !be->IsShuttingDown() && (be->GetLife() > 0.0f);
	st.inWater = genuineDeepWater;
	st.life = be->GetLife();
	st.maxLife = be->GetMaxLife();
	st.drivingOtherUnit = drivingOther;

	const CeSandboxPlayerAction act = CeSandboxEvaluatePlayerProtection(st);
	gDirector.SetP0StasisActive(act.engageStasisShield);

	if (act.engageStasisShield) {
		const float maxLife = be->GetMaxLife();
		if (maxLife > 0.0f && be->mLife < maxLife) be->mLife = maxLife;
		if (be->mMaxShields > 0.0f && be->mShields < be->mMaxShields) be->mShields = be->mMaxShields;
		const float maxEnergy = be->GetMaxEnergy();
		if (maxEnergy > 0.0f && be->mEnergy < maxEnergy) be->mEnergy = maxEnergy;
		be->SetVelocity(FVector(0.0f, 0.0f, 0.0f));
		if (!gP0StasisApplied) {
			be->SetVulnerable(FALSE);
			gP0StasisApplied = true;
		}
		return;
	}

	if (gP0StasisApplied) {
		gP0StasisApplied = false;
		if (gRespawnShieldRemainSec <= 0.0f) {
			be->SetVulnerable(TRUE);
		}
	}

	if (gRespawnShieldRemainSec > 0.0f) {
		gRespawnShieldRemainSec -= CLOCK_TICK;
		if (gRespawnShieldRemainSec <= 0.0f) {
			gRespawnShieldRemainSec = 0.0f;
			be->SetVulnerable(TRUE);
		} else {
			be->SetVulnerable(FALSE);
		}
	}

	if (act.recallToCitadel && !be->IsDying() && !be->IsShuttingDown()) {
		RecallP0ToFrontlineNode(be);
	}
}

void RegisterPlatoon(CSquad *squad, int allegiance) {
	if (!squad) return;
	const CeEntityHandle h = CeEntityHandleFor(squad);
	if (h == kCeEntityHandleInvalid) return;
	gPlatoons.Register(h, allegiance);
}

void ResetStripClocks() {
	for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
		gPipFlipSeen[i] = 0u;
		gPipPulseSec[i] = 0.0f;
	}
	gPipFlipPrimed = false;
}

bool SpawnSandboxUnit(const CeSandboxSpawnOrder &order) {
	if (!order.unitName || CeSandboxWorld::IsForbiddenUnit(order.unitName))
		return false;
	if (CeSandboxWorld::IsInsideCitadelKeepOut(order.x, order.y, CeSandboxWorld::kDirectorKeepOutRadius))
		return false;

	// Live mThingHeap safety guard before every dynamic spawn (O(1) free-byte check).
	CMemoryHeap *thingHeap = MEM_MANAGER.GetThingHeap();
	if (thingHeap && static_cast<uint32_t>(thingHeap->GetFreeSize()) < gDirector.Config().minThingHeapFreeBytes) {
		return false;
	}

	CUnitData *stats = UPhysicsManager::GetUnitData(const_cast<char *>(order.unitName));
	if (!stats) return false;

	CUnitInitThing init;
	init.mPos = FVector(order.x, order.y, order.z);
	init.mYaw = order.yaw;
	init.mPitch = 0.0f;
	init.mRoll = 0.0f;
	init.mAllegiance = static_cast<EAllegiance>(order.allegiance);
	init.mActive = TRUE;
	init.mStats = stats;

	// HQ cores and naval ships spawn directly as single units so the director
	// strips factory spawners cleanly and tracks them by 32-bit CeEntityHandle.
	if (order.role != CE_SB_ROLE_HQ && order.role != CE_SB_ROLE_NAVAL) {
		CSquad *squad = UPhysicsManager::SpawnSquad(stats->mBehaviour);
		if (squad) {
			CSquadInitThing sinit;
			sinit.Copy(&init);
			std::snprintf(sinit.mUnitName, sizeof(sinit.mUnitName), "%s", order.unitName);
			// Ground line units arrive as one 2-3 unit platoon sharing this squad
			// (retail's own CSquad::Init spawns and forms up the members). The squad
			// keeps mUnknown84 set: retail reads it to take the squad's allegiance and
			// AI state from its lead unit, and it keeps the platoon from merging away.
			const int members = (order.role == CE_SB_ROLE_LINE && order.platoonSize > 1)
				? (order.platoonSize > 3 ? 3 : order.platoonSize) : 1;
			sinit.mAmount = members;
			squad->mUnknown84 = TRUE;
			squad->Init(&sinit);
			const FVector dst(order.targetX, order.targetY, order.targetZ);
			squad->GoToPoint(dst, FALSE);
			if (SPtrSet<CUnit> *membersSet = squad->GetUnits()) {
				ListIterator<CUnit> sit(membersSet);
				for (CUnit *su = sit.First(); su; su = sit.Next()) {
					if (su && !su->IsDying() && !su->IsShuttingDown()) {
						su->GoToPoint(dst, FALSE);
					}
				}
			}
			if (order.role == CE_SB_ROLE_LINE) {
				RegisterPlatoon(squad, order.allegiance);
			}
			return true;
		}
	}

	const SINT unitIdx = UPhysicsManager::GetUnitIndex(const_cast<char *>(order.unitName));
	if (unitIdx < 0) return false;
	CThing *thing = UPhysicsManager::SpawnThing(unitIdx);
	if (!thing) return false;
	thing->Init(&init);
	if (thing->IsA(THING_TYPE_UNIT)) {
		CUnit *u = static_cast<CUnit *>(thing);
		if (order.role == CE_SB_ROLE_HQ) {
			u->ClearSpawners();
		} else {
			u->GoToPoint(FVector(order.targetX, order.targetY, order.targetZ), FALSE);
		}
	}
	return true;
}

// The opening ground forces are authored in the world as lone units with no
// squad. They are formed into platoons here the way retail's own spawners build
// a squad (SpawnerThng.cpp: a squad made empty while assembling, then each unit
// added through the squad's member slot): consecutive units of one definition
// and side pair up (infantry in threes), and a unit with no partner leads a
// squad of its own, so every Forseti ground unit answers to the Commander.
void FormOpeningPlatoons() {
	CUnit *group[3] = {NULL, NULL, NULL};
	int groupSize = 0;
	int groupWant = 0;
	const char *groupDef = NULL;
	int groupAllegiance = -1;
	int formed = 0, members = 0;
	unsigned forsetiLane = 0u, muspellLane = 0u;

	auto flush = [&]() {
		if (groupSize <= 0 || !group[0]) { groupSize = 0; return; }
		CUnitData *stats = group[0]->GetUnitData();
		CSquad *squad = stats ? UPhysicsManager::SpawnSquad(stats->mBehaviour) : NULL;
		if (squad) {
			float cx = 0.0f, cy = 0.0f, cz = 0.0f;
			for (int i = 0; i < groupSize; ++i) {
				const FVector mp = group[i]->GetPos();
				cx += mp.X; cy += mp.Y; cz += mp.Z;
			}
			const float inv = 1.0f / float(groupSize);
			CSquadInitThing sinit;
			sinit.mPos = FVector(cx * inv, cy * inv, cz * inv);
			sinit.mOrientation = group[0]->GetOrientation();
			sinit.mAllegiance = static_cast<EAllegiance>(groupAllegiance);
			sinit.mActive = TRUE;
			std::snprintf(sinit.mUnitName, sizeof(sinit.mUnitName), "%s", stats->mName);
			squad->mUnknown84 = TRUE;
			squad->mUnknown80 = TRUE;    // assembling: no merge or split while members join
			squad->Init(&sinit);
			for (int i = 0; i < groupSize; ++i) {
				if (!group[i]->GetSquad()) squad->Unknown67(group[i], 0, 0);
			}
			squad->mUnknown80 = FALSE;
			RegisterPlatoon(squad, groupAllegiance);
			// Issue immediate opening split-lane advance orders (Crossroads + flanks) using
			// per-faction lane counters so both armies march straight into battle from tick 1.
			const unsigned lane = (groupAllegiance == CeSandboxWorld::kAllegianceForseti)
			    ? forsetiLane++ : muspellLane++;
			float ox = 256.0f, oy = 256.0f, oz = CeSandboxWorld::kValleyFloorZ;
			gDirector.QueryObjectivePosition(groupAllegiance, ox, oy, oz, lane);
			const FVector goal(ox, oy, oz);
			squad->GoToPoint(goal, FALSE);
			for (int i = 0; i < groupSize; ++i) {
				if (group[i] && !group[i]->IsDying() && !group[i]->IsShuttingDown()) {
					group[i]->GoToPoint(goal, FALSE);
				}
			}
			++formed;
			members += groupSize;
		}
		groupSize = 0;
	};

	// Collect first: forming a squad must not disturb the list being walked.
	CUnit *line[CeSandboxWorld::kMaxActors];
	int lineCount = 0;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *u = it.First(); u; u = it.Next()) {
		if (!u || u->IsA(THING_TYPE_BATTLE_ENGINE) || u->IsA(THING_TYPE_COMPONENT) ||
		    u->IsDying() || u->IsShuttingDown()) continue;
		CUnitData *data = u->GetUnitData();
		if (!data || !data->mName) continue;
		// CSquad::Init resolves mUnknownA0 via UPhysicsManager::GetUnitData(mUnitName),
		// which searches mUnits only (never mComponents). Skip anything absent from mUnits.
		if (!UPhysicsManager::GetUnitData(data->mName)) continue;
		if (CeSandboxDirector::RoleForUnit(data->mName) != CE_SB_ROLE_LINE) continue;
		// Retail ground vehicles (e.g. Broadsword, Sabre) receive an auto-created
		// 1-unit squad during CUnit::Init with mUnknown84 set. Register those
		// opening squads in gPlatoons AND issue immediate split-lane advance orders.
		if (CSquad *existing = u->GetSquad()) {
			const int alleg = static_cast<int>(u->GetAllegiance());
			RegisterPlatoon(existing, alleg);
			const unsigned lane = (alleg == CeSandboxWorld::kAllegianceForseti)
			    ? forsetiLane++ : muspellLane++;
			float ox = 256.0f, oy = 256.0f, oz = CeSandboxWorld::kValleyFloorZ;
			gDirector.QueryObjectivePosition(alleg, ox, oy, oz, lane);
			const FVector goal(ox, oy, oz);
			existing->GoToPoint(goal, FALSE);
			u->GoToPoint(goal, FALSE);
			continue;
		}
		if (lineCount < CeSandboxWorld::kMaxActors) line[lineCount++] = u;
	}
	for (int i = 0; i < lineCount; ++i) {
		CUnit *u = line[i];
		const char *def = u->GetUnitData()->mName;
		const int allegiance = static_cast<int>(u->GetAllegiance());
		const bool sameGroup = groupSize > 0 && groupSize < groupWant && allegiance == groupAllegiance &&
		                       CeSandboxWorld::StrEqualsIgnoreCase(def, groupDef);
		if (!sameGroup) {
			flush();
			groupDef = def;
			groupAllegiance = allegiance;
			groupWant = CeSandboxPlatoonSizeFor(def, CE_SB_ROLE_LINE);
		}
		group[groupSize++] = u;
		if (groupSize >= groupWant) flush();
	}
	flush();
	PortSessionLog(PORT_SESSION_GAME, false,
	               "living sandbox opening platoons: %d squads, %d units", formed, members);
}

// True while the player owns this unit's platoon: an order on its squad (the
// Commander's own answer when it gives one, else what it last reported) or the
// player piloting one of its members.
bool PlatoonHeldByPlayer(CUnit *unit, CSquad *squad, const CSquad *pilotedSquad) {
	if (PortCePlayUnitIsDriven && PortCePlayUnitIsDriven(unit) != 0) return true;
	if (!squad) return false;
	if (squad == pilotedSquad) return true;
	if (PortCeCmdSquadHasPlayerOrder && PortCeCmdSquadHasPlayerOrder(squad) != 0) return true;
	const CeEntityHandle h = CeEntityHandleLookup(squad);
	return h != kCeEntityHandleInvalid && gPlatoons.HasPlayerOrder(h, gDirector.ElapsedSec());
}

// Drops platoons whose squad has gone (all members lost, or the squad shut down).
void PrunePlatoons() {
	for (unsigned i = 0; i < gPlatoons.Count(); ) {
		const CeEntityHandle h = gPlatoons.At(i);
		if (CeEntityHandleResolveSquad(h) == NULL) {
			gPlatoons.Unregister(h);
			CeEntityHandleUnregisterHandle(h);
			continue;
		}
		++i;
	}
}

// ---------------------------------------------------------------------------
// 9-slice HUD strip rendering (CE_HOOK_RENDER: strictly read-only on sim state)
// ---------------------------------------------------------------------------
unsigned LerpArgb(unsigned c0, unsigned c1, float t) {
	if (t <= 0.0f) return c0;
	if (t >= 1.0f) return c1;
	auto ch = [t](unsigned a, unsigned b) -> unsigned {
		const float v = float(a) + (float(b) - float(a)) * t;
		return v <= 0.0f ? 0u : (v >= 255.0f ? 255u : unsigned(v + 0.5f));
	};
	return (ch((c0 >> 24) & 0xffu, (c1 >> 24) & 0xffu) << 24) |
	       (ch((c0 >> 16) & 0xffu, (c1 >> 16) & 0xffu) << 16) |
	       (ch((c0 >> 8) & 0xffu, (c1 >> 8) & 0xffu) << 8) |
	       ch(c0 & 0xffu, c1 & 0xffu);
}

void BeginHudUntextured() {
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	LT.SRS(D3DRS_LIGHTING, FALSE);
	LT.SRS(D3DRS_FOGENABLE, FALSE);
	LT.SRS(D3DRS_ALPHATESTENABLE, FALSE);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_ZENABLE, FALSE);
	LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_NONE);
	LT.SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
}

void EndHudUntextured() {
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ZENABLE, TRUE);
	LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
}

// Leaves the device the way the HUD pass handed it over (HUD.RenderObjectiveBar's
// state): back-face culling, alpha test and straight alpha blending on, fog and
// lighting off, depth test on, stage 0 at the engine's texture * diffuse modulate.
void RestoreHudDeviceState() {
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_FOGENABLE, FALSE);
	LT.SRS(D3DRS_LIGHTING, FALSE);
	LT.SRS(D3DRS_ZENABLE, TRUE);
	LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	LT.SetModulate(0);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	LT.STS(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	LT.STS(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}

struct CeSbHudBatch {
	static constexpr int kMaxVerts = 3072;
	CeSbQuadVertex verts[kMaxVerts];
	int count;

	void Reset() { count = 0; }

	void Flush(LPDIRECT3DDEVICE9 dev) {
		if (dev && count >= 3) {
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(count / 3),
			                     verts, sizeof(CeSbQuadVertex));
		}
		count = 0;
	}

	void PushTri(LPDIRECT3DDEVICE9 dev, const CeSbQuadVertex &a,
	             const CeSbQuadVertex &b, const CeSbQuadVertex &c) {
		if (count + 3 > kMaxVerts) Flush(dev);
		verts[count++] = a;
		verts[count++] = b;
		verts[count++] = c;
	}

	void EmitRect(LPDIRECT3DDEVICE9 dev, float x, float y, float w, float h, unsigned col) {
		if (w <= 0.0f || h <= 0.0f) return;
		const CeSbQuadVertex v0 = {x,     y,     0.006f, 1.0f, col};
		const CeSbQuadVertex v1 = {x + w, y,     0.006f, 1.0f, col};
		const CeSbQuadVertex v2 = {x,     y + h, 0.006f, 1.0f, col};
		const CeSbQuadVertex v3 = {x + w, y + h, 0.006f, 1.0f, col};
		PushTri(dev, v0, v1, v2);
		PushTri(dev, v1, v3, v2);
	}

	void EmitNineSliceGlass(LPDIRECT3DDEVICE9 dev, const CeSandboxHudRect &rect,
	                        float radius, float inset, unsigned topCol, unsigned botCol) {
		const int kSegs = 8;
		const float rFill = (radius - inset > 1.0f) ? (radius - inset) : 1.0f;
		const float cx = rect.x + rect.w * 0.5f;
		const float cy = rect.y + rect.h * 0.5f;
		const float lx = rect.x + radius;
		const float ty = rect.y + radius;
		const float invH = rect.h > 1.0f ? (1.0f / rect.h) : 0.0f;

		float tlx[kSegs + 1], tly[kSegs + 1];
		for (int k = 0; k <= kSegs; ++k) {
			const float th = 3.14159265f + (1.57079633f * float(k) / float(kSegs));
			tlx[k] = lx + rFill * cosf(th);
			tly[k] = ty + rFill * sinf(th);
		}

		CeSbQuadVertex fan[1 + (kSegs + 1) * 4 + 1];
		int n = 0;
		fan[n++] = {cx, cy, 0.009f, 1.0f, LerpArgb(topCol, botCol, 0.5f)};
		auto emit = [&](float px, float py) {
			fan[n++] = {px, py, 0.009f, 1.0f, LerpArgb(topCol, botCol, (py - rect.y) * invH)};
		};
		for (int k = 0; k <= kSegs; ++k) emit(tlx[k], tly[k]);
		for (int k = kSegs; k >= 0; --k) emit(2.0f * cx - tlx[k], tly[k]);
		for (int k = 0; k <= kSegs; ++k) emit(2.0f * cx - tlx[k], 2.0f * cy - tly[k]);
		for (int k = kSegs; k >= 0; --k) emit(tlx[k], 2.0f * cy - tly[k]);
		fan[n++] = fan[1];

		for (int i = 1; i + 1 < n; ++i) {
			PushTri(dev, fan[0], fan[i], fan[i + 1]);
		}
	}

	void EmitNineSliceBracket(LPDIRECT3DDEVICE9 dev, const CeSandboxHudRect &rect,
	                          float radius, float glowPad, float strokeW,
	                          bool mirrorRight, float halfW, unsigned col) {
		const int kSegs = 8;
		const float cx = rect.x + rect.w * 0.5f;
		const float cy = rect.y + rect.h * 0.5f;
		const float lx = rect.x + radius;
		const float ty = rect.y + radius;
		const float coreHalf = strokeW * 0.5f;
		const float rMid = (radius - glowPad - coreHalf > 1.0f) ? (radius - glowPad - coreHalf) : 1.0f;
		const float bodySpan = (rect.w > 2.0f * radius) ? (rect.w - 2.0f * radius) : 0.0f;
		const float lipLen = (bodySpan * 0.14f < radius * 0.65f) ? (bodySpan * 0.14f) : (radius * 0.65f);

		struct SpinePt { float x, y, nx, ny, sw; };
		SpinePt pts[2 + (kSegs + 1) * 2];
		int ptCount = 0;
		if (lipLen > 1.0f) pts[ptCount++] = {lx + lipLen, ty - rMid, 0.0f, -1.0f, 0.40f};
		for (int k = kSegs; k >= 0; --k) {
			const float frac = float(k) / float(kSegs);
			const float th = 3.14159265f + (1.57079633f * frac);
			const float c = cosf(th), s = sinf(th);
			const float sw = 1.0f + 0.20f * sinf(frac * 3.14159265f);
			pts[ptCount++] = {lx + rMid * c, ty + rMid * s, c, s, sw};
		}
		for (int k = 0; k <= kSegs; ++k) {
			const float frac = float(k) / float(kSegs);
			const float th = 3.14159265f + (1.57079633f * frac);
			const float c = cosf(th), s = sinf(th);
			const float sw = 1.0f + 0.20f * sinf(frac * 3.14159265f);
			pts[ptCount++] = {lx + rMid * c, 2.0f * cy - (ty + rMid * s), c, -s, sw};
		}
		if (lipLen > 1.0f) pts[ptCount++] = {lx + lipLen, 2.0f * cy - (ty - rMid), 0.0f, 1.0f, 0.40f};

		CeSbQuadVertex strip[(2 + (kSegs + 1) * 2) * 2];
		const float minX = rect.x, maxX = rect.x + rect.w;
		const float minY = rect.y, maxY = rect.y + rect.h;
		auto clampPt = [&](float &px, float &py) {
			if (px < minX) px = minX;
			if (px > maxX) px = maxX;
			if (py < minY) py = minY;
			if (py > maxY) py = maxY;
		};
		for (int i = 0; i < ptCount; ++i) {
			float px = pts[i].x, py = pts[i].y;
			float nx = pts[i].nx, ny = pts[i].ny;
			if (mirrorRight) { px = 2.0f * cx - px; nx = -nx; }
			const float hw = halfW * pts[i].sw;
			float ox = px + nx * hw, oy = py + ny * hw;
			float ix = px - nx * hw, iy = py - ny * hw;
			clampPt(ox, oy);
			clampPt(ix, iy);
			strip[i * 2 + 0] = {ox, oy, 0.007f, 1.0f, col};
			strip[i * 2 + 1] = {ix, iy, 0.007f, 1.0f, col};
		}
		for (int i = 0; i + 1 < ptCount; ++i) {
			const CeSbQuadVertex &a0 = strip[i * 2 + 0];
			const CeSbQuadVertex &a1 = strip[i * 2 + 1];
			const CeSbQuadVertex &b0 = strip[(i + 1) * 2 + 0];
			const CeSbQuadVertex &b1 = strip[(i + 1) * 2 + 1];
			PushTri(dev, a0, a1, b0);
			PushTri(dev, a1, b1, b0);
		}
	}
};

CeSbHudBatch gHudBatch;

void DrawSafeHudTextScaled(CDXBitmapFont *font, float x, float y, unsigned colour,
                           const WCHAR *wide, float sx, float sy) {
	if (!font || !wide || !wide[0]) return;
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ZENABLE, FALSE);
	LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
	font->DrawTextWithShadow(x, y, colour, const_cast<WCHAR *>(wide), 0, 0.0f, sx, sy);
}

void DrawSafeHudText(CDXBitmapFont *font, float x, float y, unsigned colour,
                     const char *ascii, float scale, float maxW) {
	if (!font || !ascii || !ascii[0]) return;
	WCHAR wide[96] = {};
	size_t n = 0u;
	for (; ascii[n] && n + 1u < 96u; ++n) {
		const char ch = CeSandboxIsFontSmallSafeChar(ascii[n]) ? ascii[n] : ' ';
		wide[n] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
	}
	wide[n] = 0;
	SIZE ext = {0, 0};
	font->GetTextExtent(wide, &ext);
	float sx = scale;
	if (maxW > 8.0f && ext.cx > 0 && float(ext.cx) * sx > maxW) {
		sx = maxW / float(ext.cx);
		if (sx < scale * 0.55f) sx = scale * 0.55f;
	}
	DrawSafeHudTextScaled(font, x, y, colour, wide, sx, scale);
}

void DrawSafeHudTextCentered(CDXBitmapFont *font, float cx, float y, unsigned colour,
                             const char *ascii, float scale, float maxW) {
	if (!font || !ascii || !ascii[0]) return;
	WCHAR wide[96] = {};
	size_t n = 0u;
	for (; ascii[n] && n + 1u < 96u; ++n) {
		const char ch = CeSandboxIsFontSmallSafeChar(ascii[n]) ? ascii[n] : ' ';
		wide[n] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
	}
	wide[n] = 0;
	SIZE ext = {0, 0};
	font->GetTextExtent(wide, &ext);
	float sx = scale;
	if (maxW > 8.0f && ext.cx > 0 && float(ext.cx) * sx > maxW) {
		sx = maxW / float(ext.cx);
		if (sx < scale * 0.55f) sx = scale * 0.55f;
	}
	const float drawW = float(ext.cx) * sx;
	DrawSafeHudTextScaled(font, floorf(cx - drawW * 0.5f), y, colour, wide, sx, scale);
}

void DrawSafeHudTextRight(CDXBitmapFont *font, float rightX, float y, unsigned colour,
                          const char *ascii, float scale, float maxW) {
	if (!font || !ascii || !ascii[0]) return;
	WCHAR wide[96] = {};
	size_t n = 0u;
	for (; ascii[n] && n + 1u < 96u; ++n) {
		const char ch = CeSandboxIsFontSmallSafeChar(ascii[n]) ? ascii[n] : ' ';
		wide[n] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
	}
	wide[n] = 0;
	SIZE ext = {0, 0};
	font->GetTextExtent(wide, &ext);
	float sx = scale;
	if (maxW > 8.0f && ext.cx > 0 && float(ext.cx) * sx > maxW) {
		sx = maxW / float(ext.cx);
		if (sx < scale * 0.55f) sx = scale * 0.55f;
	}
	const float drawW = float(ext.cx) * sx;
	DrawSafeHudTextScaled(font, floorf(rightX - drawW), y, colour, wide, sx, scale);
}

// ---------------------------------------------------------------------------
// 3D Capture Node Beacons, Terrain-Hugging 28m Rings & Tactical Pedestals
// (Strictly D3DPT_TRIANGLELIST, zero per-frame HeightAt calls, D3DSBT_ALL guard)
// ---------------------------------------------------------------------------
DWORD MakeWorldArgb(float a, float r, float g, float b) {
	auto bclamp = [](float v) -> DWORD {
		if (v <= 0.0f) return 0u;
		if (v >= 255.0f) return 255u;
		const int iv = static_cast<int>(v + 0.5f);
		return iv <= 0 ? 0u : (iv >= 255 ? 255u : static_cast<DWORD>(iv));
	};
	return (bclamp(CeSandboxWorld::Clamp01(a) * 255.0f) << 24) |
	       (bclamp(CeSandboxWorld::Clamp01(r) * 255.0f) << 16) |
	       (bclamp(CeSandboxWorld::Clamp01(g) * 255.0f) << 8) |
	       bclamp(CeSandboxWorld::Clamp01(b) * 255.0f);
}

struct CeSbWorldBatch {
	static constexpr int kMaxVerts = 4096;
	CeSbWorldVertex verts[kMaxVerts];
	int count;

	void Reset() { count = 0; }

	void Flush(LPDIRECT3DDEVICE9 dev) {
		if (dev && count >= 3) {
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(count / 3),
			                     verts, sizeof(CeSbWorldVertex));
		}
		count = 0;
	}

	void PushQuad(LPDIRECT3DDEVICE9 dev,
	              const CeSbWorldVertex &a, const CeSbWorldVertex &b,
	              const CeSbWorldVertex &c, const CeSbWorldVertex &d) {
		if (count + 6 > kMaxVerts) Flush(dev);
		verts[count++] = a;
		verts[count++] = b;
		verts[count++] = c;
		verts[count++] = a;
		verts[count++] = c;
		verts[count++] = d;
	}

	void PushTri(LPDIRECT3DDEVICE9 dev,
	             const CeSbWorldVertex &a, const CeSbWorldVertex &b, const CeSbWorldVertex &c) {
		if (count + 3 > kMaxVerts) Flush(dev);
		verts[count++] = a;
		verts[count++] = b;
		verts[count++] = c;
	}
};

CeSbWorldBatch gWorldBatch;

void NodeFactionRgb(CeSandboxOwner owner, float ctrl, bool contested, float animT,
                    float &r, float &g, float &b, float &pulseMul) {
	if (owner == CE_SB_OWNER_FORSETI) {
		r = 0.16f; g = 0.86f; b = 1.00f;
	} else if (owner == CE_SB_OWNER_MUSPELL) {
		r = 1.00f; g = 0.34f; b = 0.14f;
	} else if (ctrl > 5.0f) {
		r = 0.52f; g = 0.90f; b = 0.94f;
	} else if (ctrl < -5.0f) {
		r = 1.00f; g = 0.56f; b = 0.28f;
	} else {
		r = 1.00f; g = 0.88f; b = 0.44f;
	}
	pulseMul = 1.0f;
	if (contested) {
		const float flash = 0.5f + 0.5f * std::sin(animT * 7.5f);
		r = r + (1.0f - r) * (0.48f * flash);
		g = g + (1.0f - g) * (0.48f * flash);
		b = b + (1.0f - b) * (0.48f * flash);
		pulseMul = 0.72f + 0.55f * flash;
	} else {
		const float breathe = 0.5f + 0.5f * std::sin(animT * 2.2f);
		pulseMul = 0.90f + 0.16f * breathe;
	}
}

void DrawCaptureNodeBeacons3D() {
	if (!gBeaconCache.ready) return;
	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	if (!dev) return;

	IDirect3DStateBlock9 *saved = EnsureBeaconStateBlock(dev);
	if (!saved || FAILED(saved->Capture())) return;

	D3DMATRIX world = {}, view = {}, proj = {};
	world._11 = world._22 = world._33 = world._44 = 1.0f;
	RENDERINFO.GetView(&view);
	RENDERINFO.GetProjection(&proj);

	const float zeroBias = 0.0f;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, &world);
	dev->SetTransform(D3DTS_VIEW, &view);
	dev->SetTransform(D3DTS_PROJECTION, &proj);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD *>(&zeroBias));
	dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD *>(&zeroBias));
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);

	// Pass 1: Opaque octagonal tactical relay emitter base pedestals & 8 perimeter marker posts
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	gWorldBatch.Reset();

	for (unsigned n = 0; n < CeSandboxWorld::kCaptureNodeCount; ++n) {
		const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(n);
		const float gz = gBeaconCache.centerZ[n];
		const CeSandboxOwner owner = gDirector.NodeOwner(n);
		const float ctrl = gDirector.NodeControl(n);
		const bool contested = gDirector.NodeContested(n);
		float r, g, b, pulseMul;
		NodeFactionRgb(owner, ctrl, contested, gWorldAnimTime + float(n) * 0.8f, r, g, b, pulseMul);

		const DWORD colSlateBot = 0xff28323cu;
		const DWORD colSlateTop = 0xff4c5864u;
		const DWORD colTrim = MakeWorldArgb(1.0f, r, g, b);
		const unsigned sides = 8u;
		const float rBase = 3.4f;
		const float rTop = 2.4f;
		const float hPed = 1.35f;
		const float zBot = gz + 0.4f;
		const float zTop = gz - hPed;

		for (unsigned k = 0; k < sides; ++k) {
			const float a0 = float(k) * (6.283185307f / float(sides));
			const float a1 = float((k + 1u) % sides) * (6.283185307f / float(sides));
			const float c0 = std::cos(a0), s0 = std::sin(a0);
			const float c1 = std::cos(a1), s1 = std::sin(a1);
			// Sloped metallic plinth sides
			gWorldBatch.PushQuad(dev,
				{ns.x + c0 * rBase, ns.y + s0 * rBase, zBot, colSlateBot},
				{ns.x + c1 * rBase, ns.y + s1 * rBase, zBot, colSlateBot},
				{ns.x + c1 * rTop,  ns.y + s1 * rTop,  zTop, colSlateTop},
				{ns.x + c0 * rTop,  ns.y + s0 * rTop,  zTop, colSlateTop});
			// Glowing faction-colored collar ring at pedestal crown
			gWorldBatch.PushQuad(dev,
				{ns.x + c0 * (rTop + 0.12f), ns.y + s0 * (rTop + 0.12f), zTop + 0.22f, colTrim},
				{ns.x + c1 * (rTop + 0.12f), ns.y + s1 * (rTop + 0.12f), zTop + 0.22f, colTrim},
				{ns.x + c1 * (rTop + 0.12f), ns.y + s1 * (rTop + 0.12f), zTop - 0.12f, colTrim},
				{ns.x + c0 * (rTop + 0.12f), ns.y + s0 * (rTop + 0.12f), zTop - 0.12f, colTrim});
			// Top deck cap
			gWorldBatch.PushTri(dev,
				{ns.x, ns.y, zTop, colTrim},
				{ns.x + c0 * rTop, ns.y + s0 * rTop, zTop, colSlateTop},
				{ns.x + c1 * rTop, ns.y + s1 * rTop, zTop, colSlateTop});
		}

		// 8 perimeter boundary marker pylons spaced around the 28m ring
		for (unsigned p = 0; p < 8u; ++p) {
			const unsigned seg = (p * kBeaconRingSegs) / 8u;
			const float px = gBeaconCache.ringX[n][seg];
			const float py = gBeaconCache.ringY[n][seg];
			const float pz = gBeaconCache.ringZ[n][seg];
			const float pw = 0.35f;
			const float ph = 2.6f;
			gWorldBatch.PushQuad(dev,
				{px - pw, py, pz + 0.3f, colSlateBot},
				{px + pw, py, pz + 0.3f, colSlateBot},
				{px + pw * 0.65f, py, pz - ph, colTrim},
				{px - pw * 0.65f, py, pz - ph, colTrim});
			gWorldBatch.PushQuad(dev,
				{px, py - pw, pz + 0.3f, colSlateBot},
				{px, py + pw, pz + 0.3f, colSlateBot},
				{px, py + pw * 0.65f, pz - ph, colTrim},
				{px, py - pw * 0.65f, pz - ph, colTrim});
		}
	}
	gWorldBatch.Flush(dev);

	// Pass 2: Alpha-blended crisp 28m terrain-hugging capture ground ring & control progress sweep
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	gWorldBatch.Reset();

	for (unsigned n = 0; n < CeSandboxWorld::kCaptureNodeCount; ++n) {
		const CeSandboxOwner owner = gDirector.NodeOwner(n);
		const float ctrl = gDirector.NodeControl(n);
		const bool contested = gDirector.NodeContested(n);
		float r, g, b, pulseMul;
		NodeFactionRgb(owner, ctrl, contested, gWorldAnimTime + float(n) * 0.8f, r, g, b, pulseMul);

		const float ringAlpha = CeSandboxWorld::Clamp01(0.72f * pulseMul);
		const DWORD colRing = MakeWorldArgb(ringAlpha, r, g, b);
		const DWORD colRingEdge = MakeWorldArgb(ringAlpha * 0.85f, 1.0f, 1.0f, 1.0f);
		const float lift = 0.38f; // 38 cm above terrain -> zero Z-fighting

		for (unsigned i = 0; i < kBeaconRingSegs; ++i) {
			const unsigned j = i + 1u;
			gWorldBatch.PushQuad(dev,
				{gBeaconCache.innerX[n][i], gBeaconCache.innerY[n][i], gBeaconCache.innerZ[n][i] - lift, colRing},
				{gBeaconCache.outerX[n][i], gBeaconCache.outerY[n][i], gBeaconCache.outerZ[n][i] - lift, colRingEdge},
				{gBeaconCache.outerX[n][j], gBeaconCache.outerY[n][j], gBeaconCache.outerZ[n][j] - lift, colRingEdge},
				{gBeaconCache.innerX[n][j], gBeaconCache.innerY[n][j], gBeaconCache.innerZ[n][j] - lift, colRing});
		}

		// Inner control-progress sweep arc showing live capture fill right on the terrain
		const float fillFrac = CeSandboxWorld::Clamp01(std::fabs(ctrl) * 0.01f);
		const unsigned fillSegs = static_cast<unsigned>(fillFrac * static_cast<float>(kBeaconRingSegs) + 0.5f);
		if (fillSegs > 0u) {
			const float pr = (ctrl >= 0.0f) ? 0.22f : 1.00f;
			const float pg = (ctrl >= 0.0f) ? 0.90f : 0.36f;
			const float pb = (ctrl >= 0.0f) ? 1.00f : 0.16f;
			const DWORD colProg = MakeWorldArgb(0.65f, pr, pg, pb);
			const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(n);
			for (unsigned i = 0; i < fillSegs && i < kBeaconRingSegs; ++i) {
				const unsigned j = i + 1u;
				const float ix0 = ns.x + (gBeaconCache.innerX[n][i] - ns.x) * 0.91f;
				const float iy0 = ns.y + (gBeaconCache.innerY[n][i] - ns.y) * 0.91f;
				const float ix1 = ns.x + (gBeaconCache.innerX[n][j] - ns.x) * 0.91f;
				const float iy1 = ns.y + (gBeaconCache.innerY[n][j] - ns.y) * 0.91f;
				const float z0 = gBeaconCache.innerZ[n][i] - (lift + 0.08f);
				const float z1 = gBeaconCache.innerZ[n][j] - (lift + 0.08f);
				gWorldBatch.PushQuad(dev,
					{ix0, iy0, z0, colProg},
					{gBeaconCache.innerX[n][i], gBeaconCache.innerY[n][i], z0, colProg},
					{gBeaconCache.innerX[n][j], gBeaconCache.innerY[n][j], z1, colProg},
					{ix1, iy1, z1, colProg});
			}
		}

		// Daylight-readable alpha-blended core beacon column (reads vividly against bright blue sky
		// BEFORE the additive glow sheath layers on top in Pass 3).
		{
			const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(n);
			const float gz = gBeaconCache.centerZ[n];
			const unsigned hexSides = 6u;
			const float zBase = gz - 1.15f;
			const float coreR = 0.85f;
			const DWORD solidBot = MakeWorldArgb(0.55f * pulseMul, r * 0.90f, g * 0.90f, b * 0.90f);
			const DWORD solidMid = MakeWorldArgb(0.32f * pulseMul, r * 0.85f, g * 0.85f, b * 0.85f);
			const DWORD solidTop = MakeWorldArgb(0.0f, r, g, b);
			for (unsigned k = 0; k < hexSides; ++k) {
				const float a0 = float(k) * (6.283185307f / float(hexSides)) + gWorldAnimTime * 0.35f;
				const float a1 = float((k + 1u) % hexSides) * (6.283185307f / float(hexSides)) + gWorldAnimTime * 0.35f;
				const float c0 = std::cos(a0), s0 = std::sin(a0);
				const float c1 = std::cos(a1), s1 = std::sin(a1);
				gWorldBatch.PushQuad(dev,
					{ns.x + c0 * coreR, ns.y + s0 * coreR, zBase, solidBot},
					{ns.x + c1 * coreR, ns.y + s1 * coreR, zBase, solidBot},
					{ns.x + c1 * (coreR * 0.80f), ns.y + s1 * (coreR * 0.80f), zBase - 42.0f, solidMid},
					{ns.x + c0 * (coreR * 0.80f), ns.y + s0 * (coreR * 0.80f), zBase - 42.0f, solidMid});
				gWorldBatch.PushQuad(dev,
					{ns.x + c0 * (coreR * 0.80f), ns.y + s0 * (coreR * 0.80f), zBase - 42.0f, solidMid},
					{ns.x + c1 * (coreR * 0.80f), ns.y + s1 * (coreR * 0.80f), zBase - 42.0f, solidMid},
					{ns.x + c1 * (coreR * 0.45f), ns.y + s1 * (coreR * 0.45f), zBase - 84.0f, solidTop},
					{ns.x + c0 * (coreR * 0.45f), ns.y + s0 * (coreR * 0.45f), zBase - 84.0f, solidTop});
			}
		}
	}
	gWorldBatch.Flush(dev);

	// Pass 3: Additive glowing vertical beacon pillars (95m sky columns) + 2.4m perimeter curtain
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
	gWorldBatch.Reset();

	for (unsigned n = 0; n < CeSandboxWorld::kCaptureNodeCount; ++n) {
		const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(n);
		const float gz = gBeaconCache.centerZ[n];
		const CeSandboxOwner owner = gDirector.NodeOwner(n);
		const float ctrl = gDirector.NodeControl(n);
		const bool contested = gDirector.NodeContested(n);
		float r, g, b, pulseMul;
		NodeFactionRgb(owner, ctrl, contested, gWorldAnimTime + float(n) * 0.8f, r, g, b, pulseMul);

		// Perimeter vertical luminous curtain around the 28m ring (visible from ground & air!)
		const DWORD curtBot = MakeWorldArgb(0.42f * pulseMul, r, g, b);
		const DWORD curtTop = MakeWorldArgb(0.0f, r, g, b);
		for (unsigned i = 0; i < kBeaconRingSegs; ++i) {
			const unsigned j = i + 1u;
			gWorldBatch.PushQuad(dev,
				{gBeaconCache.ringX[n][i], gBeaconCache.ringY[n][i], gBeaconCache.ringZ[n][i] - 0.15f, curtBot},
				{gBeaconCache.ringX[n][j], gBeaconCache.ringY[n][j], gBeaconCache.ringZ[n][j] - 0.15f, curtBot},
				{gBeaconCache.ringX[n][j], gBeaconCache.ringY[n][j], gBeaconCache.ringZ[n][j] - 2.65f, curtTop},
				{gBeaconCache.ringX[n][i], gBeaconCache.ringY[n][i], gBeaconCache.ringZ[n][i] - 2.65f, curtTop});
		}

		// Tall glowing vertical beacon pillar: bright inner core (95m) + wide outer aura sheath (72m)
		const unsigned hexSides = 6u;
		const float zBase = gz - 1.15f;
		const float coreH = 95.0f;
		const float auraH = 72.0f;
		const float coreR = 1.15f;
		const float auraR = 2.65f;
		const DWORD coreBot = MakeWorldArgb(0.86f * pulseMul, 0.45f + 0.55f * r, 0.45f + 0.55f * g, 0.45f + 0.55f * b);
		const DWORD coreMid = MakeWorldArgb(0.48f * pulseMul, r, g, b);
		const DWORD coreTop = MakeWorldArgb(0.0f, r, g, b);
		const DWORD auraBot = MakeWorldArgb(0.36f * pulseMul, r, g, b);
		const DWORD auraTop = MakeWorldArgb(0.0f, r, g, b);

		for (unsigned k = 0; k < hexSides; ++k) {
			const float a0 = float(k) * (6.283185307f / float(hexSides)) + gWorldAnimTime * 0.35f;
			const float a1 = float((k + 1u) % hexSides) * (6.283185307f / float(hexSides)) + gWorldAnimTime * 0.35f;
			const float c0 = std::cos(a0), s0 = std::sin(a0);
			const float c1 = std::cos(a1), s1 = std::sin(a1);
			// Lower bright half of core (0..38m)
			gWorldBatch.PushQuad(dev,
				{ns.x + c0 * coreR, ns.y + s0 * coreR, zBase, coreBot},
				{ns.x + c1 * coreR, ns.y + s1 * coreR, zBase, coreBot},
				{ns.x + c1 * (coreR * 0.85f), ns.y + s1 * (coreR * 0.85f), zBase - 38.0f, coreMid},
				{ns.x + c0 * (coreR * 0.85f), ns.y + s0 * (coreR * 0.85f), zBase - 38.0f, coreMid});
			// Upper tapering beam (38..95m)
			gWorldBatch.PushQuad(dev,
				{ns.x + c0 * (coreR * 0.85f), ns.y + s0 * (coreR * 0.85f), zBase - 38.0f, coreMid},
				{ns.x + c1 * (coreR * 0.85f), ns.y + s1 * (coreR * 0.85f), zBase - 38.0f, coreMid},
				{ns.x + c1 * (coreR * 0.55f), ns.y + s1 * (coreR * 0.55f), zBase - coreH, coreTop},
				{ns.x + c0 * (coreR * 0.55f), ns.y + s0 * (coreR * 0.55f), zBase - coreH, coreTop});
			// Outer volumetric aura sheath (0..72m)
			gWorldBatch.PushQuad(dev,
				{ns.x + c0 * auraR, ns.y + s0 * auraR, zBase, auraBot},
				{ns.x + c1 * auraR, ns.y + s1 * auraR, zBase, auraBot},
				{ns.x + c1 * (auraR * 0.70f), ns.y + s1 * (auraR * 0.70f), zBase - auraH, auraTop},
				{ns.x + c0 * (auraR * 0.70f), ns.y + s0 * (auraR * 0.70f), zBase - auraH, auraTop});
		}
	}
	gWorldBatch.Flush(dev);

	saved->Apply();
	LT.InvalidateAllStates();
	RENDERINFO.mWorldChanged = true;
	RENDERINFO.mViewChanged = true;
	RENDERINFO.mProjectionChanged = true;
	RENDERINFO.mFogStartChanged = true;
	RENDERINFO.mFogEndChanged = true;
	RENDERINFO.mFogDensityChanged = true;
	RENDERINFO.mFVFChanged = true;
	RENDERINFO.Apply();
}

// ---------------------------------------------------------------------------
// Live Sandbox Toybox Spawn Palette Actions (F7 / [ / ] / 1-8)
// ---------------------------------------------------------------------------
void PickSafeDrySpawnNearPlayer(float forwardDist, float sideOffset, int fallbackAllegiance,
                                float &outX, float &outY, float &outZ) {
	float px, py, pz, fx, fy;
	ReadPlayerPosAndForward(px, py, pz, fx, fy);
	const float flen = std::sqrt(fx * fx + fy * fy);
	if (flen > 1e-4f) { fx /= flen; fy /= flen; } else { fx = 0.707f; fy = 0.707f; }
	const float rx = fy;
	const float ry = -fx;
	float sx = px + fx * forwardDist + rx * sideOffset;
	float sy = py + fy * forwardDist + ry * sideOffset;
	CeSandboxClampToyboxSpawnXY(sx, sy);
	float sz = CeSandboxWorld::HeightAt(sx, sy);
	// Never spawn ground units underwater in the SE coastal strait: fall back to HQ staging pad.
	if (sz >= CeSandboxWorld::kWaterLevel - 2.0f) {
		sx = (fallbackAllegiance == CeSandboxWorld::kAllegianceForseti)
		         ? (CeSandboxWorld::kForsetiHqX + 24.0f)
		         : (CeSandboxWorld::kMuspellHqX - 24.0f);
		sy = (fallbackAllegiance == CeSandboxWorld::kAllegianceForseti)
		         ? (CeSandboxWorld::kForsetiHqY + 22.0f)
		         : (CeSandboxWorld::kMuspellHqY - 22.0f);
		sz = CeSandboxWorld::HeightAt(sx, sy);
	}
	outX = sx;
	outY = sy;
	outZ = sz;
}

void ExecuteToyboxAction(int action) {
	using namespace CeSandboxWorld;
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return;
	gOnboardRemainSec = 0.0f;

	auto toyboxHasCapRoom = [](int needUnits) -> bool {
		int live = 0;
		ListIterator<CUnit> it(&WORLD.GetUnitNB());
		for (CUnit *u = it.First(); u; u = it.Next()) {
			if (!u || u->IsA(THING_TYPE_COMPONENT) || u->IsDying() || u->IsShuttingDown()) continue;
			++live;
		}
		const int capLimit = gDirector.Config().targetUnitCap + 12;
		return (live + needUnits) <= capLimit;
	};

	float objX = 256.0f, objY = 256.0f, objZ = kValleyFloorZ;
	switch (action) {
	case CE_SB_TOY_FORSETI_TANKS: {
		if (!toyboxHasCapRoom(4)) {
			gDirector.ShowCustomBanner("TOYBOX: UNIT CAP REACHED - WAIT FOR SPACE", 3.5f, CE_SB_TONE_NEUTRAL);
			break;
		}
		float sx, sy, sz, sx2, sy2, sz2;
		PickSafeDrySpawnNearPlayer(32.0f, 10.0f, kAllegianceForseti, sx, sy, sz);
		PickSafeDrySpawnNearPlayer(32.0f, -10.0f, kAllegianceForseti, sx2, sy2, sz2);
		gDirector.QueryObjectivePosition(kAllegianceForseti, objX, objY, objZ, 0u);
		const float yaw = std::atan2(-(objX - sx), objY - sy);
		const bool a = SpawnSandboxUnit({kUnitBroadsword, kAllegianceForseti, CE_SB_ROLE_LINE,
		                                 sx, sy, sz, yaw, objX, objY, objZ, false, false, 2});
		const bool b = SpawnSandboxUnit({kUnitSabre, kAllegianceForseti, CE_SB_ROLE_LINE,
		                                 sx2, sy2, sz2, yaw, objX, objY, objZ, false, false, 2});
		gDirector.ShowCustomBanner((a || b) ? "TOYBOX: FORSETI TANK PLATOON DEPLOYED"
		                                    : "TOYBOX: UNIT HEAP BUSY",
		                           4.0f, CE_SB_TONE_FORSETI);
		break;
	}
	case CE_SB_TOY_MUSPELL_TANKS: {
		if (!toyboxHasCapRoom(4)) {
			gDirector.ShowCustomBanner("TOYBOX: UNIT CAP REACHED - WAIT FOR SPACE", 3.5f, CE_SB_TONE_NEUTRAL);
			break;
		}
		float sx, sy, sz, sx2, sy2, sz2;
		PickSafeDrySpawnNearPlayer(72.0f, -10.0f, kAllegianceMuspell, sx, sy, sz);
		PickSafeDrySpawnNearPlayer(72.0f, 10.0f, kAllegianceMuspell, sx2, sy2, sz2);
		gDirector.QueryObjectivePosition(kAllegianceMuspell, objX, objY, objZ, 0u);
		const float yaw = std::atan2(-(objX - sx), objY - sy);
		const bool a = SpawnSandboxUnit({kUnitHeavyGunTank, kAllegianceMuspell, CE_SB_ROLE_LINE,
		                                 sx, sy, sz, yaw, objX, objY, objZ, false, false, 2});
		const bool b = SpawnSandboxUnit({kUnitHeavyMech, kAllegianceMuspell, CE_SB_ROLE_LINE,
		                                 sx2, sy2, sz2, yaw, objX, objY, objZ, false, false, 2});
		gDirector.ShowCustomBanner((a || b) ? "TOYBOX: MUSPELL ARMOR PLATOON DEPLOYED"
		                                    : "TOYBOX: UNIT HEAP BUSY",
		                           4.0f, CE_SB_TONE_MUSPELL);
		break;
	}
	case CE_SB_TOY_FORSETI_AIR: {
		if (!toyboxHasCapRoom(2)) {
			gDirector.ShowCustomBanner("TOYBOX: UNIT CAP REACHED - WAIT FOR SPACE", 3.5f, CE_SB_TONE_NEUTRAL);
			break;
		}
		float sx, sy, sz, sx2, sy2, sz2;
		PickSafeDrySpawnNearPlayer(26.0f, -14.0f, kAllegianceForseti, sx, sy, sz);
		PickSafeDrySpawnNearPlayer(26.0f, 14.0f, kAllegianceForseti, sx2, sy2, sz2);
		gDirector.QueryObjectivePosition(kAllegianceForseti, objX, objY, objZ, 0u);
		const float yaw = std::atan2(-(objX - sx), objY - sy);
		const bool a = SpawnSandboxUnit({kUnitVenom, kAllegianceForseti, CE_SB_ROLE_AIR,
		                                 sx, sy, -48.0f, yaw, objX, objY, -46.0f, false, false, 1});
		const bool b = SpawnSandboxUnit({kUnitWildcatJason, kAllegianceForseti, CE_SB_ROLE_AIR,
		                                 sx2, sy2, -52.0f, yaw, objX, objY, -50.0f, false, false, 1});
		gDirector.ShowCustomBanner((a || b) ? "TOYBOX: FORSETI AIR WING SCRAMBLED"
		                                    : "TOYBOX: UNIT HEAP BUSY",
		                           4.0f, CE_SB_TONE_FORSETI);
		break;
	}
	case CE_SB_TOY_MUSPELL_AIR: {
		if (!toyboxHasCapRoom(2)) {
			gDirector.ShowCustomBanner("TOYBOX: UNIT CAP REACHED - WAIT FOR SPACE", 3.5f, CE_SB_TONE_NEUTRAL);
			break;
		}
		float sx, sy, sz, sx2, sy2, sz2;
		PickSafeDrySpawnNearPlayer(84.0f, 14.0f, kAllegianceMuspell, sx, sy, sz);
		PickSafeDrySpawnNearPlayer(84.0f, -14.0f, kAllegianceMuspell, sx2, sy2, sz2);
		gDirector.QueryObjectivePosition(kAllegianceMuspell, objX, objY, objZ, 0u);
		const float yaw = std::atan2(-(objX - sx), objY - sy);
		const bool a = SpawnSandboxUnit({kUnitMuspellFighter, kAllegianceMuspell, CE_SB_ROLE_AIR,
		                                 sx, sy, -48.0f, yaw, objX, objY, -48.0f, false, false, 1});
		const bool b = SpawnSandboxUnit({kUnitMuspellAdvFighter, kAllegianceMuspell, CE_SB_ROLE_AIR,
		                                 sx2, sy2, -52.0f, yaw, objX, objY, -52.0f, false, false, 1});
		gDirector.ShowCustomBanner((a || b) ? "TOYBOX: MUSPELL AIR WING INBOUND"
		                                    : "TOYBOX: UNIT HEAP BUSY",
		                           4.0f, CE_SB_TONE_MUSPELL);
		break;
	}
	case CE_SB_TOY_NAVAL_CLASH: {
		if (!toyboxHasCapRoom(2)) {
			gDirector.ShowCustomBanner("TOYBOX: UNIT CAP REACHED - WAIT FOR SPACE", 3.5f, CE_SB_TONE_NEUTRAL);
			break;
		}
		CeSandboxStepOutput esc = {};
		gDirector.TriggerNavalEscalationNow(esc, PortCeLivingSandboxVenturerReady());
		int deployed = 0;
		for (int i = 0; i < esc.spawnCount; ++i) {
			if (SpawnSandboxUnit(esc.spawns[i])) ++deployed;
		}
		if (deployed == 0) {
			// Flagships already alive: stagger fresh escort duel across the SE strait!
			const unsigned seq = gNavalToyboxSeq++;
			const float dy = float(static_cast<int>(seq % 4u) - 1) * 18.0f;
			const float dx = float(static_cast<int>((seq / 4u) % 2u)) * 16.0f;
			if (SpawnSandboxUnit({kUnitMarshall, kAllegianceForseti, CE_SB_ROLE_NAVAL,
			                      356.0f + dx, 112.0f + dy, kWaterLevel, -1.35f,
			                      424.0f, 140.0f + dy, kWaterLevel, false, true, 1}))
				++deployed;
			if (SpawnSandboxUnit({kUnitManticore, kAllegianceMuspell, CE_SB_ROLE_NAVAL,
			                      442.0f - dx, 158.0f - dy * 0.5f, kWaterLevel, 1.85f,
			                      366.0f, 126.0f + dy * 0.5f, kWaterLevel, false, true, 1}))
				++deployed;
			if (deployed > 0) {
				gDirector.ShowCustomBanner("TOYBOX: NAVAL CLASH TRIGGERED IN STRAIT", 5.0f, CE_SB_TONE_NAVAL);
			}
		}
		break;
	}
	case CE_SB_TOY_TOGGLE_WAVES:
		gDirector.ToggleWavesPaused();
		break;
	case CE_SB_TOY_CYCLE_LIGHTING: {
		const int nextMode = (PortCeLivingSandboxGetLightingMode() + 1) % kLightModeCount;
		PortCeLivingSandboxSetLightingMode(nextMode);
		char msg[64] = {};
		std::snprintf(msg, sizeof(msg), "LIGHTING: %s", GetLightingPreset(nextMode).name);
		gDirector.ShowCustomBanner(msg, 4.0f, CE_SB_TONE_NEUTRAL);
		break;
	}
	case CE_SB_TOY_REPAIR_PLAYER: {
		CPlayer *p0 = GAME.GetPlayer(0);
		if (CBattleEngine *be = p0 ? p0->GetBattleEngine() : NULL) {
			const float maxLife = be->GetMaxLife();
			if (maxLife > 0.0f) be->mLife = maxLife;
			if (be->mMaxShields > 0.0f) be->mShields = be->mMaxShields;
			const float maxEnergy = be->GetMaxEnergy();
			if (maxEnergy > 0.0f) be->mEnergy = maxEnergy;
			be->Rearm(1.0f);
		}
		if (CUnit *driven = ResolveLiveDrivenUnit()) {
			const float maxLife = driven->GetMaxLife();
			if (maxLife > 0.0f) driven->mLife = maxLife;
			if (driven->mMaxShields > 0.0f) driven->mShields = driven->mMaxShields;
		}
		gDirector.ShowCustomBanner("PLAYER REPAIRED AND REARMED", 3.5f, CE_SB_TONE_FORSETI);
		break;
	}
	default:
		break;
	}
}

void DrainPendingToyboxActions() {
	if (gPendingContinueEndless) {
		gPendingContinueEndless = false;
		gDirector.ContinueEndless();
	}
	const unsigned count = gPendingToyboxCount;
	gPendingToyboxCount = 0u;
	for (unsigned i = 0u; i < count; ++i) {
		ExecuteToyboxAction(gPendingToyboxActions[i]);
	}
}

} // namespace

extern "C" void PortCeLivingSandboxSetMessage(const char *message) {
	SetRefusal(message);
}

extern "C" bool PortCeLivingSandboxBegin(void) {
	gLoadRefused = false;
	gPendingNotice = false;
	gNotice = NULL;
	if (!CanBeginSession()) {
		SetRefusal("Close other special modes before starting Living Sandbox.");
		PortSessionLog(PORT_SESSION_GAME, false, "living sandbox refused: another mode or fence active");
		return false;
	}
	if (CeModeBegin(CE_MODE_LIVING_SANDBOX) != CE_MODE_BEGUN) {
		SetRefusal("Close other special modes before starting Living Sandbox.");
		PortSessionLog(PORT_SESSION_GAME, false, "living sandbox refused: mode conflict");
		return false;
	}
	if (!PortCeLivingSandboxPreflightAndBuildWorld()) {
		CeModeEnd(CE_MODE_LIVING_SANDBOX);
		return false;
	}
	CaptureCareerSnapshot();
	CeCareerSnapshotAcquire(CE_MODE_LIVING_SANDBOX, gCareerSnapshot, sizeof(CCareer));
	gArmed = true;
	gP0StasisApplied = false;
	gRespawnShieldRemainSec = 0.0f;
	gLastRecallEventTime = -1000.0f;
	gDirectorTickAccumSec = 0.0f;
	gToyboxOpen = false;
	gToyboxSelected = 0;
	gOnboardRemainSec = 0.0f;
	gOnboardingShownOnce = false;
	gWorldAnimTime = 0.0f;
	gNavalToyboxSeq = 0u;
	ClearPendingToyboxActions();
	gBeaconCache.ready = false;
	gPlatoons.Clear();
	ResetStripClocks();
	CeSandboxProfileSetNonCampaignSession(true);
	gDirector.Arm(BuildRuntimeConfig());
	return true;
}

extern "C" bool PortCeLivingSandboxActive(void) {
	return gArmed && PortCeLayer() && PortCeMenus() && !GAME.IsMultiplayer();
}

extern "C" bool PortCeLivingSandboxNodeInfo(int idx, float *x, float *y,
                                            float *control, int *owner, const char **name) {
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return false;
	return gDirector.QueryNodeInfo(idx, x, y, control, owner, name);
}

extern "C" void PortCeLivingSandboxInvalidateStateBlock(void) {
	ReleaseBeaconStateBlock();
}

extern "C" void PortCeLivingSandboxCancel(void) {
	gArmed = false;
	gLoadRefused = false;
	gP0StasisApplied = false;
	gRespawnShieldRemainSec = 0.0f;
	gLastRecallEventTime = -1000.0f;
	gDirectorTickAccumSec = 0.0f;
	gToyboxOpen = false;
	gToyboxSelected = 0;
	gOnboardRemainSec = 0.0f;
	gOnboardingShownOnce = false;
	gWorldAnimTime = 0.0f;
	gNavalToyboxSeq = 0u;
	ClearPendingToyboxActions();
	gBeaconCache.ready = false;
	ReleaseBeaconStateBlock();
	CeSandboxProfileSetNonCampaignSession(false);
#ifdef CE_SANDBOX_HAS_CITADEL
	CeSanctuaryCitadel::RuntimeShutdown();
#endif
	ClearCareerSnapshot();
	CeModeEnd(CE_MODE_LIVING_SANDBOX);
	gDirector.Reset();
	gPlatoons.Clear();
	ResetStripClocks();
	PortCeLivingSandboxDropWorld();
}

extern "C" const char *PortCeLivingSandboxMessage(void) {
	return gMessage;
}

extern "C" bool PortCeLivingSandboxLoadRefused(void) {
	if (!gArmed) return false;
	gLoadRefused = true;
	gNotice = gMessage;
	gPendingNotice = true;
	PortSessionLog(PORT_SESSION_GAME, true, "living sandbox load refused cleanly: %s", gMessage);
	return true;
}

extern "C" bool PortCeLivingSandboxTakeReturn(void) {
	if (!gArmed) return false;
	const bool hadNotice = gLoadRefused && gNotice != NULL;
	const char *savedNotice = gNotice;
	PortCeLivingSandboxCancel();
	if (hadNotice) {
		gNotice = savedNotice;
		gPendingNotice = true;
	}
	return true;
}

extern "C" bool PortCeLivingSandboxTakeNotice(const char **sentence) {
	if (sentence) *sentence = NULL;
	if (!gPendingNotice) return false;
	gPendingNotice = false;
	if (sentence) *sentence = gNotice;
	gNotice = NULL;
	return true;
}

extern "C" int PortCeLivingSandboxBeInStasis(const void *be) {
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning() || !be) return 0;
	CPlayer *p0 = GAME.GetPlayer(0);
	if (!p0 || static_cast<const void *>(p0->GetBattleEngine()) != be) return 0;
	return (gP0StasisApplied || IsP0DrivingOtherUnit()) ? 1 : 0;
}

extern "C" bool PortCeLivingSandboxRescuePlayer(int playerNumber) {
	if (!PortCeLivingSandboxActive() || playerNumber != 1) return false;
	CPlayer *p0 = GAME.GetPlayer(0);
	CBattleEngine *be = p0 ? p0->GetBattleEngine() : NULL;
	if (!be) return false;
	if (CCONTROLLER *controller = GAME.GetController(playerNumber - 1)) {
		controller->SetVibration(0, playerNumber - 1);
	}
	be->SetFlags(static_cast<short>(be->GetFlags() & ~TF_DYING));
	const bool drivingOther = IsP0DrivingOtherUnit();
	if (!drivingOther) {
		if (gP0StasisApplied) {
			be->SetVulnerable(TRUE);
			gP0StasisApplied = false;
		}
		gDirector.SetP0StasisActive(false);
	}
	RecallP0ToFrontlineNode(be);
	if (!drivingOther) {
		p0->GotoControlView();
	}
	return true;
}

extern "C" void PortCeLivingSandboxLevelBegin(int level) {
	if (!PortCeLivingSandboxActive() || level != CeSandboxWorld::kArchiveLevel)
		return;
	gP0StasisApplied = false;
	gRespawnShieldRemainSec = 0.0f;
	gLastRecallEventTime = -1000.0f;
	gDirectorTickAccumSec = 0.0f;
	gToyboxOpen = false;
	gToyboxSelected = 0;
	if (!gOnboardingShownOnce) {
		gOnboardRemainSec = 15.0f;
		gOnboardingShownOnce = true;
	} else {
		gOnboardRemainSec = 0.0f;
	}
	gWorldAnimTime = 0.0f;
	gNavalToyboxSeq = 0u;
	ClearPendingToyboxActions();
	const CeSandboxDirectorConfig cfg = BuildRuntimeConfig();
	gDirector.BeginLevel(cfg);
	gPlatoons.Clear();
	ResetStripClocks();
	BuildBeaconRingCache();

#ifdef CE_SANDBOX_HAS_CITADEL
	CeSanctuaryCitadel::RuntimeInit(CeSandboxWorld::kCitadelFloorZ);
#endif

	// Register initial world units, strip any factory spawners on HQ cores so
	// the 2 Hz CE director owns 100% of reinforcement pacing and heap budgets,
	// and dispatch immediate opening air/naval orders so combat begins on tick 1.
	unsigned openingAirLane = 0u;
	{
	CeEntityWorldLookupScope initLookupScope;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *u = it.First(); u; u = it.Next()) {
		if (!u || !u->GetUnitData() || !u->GetUnitData()->mName) continue;
		if (u->IsA(THING_TYPE_BATTLE_ENGINE) || u->IsA(THING_TYPE_COMPONENT)) continue;
		const char *def = u->GetUnitData()->mName;
		if (CeSandboxWorld::StrEqualsIgnoreCase(def, CeSandboxWorld::kUnitForsetiHq) ||
		    CeSandboxWorld::StrEqualsIgnoreCase(def, CeSandboxWorld::kUnitMuspellHq)) {
			u->ClearSpawners();
		}
		const CeEntityHandle h = CeEntityHandleFor(u);
		if (h == kCeEntityHandleInvalid) continue;
		const FVector pos = u->GetPos();
		const int alleg = static_cast<int>(u->GetAllegiance());
		gDirector.OnUnitSpawn(h, def, alleg, pos.X, pos.Y, u->GetLife());
		const CeSandboxUnitRole role = CeSandboxDirector::RoleForUnit(def);
		if (role == CE_SB_ROLE_AIR) {
			float ox = 256.0f, oy = 256.0f, oz = -48.0f;
			gDirector.QueryObjectivePosition(alleg, ox, oy, oz, openingAirLane++);
			u->GoToPoint(FVector(ox, oy, -48.0f), FALSE);
		} else if (role == CE_SB_ROLE_NAVAL) {
			const float tx = (alleg == CeSandboxWorld::kAllegianceForseti) ? 424.0f : 364.0f;
			u->GoToPoint(FVector(tx, 136.0f, CeSandboxWorld::kWaterLevel), FALSE);
		}
	}
	}
	FormOpeningPlatoons();

	PortSessionLog(PORT_SESSION_GAME, false,
	               "living sandbox started: target_cap=%d tracked=%u venturer=%d",
	               cfg.targetUnitCap, gDirector.TrackedCount(),
	               PortCeLivingSandboxVenturerReady() ? 1 : 0);
}

extern "C" void PortCeLivingSandboxLevelEnd(int level, int quit) {
	(void)level;
	if (!gArmed) return;
#ifdef CE_SANDBOX_HAS_CITADEL
	CeSanctuaryCitadel::RuntimeShutdown();
#endif
	gP0StasisApplied = false;
	gRespawnShieldRemainSec = 0.0f;
	gLastRecallEventTime = -1000.0f;
	gDirectorTickAccumSec = 0.0f;
	gToyboxOpen = false;
	gToyboxSelected = 0;
	gOnboardRemainSec = 0.0f;
	gWorldAnimTime = 0.0f;
	ClearPendingToyboxActions();
	gBeaconCache.ready = false;
	ReleaseBeaconStateBlock();
	gPlatoons.Clear();
	ResetStripClocks();
	const bool keepForRetry = (quit == QT_RESTART_LEVEL) && !gLoadRefused;
	gDirector.EndLevel(keepForRetry);
	if (keepForRetry) {
		PortCeLivingSandboxMarkRetryReset();
	}
}

extern "C" void PortCeLivingSandboxUnitSpawn(CUnit *unit, CInitThing *init) {
	(void)init;
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning() || !unit) return;
	if (unit->IsA(THING_TYPE_BATTLE_ENGINE) || unit->IsA(THING_TYPE_COMPONENT)) return;
	CUnitData *data = unit->GetUnitData();
	if (!data || !data->mName) return;
	if (CeSandboxWorld::StrEqualsIgnoreCase(data->mName, CeSandboxWorld::kUnitForsetiHq) ||
	    CeSandboxWorld::StrEqualsIgnoreCase(data->mName, CeSandboxWorld::kUnitMuspellHq)) {
		unit->ClearSpawners();
	}
	const CeEntityHandle h = CeEntityHandleFor(unit);
	if (h == kCeEntityHandleInvalid) return;
	const FVector pos = unit->GetPos();
	gDirector.OnUnitSpawn(h, data->mName, static_cast<int>(unit->GetAllegiance()),
	                      pos.X, pos.Y, unit->GetLife());
}

extern "C" void PortCeLivingSandboxUnitDestroyed(CUnit *unit) {
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning() || !unit) return;
	if (unit->IsA(THING_TYPE_COMPONENT)) return;
	const CeEntityHandle h = CeEntityHandleLookup(unit);
	if (h != kCeEntityHandleInvalid) {
		gDirector.OnUnitDestroyed(h);
	}
}

// The Commander's question: may the player order this squad? True only for a
// live ground platoon the director formed for the player's own (Forseti) side.
// The pointer is compared, never read, until the handle table has vouched for it.
extern "C" bool PortCeSandboxSquadCommandable(const void *squad) {
	if (!squad || !PortCeLivingSandboxActive() || !gDirector.IsRunning()) return false;
	const CeEntityHandle h = CeEntityHandleLookup(static_cast<const CThing *>(squad));
	if (h == kCeEntityHandleInvalid || !gPlatoons.IsCommandable(h)) return false;
	return static_cast<const void *>(CeEntityHandleResolveSquad(h)) == squad;
}

// The Commander's report: the player gave this platoon an order (active != 0)
// or released it. While an order stands the director neither steers nor reaps
// the platoon. Returns false for a squad that is not a commandable platoon.
extern "C" bool PortCeSandboxSquadPlayerOrder(const void *squad, int active) {
	if (!PortCeSandboxSquadCommandable(squad)) return false;
	const CeEntityHandle h = CeEntityHandleLookup(static_cast<const CThing *>(squad));
	return gPlatoons.SetPlayerOrder(h, active != 0, gDirector.ElapsedSec());
}

extern "C" void PortCeLivingSandboxTickPre(void) {
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return;
	if (GAME.IsPaused() || GAME.GetGameState() == GAME_STATE_PRE_RUNNING) return;

	// Drain any Toybox or Endless-continue requests queued from the key hook on the sim tick.
	DrainPendingToyboxActions();

	UpdateP0SurvivalAndStasis();

#ifdef CE_SANDBOX_HAS_CITADEL
	// Citadel walkability is simulation: pushing units out of solid masonry here,
	// in the sim phase, keeps it at the game's tick rate and out of the renderer.
	CeSanctuaryCitadel::RuntimeTickSim();
#endif

	// Gate unit sampling and pressure collection on the director's 2 Hz cadence so
	// 9/10 ticks skip stack allocation and world scans entirely.
	gDirectorTickAccumSec += CLOCK_TICK;
	const float stepSec = gDirector.Config().directorStepSec;
	if (gDirectorTickAccumSec + 1e-5f < stepSec) {
		return;
	}
	gDirectorTickAccumSec -= stepSec;
	if (gDirectorTickAccumSec > stepSec) gDirectorTickAccumSec = 0.0f;

	// The unit & squad the player is currently piloting (Play Any Unit), if any.
	CUnit *drivenUnit = ResolveLiveDrivenUnit();
	const CSquad *pilotedSquad = drivenUnit ? drivenUnit->GetSquad() : NULL;
	const bool drivingOther = (drivenUnit != NULL) || IsP0DrivingOtherUnit();

	float playerX = CeSandboxWorld::kPlayerSpawnX;
	float playerY = CeSandboxWorld::kPlayerSpawnY;
	if (drivenUnit) {
		const FVector dp = drivenUnit->GetPos();
		playerX = dp.X;
		playerY = dp.Y;
	} else if (CPlayer *p0 = GAME.GetPlayer(0)) {
		if (CBattleEngine *be = p0->GetBattleEngine()) {
			const FVector bp = be->GetPos();
			playerX = bp.X;
			playerY = bp.Y;
		}
	}
	constexpr float kNearPlayerDist2 = 110.0f * 110.0f;

	// Collect lightweight node presence and tracked unit mobility samples.
	CeSandboxNodePresence presence = {};
	CeSandboxTrackedSample samples[CeSandboxDirector::kMaxTrackedUnits];
	unsigned sampleCount = 0u;
	int liveUnits = 0;

	const float capR2 = gDirector.Config().captureRadius * gDirector.Config().captureRadius;
	{
	CeEntityWorldLookupScope worldLookupScope;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *u = it.First(); u; u = it.Next()) {
		if (!u || u->IsA(THING_TYPE_COMPONENT) || u->IsDying() || u->IsShuttingDown() || u->GetLife() <= 0.0f) continue;
		++liveUnits;

		const FVector pos = u->GetPos();
		const int alleg = static_cast<int>(u->GetAllegiance());
		const bool isP0 = (u->IsA(THING_TYPE_BATTLE_ENGINE) != FALSE);
		const bool isDriven = (u == drivenUnit);
		// Weight = 4 on the currently piloted unit; 0 on parked invulnerable stasis BE!
		const int weight = CeSandboxCaptureWeightForUnit(isP0, isDriven, drivingOther);

		if (weight > 0) {
			for (unsigned n = 0; n < CeSandboxWorld::kCaptureNodeCount; ++n) {
				const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(n);
				const float dx = pos.X - ns.x;
				const float dy = pos.Y - ns.y;
				if (dx * dx + dy * dy <= capR2) {
					if (alleg == CeSandboxWorld::kAllegianceForseti) presence.forsetiWeight[n] += weight;
					else if (alleg == CeSandboxWorld::kAllegianceMuspell) presence.muspellWeight[n] += weight;
				}
			}
		}

		if (!isP0 && sampleCount < CeSandboxDirector::kMaxTrackedUnits) {
			const CeEntityHandle h = CeEntityHandleLookup(u);
			if (h != kCeEntityHandleInvalid) {
				CSquad *squad = u->GetSquad();
				CeEntityHandle squadHandle = squad ? CeEntityHandleLookup(squad) : kCeEntityHandleInvalid;
				if (squadHandle != kCeEntityHandleInvalid && !gPlatoons.Contains(squadHandle))
					squadHandle = kCeEntityHandleInvalid;
				const float pdx = pos.X - playerX;
				const float pdy = pos.Y - playerY;
				const bool nearPlayer = (pdx * pdx + pdy * pdy) < kNearPlayerDist2;
				samples[sampleCount++] = {
					h, pos.X, pos.Y, pos.Z, u->GetLife(),
					u->GetCurrentTarget() != NULL, true,
					PlatoonHeldByPlayer(u, squad, pilotedSquad), squadHandle,
					nearPlayer
				};
			}
		}
	}
	}

	// Read heap and event pressure directly in O(1) without walking free lists.
	CMemoryHeap *thingHeap = MEM_MANAGER.GetThingHeap();
	CeSandboxPressure pressure = {};
	const float frameDt = GAME.GetRenderFrameLength();
	pressure.frameTimeMs = (std::isfinite(frameDt) && frameDt > 0.0f)
		? (((frameDt < 10.0f) ? frameDt : 10.0f) * (CLOCK_TICK * 1000.0f))
		: 16.67f;
	pressure.liveWorldUnits = liveUnits;
	pressure.eventPending = static_cast<int>(EVENT_MANAGER.TotalEvents());
	const int eventCap = PortCeSandboxActiveEventPoolCapacity();
	pressure.eventCapacity = eventCap > 0 ? eventCap : kCeRetailEventPoolCapacity;
	pressure.thingHeapFreeBytes = thingHeap ? static_cast<uint32_t>(thingHeap->GetFreeSize()) : (2u * 1024u * 1024u);
	pressure.venturerAvailable = PortCeLivingSandboxVenturerReady();

	CeSandboxStepOutput stepOut = {};
	if (!gDirector.Tick(stepSec, pressure, presence, samples, sampleCount, &stepOut)) {
		return;
	}

	// Execute stuck-unit reaps first to reclaim heap headroom before spawning.
	for (int i = 0; i < stepOut.reapCount; ++i) {
		CUnit *u = CeEntityHandleResolveUnit(stepOut.reaps[i].handle);
		if (u && !u->IsDying() && !u->IsShuttingDown() &&
		    !u->IsA(THING_TYPE_BATTLE_ENGINE) && !u->IsA(THING_TYPE_COMPONENT)) {
			// The handle goes before the thing does: a removed unit's slot is never
			// left naming freed memory.
			CeEntityHandleUnregister(u);
			u->Remove();
		}
	}
	PrunePlatoons();

	// Issue frontline movement / Sanctuary keep-out steer orders.
	{
		CeEntityWorldLookupScope moveLookupScope;
		for (int i = 0; i < stepOut.moveCount; ++i) {
			CUnit *u = CeEntityHandleResolveUnit(stepOut.moves[i].handle);
			if (u && !u->IsDying() && !u->IsShuttingDown() && !u->IsA(THING_TYPE_COMPONENT) &&
			    !PlatoonHeldByPlayer(u, u->GetSquad(), pilotedSquad)) {
				u->GoToPoint(FVector(stepOut.moves[i].x, stepOut.moves[i].y, stepOut.moves[i].z), FALSE);
			}
		}
	}

	// Coalesce mThingHeap cleanly during diegetic regroup lulls.
	if (stepOut.requestHeapCoalesce) {
		CMemoryHeap *thingHeap = MEM_MANAGER.GetThingHeap();
		if (thingHeap) thingHeap->Cleanup();
	}

	// Spawn capped reinforcement / HQ rebuild / Naval Escalation units.
	for (int i = 0; i < stepOut.spawnCount; ++i) {
		const CeSandboxSpawnOrder &sp = stepOut.spawns[i];
		if (!SpawnSandboxUnit(sp) && sp.isHqRebuild) {
			gDirector.OnHqRebuildSpawnFailed(sp.allegiance);
		}
	}
}

extern "C" void PortCeLivingSandboxDrawWorld(CPlayer *player, int viewpoint) {
	(void)player;
	if (viewpoint != 0 || gMirrorPass) return;
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return;

	float dt = GAME.GetRenderFrameLength() * CLOCK_TICK;
	if (!(dt > 0.0f && dt <= 0.25f)) dt = 1.0f / 60.0f;
	if (!GAME.IsPaused()) {
		gWorldAnimTime += dt;
		if (gWorldAnimTime > 6283.1853f) gWorldAnimTime -= 6283.1853f;
	}

	// Render all 5 capture node beacons, 28m terrain-hugging ground rings, and relay pedestals.
	DrawCaptureNodeBeacons3D();

#ifdef CE_SANDBOX_HAS_CITADEL
	float eyeX, eyeY, eyeZ, aimX, aimY, aimZ;
	ReadViewEyeAndAim(eyeX, eyeY, eyeZ, aimX, aimY, aimZ);
	// Presentation only: the eye, the ripples and the pedestal's view. Unit
	// collision is the sim tick's (PortCeLivingSandboxTickPre).
	CeSanctuaryCitadel::RuntimeUpdate(dt, GAME.IsPaused() != FALSE,
	                                  eyeX, eyeY, eyeZ, aimX, aimY, aimZ);
	CeSanctuaryCitadel::RuntimeDrawWorld();
	CeSanctuaryCitadel::RuntimeDrawDomeFx();
#endif
}

extern "C" bool PortCeLivingSandboxKey(unsigned char key, bool repeat) {
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return false;
	if (LT.GetKeytrap() || GAME.IsPaused() || GAMEINTERFACE.IsMenuUp() ||
	    GAME.IsFreeCameraOn(0) ||
	    PortCePhotoOn() || GAME.GetGameState() != GAME_STATE_PLAYING ||
	    (PortCeCmdMapOpen && PortCeCmdMapOpen())) {
		return false;
	}

	// Round Victory / Defeat overlay actions: [Enter] New Round or [K] Keep Playing Endless.
	// Block Toybox and Citadel shortcuts while the match-end overlay is up so nothing fires behind it.
	if (gDirector.MatchOutcome() != CE_SB_MATCH_PLAYING) {
		if (!repeat && (key == DIK_RETURN || key == DIK_NUMPADENTER)) {
			GAME.SetQuit(QT_RESTART_LEVEL);
			return true;
		}
		if (!repeat && key == DIK_K) {
			gPendingContinueEndless = true;
			return true;
		}
		return false;
	}

#ifdef CE_SANDBOX_HAS_CITADEL
	if (CeSanctuaryCitadel::RuntimeHandleKey(static_cast<unsigned>(key), repeat)) {
		return true;
	}
#endif

	// Toggle Live Sandbox Toybox spawn palette (F7 — non-conflicting with F5/F6/F9/F11/M/E/V).
	if (key == DIK_F7) {
		if (!repeat) {
			gToyboxOpen = !gToyboxOpen;
			gOnboardRemainSec = 0.0f;
		}
		return true;
	}

	// Dismiss 15-second onboarding strip on H.
	if (!repeat && key == DIK_H && gOnboardRemainSec > 0.0f) {
		gOnboardRemainSec = 0.0f;
		return true;
	}

	// Toybox navigation & direct triggers only act while the palette is open (F7) so keys never
	// fire blindly or collide with other systems when the palette is hidden.
	if (gToyboxOpen) {
		if (key == DIK_ESCAPE) {
			if (!repeat) gToyboxOpen = false;
			return true;
		}
		if (key == DIK_LBRACKET) {
			if (!repeat) gToyboxSelected = (gToyboxSelected + 1) % CE_SB_TOY_COUNT;
			return true;
		}
		if (key == DIK_RBRACKET) {
			if (!repeat) QueueToyboxAction(gToyboxSelected);
			return true;
		}
		if (key >= DIK_1 && key <= DIK_8) {
			if (!repeat) {
				gToyboxSelected = static_cast<int>(key - DIK_1);
				QueueToyboxAction(gToyboxSelected);
			}
			return true;
		}
		int numpadAction = -1;
		switch (key) {
		case DIK_NUMPAD1: numpadAction = 0; break;
		case DIK_NUMPAD2: numpadAction = 1; break;
		case DIK_NUMPAD3: numpadAction = 2; break;
		case DIK_NUMPAD4: numpadAction = 3; break;
		case DIK_NUMPAD5: numpadAction = 4; break;
		case DIK_NUMPAD6: numpadAction = 5; break;
		case DIK_NUMPAD7: numpadAction = 6; break;
		case DIK_NUMPAD8: numpadAction = 7; break;
		default: break;
		}
		if (numpadAction >= 0) {
			if (!repeat) {
				gToyboxSelected = numpadAction;
				QueueToyboxAction(gToyboxSelected);
			}
			return true;
		}
	}

	return false;
}

extern "C" float PortCeLivingSandboxHudTopBottom(float viewportW, float viewportH) {
	if (!(viewportW > 0.0f && viewportH > 0.0f)) return 0.0f;
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return 0.0f;
	const bool pauseMenuOpen = (GAME.GetPauseMenu() && GAME.GetPauseMenu()->mActive);
	if (PortCePhotoOn() || GAME.IsPaused() || GAMEINTERFACE.IsMenuUp() || pauseMenuOpen ||
	    (PortCeCmdMapOpen && PortCeCmdMapOpen()) ||
	    GAME.GetGameState() != GAME_STATE_PLAYING) return 0.0f;
	const float uiScale = ComputeSandboxUiScale(viewportH);
	const CeSandboxHudState state = gDirector.BuildHudState();
	const CeSandboxHudLayout layout = CeSandboxComputeHudLayout(viewportW, viewportH, uiScale, state.showBanner, false);
	if (!layout.valid) return 0.0f;
	float bottom = layout.showBanner ? (layout.bannerBox.y + layout.bannerBox.h)
	                                 : (layout.panel.y + layout.panel.h + floorf(18.0f * uiScale));
	if (state.matchOutcome == CE_SB_MATCH_PLAYING) {
		float px, py, pz, fx, fy;
		ReadPlayerPosAndForward(px, py, pz, fx, fy);
		const int inNode = CeSandboxFindPlayerCaptureNode(
			px, py, gDirector.Config().captureRadius,
			state.nodeControl, state.nodeOwner, state.nodeContested,
			NULL, 0u, NULL);
		if (inNode >= 0) {
			const float capBot = layout.captureBarBox.y + layout.captureBarBox.h;
			if (capBot > bottom) bottom = capBot;
		}
	}
	return bottom;
}

extern "C" void PortCeLivingSandboxDrawHud(CPlayer *player, int viewpoint) {
	(void)player;
	if (viewpoint != 0) return;
	if (!PortCeLivingSandboxActive() || !gDirector.IsRunning()) return;
	const bool pauseMenuOpen = (GAME.GetPauseMenu() && GAME.GetPauseMenu()->mActive);
	if (PortCePhotoOn() || GAME.IsPaused() || GAMEINTERFACE.IsMenuUp() || pauseMenuOpen ||
	    (PortCeCmdMapOpen && PortCeCmdMapOpen()) ||
	    GAME.GetGameState() != GAME_STATE_PLAYING) {
		if (PortCeCmdMapOpen && PortCeCmdMapOpen()) gOnboardRemainSec = 0.0f;
		return;
	}

	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	CDXBitmapFont *font = PLATFORM.Font(FONT_SMALL);
	if (!dev || !font) return;

	const float vw = static_cast<float>(PLATFORM.GetWindowWidth());
	const float vh = static_cast<float>(PLATFORM.GetWindowHeight());
	if (!(vw > 0.0f && vh > 0.0f)) return;
	const float uiScale = ComputeSandboxUiScale(vh);

	float frameDt = GAME.GetRenderFrameLength() * CLOCK_TICK;
	if (!(frameDt > 0.0f && frameDt <= 0.25f)) frameDt = 1.0f / 60.0f;
	if (gOnboardRemainSec > 0.0f) {
		gOnboardRemainSec -= frameDt;
		if (gOnboardRemainSec < 0.0f) gOnboardRemainSec = 0.0f;
	}

	char cueTitle[64] = {};
	char cueLine[96] = {};
	char cueNote[96] = {};
	bool showCue = false;
#ifdef CE_SANDBOX_HAS_CITADEL
	{
		float eyeX, eyeY, eyeZ, aimX, aimY, aimZ;
		ReadViewEyeAndAim(eyeX, eyeY, eyeZ, aimX, aimY, aimZ);
		showCue = CeSanctuaryCitadel::RuntimeCue(eyeX, eyeY,
		                                         cueTitle, sizeof(cueTitle),
		                                         cueLine, sizeof(cueLine),
		                                         cueNote, sizeof(cueNote));
	}
#endif

	const CeSandboxHudState state = gDirector.BuildHudState();
	const bool showOverlay = (state.matchOutcome != CE_SB_MATCH_PLAYING);
	const bool showOnboard = (!showOverlay && !showCue && gOnboardRemainSec > 0.0f);
	const CeSandboxHudLayout layout = CeSandboxComputeHudLayout(vw, vh, uiScale, state.showBanner, showCue && !showOverlay);
	if (!layout.valid) return;

	float playerX, playerY, playerZ, fwdX, fwdY;
	ReadPlayerPosAndForward(playerX, playerY, playerZ, fwdX, fwdY);

	// On-screen capture progress bar whenever player stands inside a 28m capture ring.
	char capLabel[80] = {};
	float capProgress = 0.0f;
	const int inNodeIdx = CeSandboxFindPlayerCaptureNode(
		playerX, playerY, gDirector.Config().captureRadius,
		state.nodeControl, state.nodeOwner, state.nodeContested,
		capLabel, sizeof(capLabel), &capProgress);
	const bool showCapBar = (!showOverlay && inNodeIdx >= 0);

	// Distance & bearing toward active front objective (or enemy HQ when all 5 nodes held).
	char objBearing[80] = {};
	{
		float ox = 256.0f, oy = 256.0f, oz = CeSandboxWorld::kValleyFloorZ;
		const int objNode = gDirector.QueryObjectiveNode(CeSandboxWorld::kAllegianceForseti, 0u);
		gDirector.QueryObjectivePosition(CeSandboxWorld::kAllegianceForseti, ox, oy, oz, 0u);
		const char *objName = (objNode >= 0 && objNode < static_cast<int>(CeSandboxWorld::kCaptureNodeCount))
		    ? CeSandboxWorld::CaptureNode(static_cast<unsigned>(objNode)).name
		    : "MUSPELL HQ";
		CeSandboxFormatObjectiveBearing(playerX, playerY, fwdX, fwdY, ox, oy, objName,
		                                objBearing, sizeof(objBearing));
	}
	const bool showObjPill = (!layout.showBanner && !showCapBar && !showOverlay && objBearing[0] != '\0');
	const float objScale = 0.72f * uiScale;
	const float objPillH = floorf(18.0f * uiScale);
	const float objPillY = layout.panel.y + layout.panel.h + floorf(4.0f * uiScale);
	float objPillW = floorf(220.0f * uiScale);
	if (showObjPill) {
		WCHAR wObj[80] = {};
		size_t wn = 0u;
		for (; objBearing[wn] && wn + 1u < 80u; ++wn) {
			const char ch = CeSandboxIsFontSmallSafeChar(objBearing[wn]) ? objBearing[wn] : ' ';
			wObj[wn] = static_cast<WCHAR>(static_cast<unsigned char>(ch));
		}
		wObj[wn] = 0;
		SIZE ext = {0, 0};
		font->GetTextExtent(wObj, &ext);
		objPillW = floorf(float(ext.cx) * objScale + 22.0f * uiScale);
		const float minPillW = floorf(160.0f * uiScale);
		if (objPillW < minPillW) objPillW = minPillW;
		if (objPillW > layout.panel.w) objPillW = layout.panel.w;
	}
	const float objPillX = floorf(layout.panel.x + (layout.panel.w - objPillW) * 0.5f);

	BeginHudUntextured();
	gHudBatch.Reset();

	const float inset = layout.glowPad + layout.strokeWidth * 0.45f;
	const float coreHalf = layout.strokeWidth * 0.5f;

	// Top-center 9-slice Tug-of-War strip: dark glass + Forseti cyan left bracket + Muspell crimson right bracket.
	gHudBatch.EmitNineSliceGlass(dev, layout.panel, layout.cornerRadius, inset, 0xd80b1c2eu, 0xe406101au);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth, false, coreHalf + layout.glowPad, 0x4c28d4ffu);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth, false, coreHalf, 0xf23ce4ffu);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth, false, coreHalf * 0.42f, 0xffccf8ffu);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth, true, coreHalf + layout.glowPad, 0x4cff4414u);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth, true, coreHalf, 0xf2f04e1au);
	gHudBatch.EmitNineSliceBracket(dev, layout.panel, layout.cornerRadius, layout.glowPad, layout.strokeWidth, true, coreHalf * 0.42f, 0xffffc464u);

	// Dual-faction Frontline Ticket / Domination gauge bar tucked cleanly along top edge of strip
	if (!state.endlessMode && state.maxTickets > 0.0f) {
		const float barPad = floorf(18.0f * uiScale);
		const float barW = layout.panel.w - 2.0f * barPad;
		const float halfW = floorf(barW * 0.5f) - floorf(2.0f * uiScale);
		const float barH = floorf(3.0f * uiScale);
		const float barY = layout.panel.y + floorf(3.0f * uiScale);
		const float fFrac = CeSandboxWorld::Clamp01(state.forsetiTickets / state.maxTickets);
		const float mFrac = CeSandboxWorld::Clamp01(state.muspellTickets / state.maxTickets);
		const float leftX = layout.panel.x + barPad;
		const float rightX = layout.panel.x + layout.panel.w - barPad - halfW;
		gHudBatch.EmitRect(dev, leftX, barY, halfW, barH, 0x80102438u);
		gHudBatch.EmitRect(dev, leftX, barY, halfW * fFrac, barH, 0xf032d8ffu);
		gHudBatch.EmitRect(dev, rightX, barY, halfW, barH, 0x80321210u);
		gHudBatch.EmitRect(dev, rightX + halfW * (1.0f - mFrac), barY, halfW * mFrac, barH, 0xf0ff4c28u);
	}

	// Render-side pip pulses: a node that changed hands since the last frame
	// starts a 0.4 s pulse. The first frame of a level only records the serials.
	{
		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			if (gPipFlipPrimed && state.nodeFlipSerial[i] != gPipFlipSeen[i])
				gPipPulseSec[i] = kCeSandboxPipPulseSec;
			else if (gPipPulseSec[i] > 0.0f)
				gPipPulseSec[i] = gPipPulseSec[i] > frameDt ? gPipPulseSec[i] - frameDt : 0.0f;
			gPipFlipSeen[i] = state.nodeFlipSerial[i];
		}
		gPipFlipPrimed = true;
	}

	// 5 Contested Capture Node pips with proportional control fill.
	for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
		const CeSandboxHudRect &pip = layout.nodePips[i];
		const float ctrl = state.nodeControl[i]; // [-100..+100]
		const CeSandboxOwner owner = state.nodeOwner[i];
		const unsigned bg = (owner == CE_SB_OWNER_FORSETI) ? 0xc80a2234u
		                  : (owner == CE_SB_OWNER_MUSPELL) ? 0xc82c0e0cu
		                                                   : 0xc81a1c24u;
		const float pulse = gPipPulseSec[i] > 0.0f ? gPipPulseSec[i] / kCeSandboxPipPulseSec : 0.0f;
		if (pulse > 0.0f) {
			// A bright frame that swells out and fades as the node changes hands.
			const float grow = floorf((1.0f - pulse) * 4.0f * uiScale) + floorf(1.0f * uiScale);
			const unsigned ring = (owner == CE_SB_OWNER_FORSETI) ? 0x0050e4ffu
			                    : (owner == CE_SB_OWNER_MUSPELL) ? 0x00ff6a3cu
			                                                     : 0x00f2c040u;
			gHudBatch.EmitRect(dev, pip.x - grow, pip.y - grow, pip.w + 2.0f * grow, pip.h + 2.0f * grow,
			                   LerpArgb(ring, ring | 0xd0000000u, pulse));
		}
		// The pip the fight is over wears a thin white underline.
		if (static_cast<int>(i) == state.activeFrontNode && !state.regroupActive) {
			gHudBatch.EmitRect(dev, pip.x, pip.y + pip.h + 1.0f, pip.w, uiScale >= 1.5f ? 2.0f : 1.0f, 0xd0f4f8ffu);
		}
		gHudBatch.EmitRect(dev, pip.x, pip.y, pip.w, pip.h, bg);

		const float innerW = pip.w - 2.0f;
		const float innerH = pip.h - 2.0f;
		const float midX = pip.x + 1.0f + innerW * 0.5f;
		const float absCtrl = fabsf(ctrl);
		if (absCtrl >= 0.5f) {
			const float frac = CeSandboxWorld::Clamp01(absCtrl * 0.01f);
			const float wFill = (innerW * 0.5f) * frac;
			const unsigned baseFill = (owner == CE_SB_OWNER_FORSETI) ? 0xf032d8ffu
			                        : (owner == CE_SB_OWNER_MUSPELL) ? 0xf0ff4c28u
			                        : (ctrl > 0.0f)                  ? 0xd85cc8f0u
			                                                         : 0xd8f47240u;
			const unsigned fillCol = LerpArgb(baseFill, 0xffffffffu, pulse * 0.85f);
			if (ctrl > 0.0f) {
				gHudBatch.EmitRect(dev, midX - wFill, pip.y + 1.0f, wFill, innerH, fillCol);
			} else {
				gHudBatch.EmitRect(dev, midX, pip.y + 1.0f, wFill, innerH, fillCol);
			}
		}
		// Subtle neutral centre mark so 0.0 reads unmistakably empty/neutral.
		gHudBatch.EmitRect(dev, floorf(midX), pip.y + 1.0f, 1.0f, innerH, 0x70b4c0ccu);
	}

	// Translucent dark backing pill behind the OBJ: bearing readout so bright terrain / hex dome lines never cut through text
	if (showObjPill) {
		const float bdr = uiScale >= 1.5f ? 1.5f : 1.0f;
		gHudBatch.EmitRect(dev, objPillX, objPillY, objPillW, objPillH, 0x8838c8e8u);
		gHudBatch.EmitRect(dev, objPillX + bdr, objPillY + bdr,
		                   objPillW - 2.0f * bdr, objPillH - 2.0f * bdr, 0xb808121eu);
	}

	// Event / status banner below the 5-node strip
	if (layout.showBanner) {
		const CeSandboxBannerTone tone = state.bannerTone;
		const unsigned topGlass = tone == CE_SB_TONE_MUSPELL ? 0xe02c0e0cu
		                        : tone == CE_SB_TONE_FORSETI ? 0xe00b2638u
		                        : tone == CE_SB_TONE_NAVAL   ? 0xe0241a0au : 0xe01c222eu;
		const unsigned botGlass = tone == CE_SB_TONE_MUSPELL ? 0xe8180606u
		                        : tone == CE_SB_TONE_FORSETI ? 0xe8061420u
		                        : tone == CE_SB_TONE_NAVAL   ? 0xe8120c04u : 0xe80c1018u;
		const unsigned haloCol  = tone == CE_SB_TONE_MUSPELL ? 0x50ff3c20u
		                        : tone == CE_SB_TONE_FORSETI ? 0x5028e0ffu
		                        : tone == CE_SB_TONE_NAVAL   ? 0x50ffb028u : 0x4090a4b8u;
		const unsigned bodyCol  = tone == CE_SB_TONE_MUSPELL ? 0xf4f04e1au
		                        : tone == CE_SB_TONE_FORSETI ? 0xf43ce4ffu
		                        : tone == CE_SB_TONE_NAVAL   ? 0xf4ffc040u : 0xe8b4c4d4u;
		const unsigned coreCol  = tone == CE_SB_TONE_MUSPELL ? 0xffffc870u
		                        : tone == CE_SB_TONE_FORSETI ? 0xffd8fbffu
		                        : tone == CE_SB_TONE_NAVAL   ? 0xfffff0c8u : 0xffe8f0f8u;
		const float br = floorf(9.0f * uiScale);
		gHudBatch.EmitNineSliceGlass(dev, layout.bannerBox, br, inset, topGlass, botGlass);
		for (int side = 0; side < 2; ++side) {
			const bool right = (side == 1);
			gHudBatch.EmitNineSliceBracket(dev, layout.bannerBox, br, layout.glowPad, layout.strokeWidth, right, coreHalf + layout.glowPad, haloCol);
			gHudBatch.EmitNineSliceBracket(dev, layout.bannerBox, br, layout.glowPad, layout.strokeWidth, right, coreHalf, bodyCol);
			gHudBatch.EmitNineSliceBracket(dev, layout.bannerBox, br, layout.glowPad, layout.strokeWidth, right, coreHalf * 0.42f, coreCol);
		}
	}

	// On-screen Capture Progress Bar when standing inside a capture node's 28m ring
	if (showCapBar) {
		const float cr = floorf(8.0f * uiScale);
		const float nodeCtrl = state.nodeControl[inNodeIdx];
		const bool isForsetiLead = (nodeCtrl >= 0.0f);
		gHudBatch.EmitNineSliceGlass(dev, layout.captureBarBox, cr, inset, 0xd80b1c2cu, 0xe6061018u);
		const unsigned accent = state.nodeContested[inNodeIdx] ? 0xf0ffd048u
		                      : isForsetiLead                  ? 0xf032dcffu
		                                                       : 0xf0ff522cu;
		gHudBatch.EmitNineSliceBracket(dev, layout.captureBarBox, cr, layout.glowPad, layout.strokeWidth, false, coreHalf, accent);
		gHudBatch.EmitNineSliceBracket(dev, layout.captureBarBox, cr, layout.glowPad, layout.strokeWidth, true, coreHalf, accent);
		const float barPad = floorf(16.0f * uiScale);
		const float barX = layout.captureBarBox.x + barPad;
		const float barW = layout.captureBarBox.w - 2.0f * barPad;
		const float barH = floorf(5.0f * uiScale);
		const float barY = layout.captureBarBox.y + layout.captureBarBox.h - barH - floorf(4.0f * uiScale);
		gHudBatch.EmitRect(dev, barX, barY, barW, barH, 0xc8121c28u);
		gHudBatch.EmitRect(dev, barX + 1.0f, barY + 1.0f, (barW - 2.0f) * capProgress, barH - 2.0f, accent);
	}

	// Optional Sanctuary Citadel exhibit / pedestal / repair-dome cue box at bottom-center
	if (layout.showCue) {
		const float cr = floorf(10.0f * uiScale);
		gHudBatch.EmitNineSliceGlass(dev, layout.cueBox, cr, inset, 0xdc0c1c2au, 0xe8061018u);
		for (int side = 0; side < 2; ++side) {
			const bool right = (side == 1);
			gHudBatch.EmitNineSliceBracket(dev, layout.cueBox, cr, layout.glowPad, layout.strokeWidth, right, coreHalf + layout.glowPad, 0x4838d8ffu);
			gHudBatch.EmitNineSliceBracket(dev, layout.cueBox, cr, layout.glowPad, layout.strokeWidth, right, coreHalf, 0xee60e8ffu);
			gHudBatch.EmitNineSliceBracket(dev, layout.cueBox, cr, layout.glowPad, layout.strokeWidth, right, coreHalf * 0.42f, 0xffd8fbffu);
		}
	}

	// Clean dismissible 15-second onboarding strip on first spawn
	if (showOnboard) {
		const float orad = floorf(9.0f * uiScale);
		gHudBatch.EmitNineSliceGlass(dev, layout.onboardBox, orad, inset, 0xdc0a1e2eu, 0xe8061018u);
		gHudBatch.EmitNineSliceBracket(dev, layout.onboardBox, orad, layout.glowPad, layout.strokeWidth, false, coreHalf, 0xee3ce4ffu);
		gHudBatch.EmitNineSliceBracket(dev, layout.onboardBox, orad, layout.glowPad, layout.strokeWidth, true, coreHalf, 0xeeffb848u);
	}

	// Live On-Screen Sandbox Toybox Palette (F7 toggle, right corner, non-pausing)
	if (gToyboxOpen && !showOverlay) {
		const float tr = floorf(10.0f * uiScale);
		gHudBatch.EmitNineSliceGlass(dev, layout.toyboxBox, tr, inset, 0xe20b1b2cu, 0xee060e18u);
		gHudBatch.EmitNineSliceBracket(dev, layout.toyboxBox, tr, layout.glowPad, layout.strokeWidth, false, coreHalf, 0xf03ce4ffu);
		gHudBatch.EmitNineSliceBracket(dev, layout.toyboxBox, tr, layout.glowPad, layout.strokeWidth, true, coreHalf, 0xf0ff9c38u);
		const float rowY0 = layout.toyboxBox.y + floorf(26.0f * uiScale);
		const float rowStep = floorf(19.0f * uiScale);
		const float rowPad = floorf(10.0f * uiScale);
		if (gToyboxSelected >= 0 && gToyboxSelected < CE_SB_TOY_COUNT) {
			gHudBatch.EmitRect(dev, layout.toyboxBox.x + rowPad,
			                   rowY0 + float(gToyboxSelected) * rowStep - floorf(2.0f * uiScale),
			                   layout.toyboxBox.w - 2.0f * rowPad, rowStep - floorf(2.0f * uiScale),
			                   0x88246894u);
		}
	}

	// Centered Round Victory / Defeat summary overlay
	if (showOverlay) {
		const bool forsetiWon = (state.matchOutcome == CE_SB_MATCH_FORSETI_VICTORY);
		const float vr = floorf(12.0f * uiScale);
		const unsigned topG = forsetiWon ? 0xe80a263au : 0xe82e0e0cu;
		const unsigned botG = forsetiWon ? 0xf205121eu : 0xf2160606u;
		const unsigned body = forsetiWon ? 0xf63ce4ffu : 0xf6f04e1au;
		const unsigned core = forsetiWon ? 0xffd8fbffu : 0xffffc870u;
		gHudBatch.EmitNineSliceGlass(dev, layout.overlayBox, vr, inset, topG, botG);
		for (int side = 0; side < 2; ++side) {
			const bool right = (side == 1);
			gHudBatch.EmitNineSliceBracket(dev, layout.overlayBox, vr, layout.glowPad, layout.strokeWidth, right, coreHalf + layout.glowPad, forsetiWon ? 0x5828e0ffu : 0x58ff3c20u);
			gHudBatch.EmitNineSliceBracket(dev, layout.overlayBox, vr, layout.glowPad, layout.strokeWidth, right, coreHalf, body);
			gHudBatch.EmitNineSliceBracket(dev, layout.overlayBox, vr, layout.glowPad, layout.strokeWidth, right, coreHalf * 0.42f, core);
		}
	}

	gHudBatch.Flush(dev);
	EndHudUntextured();

	// Crisp FONT_SMALL labels
	const float textScale = 0.84f * uiScale;
	const float textY = layout.panel.y + floorf(6.0f * uiScale);
	const float sidePad = floorf(18.0f * uiScale);
	DrawSafeHudText(font, layout.panel.x + sidePad, textY, 0xffcceeffu,
	                state.headerLeft, textScale, floorf(115.0f * uiScale));
	DrawSafeHudTextCentered(font, layout.panel.x + layout.panel.w * 0.5f, textY, 0xfff4f8ffu,
	                        state.headerMid, textScale, floorf(210.0f * uiScale));
	DrawSafeHudTextRight(font, layout.panel.x + layout.panel.w - sidePad, textY, 0xffffd4c0u,
	                     state.headerRight, textScale, floorf(115.0f * uiScale));

	// One short tag under each pip names its node: owned ones in their faction's
	// colour, the rest in quiet slate.
	for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
		const CeSandboxHudRect &tag = layout.nodeTags[i];
		const CeSandboxOwner owner = state.nodeOwner[i];
		const unsigned tagCol = (owner == CE_SB_OWNER_FORSETI) ? 0xff9ce8ffu
		                      : (owner == CE_SB_OWNER_MUSPELL) ? 0xffffb090u
		                                                       : 0xffb4c0ccu;
		DrawSafeHudTextCentered(font, tag.x + tag.w * 0.5f, tag.y, tagCol,
		                        CeSandboxWorld::CaptureNode(i).shortTag, 0.62f * uiScale, tag.w);
	}

	// Compact distance & bearing indicator inside its translucent pill right beneath the top strip.
	if (showObjPill) {
		DrawSafeHudTextCentered(font, objPillX + objPillW * 0.5f,
		                        objPillY + floorf(3.0f * uiScale),
		                        0xffe6f4ffu, objBearing, objScale, objPillW - floorf(14.0f * uiScale));
	}

	if (layout.showBanner) {
		const float bannerY = layout.bannerBox.y + floorf(4.0f * uiScale);
		const unsigned bannerCol = state.bannerTone == CE_SB_TONE_MUSPELL ? 0xffffb890u
		                         : state.bannerTone == CE_SB_TONE_FORSETI ? 0xff9cf0ffu
		                         : state.bannerTone == CE_SB_TONE_NAVAL   ? 0xffffe2a0u : 0xffe6f0f8u;
		DrawSafeHudTextCentered(font, layout.bannerBox.x + layout.bannerBox.w * 0.5f, bannerY,
		                        bannerCol, state.bannerText, 0.82f * uiScale,
		                        layout.bannerBox.w - floorf(24.0f * uiScale));
	}

	if (showCapBar) {
		const unsigned capCol = state.nodeContested[inNodeIdx] ? 0xffffe488u
		                      : (state.nodeControl[inNodeIdx] >= 0.0f) ? 0xffa6f2ffu : 0xffffc098u;
		DrawSafeHudTextCentered(font, layout.captureBarBox.x + layout.captureBarBox.w * 0.5f,
		                        layout.captureBarBox.y + floorf(3.0f * uiScale),
		                        capCol, capLabel, 0.74f * uiScale,
		                        layout.captureBarBox.w - floorf(20.0f * uiScale));
	}

	if (layout.showCue) {
		char sTitle[64], sLine[96], sNote[96];
		CeSandboxSanitizeHudText(cueTitle, sTitle, sizeof(sTitle));
		CeSandboxSanitizeHudText(cueLine, sLine, sizeof(sLine));
		CeSandboxSanitizeHudText(cueNote, sNote, sizeof(sNote));
		const float cx = layout.cueBox.x + layout.cueBox.w * 0.5f;
		const float maxW = layout.cueBox.w - floorf(24.0f * uiScale);
		DrawSafeHudTextCentered(font, cx, layout.cueBox.y + floorf(6.0f * uiScale), 0xff8cf4ffu, sTitle, 0.86f * uiScale, maxW);
		DrawSafeHudTextCentered(font, cx, layout.cueBox.y + floorf(22.0f * uiScale), 0xffeef6ffu, sLine, 0.78f * uiScale, maxW);
		DrawSafeHudTextCentered(font, cx, layout.cueBox.y + floorf(37.0f * uiScale), 0xffb8d4e8u, sNote, 0.72f * uiScale, maxW);
	}

	if (showOnboard) {
		const float cx = layout.onboardBox.x + layout.onboardBox.w * 0.5f;
		const float maxW = layout.onboardBox.w - floorf(20.0f * uiScale);
		DrawSafeHudTextCentered(font, cx, layout.onboardBox.y + floorf(6.0f * uiScale), 0xff9cf0ffu,
		                        "(M) COMMANDER MAP - (E) PILOT ANY UNIT - (F7) SANDBOX TOYBOX",
		                        0.72f * uiScale, maxW);
		DrawSafeHudTextCentered(font, cx, layout.onboardBox.y + floorf(22.0f * uiScale), 0xffeef6ffu,
		                        "CAPTURE BEACONS AND DESTROY MUSPELL HQ - (H) DISMISS",
		                        0.70f * uiScale, maxW);
	}

	if (gToyboxOpen && !showOverlay) {
		const float cx = layout.toyboxBox.x + layout.toyboxBox.w * 0.5f;
		const float padX = layout.toyboxBox.x + floorf(14.0f * uiScale);
		const float maxW = layout.toyboxBox.w - floorf(24.0f * uiScale);
		DrawSafeHudTextCentered(font, cx, layout.toyboxBox.y + floorf(6.0f * uiScale), 0xff9cf0ffu,
		                        "SANDBOX TOYBOX (F7)", 0.78f * uiScale, maxW);
		const float rowY0 = layout.toyboxBox.y + floorf(26.0f * uiScale);
		const float rowStep = floorf(19.0f * uiScale);
		const int lightMode = PortCeLivingSandboxGetLightingMode();
		for (int a = 0; a < CE_SB_TOY_COUNT; ++a) {
			const bool sel = (a == gToyboxSelected);
			const unsigned col = sel ? 0xffffffffu : 0xffcce2f4u;
			DrawSafeHudText(font, padX, rowY0 + float(a) * rowStep, col,
			                CeSandboxToyboxLabel(a, state.wavesPaused, lightMode),
			                0.70f * uiScale, maxW);
		}
		DrawSafeHudTextCentered(font, cx, layout.toyboxBox.y + layout.toyboxBox.h - floorf(16.0f * uiScale),
		                        0xff9ab8ccu, "KEYS 1-8 OR (F7) CLOSE", 0.64f * uiScale, maxW);
	}

	if (showOverlay) {
		const bool forsetiWon = (state.matchOutcome == CE_SB_MATCH_FORSETI_VICTORY);
		const float cx = layout.overlayBox.x + layout.overlayBox.w * 0.5f;
		const float maxW = layout.overlayBox.w - floorf(28.0f * uiScale);
		const char *title = forsetiWon
		    ? (state.victoryReason == CE_SB_REASON_HQ_DESTROYED
		           ? "VICTORY - MUSPELL HQ DESTROYED"
		           : "VICTORY - FRONTLINE DOMINATION")
		    : (state.victoryReason == CE_SB_REASON_HQ_DESTROYED
		           ? "DEFEAT - FORSETI HQ DESTROYED"
		           : "DEFEAT - FORSETI TICKETS DEPLETED");
		const unsigned totalSec = static_cast<unsigned>(state.elapsedSec > 0.0 ? state.elapsedSec : 0.0);
		char line1[80] = {}, line2[80] = {}, line3[80] = {};
		std::snprintf(line1, sizeof(line1), "TIME %02u:%02u - ENEMY KILLED %llu - CAPTURES %llu",
		              totalSec / 60u, totalSec % 60u,
		              static_cast<unsigned long long>(state.forsetiKills),
		              static_cast<unsigned long long>(state.totalNodeCaptures));
		std::snprintf(line2, sizeof(line2), "TICKETS FORSETI %d VS MUSPELL %d - REDEPLOYS %llu",
		              static_cast<int>(state.forsetiTickets + 0.5f),
		              static_cast<int>(state.muspellTickets + 0.5f),
		              static_cast<unsigned long long>(state.totalPlayerRecalls));
		std::snprintf(line3, sizeof(line3), "(ENTER) NEW ROUND  -  (K) KEEP PLAYING ENDLESS");
		DrawSafeHudTextCentered(font, cx, layout.overlayBox.y + floorf(18.0f * uiScale),
		                        forsetiWon ? 0xff8ef4ffu : 0xffffa680u, title, 1.00f * uiScale, maxW);
		DrawSafeHudTextCentered(font, cx, layout.overlayBox.y + floorf(52.0f * uiScale),
		                        0xffeef6ffu, line1, 0.78f * uiScale, maxW);
		DrawSafeHudTextCentered(font, cx, layout.overlayBox.y + floorf(76.0f * uiScale),
		                        0xffcde0f0u, line2, 0.76f * uiScale, maxW);
		DrawSafeHudTextCentered(font, cx, layout.overlayBox.y + floorf(114.0f * uiScale),
		                        0xffffe498u, line3, 0.84f * uiScale, maxW);
	}

	// Every state this pass changed goes back, text included.
	RestoreHudDeviceState();
}

extern "C" void PortCeLivingSandboxFilterSave(CCareer *career, void *dest) {
	if (career != &CAREER || !dest || !gCareerSnapshotHeld || !gArmed) return;
	CCareer filtered;
	std::memcpy((void *)&filtered, (const void *)gCareerSnapshot, sizeof(filtered));
	filtered.SetMusicVolume(career->GetMusicVolume());
	filtered.SetSoundVolume(career->GetSoundVolume());
	for (int player = 0; player < 2; ++player) {
		filtered.SetInvertYAxis(player, career->GetInvertYAxis(player));
		filtered.SetInvertJetYAxis(player, career->GetInvertJetYAxis(player));
		filtered.SetIsGod(player, career->GetIsGod(player));
		filtered.SetVibration(player, career->GetVibration(player));
		filtered.SetControllerConfigurationNum(player, career->GetControllerConfigurationNum(player));
	}
	filtered.SetScreenPosX(career->GetScreenPosX());
	filtered.SetScreenPosY(career->GetScreenPosY());
	std::memcpy(dest, (const void *)&filtered, sizeof(filtered));
}

#endif
