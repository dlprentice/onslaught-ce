// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_bench_testkit.cpp: Test-kit verbs and state keys for the Blank
// Controlled Unit Test Bench (CE_MODE_TEST_BENCH). Compiled ONLY under --test-kit.
//
// Verbs:
//   bench-start [donor_level]
//       Arms CE_MODE_TEST_BENCH using donor archive <donor_level>_res_PC.aya (default 100)
//       and starts the blank flat 512x512m calibration arena.
//   bench-spawn <unit_name> <x> <y> <z> <yaw_deg> <side> [passive]
//       Preloads retail standalone meshes & textures for <unit_name> (quoting or
//       underscore-to-space fallback supported) and spawns via UPhysicsManager::SpawnThing.
//   bench-take <x> <y>
//       Takes control of the nearest live friendly unit to (x, y) via Play Any Unit.
//   bench-pilot-last
//       Takes control of the most recently bench-spawned unit via Play Any Unit.
//   bench-aim <yaw_deg> <pitch_deg>
//       Points the Play Any Unit camera cleanly to (yaw_deg, pitch_deg).
//   bench-aim-at <x> <y> <z>
//       Points the Play Any Unit camera directly at world point (x, y, z).
//   bench-fire-measure <shots>
//       Fires the controlled unit and logs exact unit, weapon, reticle_pt, muzzle_pt,
//       barrel_pt, impact_pt, miss_m, and fire_state into bench.measure & stdout/log.
//   bench-clear
//       Cleanly removes all bench-spawned units between test cases.
//   bench-list-units
//       Enumerates every unit definition in UPhysicsManager and live units with their
//       Play Any Unit FactsOf() playability verdicts.
// Excluded from non---test-kit builds by port/build.py (*testkit* filter).
#ifdef CE_VERSION

#include "common.h"
#include "game.h"
#include "frontend.h"
#include "world.h"
#include "thing.h"
#include "unit.h"
#include "weapon.h"
#include "round.h"
#include "map.h"
#include "Camera.h"
#include "player.h"
#include "BattleEngine.h"
#include "WorldPhysicsManager.h"
#include "ce_playunit.h"
#include "ce_playunit_rules.h"
#include "ce_test_bench.h"
#include "ce_entity_handles.h"
#include "../platform/common/ce_testkit.h"
#include "../platform/common/portlog.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
bool PortCeTestBenchActive(void) __attribute__((weak));
bool PortCeTestBenchStart(int donorLevel) __attribute__((weak));
bool PortCeTestBenchStartMode(int donorLevel, bool navalBasin) __attribute__((weak));
void PortCeTestBenchCancel(void) __attribute__((weak));
bool PortCeTestBenchPreloadUnitAssets(const char *unitName) __attribute__((weak));
}

namespace {

static const int kMaxBenchTracked = 64;
struct BenchTrackedUnit {
	CUnit *ptr;
	int thingNumber;
	CeEntityHandle handle;
};

BenchTrackedUnit gSpawned[kMaxBenchTracked] = {};
int gSpawnedCount = 0;
CUnit *gLastSpawned = NULL;
int gLastSpawnedNumber = -1;
CeEntityHandle gLastSpawnedHandle = kCeEntityHandleInvalid;

char gLastSpawnReport[256] = {};
char gLastMeasureReport[512] = {};
char gLastUnitsSummary[512] = {};

struct MeasureJob {
	bool active;
	int targetShots;
	int shotsFired;
	int shotsMeasured;
	int ticksElapsed;
	int maxTicks;
	CThing *trackedRound;
	int trackedRoundNumber;
	CeEntityHandle trackedRoundHandle;
	int seenRoundNumbers[64];
	int seenRoundCount;
	float launchReticle[3];
	float launchMuzzle[3];
	float launchBarrel[3];
	float lastRoundPos[3];
	int launchFireState;
	char unitName[64];
	char weaponName[64];
	float sumMiss;
	float maxMiss;
};

MeasureJob gMeasure = {};

bool InPlayingLevel() {
	return GAME.GetGameState() == GAME_STATE_PLAYING && !GAME.IsPaused();
}

CUnit *ResolveLiveUnit(CUnit *ptr, int thingNumber, CeEntityHandle handle) {
	if (!ptr) return NULL;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next()) {
		if ((void *)t != (void *)ptr) continue;
		const bool match = (handle != kCeEntityHandleInvalid)
			? CeEntityHandleMatches(t, handle)
			: (t->GetThingNumber() == thingNumber);
		if (match && (t->GetThingType() & THING_TYPE_UNIT))
			return static_cast<CUnit *>(t);
	}
	return NULL;
}

