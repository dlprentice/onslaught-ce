#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Play as a unit, free fire (port/game/ce_playunit.cpp, ce_playunit_rules.h): the production fire region compiled against fake weapons.

The module's free-fire region (between its "free fire (begin)" and "free fire (end)" lines: the ground height, the weapon choice, the view's aim and the native calls) is taken
from the source as it stands and compiled with the real rules header against a fake unit and a fake map. The fake unit mimics the stock handler's phases as they were read from
the game's code (aim; the second phase arms, the first discharges once the unit stands armed; a shot leaves the weapon recovering) and records every call, so what is checked is
who owns the trigger and which native calls are made, with no enemy, no world and no projectile simulation: only the game's own run (a test build's probe on level 201) shows
what the real weapon does with the point. Causal controls change the production text (an AI target kept, the arm or the discharge left out, the held-input gate dropped, the
range or the line not asked, the sky given a point, a cleared weapon not replaced) and each must make the fixture fail.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
PORT = ROOT / "port"
MODULE = PORT / "game/ce_playunit_weapons.cpp"
PLAYUNIT_FILES = ("ce_playunit_weapons.cpp", "ce_playunit_drive.cpp", "ce_playunit.cpp", "ce_playunit_camera.cpp", "ce_playunit_render.cpp")


def read_playunit():
    return "\n".join((PORT / "game" / n).read_text() for n in PLAYUNIT_FILES)
BEGIN = "// ---- free fire (begin)"
END = "// ---- free fire (end)"


def production_region():
    source = MODULE.read_text()
    start = source.index(BEGIN)
    return source[start:source.index(END, start)]


