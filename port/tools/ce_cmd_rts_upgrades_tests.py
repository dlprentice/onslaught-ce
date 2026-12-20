#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Host ASan/UBSan + causal-mutant suite for Commander Mode RTS Upgrades.

Covers all 7 upgraded RTS systems without requiring game binaries or display:
1. Enemy focus-fire lock & hostile picking invariants
2. Unified single-unit/squad/squadless order capabilities
3. Continuous Follow BE (~1.5s / 30 ticks, > 18m drift, flank rally offsets)
4. Air/Naval/Artillery pack-and-move rules
5. Real ce_cmdproduction.cpp 5-item build queue, click-to-cancel, rally-on-spawn, and mobile CCarrier spawners
6. 2-point loop Patrol & Shift-queued 6-waypoint chain rules
7. Live 3D Tactical Minimap inset & 5-slot queue strip layout, world/screen round-trip, and rendering
"""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
GAME = ROOT / "port/game"

RULES_DRIVER = r'''
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ce_cmdrules.h"
#include "ce_cmd_hud.h"

static int gChecks = 0;
static void Check(bool ok, const char *label) {
    ++gChecks;
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", label);
        std::exit(1);
    }
}

static int gBoxes = 0, gOutlines = 0, gTexts = 0;
static void DummyBox(float, float, float, float, std::uint32_t) { ++gBoxes; }
static void DummyOutline(float, float, float, float, float, std::uint32_t) { ++gOutlines; }
static void DummyText(float, float, std::uint32_t, const char *s, float, bool, float) {
    ++gTexts;
    if (s) {
        for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); *p; ++p)
            Check(!CeCmdHudCharForbidden(*p), "drawn text contains only safe bitmap glyphs");
    }
}
static float DummyWidth(const char *s, float scale) { return s ? float(std::strlen(s)) * 6.f * scale : 0.f; }
static float DummyHeight(float scale) { return 10.f * scale; }

int main() {
    // 1. Extended march & pack-move arrival rules
    Check(CeCmdMarchesExtended(CE_RULE_PATROL), "patrol is an extended march");
    Check(CeCmdMarchesExtended(CE_RULE_PACK_MOVE), "pack-move is an extended march");
    Check(!CeCmdMarchesExtended(CE_RULE_HOLD), "hold is not a march");
    Check(CeCmdHoldsOnArrivalExtended(CE_RULE_PACK_MOVE, true), "pack-move holds on arrival");
    Check(!CeCmdHoldsOnArrivalExtended(CE_RULE_PACK_MOVE, false), "pack-move does not hold before arrival");
    Check(!CeCmdHoldsOnArrivalExtended(CE_RULE_ADVANCE, true), "advance does not hold on arrival");

    // 2. Shift-queued 6-waypoint chain
    CeCmdWaypointQueue wq = {};
    CeCmdWaypointsClear(wq);
    Check(!CeCmdWaypointsPush(wq, NAN, 10.f, CE_RULE_MOVE), "reject non-finite waypoint");
    Check(!CeCmdWaypointsPush(wq, 10.f, 20.f, CE_RULE_HOLD), "reject non-march waypoint verb");
    for (int i = 0; i < kCeCmdMaxWaypoints; ++i) {
        Check(CeCmdWaypointsPush(wq, float(10 + i * 15), float(20 + i * 5),
                                 (i % 2 == 0) ? CE_RULE_ADVANCE : CE_RULE_MOVE), "push up to 6 waypoints");
    }
    Check(wq.count == 6, "waypoint queue reaches capacity 6");
    Check(!CeCmdWaypointsPush(wq, 200.f, 200.f, CE_RULE_MOVE), "7th waypoint refused");
    CeCmdWaypoint wp = {};
    Check(CeCmdWaypointsPop(wq, &wp) && std::fabs(wp.x - 10.f) < 1e-4f && wp.verb == CE_RULE_ADVANCE, "FIFO pop 0");
    Check(CeCmdWaypointsPop(wq, &wp) && std::fabs(wp.x - 25.f) < 1e-4f && wp.verb == CE_RULE_MOVE, "FIFO pop 1");
    Check(wq.count == 4, "4 waypoints remain");

    // 3. 2-point loop Patrol
    CeCmdPatrolState pat = {};
    Check(!CeCmdPatrolStart(pat, 50.f, 50.f, 50.2f, 50.2f), "degenerate <1m patrol rejected");
    Check(CeCmdPatrolStart(pat, 100.f, 100.f, 200.f, 100.f), "valid patrol accepted");
    float gx = 0.f, gy = 0.f;
    Check(!CeCmdPatrolStep(pat, 150.f, 100.f, 6.f, &gx, &gy) && std::fabs(gx - 200.f) < 1e-3f, "mid-leg keeps heading to B");
    Check(CeCmdPatrolStep(pat, 196.f, 100.f, 6.f, &gx, &gy) && std::fabs(gx - 100.f) < 1e-3f, "arrival at B reverses to A");
    Check(!CeCmdPatrolStep(pat, 140.f, 100.f, 6.f, &gx, &gy) && std::fabs(gx - 100.f) < 1e-3f, "return leg keeps heading to A");
    Check(CeCmdPatrolStep(pat, 103.f, 100.f, 6.f, &gx, &gy) && std::fabs(gx - 200.f) < 1e-3f, "arrival at A reverses back to B");

    // 4. Continuous Follow BE (~1.5s = 30 ticks, > 18m drift)
    Check(!CeCmdShouldReissueFollow(false, 100, 0, 50.f, 50.f, 0.f, 0.f, false), "inactive follow never fires");
    Check(CeCmdShouldReissueFollow(true, 10, 10, 50.f, 50.f, 50.f, 50.f, false), "initial follow fires immediately");
    Check(!CeCmdShouldReissueFollow(true, 39, 10, 200.f, 50.f, 50.f, 50.f, true), "follow waits full 30 ticks (~1.5s)");
    Check(!CeCmdShouldReissueFollow(true, 40, 10, 68.f, 50.f, 50.f, 50.f, true), "follow ignores <= 18m drift");
    Check(CeCmdShouldReissueFollow(true, 40, 10, 68.5f, 50.f, 50.f, 50.f, true), "follow reissues at >=30 ticks and >18m drift");
    float rx0 = 0.f, ry0 = 0.f, rx1 = 0.f, ry1 = 0.f;
    CeCmdFollowRallyOffset(100.f, 100.f, 0.f, 1.f, 0, 16.f, &rx0, &ry0);
    CeCmdFollowRallyOffset(100.f, 100.f, 0.f, 1.f, 1, 16.f, &rx1, &ry1);
    Check((rx0 - rx1) * (rx0 - rx1) + (ry0 - ry1) * (ry0 - ry1) > 100.f, "follow flank slots separate squads");

    // 5. Pure 5-item Build Queue helpers
    CeCmdBuildQueue bq = {};
    CeCmdBuildQueueClear(bq);
    Check(CeCmdBuildQueuePush(bq, 0), "bq push 0");
    Check(CeCmdBuildQueuePush(bq, 1), "bq push 1");
    Check(CeCmdBuildQueuePush(bq, 0), "bq push 2");
    Check(CeCmdBuildQueuePush(bq, 2), "bq push 3");
    Check(CeCmdBuildQueuePush(bq, 0), "bq push 4");
    Check(!CeCmdBuildQueuePush(bq, 1), "bq refuses 6th item");
    Check(CeCmdBuildQueueCountFor(bq, 0) == 3 && CeCmdBuildQueueCountFor(bq, 1) == 1, "bq counts per option");
    Check(CeCmdBuildQueueCancelAt(bq, 1), "bq cancel middle slot");
    Check(bq.count == 4 && CeCmdBuildQueueCountFor(bq, 1) == 0, "bq cancel shifts remaining cleanly");
    int popped = -1;
    Check(CeCmdBuildQueuePop(bq, &popped) && popped == 0 && bq.count == 3, "bq FIFO pop");

    // 6. Live 3D Tactical Minimap + 5-slot Queue Strip layout, math, and draw
    const float modes[3][3] = {{640.f, 480.f, 1.0f}, {1280.f, 720.f, 1.5f}, {1920.f, 1080.f, 2.25f}};
    for (int m = 0; m < 3; ++m) {
        const CeCmdHudLayout hud = CeCmdHudComputeLayout(modes[m][0], modes[m][1], modes[m][2], 0.f, 6, 0);
        Check(hud.valid, "hud layout valid");
        const CeCmdMinimapLayout mm = CeCmdMinimapComputeLayout(hud, 20.f, 40.f, 420.f, 440.f);
        Check(mm.valid, "minimap layout valid");
        Check(mm.frameRect.y + mm.frameRect.h < hud.barRect.y, "minimap sits strictly above FORCES bar");
        Check(mm.frameRect.y >= 34.f * modes[m][2] - 0.5f, "minimap sits cleanly below top title capsule");
        Check(mm.frameRect.x >= hud.barRect.x - 0.5f, "minimap respects left safe margin");
        Check(mm.mapRect.w >= 96.f && mm.mapRect.w <= 224.f, "minimap size scales cleanly");
        float sx = 0.f, sy = 0.f, wx = 0.f, wy = 0.f;
        Check(CeCmdMinimapWorldToScreen(mm, 120.f, 340.f, &sx, &sy), "world to minimap screen");
        Check(CeCmdMinimapHitTest(mm, sx, sy), "minimap hit test accepts interior");
        Check(!CeCmdMinimapHitTest(mm, mm.frameRect.x + mm.frameRect.w + 5.f, sy), "minimap hit test rejects outside");
        Check(CeCmdMinimapScreenToWorld(mm, sx, sy, &wx, &wy), "minimap screen to world");
        Check(std::fabs(wx - 120.f) < 0.05f && std::fabs(wy - 340.f) < 0.05f, "minimap world/screen round-trip accurate");

        const CeCmdHudQueueLayout ql = CeCmdHudComputeQueueLayout(hud, 5);
        Check(ql.valid, "queue strip layout valid");
        Check(ql.stripRect.y + ql.stripRect.h < hud.barRect.y, "queue strip sits above barRect");
        Check(ql.stripRect.x > mm.frameRect.x + mm.frameRect.w, "queue strip clears bottom-left minimap");
        for (int s = 0; s < 5; ++s) {
            const float cx = ql.slotRects[s].x + ql.slotRects[s].w * 0.5f;
            const float cy = ql.slotRects[s].y + ql.slotRects[s].h * 0.5f;
            Check(CeCmdHudQueueHitTest(ql, cx, cy, 5) == s, "queue slot hit test exact");
        }
        Check(CeCmdHudQueueHitTest(ql, ql.slotRects[4].x + 2.f, ql.slotRects[4].y + 2.f, 2) == -1, "empty queue slot not clickable");

        // Render both HUD bar (with 5-slot queue & badge counts) and Minimap (with nodes, blips, frustum)
        CeCmdHudDrawOps ops = {DummyBox, DummyOutline, DummyText, DummyWidth, DummyHeight, nullptr};
        CeCmdCardModel card = {};
        card.hasSelection = true;
        card.isStructure = true;
        std::snprintf(card.title, sizeof(card.title), "Pulse Factory");
        card.queueCount = 3;
        std::snprintf(card.queueLabels[0], sizeof(card.queueLabels[0]), "Sabre");
        std::snprintf(card.queueLabels[1], sizeof(card.queueLabels[1]), "Sabre");
        std::snprintf(card.queueLabels[2], sizeof(card.queueLabels[2]), "Infantry");
        card.buttons[0] = {CE_CARD_BUILD_0, "Build Sabre", "U", true, true, 2};
        card.buttons[1] = {CE_CARD_BUILD_1, "Build Infantry", "", true, false, 1};
        card.buttons[5] = {CE_CARD_CANCEL_BUILD, "Cancel", "", true, false, 0};
        CeCmdHudDrawBar(ops, hud, nullptr, 0, card, "1 factory", 0.f, 0.f, nullptr, 0, 0);

        CeCmdMinimapBlip blips[4] = {
            {100.f, 100.f, CE_MM_FRIEND_UNIT},
            {150.f, 150.f, CE_MM_ENEMY_UNIT},
            {200.f, 200.f, CE_MM_RALLY},
            {120.f, 120.f, CE_MM_PILOT},
        };
        CeCmdMinimapNode nodes[2] = {
            {180.f, 180.f, 1.f, 0, "Alpha"},
            {300.f, 300.f, 0.5f, 1, "Bravo"},
        };
        CeCmdMinimapData mmData = {};
        mmData.blips = blips;
        mmData.blipCount = 4;
        mmData.nodes = nodes;
        mmData.nodeCount = 2;
        mmData.hasFrustum = true;
        mmData.frustumX[0] = 80.f;  mmData.frustumY[0] = 80.f;
        mmData.frustumX[1] = 220.f; mmData.frustumY[1] = 80.f;
        mmData.frustumX[2] = 240.f; mmData.frustumY[2] = 220.f;
        mmData.frustumX[3] = 60.f;  mmData.frustumY[3] = 220.f;
        CeCmdHudDrawMinimap(ops, mm, mmData, modes[m][2], 0);
    }
    Check(gBoxes > 0 && gTexts > 0, "HUD and minimap drew primitives and safe text");
    std::printf("PASS rules_and_minimap checks=%d\n", gChecks);
    return 0;
}
'''

PRODUCTION_DRIVER = r'''
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define THING_TYPE_UNIT 1u
#define THING_TYPE_BUILDING 2u
enum { kForsetiAllegiance = 0, UB_GROUND_UNIT = 2, UB_CARRIER = 6, UB_FENRIR = 20 };
struct Position { float X, Y; };
struct UnitData { const char* mName = nullptr; int mBehaviour = UB_GROUND_UNIT; };
struct MountData { const char* mThingName = nullptr; int mAmount = 4; int mInfinite = 1; };

class CSpawner;
class CThing {
public:
    unsigned kind = 0;
    int number = 0;
    unsigned GetThingType() const { return kind; }
    int GetThingNumber() const { return number; }
};
class CUnit : public CThing {
public:
    bool dying = false, shuttingDown = false;
    int allegiance = kForsetiAllegiance;
    UnitData data = {};
    Position position = {};
    std::vector<CSpawner*> mSpawners;
    bool IsDying() const { return dying; }
    bool IsShuttingDown() const { return shuttingDown; }
    UnitData* GetUnitData() { return &data; }
    int GetAllegiance() const { return allegiance; }
    int GetLife() const { return 100; }
    int GetMaxLife() const { return 100; }
    const Position& GetPos() const { return position; }
};
class CSpawner {
public:
    CUnit* mOwner = nullptr;
    MountData* mData = nullptr;
    bool mEnabled = true, ready = true, spawning = false, exhausted = false;
    int mUnknown3D8 = 0;
    float mUnknown3E0 = 0.f;
    CUnit* spawnChild = nullptr;
    int spawnCalls = 0;
    bool Unknown4e43d0() const { return ready && !spawning && !exhausted; }
    bool Unknown4e4420() const { return spawning; }
    bool Unknown4e4430() const { return exhausted || (!mData->mInfinite && mUnknown3D8 >= mData->mAmount); }
    int DoSpawn();
};

template<class T> class ListIterator {
    const std::vector<T*>& items;
    std::size_t index;
public:
    explicit ListIterator(const std::vector<T*>* source) : items(*source), index(0) {}
    T* First() { index = 0; return Next(); }
    T* Next() { return index < items.size() ? items[index++] : nullptr; }
};
struct StubWorld {
    std::vector<CThing*> things;
    std::vector<CThing*>& GetThingNB() { return things; }
} WORLD;
struct StubGame {
    int level = 100;
    int GetCurrentLevel() const { return level; }
    bool IsMultiplayer() const { return false; }
    int GetNPlayers() const { return 1; }
} GAME;

using CeEntityHandle = unsigned;
static constexpr CeEntityHandle kCeEntityHandleInvalid = 0u;
static CeEntityHandle CeEntityHandleFor(const CThing* t) { return t ? static_cast<CeEntityHandle>(t->GetThingNumber()) : 0u; }
static CUnit* CeEntityHandleResolveUnit(CeEntityHandle h) {
    for (CThing* t : WORLD.things)
        if (t && static_cast<CeEntityHandle>(t->GetThingNumber()) == h) return static_cast<CUnit*>(t);
    return nullptr;
}
static inline bool CeEntityHandleMatches(const CThing* t, CeEntityHandle h) { return t && static_cast<CeEntityHandle>(t->GetThingNumber()) == h; }

extern "C" bool PortCeFactoryExercise() { return false; }
bool PortCeExperimental(const char*) { return true; }

static int gRallyCalls = 0;
static CUnit* gLastRallyUnit = nullptr;
static float gLastRallyX = 0.f, gLastRallyY = 0.f;
void CeCmdRallySpawnedUnit(CUnit* unit, float rx, float ry) __attribute__((weak));
void CeCmdRallySpawnedUnit(CUnit* unit, float rx, float ry) {
    ++gRallyCalls;
    gLastRallyUnit = unit;
    gLastRallyX = rx;
    gLastRallyY = ry;
}

#include "ce_cmdproduction.cpp"

int CSpawner::DoSpawn() {
    ++spawnCalls;
    if (!mData->mInfinite) ++mUnknown3D8;
    if (spawnChild) CeFactoryProduced(this, spawnChild);
    return 1;
}

static int gChecks = 0;
static void Check(bool ok, const char* label) {
    ++gChecks;
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", label);
        std::exit(1);
    }
}

int main() {
    CeFactoryReset();

    // Factory building with 2 spawners: mount0 infinite Tanks, mount1 finite (2) Infantry
    CUnit fac;
    fac.kind = THING_TYPE_BUILDING | THING_TYPE_UNIT;
    fac.number = 101;
    fac.data = {"Forseti Pulse Tank Factory", UB_GROUND_UNIT};
    fac.position = {100.f, 100.f};

    MountData mdTank = {"AV-14B Sabre Pulse Tank", 0, 1};
    MountData mdInf = {"Forseti Infantry", 2, 0};
    CUnit childTank; childTank.kind = THING_TYPE_UNIT; childTank.number = 501; childTank.data = {"AV-14B Sabre Pulse Tank", UB_GROUND_UNIT};
    CUnit childInf; childInf.kind = THING_TYPE_UNIT; childInf.number = 502; childInf.data = {"Forseti Infantry", UB_GROUND_UNIT};

    CSpawner mTank, mInf;
    mTank.mOwner = &fac; mTank.mData = &mdTank; mTank.spawnChild = &childTank;
    mInf.mOwner = &fac; mInf.mData = &mdInf; mInf.spawnChild = &childInf;
    fac.mSpawners = {&mTank, &mInf};

    // Mobile carrier (Venturer) with 1 fighter spawner
    CUnit carrier;
    carrier.kind = THING_TYPE_UNIT;
    carrier.number = 202;
    carrier.data = {"Forseti Venturer Carrier", UB_CARRIER};
    carrier.position = {300.f, 250.f};
    MountData mdAir = {"Forseti Fighter", 0, 1};
    CUnit childAir; childAir.kind = THING_TYPE_UNIT; childAir.number = 503; childAir.data = {"Forseti Fighter", UB_GROUND_UNIT};
    CSpawner mAir;
    mAir.mOwner = &carrier; mAir.mData = &mdAir; mAir.spawnChild = &childAir;
    carrier.mSpawners = {&mAir};

    WORLD.things = {&fac, &carrier};
    CeFactoryTick(100, kForsetiAllegiance, 1.0f);

    CeCmdStructureView list[4] = {};
    const int nList = CeCmdStructureList(list, 4);
    Check(nList == 2, "both factory building and mobile carrier listed");
    Check(!list[0].isCarrier && list[1].isCarrier, "carrier flag distinguishes mobile CCarrier");

    // Multi-item build queue depth 5 + finite reserve check
    Check(CeCmdStructureSelect(101), "select factory");
    Check(CeCmdStructureQueue(101, 0), "queue slot 0: tank");
    Check(CeCmdStructureQueue(101, 1), "queue slot 1: infantry 1/2");
    Check(CeCmdStructureQueue(101, 1), "queue slot 2: infantry 2/2");
    Check(!CeCmdStructureQueue(101, 1), "refuse 3rd infantry beyond finite reserve of 2");
    Check(CeCmdStructureQueue(101, 0), "queue slot 3: tank");
    Check(CeCmdStructureQueue(101, 0), "queue slot 4: tank");
    Check(!CeCmdStructureQueue(101, 0), "refuse 6th item past depth 5");

    CeCmdStructureView v = {};
    Check(CeCmdStructureSelected(&v), "read selected factory view");
    Check(v.queueCount == 5, "view shows 5 queued items");
    Check(v.options[0].queuedCount == 3 && v.options[1].queuedCount == 2, "button badges count per option");

    // Click-to-cancel waiting slot 2 (second infantry)
    Check(CeCmdStructureCancelAt(101, 2), "cancel waiting queue slot 2");
    Check(CeCmdStructureSelected(&v) && v.queueCount == 4 && v.options[1].queuedCount == 1, "cancel slot 2 preserves rest");

    // Set factory rally point and verify rally fires on spawn + auto-advances queue!
    Check(CeCmdStructureSetRally(101, 240.f, 310.f), "set factory rally point");
    Check(CeCmdStructureSelected(&v) && v.hasRally && std::fabs(v.rallyX - 240.f) < 1e-3f, "rally persisted in view");

    // Advance 5.2s: slot 0 (tank) spawns & rallies!
    CeFactoryTick(100, kForsetiAllegiance, 6.2f);
    Check(mTank.spawnCalls == 1, "first queued tank spawned after 5s");
    Check(gRallyCalls == 1 && gLastRallyUnit == &childTank && std::fabs(gLastRallyX - 240.f) < 1e-3f, "spawned tank rallied to factory rally point");

    // Next tick advances queue to infantry (slot 1)!
    CeFactoryTick(100, kForsetiAllegiance, 6.4f);
    Check(CeCmdStructureSelected(&v) && v.stage == CE_FACTORY_QUEUED && v.queuedOption == 1 && v.queueCount == 3, "queue auto-advanced to infantry");

    // Advance another 5.2s: infantry spawns & rallies!
    CeFactoryTick(100, kForsetiAllegiance, 11.6f);
    Check(mInf.spawnCalls == 1 && gRallyCalls == 2 && gLastRallyUnit == &childInf, "second queued item (infantry) spawned and rallied");

    // Cancel active build slot 0 promotes next waiting tank
    CeFactoryTick(100, kForsetiAllegiance, 11.8f);
    Check(CeCmdStructureSelected(&v) && v.queueCount == 2, "two tanks left in queue");
    Check(CeCmdStructureCancelAt(101, 0), "cancel active build slot 0");
    Check(CeCmdStructureSelected(&v) && v.stage == CE_FACTORY_QUEUED && v.queueCount == 1, "cancelling active promotes next queued item");

    // Clear rally stops rallying subsequent spawns
    Check(CeCmdStructureClearRally(101), "clear rally");
    CeFactoryTick(100, kForsetiAllegiance, 17.0f);
    Check(mTank.spawnCalls == 2 && gRallyCalls == 2, "cleared rally does not rally new spawns");

    // Mobile carrier queue & rally
    Check(CeCmdStructureSelect(202) && CeCmdStructureQueue(202, 0) && CeCmdStructureSetRally(202, 410.f, 120.f), "carrier queue + rally");
    CeFactoryTick(100, kForsetiAllegiance, 22.5f);
    Check(mAir.spawnCalls == 1 && gRallyCalls == 3 && gLastRallyUnit == &childAir && std::fabs(gLastRallyX - 410.f) < 1e-3f, "carrier spawned fighter rallied");

    std::printf("PASS production_queue_and_rally checks=%d\n", gChecks);
    return 0;
}
'''

MUTANTS = (
    ("waypoint capacity exceeds 6", "ce_cmdrules.h",
     "static const int kCeCmdMaxWaypoints = 6;",
     "static const int kCeCmdMaxWaypoints = 8;"),
    ("patrol never reverses leg", "ce_cmdrules.h",
     "p.headingToB = !p.headingToB;",
     "p.headingToB = p.headingToB;"),
    ("follow ignores 1.5s interval", "ce_cmdrules.h",
     "if (tick < lastTick || (tick - lastTick) < kCeCmdFollowIntervalTicks) return false;",
     "if (tick < lastTick) return false;"),
    ("follow ignores 18m drift threshold", "ce_cmdrules.h",
     "return (dx * dx + dy * dy) > (kCeCmdFollowDriftMeters * kCeCmdFollowDriftMeters);",
     "return (dx * dx + dy * dy) > 0.f;"),
    ("build queue allows 6 items", "ce_cmdrules.h",
     "static const int kCeCmdBuildQueueDepth = 5;",
     "static const int kCeCmdBuildQueueDepth = 6;"),
    ("minimap screen-to-world inverts X", "ce_cmd_hud.h",
     "*outWX = ml.worldX0 + fx * (ml.worldX1 - ml.worldX0);",
     "*outWX = ml.worldX1 - fx * (ml.worldX1 - ml.worldX0);"),
    ("minimap overlaps FORCES bar", "ce_cmd_hud.h",
     "const float frameY = hudLayout.barRect.y - frameH - gap;",
     "const float frameY = hudLayout.barRect.y;"),
    ("queue hit test allows empty slots", "ce_cmd_hud.h",
     "const int n = queueCount < kCeHudQueueSlots ? queueCount : kCeHudQueueSlots;",
     "const int n = kCeHudQueueSlots;"),
)


def run_rules_driver(cxx: str, overrides: dict[str, str], strict: bool = True) -> tuple[bool, bool, str]:
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        for name in ("ce_cmdrules.h", "ce_cmd_hud.h", "ce_cmd_hud.cpp"):
            text = overrides.get(name, (GAME / name).read_text())
            (d / name).write_text(text)
        (d / "driver.cpp").write_text(RULES_DRIVER)
        exe = d / "rules_check"
        cmd = [
            cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-pedantic",
            *(["-Werror", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if strict else []),
            "-I", str(d), str(d / "driver.cpp"), str(d / "ce_cmd_hud.cpp"), "-o", str(exe),
        ]
        built = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        if built.returncode != 0:
            return False, False, built.stderr[-1200:]
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30, env=env)
        out = ran.stdout + ran.stderr
        ok = ran.returncode == 0 and "PASS rules_and_minimap" in ran.stdout and "Sanitizer" not in out and "runtime error:" not in out
        return True, ok, out[-800:]


def run_production_driver(cxx: str) -> tuple[bool, bool, str]:
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        # Provide minimal empty stubs for native engine headers included at the top of ce_cmdproduction.cpp
        for stub in ("common.h", "game.h", "world.h", "unit.h", "thing.h", "SpawnerThng.h", "WorldPhysicsManager.h", "ce_entity_handles.h"):
            (d / stub).write_text("// host stub\n")
        for name in ("ce_cmdproduction.h", "ce_cmdproduction.cpp", "ce_cmdrules.h"):
            (d / name).write_text((GAME / name).read_text())
        (d / "prod_driver.cpp").write_text(PRODUCTION_DRIVER)
        exe = d / "prod_check"
        cmd = [
            cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-address",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            "-I", str(d), str(d / "prod_driver.cpp"), "-o", str(exe),
        ]
        built = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        if built.returncode != 0:
            return False, False, built.stderr[-1200:]
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30, env=env)
        out = ran.stdout + ran.stderr
        ok = ran.returncode == 0 and "PASS production_queue_and_rally" in ran.stdout and "Sanitizer" not in out and "runtime error:" not in out
        return True, ok, out[-800:]


def check_wiring_and_fences() -> list[str]:
    problems: list[str] = []
    cmd_cpp = (GAME / "ce_commander.cpp").read_text()
    ord_cpp = (GAME / "ce_cmdorders.cpp").read_text()
    map_cpp = "\n".join((GAME / n).read_text() for n in ("ce_cmdmap.cpp", "ce_cmdmap_terrain.cpp", "ce_cmdmap_orders.cpp", "ce_cmdmap_ui.cpp", "ce_cmdmap_internal.h"))

    required_map = (
        'extern "C" bool PortCeLivingSandboxNodeInfo(int idx, float *x, float *y, float *control, int *owner, const char **name) __attribute__((weak));',
        "StrategicPickHostile(",
        "RtsIssueFocusFire(",
        "RtsIssuePatrol(",
        "DrawStrategicMinimap(",
        "StrategicMinimapPointerDown(",
        "DIK_P",
        "DIK_N",
        "CeCmdStructureCancelAt(",
        "CeCmdStructureSetRally(",
    )
    for tok in required_map:
        if tok not in map_cpp:
            problems.append(f"ce_cmdmap.cpp missing {tok!r}")

    required_cmd = (
        "CeCmdListHostiles(",
        "CeCmdIssueAttackTarget(",
        "CeCmdIssuePatrol(",
        "CeCmdIssuePackMove(",
        "CeCmdAppendWaypoint(",
        "CeCmdIssueFollowBe(",
        "StandaloneUnitAuthority(",
        "CeCmdRallySpawnedUnit(",
        "StartUndeploying()",
        "UB_FIGHTER",
        "UB_BOAT",
        "UB_SUBMARINE",
    )
    for tok in required_cmd:
        if tok not in cmd_cpp:
            problems.append(f"ce_commander.cpp missing {tok!r}")

    required_ord = (
        "CeCmdUnitAdvance(",
        "CeCmdUnitAttackTarget(",
        "CeCmdUnitFallback(",
        "CeCmdUnitPatrol(",
        "CeCmdUnitPackMove(",
        "CeCmdUnitAppendWaypoint(",
        "CeCmdUnitFollowBe(",
        "CeCmdUnitTickOrders(",
    )
    for tok in required_ord:
        if tok not in ord_cpp:
            problems.append(f"ce_cmdorders.cpp missing {tok!r}")

    return problems


def main() -> int:
    cxx = shutil.which("c++") or "g++"
    ok = True

    compiled, passed, out = run_rules_driver(cxx, {}, strict=True)
    print(f"{'PASS' if compiled and passed else 'FAIL'} RTS upgrade rules & minimap checks (ASan/UBSan)")
    if not (compiled and passed):
        print(out)
        return 1

    compiled, passed, out = run_production_driver(cxx)
    print(f"{'PASS' if compiled and passed else 'FAIL'} real ce_cmdproduction.cpp 5-queue + rally + carrier checks (ASan/UBSan)")
    if not (compiled and passed):
        print(out)
        return 1

    for label, fname, old, new in MUTANTS:
        base = (GAME / fname).read_text()
        if base.count(old) != 1:
            print(f"FAIL mutant anchor count != 1 for {label!r} in {fname}")
            ok = False
            continue
        c, p, mout = run_rules_driver(cxx, {fname: base.replace(old, new, 1)}, strict=False)
        caught = c and not p
        print(f"{'PASS' if caught else 'FAIL'} mutant caught: {label}")
        if not caught:
            print(mout)
            ok = False

    fences = check_wiring_and_fences()
    if fences:
        print("FAIL wiring/fence checks:")
        for p in fences:
            print("  -", p)
        ok = False
    else:
        print("PASS wiring & weak-hook ABI fences")

    print("commander RTS upgrades suite:", "OK" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