void RecordSpawned(CUnit *u) {
	if (!u) return;
	const int num = u->GetThingNumber();
	const CeEntityHandle h = CeEntityHandleFor(u);
	gLastSpawned = u;
	gLastSpawnedNumber = num;
	gLastSpawnedHandle = h;
	if (gSpawnedCount < kMaxBenchTracked) {
		gSpawned[gSpawnedCount].ptr = u;
		gSpawned[gSpawnedCount].thingNumber = num;
		gSpawned[gSpawnedCount].handle = h;
		++gSpawnedCount;
	}
}

void ClearTrackedList() {
	for (int i = 0; i < gSpawnedCount; ++i) {
		if (gSpawned[i].handle != kCeEntityHandleInvalid)
			CeEntityHandleUnregisterHandle(gSpawned[i].handle);
	}
	gSpawnedCount = 0;
	gLastSpawned = NULL;
	gLastSpawnedNumber = -1;
	gLastSpawnedHandle = kCeEntityHandleInvalid;
}

void ResetMeasureJob() {
	CePlayUnitTestBenchSetForceFire(false);
	if (gMeasure.trackedRoundHandle != kCeEntityHandleInvalid)
		CeEntityHandleUnregisterHandle(gMeasure.trackedRoundHandle);
	std::memset(&gMeasure, 0, sizeof(gMeasure));
	gMeasure.trackedRoundNumber = -1;
	gMeasure.trackedRoundHandle = kCeEntityHandleInvalid;
}

void BenchCleanup() {
	ResetMeasureJob();
	ClearTrackedList();
	if (PortCeTestBenchCancel) PortCeTestBenchCancel();
}

// Resolve unit index by exact name, case-insensitive name, or '_' -> ' ' substitution
// (convenient for test scripts passing single-token names like Forseti_Light_Tank).
SINT FindUnitIndexFlexible(const char *rawName, char *resolvedOut, size_t resolvedCap) {
	if (!rawName || !rawName[0] || !UPhysicsManager::mUnits) return -1;
	const SINT exact = UPhysicsManager::GetUnitIndex(const_cast<char *>(rawName));
	if (exact >= 0) {
		if (resolvedOut && resolvedCap) std::snprintf(resolvedOut, resolvedCap, "%s", rawName);
		return exact;
	}
	char spaced[128] = {};
	size_t i = 0u;
	for (; rawName[i] && i + 1u < sizeof(spaced); ++i)
		spaced[i] = (rawName[i] == '_') ? ' ' : rawName[i];
	spaced[i] = '\0';

	SINT idx = 0;
	for (CUnitData *d = UPhysicsManager::mUnits->First(); d; d = UPhysicsManager::mUnits->Next(), ++idx) {
		if (d->mName && (CeTestBench::StrEqualsIgnoreCase(d->mName, rawName) ||
		                 CeTestBench::StrEqualsIgnoreCase(d->mName, spaced))) {
			if (resolvedOut && resolvedCap) std::snprintf(resolvedOut, resolvedCap, "%s", d->mName);
			return idx;
		}
	}
	return -1;
}

// ---- bench-start [donor_level] [naval] ----
CeTestResult VerbBenchStart(CeTestArgs &a, CeTestReply &r) {
	if (!PortCeTestBenchStart) {
		CeTestReplyf(r, "test bench provider not linked");
		return CE_TEST_FAILED;
	}
	int donor = CeTestBench::kDefaultDonorLevel;
	bool naval = false;
	for (int i = 1; i < a.count; ++i) {
		if (CeTestBench::StrEqualsIgnoreCase(a.word[i], "naval") ||
		    CeTestBench::StrEqualsIgnoreCase(a.word[i], "water")) {
			naval = true;
		} else {
			donor = std::atoi(a.word[i]);
		}
	}
	const bool ok = PortCeTestBenchStartMode ? PortCeTestBenchStartMode(donor, naval) : PortCeTestBenchStart(donor);
	if (!ok) {
		CeTestReplyf(r, "bench-start failed for donor level %d", donor);
		return CE_TEST_FAILED;
	}
	const int launchLevel = CeTestBench::SanitizeDonorLevel(donor);
	FRONTEND.mSelectedLevel = launchLevel;
	if (FRONTEND.IsRunning())
		FRONTEND.SetQuit(launchLevel);
	else
		GAME.SetQuit(QT_RESTART_LEVEL);
	CeTestReplyf(r, "bench started donor=%d naval=%d world=%d",
	             launchLevel, naval ? 1 : 0, CeTestBench::kBaseWorldId);
	return CE_TEST_DONE;
}