DRIVER = r'''
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <string>
#include <cstring>
#include <cstddef>
#include "ce_playunit_rules.h"
#include "ce_playunit_tactics.h"
#include "ce_playunit_camera.h"
typedef intptr_t SINT;
typedef unsigned long ULONG;
typedef int BOOL;
#define FALSE 0
#define TRUE 1
enum { THING_TYPE_UNIT = 1u << 1, THING_TYPE_AMMUNITION = 1u << 2, THING_TYPE_TREE = 1u << 3, THING_TYPE_EXPLOSION = 1u << 4 };
enum ECollisionType { kCollideNothing = 0, kCollideGround = 1, kCollideWater = 2, kCollideThing = 3 };
struct FVector {
    float X, Y, Z;
    FVector(float x=0, float y=0, float z=0): X(x), Y(y), Z(z) {}
    FVector operator+(const FVector &o) const { return FVector(X + o.X, Y + o.Y, Z + o.Z); }
    FVector operator-(const FVector &o) const { return FVector(X - o.X, Y - o.Y, Z - o.Z); }
    FVector operator*(float s) const { return FVector(X * s, Y * s, Z * s); }
};
struct FMatrix {};
struct CLine {
    FVector start, end;
    CLine(const FVector &a, const FVector &b): start(a), end(b) {}
};
struct CThing {
    ULONG thingType = THING_TYPE_UNIT;
    BOOL dying = FALSE;
    virtual ~CThing() {}
    ULONG GetThingType() const { return thingType; }
    BOOL IsDying() const { return dying; }
};
struct CWorldLineColReport {
    CThing *mHitThing = nullptr;
    SINT mUnknown04 = -1;
    ECollisionType mHitType = kCollideNothing;
    float mDistToImpact = 0.f;
};
// the map: z down, so a higher ground has a lower z
static int gTerrain = 0;		// 0 flat, 1 a ridge across y in -8..-6, 2 deep ocean seabed (+20), 3 ridge behind unit across y in -9..-7
static float gWaterZ = 1000.f;	// far below flat ground by default; set to 0.f for naval/over-water checks
struct Map {
    float Collide(FVector &p) {
        if (gTerrain == 1 && p.Y > -8.f && p.Y < -6.f) return -2.f;
        if (gTerrain == 2) return 20.f;
        if (gTerrain == 3 && p.Y > -9.f && p.Y < -7.f) return -9.f;
        return 0.f;
    }
    float GetWaterLevel() const { return gWaterZ; }
} MAP;
struct FakeHitTarget {
    CThing *thing = nullptr;
    FVector center{0.f, 0.f, 0.f};
    float radius = 1.f;
};
static std::vector<FakeHitTarget> gWorldTargets;
struct World {
    ECollisionType FindFirstThingToHitLine(CLine line, CThing *ignore, CWorldLineColReport *out,
                                           BOOL = FALSE, BOOL = TRUE, int = 2, ULONG = 0, BOOL = FALSE, int = -1) {
        out->mHitThing = nullptr; out->mHitType = kCollideNothing; out->mDistToImpact = 0.f;
        const FVector d = line.end - line.start;
        const float len = std::sqrt(d.X * d.X + d.Y * d.Y + d.Z * d.Z);
        if (!(len > 1e-5f)) return kCollideNothing;
        const FVector dir = d * (1.f / len);
        float bestT = len + 1.f;
        CThing *bestThing = nullptr;
        for (const auto &tgt : gWorldTargets) {
            if (!tgt.thing || tgt.thing == ignore) continue;
            const FVector oc = line.start - tgt.center;
            const float b = oc.X * dir.X + oc.Y * dir.Y + oc.Z * dir.Z;
            const float c = oc.X * oc.X + oc.Y * oc.Y + oc.Z * oc.Z - tgt.radius * tgt.radius;
            const float disc = b * b - c;
            if (disc < 0.f) continue;
            float t = -b - std::sqrt(disc);
            if (t < 0.f) t = -b + std::sqrt(disc);
            if (t >= 0.f && t <= len && t < bestT) { bestT = t; bestThing = tgt.thing; }
        }
        if (bestThing) {
            out->mHitThing = bestThing;
            out->mHitType = kCollideThing;
            out->mDistToImpact = bestT;
            return kCollideThing;
        }
        return kCollideNothing;
    }
} WORLD;
struct CRoundData {
    float mGravity = 0.f;
    BOOL mCanGoUnderWater = TRUE;
};
struct CWeaponData {
    const char *mName = nullptr;
};
struct CWeaponModeData {
    CRoundData *mRound = nullptr;
    float mMaxRange = 80.f;
};
struct CWeapon {
    CWeaponData *mData = nullptr;
    CWeaponModeData *mMode = nullptr;
    CWeaponModeData defaultMode;
    CRoundData defaultRound;
    float lo = 0.f, hi = 80.f;
    bool ready = true;
    FVector primaryPos{0.f, 0.f, 0.f};
    CWeapon() { defaultMode.mRound = &defaultRound; }
    BOOL ReadyToFire() { return ready; }
    float GetMinRange(FVector) { return lo; }
    float GetMaxRange(FVector) { return hi; }
    FVector GetPrimaryPosition() { return primaryPos; }
};
template <class T> struct SPtrSet {
    std::vector<T*> items;
    T *First() const { return items.empty() ? nullptr : items[0]; }
};
template <class T> struct ListIterator {
    std::vector<T*> *list; size_t at = 0;
    explicit ListIterator(SPtrSet<T> *s): list(&s->items) {}
    T *First() { at = 0; return Next(); }
    T *Next() { return at < list->size() ? (*list)[at++] : nullptr; }
};
template <class T> struct CActiveReader {
    T *ptr = nullptr;
    T *ToRead() const { return ptr; }
};
struct CUnit : public CThing {
    CWeapon *mCurrentWeapon = nullptr;
    SPtrSet<CWeapon> mWeapons;
    SPtrSet<CActiveReader<CUnit>> mChildren;
    FVector pos{0.f, 0.f, -1.f};
    FVector launchPos{0.f, 0.f, 0.f};
    int mUnknown168 = 0;			// arming begun
    bool armed = false;			// stands ready to discharge
    int armTicks = 0, recoverTicks = 0;
    // what was asked
    std::vector<int> order;			// 1 aim, 2 discharge, 3 arm
    int aimCalls = 0, armCalls = 0, fireCalls = 0, rounds = 0;
    SINT lastTarget = -1;
    FVector aimed;
    FVector GetPos() const { return pos; }
    float GetLife() const { return 100.f; }
    BOOL Active() const { return TRUE; }
    void GetLaunchPosition(CWeapon *, SINT, FVector &outPos, FMatrix &, BOOL) {
        if (launchPos.X != 0.f || launchPos.Y != 0.f || launchPos.Z != 0.f) outPos = launchPos;
    }
    void WeaponUnknown509140(SINT target, SINT point) {
        ++aimCalls; order.push_back(1); lastTarget = target;
        aimed = *reinterpret_cast<FVector*>(point);
    }
    BOOL Unknown84() { return mCurrentWeapon && armed && mCurrentWeapon->ready; }
    BOOL Unknown74() {
        ++fireCalls; order.push_back(2);
        if (mCurrentWeapon && armed && mCurrentWeapon->ready) {
            ++rounds; mCurrentWeapon->ready = false; recoverTicks = 6; armed = false; mUnknown168 = 0; return TRUE;
        }
        return FALSE;
    }
    BOOL Unknown86() {
        ++armCalls; order.push_back(3);
        if (!mCurrentWeapon || mUnknown168 || armed || !mCurrentWeapon->ready) return FALSE;
        mUnknown168 = 1; armTicks = 3; return TRUE;
    }
    // the unit's own time: arming completes, recovery ends
    void World() {
        if (mUnknown168 && armTicks > 0 && --armTicks == 0) armed = true;
        if (mCurrentWeapon && !mCurrentWeapon->ready && recoverTicks > 0 && --recoverTicks == 0) mCurrentWeapon->ready = true;
    }
};
static FVector gAimPoint;
static bool gAimValid = false;
static bool gIsBomber = false;
static CePlayUnitBallisticArc gBallisticArc = {};
static CePlayUnitCameraRig gUnitViewRig = {};
static bool gUnitViewMade = false;
static float gUnitViewAimStart = 0.f;
static CePlayUnitCameraPose gUnitViewLastPose = {};
static void TestRecordReticle(const float *, bool) {}
@REGION@
static int failed = 0, checks = 0;
static void check(bool ok, const char *name) { ++checks; if (!ok) { ++failed; std::printf("FAIL %s\n", name); } }
static bool near(float a, float b, float e = 0.02f) { return std::fabs(a - b) < e; }
static CePlayUnitLaw Law() { return CePlayUnitClasses()[CE_PLAYUNIT_CLASS_TANK].law; }

struct Run {
    CUnit u; CWeapon gun; std::vector<int> states; FVector aim; bool haveAim = false;
    FVector eye{0.f, -10.f, -8.f}, look{0.f, 0.6f, 0.8f};		// the view: ground 10 along the ray, at y = -4
    Run() {
        gun.mMode = &gun.defaultMode; u.mCurrentWeapon = &gun; u.mWeapons.items = {&gun};
        gWorldTargets.clear(); gUnitViewMade = false; gUnitViewRig = {}; gUnitViewAimStart = 0.f; gUnitViewLastPose = {};
        gIsBomber = false; gBallisticArc = {};
    }
    // one tick, as the module's FireTick makes it (the gate it asks first is the rules' own, checked in ce_playunit_tests.py)
    int Tick(bool held) {
        const CePlayUnitLaw law = Law();
        const int state = FireAim(&u, eye, look, law, &aim, &haveAim);
        DriveFire(&u, aim, haveAim, state, held);
        u.World();
        states.push_back(state);
        return state;
    }
    bool Saw(int s) const { for (int v : states) if (v == s) return true; return false; }
};

int main() {
    // no enemy anywhere: held fire arms, discharges, recovers and arms again, always with no target and at the ground point under the view
    {
        Run r; for (int i = 0; i < 40; ++i) r.Tick(true);
        check(r.u.rounds >= 3, "no_enemy_still_fires");
        check(r.u.lastTarget == 0, "aim_has_no_target");
        check(near(r.u.aimed.X, 0.f) && near(r.u.aimed.Y, -4.f) && near(r.u.aimed.Z, 0.f), "aim_is_the_ground_under_the_view");
        check(r.Saw(CE_PLAYUNIT_FIRE_READY) && r.Saw(CE_PLAYUNIT_FIRE_ARMING) && r.Saw(CE_PLAYUNIT_FIRE_RECOVERING), "state_goes_through_ready_arming_recovering");
        check(r.u.armCalls >= 3 && r.u.fireCalls >= 3, "uses_the_native_arm_and_the_native_discharge");
        // the order inside the held ticks: each aim is followed by the arm (not armed) or the discharge (armed), never both in one tick
        bool paired = r.u.order.size() > 0 && r.u.order.size() % 2 == 0;
        for (size_t i = 0; paired && i + 1 < r.u.order.size(); i += 2) paired = r.u.order[i] == 1 && (r.u.order[i + 1] == 2 || r.u.order[i + 1] == 3);
        check(paired, "aim_comes_before_arm_or_discharge");
        check(r.u.rounds <= 40 / 4, "no_shortcut_on_the_rate_of_fire");
        // a discharge happens only after an arm and never in the tick that arms
        int arms = 0;
        for (int v : r.u.order) if (v == 3) ++arms;
        check(r.u.rounds <= arms, "every_round_follows_an_arm");
    }
    // no hold, no calls
    { Run r; for (int i = 0; i < 20; ++i) r.Tick(false); check(r.u.aimCalls == 0 && r.u.armCalls == 0 && r.u.fireCalls == 0 && r.u.rounds == 0, "no_hold_no_native_calls");
      check(r.Saw(CE_PLAYUNIT_FIRE_READY), "state_is_told_without_a_hold"); }
    // the sky: converges cleanly along the camera ray at weapon reach and stays fireable
    { Run r; r.look = FVector(0.f, 0.6f, -0.8f); for (int i = 0; i < 40; ++i) r.Tick(true);
      const float dx = r.u.aimed.X - r.u.pos.X, dy = r.u.aimed.Y - r.u.pos.Y, dz = r.u.aimed.Z - (r.u.pos.Z - 1.f);
      check(r.u.rounds >= 1 && near(std::sqrt(dx * dx + dy * dy + dz * dz), 80.f * 0.99f, 0.5f), "the_sky_is_fired_at_the_weapons_reach");
      check(r.u.aimed.Y > r.u.pos.Y && r.u.aimed.Z < r.u.pos.Z, "the_sky_is_fired_along_the_look");
      check(!r.Saw(CE_PLAYUNIT_FIRE_OUT_OF_RANGE), "the_sky_is_not_out_of_range"); }
    // real ground hit beyond weapon maxRange: honestly reports OUT_OF_RANGE (no silent short shots!), while still turning the gun toward the clamped aim point
    { Run r; r.gun.hi = 3.f; for (int i = 0; i < 40; ++i) r.Tick(true);
      check(r.u.rounds == 0 && r.u.armCalls == 0, "beyond_reach_does_not_silently_fire_short");
      check(r.u.aimCalls == 40, "beyond_reach_turns_the_gun_every_tick");
      const float dx = r.u.aimed.X - r.u.pos.X, dy = r.u.aimed.Y - r.u.pos.Y, dz = r.u.aimed.Z - (r.u.pos.Z - 1.f);
      check(near(std::sqrt(dx * dx + dy * dy + dz * dz), 3.f, 0.05f), "aim_is_clamped_to_the_weapons_range");
      check(r.Saw(CE_PLAYUNIT_FIRE_OUT_OF_RANGE), "beyond_reach_reports_out_of_range"); }
    // camera-ray sphere clamp when camera is offset from muzzle and ground hit is past maxRange
    { Run r; r.eye = FVector(0.f, -20.f, -10.f); r.look = FVector(0.f, 1.f, 0.f); r.u.pos = FVector(0.f, 0.f, -2.f); r.gun.hi = 50.f;
      CUnit farTarget; gWorldTargets.push_back({&farTarget, FVector(0.f, 120.f, -10.f), 5.f});
      r.Tick(true);
      check(r.Saw(CE_PLAYUNIT_FIRE_OUT_OF_RANGE), "far_entity_reports_out_of_range");
      check(near(r.u.aimed.Z, -10.f, 0.05f), "far_clamp_stays_on_camera_ray"); }
    // 3D entity/building raycast FIRST: enemy aircraft hovering in front of background ground is hit directly
    { Run r; r.eye = FVector(0.f, 0.f, -10.f); r.look = FVector(0.f, 1.f, 0.f); r.u.pos = FVector(0.f, 2.f, -2.f);
      CUnit enemyPlane; gWorldTargets.push_back({&enemyPlane, FVector(0.f, 40.f, -10.f), 2.f});
      for (int i = 0; i < 12; ++i) r.Tick(true);
      check(r.u.rounds >= 1 && near(r.u.aimed.Y, 38.f, 0.1f) && near(r.u.aimed.Z, -10.f, 0.1f), "entity_raycast_hits_3d_target_first"); }
    // attached child components are ignored by self-hop during 3D raycast
    { Run r; r.eye = FVector(0.f, 0.f, -10.f); r.look = FVector(0.f, 1.f, 0.f); r.u.pos = FVector(0.f, 2.f, -2.f);
      CUnit childTurret, enemy;
      CActiveReader<CUnit> childRef{&childTurret};
      r.u.mChildren.items = {&childRef};
      gWorldTargets.push_back({&childTurret, FVector(0.f, 10.f, -10.f), 2.f});
      gWorldTargets.push_back({&enemy, FVector(0.f, 50.f, -10.f), 2.f});
      r.Tick(true);
      check(near(r.u.aimed.Y, 48.f, 0.1f), "entity_raycast_skips_attached_child"); }
    // pose.aimStart skips a ridge behind the unit so it never hijacks aim or triggers false BLOCKED
    { Run r; gTerrain = 3; r.eye = FVector(0.f, -12.f, -12.f); r.look = FVector(0.f, 0.8f, 0.6f); r.u.pos = FVector(0.f, 0.f, 0.f);
      gUnitViewMade = true; gUnitViewRig.valid = true; gUnitViewAimStart = 10.f;
      r.Tick(true);
      gTerrain = 0;
      check(r.Saw(CE_PLAYUNIT_FIRE_READY) && r.u.aimed.Y > 0.f, "aim_start_skips_ridge_behind_unit"); }
    // real emitter launch position used for range & LOS instead of hardcoded root lift
    { Run r; r.eye = FVector(0.f, 0.f, -5.f); r.look = FVector(0.f, 1.f, 0.f); r.u.pos = FVector(0.f, 0.f, 0.f);
      r.u.launchPos = FVector(0.f, 30.f, -5.f); r.gun.hi = 25.f;
      CUnit enemy; gWorldTargets.push_back({&enemy, FVector(0.f, 50.f, -5.f), 2.f});
      r.Tick(true);
      check(r.Saw(CE_PLAYUNIT_FIRE_READY), "real_emitter_muzzle_used_for_range"); }
    // inside the weapon's minimum
    { Run r; r.gun.lo = 30.f; for (int i = 0; i < 10; ++i) r.Tick(true); check(r.u.rounds == 0 && r.u.armCalls == 0, "too_near_is_not_fired_at"); }
    // the ground rises into the line of fire
    { Run r; gTerrain = 1; r.eye = FVector(0.f, -10.f, -8.f); r.look = FVector(0.f, 0.6f, 0.8f); r.u.pos = FVector(0.f, -12.f, 0.f);
      for (int i = 0; i < 10; ++i) { r.Tick(true); }
      gTerrain = 0;
      check(r.u.rounds == 0 && r.u.armCalls == 0, "a_blocked_line_is_not_fired_through"); check(r.Saw(CE_PLAYUNIT_FIRE_BLOCKED), "a_blocked_line_is_told"); }
    // waterline mount (naval hull gun at waterZ) is not falsely blocked by flat water surface
    { Run r; gTerrain = 2; gWaterZ = 0.f; r.u.pos = FVector(0.f, -20.f, 0.f); r.u.launchPos = FVector(0.f, -20.f, 0.f);
      r.eye = FVector(0.f, -25.f, -8.f); r.look = FVector(0.f, 0.8f, 0.6f);
      r.Tick(true);
      gTerrain = 0; gWaterZ = 1000.f;
      check(r.Saw(CE_PLAYUNIT_FIRE_READY), "waterline_mount_not_self_blocked"); }
    // submerged submarine torpedo muzzle (z=+4 below waterZ=0) aims underwater without overhead water blocking or surface clamping
    { Run r; gTerrain = 2; gWaterZ = 0.f; r.u.pos = FVector(0.f, 0.f, 4.f); r.u.launchPos = FVector(0.f, 0.f, 4.f);
      r.eye = FVector(0.f, -10.f, 4.f); r.look = FVector(0.f, 1.f, 0.f);
      CUnit subTarget; gWorldTargets.push_back({&subTarget, FVector(0.f, 40.f, 4.f), 2.f});
      r.Tick(true);
      gTerrain = 0; gWaterZ = 1000.f;
      check(r.Saw(CE_PLAYUNIT_FIRE_READY) && near(r.u.aimed.Z, 4.f, 0.1f), "submerged_torpedo_not_blocked_by_overhead_water"); }
    // the weapon is between shots: held fire asks the native calls and the weapon decides; no round is made before it is ready
    { Run r; r.gun.ready = false; r.gun.hi = 80.f; for (int i = 0; i < 3; ++i) r.Tick(true);
      check(r.u.rounds == 0 && r.Saw(CE_PLAYUNIT_FIRE_RECOVERING), "a_weapon_between_shots_does_not_fire"); }
    // a cleared current weapon is replaced by the first ready one; with none ready or none at all there is nothing to say or do
    { Run r; CWeapon invalid; r.u.mCurrentWeapon = nullptr; r.u.mWeapons.items = {&invalid, &r.gun};
      for (int i = 0; i < 12; ++i) r.Tick(true);
      check(r.u.mCurrentWeapon == &r.gun && r.u.rounds >= 1, "a_cleared_weapon_is_replaced_by_a_usable_one"); }
    { Run r; r.u.mCurrentWeapon = nullptr; r.gun.ready = false; for (int i = 0; i < 5; ++i) r.Tick(true);
      check(r.u.rounds == 0 && r.Saw(CE_PLAYUNIT_FIRE_RECOVERING), "no_ready_weapon_is_recovering"); }
    { Run r; r.u.mCurrentWeapon = nullptr; r.u.mWeapons.items.clear(); for (int i = 0; i < 5; ++i) r.Tick(true);
      check(r.u.aimCalls == 0 && r.u.armCalls == 0 && r.u.fireCalls == 0, "no_weapon_is_safe"); }
    // a weapon with no mode is not usable
    { Run r; r.gun.mMode = nullptr; r.u.mCurrentWeapon = nullptr; for (int i = 0; i < 5; ++i) r.Tick(true); check(r.u.aimCalls == 0 && r.u.fireCalls == 0, "a_weapon_with_no_mode_is_not_used"); }
    // a number that is not one never reaches the weapon
    { Run r; r.gun.hi = NAN; for (int i = 0; i < 5; ++i) r.Tick(true); check(r.u.armCalls == 0 && r.u.fireCalls == 0 && r.u.rounds == 0, "a_range_that_is_not_a_number_is_safe"); }
    { Run r; r.look = FVector(NAN, 0.6f, 0.8f); for (int i = 0; i < 5; ++i) r.Tick(true); check(r.u.armCalls == 0 && r.u.fireCalls == 0 && r.u.aimCalls == 0, "a_view_that_is_not_a_number_is_safe"); }
    // turning the view moves the point
    { Run r; r.look = FVector(0.6f, 0.f, 0.8f); r.eye = FVector(-10.f, 0.f, -8.f); for (int i = 0; i < 6; ++i) r.Tick(true); check(near(r.u.aimed.X, -4.f) && near(r.u.aimed.Y, 0.f), "turning_the_view_moves_the_aim"); }
    // naval / over-water aiming hits water surface (z=0), not deep seabed (z=+20)
    { Run r; gTerrain = 2; gWaterZ = 0.f; for (int i = 0; i < 12; ++i) r.Tick(true);
      gTerrain = 0; gWaterZ = 1000.f;
      check(r.u.rounds >= 1 && near(r.u.aimed.Y, -4.f) && near(r.u.aimed.Z, 0.f), "over_water_aims_at_water_surface_not_seabed"); }
    // mUnknown168 == 2 post-fire recovery reports RECOVERING, never false ARMING
    { Run r; r.u.mUnknown168 = 2;
      const int st = r.Tick(false);
      check(st == CE_PLAYUNIT_FIRE_RECOVERING, "post_fire_cooldown_is_recovering_not_arming"); }
    // bomber gravity bomb ignores retail 1m AI overflight maxRange and aims at live CCIP impact point
    { Run r; gIsBomber = true; r.gun.hi = 1.f; r.gun.defaultRound.mGravity = 1.f;
      gBallisticArc.valid = true; gBallisticArc.impact[0] = 12.f; gBallisticArc.impact[1] = 48.f; gBallisticArc.impact[2] = 0.f;
      const int st = r.Tick(true);
      gIsBomber = false; gBallisticArc = {};
      check(st == CE_PLAYUNIT_FIRE_READY && near(r.u.aimed.X, 12.f) && near(r.u.aimed.Y, 48.f), "bomber_gravity_bomb_uses_ccip_impact"); }
    std::printf("checks %d failed %d\n", checks, failed);
    return failed ? 1 : 0;
}
'''