// ---- bench-spawn <unit_name> <x> <y> <z> <yaw_deg> <side> [passive] ----
CeTestResult VerbBenchSpawn(CeTestArgs &a, CeTestReply &r) {
	if (a.count < 7) {
		CeTestReplyf(r, "usage: bench-spawn <unit_name> <x> <y> <z> <yaw_deg> <side> [passive]");
		return CE_TEST_FAILED;
	}
	if (!InPlayingLevel()) {
		CeTestReplyf(r, "waiting for playing level");
		return CE_TEST_PENDING;
	}

	// Support multi-word unit names by parsing trailing fixed arguments from the right.
	bool passive = false;
	int endIdx = a.count;
	if (endIdx > 7 && CeTestBench::StrEqualsIgnoreCase(a.word[endIdx - 1], "passive")) {
		passive = true;
		--endIdx;
	}
	if (endIdx < 7) {
		CeTestReplyf(r, "usage: bench-spawn <unit_name> <x> <y> <z> <yaw_deg> <side> [passive]");
		return CE_TEST_FAILED;
	}

	const char *sideTok = a.word[endIdx - 1];
	const float yawDeg = static_cast<float>(std::atof(a.word[endIdx - 2]));
	const float z = static_cast<float>(std::atof(a.word[endIdx - 3]));
	const float y = static_cast<float>(std::atof(a.word[endIdx - 4]));
	const float x = static_cast<float>(std::atof(a.word[endIdx - 5]));

	int allegiance = CeTestBench::kAllegianceForseti;
	if (!CeTestBench::ParseSideToken(sideTok, &allegiance)) {
		CeTestReplyf(r, "invalid side: %s", sideTok);
		return CE_TEST_FAILED;
	}
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(yawDeg)) {
		CeTestReplyf(r, "non-finite spawn coordinates");
		return CE_TEST_FAILED;
	}

	char rawName[128] = {};
	size_t pos = 0u;
	for (int i = 1; i < endIdx - 5; ++i) {
		if (i > 1 && pos + 1u < sizeof(rawName)) rawName[pos++] = ' ';
		const size_t wlen = std::strlen(a.word[i]);
		for (size_t k = 0u; k < wlen && pos + 1u < sizeof(rawName); ++k)
			rawName[pos++] = a.word[i][k];
	}
	rawName[pos] = '\0';

	char unitName[128] = {};
	const SINT unitIdx = FindUnitIndexFlexible(rawName, unitName, sizeof(unitName));
	if (unitIdx < 0) {
		CeTestReplyf(r, "unknown unit definition: %s", rawName);
		return CE_TEST_FAILED;
	}

	if (PortCeTestBenchPreloadUnitAssets)
		PortCeTestBenchPreloadUnitAssets(unitName);

	CUnitData *unitData = UPhysicsManager::GetUnitData(unitIdx);
	if (!unitData) {
		CeTestReplyf(r, "GetUnitData returned NULL for %s (idx %d)", unitName, static_cast<int>(unitIdx));
		return CE_TEST_FAILED;
	}

	CThing *thing = UPhysicsManager::SpawnThing(unitIdx);
	if (!thing) {
		CeTestReplyf(r, "SpawnThing returned NULL for %s (idx %d)", unitName, static_cast<int>(unitIdx));
		return CE_TEST_FAILED;
	}

	CUnitInitThing init;
	init.mPos = FVector(x, y, z);
	init.mYaw = yawDeg * (3.14159265f / 180.f);
	init.mPitch = 0.0f;
	init.mRoll = 0.0f;
	init.mOrientation.MakeRotationYawF(init.mYaw);
	init.mVelocity = FVector(0.f, 0.f, 0.f);
	init.mStats = unitData;
	init.mMeshNo = 0;
	init.mAllegiance = static_cast<EAllegiance>(allegiance);
	init.mTarget = 0;
	init.mActive = TRUE;
	init.mAttachScriptsToUnits = FALSE;
	std::snprintf(init.mName, sizeof(init.mName), "ce.bench.unit");
	thing->Init(&init);

	if (thing->IsA(THING_TYPE_UNIT)) {
		CUnit *u = static_cast<CUnit *>(thing);
		if (passive) {
			u->SetAIState(AI_OFF);
			u->Stop();
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next()) {
				CUnit *child = cr->ToRead();
				if (child && !child->IsDying()) {
					child->SetAIState(AI_OFF);
					child->Stop();
				}
			}
		}
		RecordSpawned(u);
		std::snprintf(gLastSpawnReport, sizeof(gLastSpawnReport),
		              "unit=%s thing=%d class=%s pos=%.2f,%.2f,%.2f side=%d passive=%d",
		              unitName, u->GetThingNumber(), u->_GetClassName(),
		              u->GetPos().X, u->GetPos().Y, u->GetPos().Z, allegiance, passive ? 1 : 0);
		CeTestReplyf(r, "%s", gLastSpawnReport);
		return CE_TEST_DONE;
	}

	std::snprintf(gLastSpawnReport, sizeof(gLastSpawnReport),
	              "thing=%d class=%s pos=%.2f,%.2f,%.2f",
	              thing->GetThingNumber(), thing->_GetClassName(),
	              thing->GetPos().X, thing->GetPos().Y, thing->GetPos().Z);
	CeTestReplyf(r, "%s", gLastSpawnReport);
	return CE_TEST_DONE;
}

// ---- bench-take <x> <y> ----
CeTestResult VerbBenchTake(CeTestArgs &a, CeTestReply &r) {
	if (a.count < 3) {
		CeTestReplyf(r, "usage: bench-take <x> <y>");
		return CE_TEST_FAILED;
	}
	if (!InPlayingLevel()) {
		CeTestReplyf(r, "waiting for playing level");
		return CE_TEST_PENDING;
	}
	const float tx = static_cast<float>(std::atof(a.word[1]));
	const float ty = static_cast<float>(std::atof(a.word[2]));
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
	if (!engine) {
		CeTestReplyf(r, "no player battle engine");
		return CE_TEST_FAILED;
	}

	CUnit *best = NULL;
	float bestD2 = 1e30f;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next()) {
		if (!(t->GetThingType() & THING_TYPE_UNIT) || t == (CThing *)engine) continue;
		CUnit *u = static_cast<CUnit *>(t);
		if (u->IsDying() || u->GetLife() <= 0.f || u->GetAllegiance() != engine->GetAllegiance()) continue;
		const float dx = u->GetPos().X - tx;
		const float dy = u->GetPos().Y - ty;
		const float d2 = dx * dx + dy * dy;
		if (d2 < bestD2) {
			bestD2 = d2;
			best = u;
		}
	}
	if (!best) {
		CeTestReplyf(r, "no live friendly unit near (%.1f, %.1f)", tx, ty);
		return CE_TEST_FAILED;
	}
	const char *reason = NULL;
	if (!CePlayUnitTestBenchTake(best, &reason)) {
		CeTestReplyf(r, "take refused for thing=%d (%s): %s",
		             best->GetThingNumber(), best->_GetClassName(), reason ? reason : "unknown");
		return CE_TEST_FAILED;
	}
	CeTestReplyf(r, "taking thing=%d class=%s name=%s",
	             best->GetThingNumber(), best->_GetClassName(),
	             (best->GetUnitData() && best->GetUnitData()->mName) ? best->GetUnitData()->mName : "-");
	return CE_TEST_DONE;
}