class FreeFire(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        parent = ROOT / "local-data" / "ce-playunit-fire-tests"
        parent.mkdir(parents=True, exist_ok=True)
        cls.tmp = tempfile.TemporaryDirectory(dir=parent)
        cls.scratch = Path(cls.tmp.name)
        cls.region = production_region()
        cls.module = read_playunit()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_control(self, name, region):
        folder = self.scratch / name
        folder.mkdir()
        cpp = folder / "driver.cpp"
        cpp.write_text(DRIVER.replace("@REGION@", region))
        exe = folder / "driver"
        built = subprocess.run(["g++", "-std=c++14", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", "-I", str(PORT / "game"), str(cpp), "-o", str(exe)],
                               capture_output=True, text=True, timeout=120)
        self.assertEqual(built.returncode, 0, "the fixture did not compile:\n" + built.stdout[-1500:] + built.stderr[-1500:])
        ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        return ran.returncode, ran.stdout.splitlines()

    def test_the_production_region_fires_with_no_enemy(self):
        status, lines = self.run_control("native", self.region)
        self.assertEqual([l for l in lines if l.startswith("FAIL")], [])
        self.assertEqual(status, 0)
        summary = [l for l in lines if l.startswith("checks ")]
        self.assertEqual(len(summary), 1)
        self.assertGreaterEqual(int(summary[0].split()[1]), 25, "too few checks ran")

    def test_causal_controls(self):
        aim_call = "u->WeaponUnknown509140(0, (SINT)&gAimPoint);"
        changes = {
            "keep_an_ai_target": (aim_call, aim_call.replace("(0,", "(1,"), "aim_has_no_target"),
            "omit_arm": ("else u->Unknown86();", "else {}", "uses_the_native_arm_and_the_native_discharge"),
            "omit_discharge": ("if (u->Unknown84()) u->Unknown74();", "if (u->Unknown84()) {}", "no_enemy_still_fires"),
            "arm_and_discharge_together": ("if (u->Unknown84()) u->Unknown74();\n	else u->Unknown86();", "if (u->Unknown84()) u->Unknown74();\n	u->Unknown86();", "aim_comes_before_arm_or_discharge"),
            "discharge_before_aim": (aim_call + "\n	if (!CePlayUnitFireActs", "if (u->Unknown84()) u->Unknown74();\n	" + aim_call + "\n	if (!CePlayUnitFireActs", "aim_comes_before_arm_or_discharge"),
            "held_gate_on_aim": ("if (!haveAim || !CePlayUnitFireAims(held, state)) return;", "if (!haveAim || !CePlayUnitFireAims(true, state)) return;", "no_hold_no_native_calls"),
            "calls_ignore_the_state": ("if (!CePlayUnitFireActs(held, state)) return;", "if (false) return;", "too_near_is_not_fired_at"),
            "calls_without_a_point": ("if (!haveAim || !CePlayUnitFireAims(held, state)) return;", "if (!CePlayUnitFireAims(held, state)) return;", "a_view_that_is_not_a_number_is_safe"),
            "the_sky_has_no_point": ("if (!surfaceHit)", "if (false && !surfaceHit)", "the_sky_is_fired_at_the_weapons_reach"),
            "the_sky_is_behind": ("if (!CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, skyR, hit, waterZ))",
                                  "if (true || !CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, skyR, hit, waterZ)) { hit[0] = ray.startPt[0] - ray.look[0] * 50.f; hit[1] = ray.startPt[1] - ray.look[1] * 50.f; hit[2] = ray.startPt[2] - ray.look[2] * 50.f; } else", "the_sky_is_fired_along_the_look"),
            "range_not_asked": ("range = CePlayUnitRange(muzzle, hit, minR, maxR, shot, effWaterZ);",
                                "range = CE_PLAYUNIT_RANGE_OK; shot[0] = hit[0]; shot[1] = hit[1]; shot[2] = hit[2]; (void)minR; (void)maxR;", "aim_is_clamped_to_the_weapons_range"),
            "range_from_the_wrong_end": ("range = CePlayUnitRange(muzzle, hit, minR, maxR, shot, effWaterZ);",
                                         "range = CePlayUnitRange(muzzle, hit, minR, maxR * 1000.f, shot, effWaterZ);", "aim_is_clamped_to_the_weapons_range"),
            "far_silently_fires_short": ("CePlayUnitFireStateOf(true, *haveAim, range,",
                                         "CePlayUnitFireStateOf(true, *haveAim, range == CE_PLAYUNIT_RANGE_TOO_FAR ? CE_PLAYUNIT_RANGE_OK : range,", "beyond_reach_does_not_silently_fire_short"),
            "entity_raycast_disabled": ("const ECollisionType col = WORLD.FindFirstThingToHitLine(CLine(segStart, segEnd), u, &wlcr, FALSE, TRUE, 2, ignoreTypes, TRUE, -1);",
                                        "const ECollisionType col = kCollideNothing; (void)segStart; (void)segEnd; (void)wlcr; (void)ignoreTypes;", "entity_raycast_hits_3d_target_first"),
            "child_not_skipped": ("if (IsOwnOrAttached(u, wlcr.mHitThing))", "if (false && IsOwnOrAttached(u, wlcr.mHitThing))", "entity_raycast_skips_attached_child"),
            "aim_start_ignored": ("const float aimStart = (gUnitViewMade && gUnitViewRig.valid && isfinite(gUnitViewAimStart) && gUnitViewAimStart > 0.f)\n\t\t? gUnitViewAimStart : 0.f;",
                                  "const float aimStart = 0.f;", "aim_start_skips_ridge_behind_unit"),
            "muzzle_ignored": ("u->GetLaunchPosition(w, 0, pos, ori, FALSE);", "(void)ori;", "real_emitter_muzzle_used_for_range"),
            "camera_ray_clamp_disabled": ("if (CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, maxR, rayShot, effWaterZ))",
                                          "if (false && CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, maxR, rayShot, effWaterZ))", "far_clamp_stays_on_camera_ray"),
            "submerged_water_bypass_disabled": ("const float effWaterZ = submerged ? NAN : waterZ;",
                                                "const float effWaterZ = waterZ;", "submerged_torpedo_not_blocked_by_overhead_water"),
            "minimum_not_asked": ("range = CePlayUnitRange(muzzle, hit, minR, maxR, shot, effWaterZ);",
                                  "range = CePlayUnitRange(muzzle, hit, 0.f, maxR, shot, effWaterZ); (void)minR;", "too_near_is_not_fired_at"),
            "water_level_ignored": ("out->waterZ = MAP.GetWaterLevel();", "out->waterZ = NAN;", "over_water_aims_at_water_surface_not_seabed"),
            "line_not_asked": ("line = CePlayUnitLineClear(", "line = true || CePlayUnitLineClear(", "a_blocked_line_is_not_fired_through"),
            "aim_at_the_unit_not_the_ground": ("*aim = FVector(shot[0], shot[1], shot[2]);", "*aim = FVector(u->GetPos().X, u->GetPos().Y + 20.f, u->GetPos().Z);", "aim_is_the_ground_under_the_view"),
            "view_direction_mirrored": ("l[3] = {look.X, look.Y, look.Z}", "l[3] = {look.X, -look.Y, look.Z}", "aim_is_the_ground_under_the_view"),
            "view_origin_is_the_unit": ("e[3] = {eye.X, eye.Y, eye.Z}", "e[3] = {u->GetPos().X, u->GetPos().Y, u->GetPos().Z}", "aim_is_the_ground_under_the_view"),
            "cleared_weapon_not_replaced": ("if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];", "", "a_cleared_weapon_is_replaced_by_a_usable_one"),
            "a_weapon_with_no_mode": ("hasMode[count] = w->mMode != NULL;\n\t\tready[count] = w->mMode && w->ReadyToFire() != FALSE;", "hasMode[count] = true;\n\t\tready[count] = w->ReadyToFire() != FALSE;", "a_cleared_weapon_is_replaced_by_a_usable_one"),
            "state_ignores_arming": ("const bool weaponArming = (u->mUnknown168 == 1);\n\treturn CePlayUnitFireStateOf(true, *haveAim, range, line, weaponReady, u->Unknown84() != FALSE, weaponArming);",
                                     "const bool weaponArming = false;\n\treturn CePlayUnitFireStateOf(true, *haveAim, range, line, weaponReady, false, weaponArming);", "state_goes_through_ready_arming_recovering"),
            "state_ignores_recovery": ("const bool weaponReady = (w->ReadyToFire() != FALSE) && (u->mUnknown168 != 2) && (u->mUnknown168 != 3);",
                                       "const bool weaponReady = true;", "state_goes_through_ready_arming_recovering"),
        }
        for name, (before, after, expected) in changes.items():
            with self.subTest(control=name):
                self.assertEqual(self.region.count(before), 1, f"the text a control changes is not unique: {before[:60]!r}")
                status, lines = self.run_control("control-" + name, self.region.replace(before, after))
                self.assertNotEqual(status, 0, f"control escaped: {name}")
                self.assertIn("FAIL " + expected, lines, f"the fixture did not say {expected!r}: {[l for l in lines if l.startswith('FAIL')][:4]}")

    def test_the_region_is_the_only_owner_of_the_native_calls(self):
        code = "\n".join(l for l in self.module.split("\n") if not l.strip().startswith("//"))
        region = "\n".join(l for l in self.region.split("\n") if not l.strip().startswith("//"))
        for call in ("WeaponUnknown509140(", "Unknown74()", "Unknown86()"):
            self.assertEqual(region.count(call), 1, f"{call} is made once in the region")
        self.assertEqual(code.count("WeaponUnknown509140("), 1, "the module calls the weapon's aim in one place")
        self.assertEqual(code.count("->Unknown86()"), 1)
        for banned in ("mAI", "mTarget", "FloatRandom", "rand(", "GetTargetablePos", "FireAtTarget()", "SelectWeaponForTarget"):
            self.assertNotIn(banned, region, f"free fire touches {banned}")
        # the held input and the gate stand in the tick that calls the region
        tick = code[code.index("void FireTick("):code.index("void Drive(")]
        self.assertIn("CePlayUnitFreeFireAllowed(FillGate(true), gLaw->freeFire, PortCeCmdMapOpen())", tick)
        self.assertLess(tick.index("CePlayUnitFreeFireAllowed("), tick.index("DriveFire(u, aim"), "the gate is asked before any native call")
        self.assertIn("DriveFire(u, aim, haveAim, gFireState, held);", tick)
        drive = code[code.index("void Drive("):code.index("void CePlayUnitRenderState()") if "void CePlayUnitRenderState()" in code else None]
        self.assertEqual(drive.count("FireTick(u, in.fire);"), 1, "the held input of this tick is what the fire tick is given")
        self.assertEqual(code.count("FireTick("), 2, "one definition, one call")
        # the stock handler stays as the fallback, only for a held fire the free path did not take
        self.assertIn("u->mAI->CUnitAI::FireAtTarget();", tick)
        self.assertRegex(tick, r"return;\n\t}\n\tif \(held && u->mAI\)")

    def test_the_test_only_control_is_compiled_out_of_shipped_builds(self):
        text = self.module
        self.assertIn("BEA_PORT_PLAYUNIT_STOCKFIRE", text)
        shipped = re.sub(r"#ifdef CE_PLAYUNIT_TEST.*?(?:#else.*?)?#endif", "", text, flags=re.S)
        self.assertNotIn("STOCKFIRE", shipped)
        self.assertNotIn("gStockFire", shipped)


if __name__ == "__main__":
    unittest.main(verbosity=2)