// ---- bench-pilot-last ----
CeTestResult VerbBenchPilotLast(CeTestArgs &, CeTestReply &r) {
	if (!InPlayingLevel()) {
		CeTestReplyf(r, "waiting for playing level");
		return CE_TEST_PENDING;
	}
	CUnit *u = ResolveLiveUnit(gLastSpawned, gLastSpawnedNumber, gLastSpawnedHandle);
	if (!u) {
		CeTestReplyf(r, "no live last-spawned unit");
		return CE_TEST_FAILED;
	}
	const char *reason = NULL;
	if (!CePlayUnitTestBenchTake(u, &reason)) {
		CeTestReplyf(r, "pilot-last refused for thing=%d (%s): %s",
		             u->GetThingNumber(), u->_GetClassName(), reason ? reason : "unknown");
		return CE_TEST_FAILED;
	}
	CeTestReplyf(r, "piloting thing=%d class=%s name=%s",
	             u->GetThingNumber(), u->_GetClassName(),
	             (u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : "-");
	return CE_TEST_DONE;
}

// ---- bench-aim <yaw_deg> <pitch_deg> ----
CeTestResult VerbBenchAim(CeTestArgs &a, CeTestReply &r) {
	if (a.count < 3) {
		CeTestReplyf(r, "usage: bench-aim <yaw_deg> <pitch_deg>");
		return CE_TEST_FAILED;
	}
	if (!CePlayUnitDrivingNow()) {
		CeTestReplyf(r, "not driving a unit");
		return CE_TEST_FAILED;
	}
	const float yawRad = static_cast<float>(std::atof(a.word[1])) * (3.14159265f / 180.f);
	const float pitchRad = static_cast<float>(std::atof(a.word[2])) * (3.14159265f / 180.f);
	if (!CePlayUnitTestBenchSetLook(yawRad, pitchRad)) {
		CeTestReplyf(r, "failed to set look angles");
		return CE_TEST_FAILED;
	}
	CeTestReplyf(r, "aim yaw=%.2f pitch=%.2f", static_cast<float>(std::atof(a.word[1])), static_cast<float>(std::atof(a.word[2])));
	return CE_TEST_DONE;
}

// ---- bench-aim-at <x> <y> <z> ----
static int gAimAtSteps = 0;

CeTestResult VerbBenchAimAt(CeTestArgs &a, CeTestReply &r) {
	if (a.count < 4) {
		gAimAtSteps = 0;
		CeTestReplyf(r, "usage: bench-aim-at <x> <y> <z>");
		return CE_TEST_FAILED;
	}
	if (!CePlayUnitDrivingNow()) {
		gAimAtSteps = 0;
		CeTestReplyf(r, "not driving a unit");
		return CE_TEST_FAILED;
	}
	const float to[3] = {
		static_cast<float>(std::atof(a.word[1])),
		static_cast<float>(std::atof(a.word[2])),
		static_cast<float>(std::atof(a.word[3]))
	};
	// Aim from the camera orbit anchor (exact pivot the center reticle ray passes through for
	// side==0 vehicles/turrets/artillery/aircraft/naval), falling back to camera eye or unit pose.
	CCamera *cam = GAME.GetCurrentCamera(0);
	float from[3] = {0.f, 0.f, 0.f};
	if (!CePlayUnitTestBenchAimAnchor(from)) {
		if (cam) {
			const FVector ep = cam->GetPos();
			from[0] = ep.X; from[1] = ep.Y; from[2] = ep.Z;
		} else if (!CePlayUnitDrivenPose(from, NULL, NULL)) {
			gAimAtSteps = 0;
			CeTestReplyf(r, "no active camera or unit pose");
			return CE_TEST_FAILED;
		}
	}
	float yawRad = 0.f, pitchRad = 0.f;
	if (!CeTestBench::ComputeAimYawPitch(from, to, &yawRad, &pitchRad)) {
		gAimAtSteps = 0;
		CeTestReplyf(r, "degenerate aim-at vector");
		return CE_TEST_FAILED;
	}
	// Accept pitch clamping gracefully (e.g. units with limited depression/elevation still aim as close as allowed).
	(void)CePlayUnitTestBenchSetLook(yawRad, pitchRad);
	++gAimAtSteps;
	if (gAimAtSteps < 3)
		return CE_TEST_PENDING;
	gAimAtSteps = 0;
	CeTestReplyf(r, "aim-at (%.2f,%.2f,%.2f) yaw=%.2f pitch=%.2f",
	             to[0], to[1], to[2], yawRad * (180.f / 3.14159265f), pitchRad * (180.f / 3.14159265f));
	return CE_TEST_DONE;
}

bool IsBenchProjectile(CThing *t) {
	if (!t) return false;
	if (t->GetThingType() & THING_TYPE_AMMUNITION) return true;
	const char *cls = t->_GetClassName();
	return cls && !std::strcmp(cls, "CMissile");
}

bool IsBenchRoundOwnedBySide(CThing *t, int wantAlleg) {
	if (!t) return false;
	const char *cls = t->_GetClassName();
	if (cls && (!std::strcmp(cls, "CRound") || !std::strcmp(cls, "CMissile")))
		return static_cast<int>(static_cast<CRound *>(t)->mAllegiance) == wantAlleg;
	return true;
}

// ---- bench-fire-measure <shots> ----
CeTestResult VerbBenchFireMeasure(CeTestArgs &a, CeTestReply &r) {
	if (a.count < 2) {
		CeTestReplyf(r, "usage: bench-fire-measure <shots>");
		return CE_TEST_FAILED;
	}
	if (!InPlayingLevel() || !CePlayUnitDrivingNow()) {
		ResetMeasureJob();
		CeTestReplyf(r, "must be driving a unit in a playing level");
		return CE_TEST_FAILED;
	}

	if (!gMeasure.active) {
		int want = std::atoi(a.word[1]);
		if (want < 1) want = 1;
		if (want > 16) want = 16;
		std::memset(&gMeasure, 0, sizeof(gMeasure));
		gMeasure.active = true;
		gMeasure.targetShots = want;
		gMeasure.maxTicks = want * 90 + 180;
		if (gMeasure.maxTicks > 360) gMeasure.maxTicks = 360;
		gMeasure.trackedRoundNumber = -1;
		gMeasure.trackedRoundHandle = kCeEntityHandleInvalid;
		// Snapshot already-in-flight ammunition/missiles so only projectiles spawned during this measurement are paired with launch telemetry.
		ListIterator<CThing> preIt(&WORLD.GetThingNB());
		for (CThing *t = preIt.First(); t && gMeasure.seenRoundCount < 64; t = preIt.Next()) {
			if (IsBenchProjectile(t))
				gMeasure.seenRoundNumbers[gMeasure.seenRoundCount++] = t->GetThingNumber();
		}
		CePlayUnitTestBenchSetForceFire(true);
	}

	++gMeasure.ticksElapsed;
	CePlayUnitBenchSnapshot snap = {};
	CePlayUnitTestBenchSnapshot(&snap);
	if (snap.unitName[0]) std::snprintf(gMeasure.unitName, sizeof(gMeasure.unitName), "%s", snap.unitName);
	if (snap.weaponName[0]) std::snprintf(gMeasure.weaponName, sizeof(gMeasure.weaponName), "%s", snap.weaponName);

	// Track live rounds/missiles owned by the driven unit (or any newly spawned projectile while firing).
	CThing *liveRound = NULL;
	if (gMeasure.trackedRound) {
		ListIterator<CThing> it(&WORLD.GetThingNB());
		for (CThing *t = it.First(); t; t = it.Next()) {
			if (t != gMeasure.trackedRound) continue;
			const bool ok = (gMeasure.trackedRoundHandle != kCeEntityHandleInvalid)
				? CeEntityHandleMatches(t, gMeasure.trackedRoundHandle)
				: (t->GetThingNumber() == gMeasure.trackedRoundNumber);
			if (ok && IsBenchProjectile(t) && !t->IsDying()) {
				liveRound = t;
				const FVector rp = t->GetPos();
				gMeasure.lastRoundPos[0] = rp.X;
				gMeasure.lastRoundPos[1] = rp.Y;
				gMeasure.lastRoundPos[2] = rp.Z;
				break;
			}
		}
		if (!liveRound) {
			// Tracked round just impacted or expired: compute miss metrics!
			CeTestBench::ShotMetrics metrics = {};
			float missM = -1.f, rangeErr = 0.f, deflErr = 0.f;
			if (CeTestBench::ComputeShotMetrics(gMeasure.launchReticle, gMeasure.launchBarrel,
			                                    gMeasure.lastRoundPos, &metrics, gMeasure.launchMuzzle)) {
				missM = metrics.miss3dMeters;
				rangeErr = metrics.signedRangeErrMeters;
				deflErr = metrics.signedDeflectionErrMeters;
				gMeasure.sumMiss += missM;
				if (missM > gMeasure.maxMiss) gMeasure.maxMiss = missM;
			}
			++gMeasure.shotsMeasured;
			std::snprintf(gLastMeasureReport, sizeof(gLastMeasureReport),
			              "unit=%s weapon=%s reticle_pt=%.2f,%.2f,%.2f muzzle_pt=%.2f,%.2f,%.2f barrel_pt=%.2f,%.2f,%.2f impact_pt=%.2f,%.2f,%.2f miss_m=%.3f range_err_m=%.3f defl_err_m=%.3f fire_state=%d",
			              gMeasure.unitName, gMeasure.weaponName,
			              gMeasure.launchReticle[0], gMeasure.launchReticle[1], gMeasure.launchReticle[2],
			              gMeasure.launchMuzzle[0], gMeasure.launchMuzzle[1], gMeasure.launchMuzzle[2],
			              gMeasure.launchBarrel[0], gMeasure.launchBarrel[1], gMeasure.launchBarrel[2],
			              gMeasure.lastRoundPos[0], gMeasure.lastRoundPos[1], gMeasure.lastRoundPos[2],
			              missM, rangeErr, deflErr, gMeasure.launchFireState);
			PortSessionLog(PORT_SESSION_GAME, false, "bench-fire-measure: %s", gLastMeasureReport);
			if (gMeasure.trackedRoundHandle != kCeEntityHandleInvalid)
				CeEntityHandleUnregisterHandle(gMeasure.trackedRoundHandle);
			gMeasure.trackedRound = NULL;
			gMeasure.trackedRoundNumber = -1;
			gMeasure.trackedRoundHandle = kCeEntityHandleInvalid;
		}
	}

	if (!gMeasure.trackedRound && gMeasure.shotsFired < gMeasure.targetShots) {
		// Look for a newly launched friendly projectile (CRound or CMissile owned by player's side) not seen before this tick.
		CPlayer *player = GAME.GetPlayer(0);
		CBattleEngine *be = player ? player->GetBattleEngine() : NULL;
		const int wantAlleg = be ? static_cast<int>(be->GetAllegiance()) : CeTestBench::kAllegianceForseti;
		ListIterator<CThing> it(&WORLD.GetThingNB());
		for (CThing *t = it.First(); t; t = it.Next()) {
			if (!IsBenchProjectile(t) || t->IsDying()) continue;
			if (!IsBenchRoundOwnedBySide(t, wantAlleg)) continue;
			const int num = t->GetThingNumber();
			bool alreadySeen = false;
			for (int s = 0; s < gMeasure.seenRoundCount; ++s) {
				if (gMeasure.seenRoundNumbers[s] == num) { alreadySeen = true; break; }
			}
			if (alreadySeen) continue;
			if (gMeasure.seenRoundCount < 64)
				gMeasure.seenRoundNumbers[gMeasure.seenRoundCount++] = num;
			gMeasure.trackedRound = t;
			gMeasure.trackedRoundNumber = num;
			gMeasure.trackedRoundHandle = CeEntityHandleFor(t);
			for (int k = 0; k < 3; ++k) {
				gMeasure.launchReticle[k] = snap.reticlePt[k];
				gMeasure.launchMuzzle[k] = snap.muzzlePt[k];
				gMeasure.launchBarrel[k] = snap.barrelPt[k];
			}
			const FVector rp = t->GetPos();
			gMeasure.lastRoundPos[0] = rp.X;
			gMeasure.lastRoundPos[1] = rp.Y;
			gMeasure.lastRoundPos[2] = rp.Z;
			gMeasure.launchFireState = snap.fireState;
			++gMeasure.shotsFired;
			break;
		}
	}
	// Mark any additional burst rounds/missiles spawned while already tracking another projectile as seen so they aren't
	// mispaired with a later bomber/turret pose after the tracked projectile lands.
	if (gMeasure.trackedRound) {
		ListIterator<CThing> seenIt(&WORLD.GetThingNB());
		for (CThing *t = seenIt.First(); t && gMeasure.seenRoundCount < 64; t = seenIt.Next()) {
			if (!IsBenchProjectile(t)) continue;
			const int num = t->GetThingNumber();
			bool found = false;
			for (int s = 0; s < gMeasure.seenRoundCount; ++s) {
				if (gMeasure.seenRoundNumbers[s] == num) { found = true; break; }
			}
			if (!found) gMeasure.seenRoundNumbers[gMeasure.seenRoundCount++] = num;
		}
	}

	if (gMeasure.shotsFired >= gMeasure.targetShots) {
		CePlayUnitTestBenchSetForceFire(false);
	}

	int effectiveMaxTicks = gMeasure.maxTicks;
	if (gMeasure.trackedRound) {
		int flightGrace = 240;
		const char *cls = gMeasure.trackedRound->_GetClassName();
		if (cls && (!std::strcmp(cls, "CRound") || !std::strcmp(cls, "CMissile"))) {
			CRound *rd = static_cast<CRound *>(gMeasure.trackedRound);
			if (rd->mData && rd->mData->mLifeSpan > 12.f) {
				int lifeTicks = static_cast<int>(rd->mData->mLifeSpan * 20.f) + 60;
				if (lifeTicks > 1300) lifeTicks = 1300;
				if (lifeTicks > flightGrace) flightGrace = lifeTicks;
			}
		}
		effectiveMaxTicks = gMeasure.maxTicks + flightGrace;
	}
	if (gMeasure.shotsMeasured >= gMeasure.targetShots || gMeasure.ticksElapsed >= effectiveMaxTicks) {
		if (gMeasure.shotsMeasured == 0) {
			// No projectile observed (e.g., hitscan/blocked/out-of-range) or still in flight at timeout: log full snapshot + last tracked pos.
			int hasTarget = -1;
			if (gMeasure.trackedRound) {
				const char *cls = gMeasure.trackedRound->_GetClassName();
				if (cls && (!std::strcmp(cls, "CRound") || !std::strcmp(cls, "CMissile"))) {
					hasTarget = static_cast<CRound *>(gMeasure.trackedRound)->mUnknownE8.ToRead() ? 1 : 0;
				}
			}
			std::snprintf(gLastMeasureReport, sizeof(gLastMeasureReport),
			              "unit=%s weapon=%s reticle_pt=%.2f,%.2f,%.2f muzzle_pt=%.2f,%.2f,%.2f barrel_pt=%.2f,%.2f,%.2f impact_pt=nan,nan,nan last_pt=%.2f,%.2f,%.2f has_target=%d miss_m=-1.000 fire_state=%d fired=%d ticks=%d",
			              snap.unitName, snap.weaponName,
			              snap.reticlePt[0], snap.reticlePt[1], snap.reticlePt[2],
			              snap.muzzlePt[0], snap.muzzlePt[1], snap.muzzlePt[2],
			              snap.barrelPt[0], snap.barrelPt[1], snap.barrelPt[2],
			              gMeasure.lastRoundPos[0], gMeasure.lastRoundPos[1], gMeasure.lastRoundPos[2],
			              hasTarget, snap.fireState, gMeasure.shotsFired, gMeasure.ticksElapsed);
			PortSessionLog(PORT_SESSION_GAME, false, "bench-fire-measure: %s", gLastMeasureReport);
		}
		CeTestReplyf(r, "%s", gLastMeasureReport);
		ResetMeasureJob();
		return CE_TEST_DONE;
	}

	return CE_TEST_PENDING;
}

// ---- bench-clear ----
CeTestResult VerbBenchClear(CeTestArgs &, CeTestReply &r) {
	ResetMeasureJob();
	int removed = 0;
	for (int i = 0; i < gSpawnedCount; ++i) {
		CUnit *u = ResolveLiveUnit(gSpawned[i].ptr, gSpawned[i].thingNumber, gSpawned[i].handle);
		if (u && !u->IsShuttingDown()) {
			u->Shutdown();
			++removed;
		}
	}
	ClearTrackedList();
	CeTestReplyf(r, "cleared %d bench units", removed);
	return CE_TEST_DONE;
}

// ---- bench-list-units ----
CeTestResult VerbBenchListUnits(CeTestArgs &, CeTestReply &r) {
	int totalDefs = 0, liveUnits = 0, takeableLive = 0;
	if (UPhysicsManager::mUnits) {
		for (CUnitData *d = UPhysicsManager::mUnits->First(); d; d = UPhysicsManager::mUnits->Next()) {
			++totalDefs;
			if (d->mName) {
				PortSessionLog(PORT_SESSION_GAME, false,
				               "bench-unit-def: idx=%d name=%s behaviour=%d",
				               totalDefs - 1, d->mName, static_cast<int>(d->mBehaviour));
			}
		}
	}
	if (GAME.GetGameState() != GAME_STATE_NOT_RUNNING) {
		ListIterator<CThing> it(&WORLD.GetThingNB());
		for (CThing *t = it.First(); t; t = it.Next()) {
			if (!(t->GetThingType() & THING_TYPE_UNIT)) continue;
			CUnit *u = static_cast<CUnit *>(t);
			++liveUnits;
			char clsName[32] = {};
			char reason[32] = {};
			const int ok = CePlayUnitTestBenchUnitVerdict(u, clsName, sizeof(clsName), reason, sizeof(reason));
			if (ok > 0) ++takeableLive;
			const char *uname = (u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : "-";
			PortSessionLog(PORT_SESSION_GAME, false,
			               "bench-unit-live: thing=%d cpp=%s name=%s class=%s verdict=%s",
			               u->GetThingNumber(), u->_GetClassName(), uname, clsName, reason);
		}
	}
	std::snprintf(gLastUnitsSummary, sizeof(gLastUnitsSummary),
	              "defs=%d live=%d takeable=%d", totalDefs, liveUnits, takeableLive);
	CeTestReplyf(r, "%s", gLastUnitsSummary);
	return CE_TEST_DONE;
}

bool StateBenchActive(char *out, size_t size) {
	const bool active = PortCeTestBenchActive && PortCeTestBenchActive();
	std::snprintf(out, size, "%d", active ? 1 : 0);
	return true;
}

bool StateBenchLastSpawn(char *out, size_t size) {
	if (!gLastSpawnReport[0]) return false;
	std::snprintf(out, size, "%s", gLastSpawnReport);
	return true;
}

bool StateBenchMeasure(char *out, size_t size) {
	if (!gLastMeasureReport[0]) return false;
	std::snprintf(out, size, "%s", gLastMeasureReport);
	return true;
}

bool StateBenchUnits(char *out, size_t size) {
	if (!gLastUnitsSummary[0]) return false;
	std::snprintf(out, size, "%s", gLastUnitsSummary);
	return true;
}

struct BenchCleanupRegistrar {
	BenchCleanupRegistrar() { CeTestKitRegisterCleanup(BenchCleanup); }
} gBenchCleanupReg;

} // namespace

CE_TEST_VERB("bench-start", "bench-start [donor_level]: launch blank controlled test bench arena", CE_TEST_INPUT, VerbBenchStart);
CE_TEST_VERB("bench-spawn", "bench-spawn <unit_name> <x> <y> <z> <yaw_deg> <side> [passive]: preload & spawn unit", CE_TEST_INPUT, VerbBenchSpawn);
CE_TEST_VERB("bench-take", "bench-take <x> <y>: take control of nearest friendly unit via Play Any Unit", CE_TEST_INPUT, VerbBenchTake);
CE_TEST_VERB("bench-pilot-last", "bench-pilot-last: take control of the most recently spawned bench unit", CE_TEST_INPUT, VerbBenchPilotLast);
CE_TEST_VERB("bench-aim", "bench-aim <yaw_deg> <pitch_deg>: aim Play Any Unit camera to angles", CE_TEST_INPUT, VerbBenchAim);
CE_TEST_VERB("bench-aim-at", "bench-aim-at <x> <y> <z>: aim Play Any Unit camera at world point", CE_TEST_INPUT, VerbBenchAimAt);
CE_TEST_VERB("bench-fire-measure", "bench-fire-measure <shots>: fire and log reticle/muzzle/barrel/impact miss", CE_TEST_INPUT, VerbBenchFireMeasure);
CE_TEST_VERB("bench-clear", "bench-clear: remove all bench-spawned units", CE_TEST_INPUT, VerbBenchClear);
CE_TEST_VERB("bench-list-units", "bench-list-units: list UPhysicsManager unit defs and live FactsOf verdicts", CE_TEST_INPUT, VerbBenchListUnits);

CE_TEST_STATE("bench.active", StateBenchActive);
CE_TEST_STATE("bench.last_spawn", StateBenchLastSpawn);
CE_TEST_STATE("bench.measure", StateBenchMeasure);
CE_TEST_STATE("bench.units", StateBenchUnits);

#endif
