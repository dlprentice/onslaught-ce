// SPDX-License-Identifier: GPL-3.0-only
// Compiled C++ behavioral test for port/game/ce_entity_handles.cpp:
// verifies live resolution, dying-unit unit_destroyed lookup preservation,
// post-unregistration invalidation, classic placement-new ABA protection
// (both tracked and untracked destruction), dangling-pointer safety,
// and deterministic rapid recycle + level-reset generation behavior.

#include "common.h"
#include "world.h"
#include "thing.h"
#include "unit.h"
#include "squad.h"
#include "ce_entity_handles.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <set>
#include <vector>

CWorld WORLD;

namespace {

int gFails = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++gFails;
    }
}

void AddUnitToWorld(CUnit* u) { WORLD.GetThingNB().Add(u); }
void RemoveUnitFromWorld(CUnit* u) { WORLD.GetThingNB().Remove(u); }
void AddSquadToWorld(CSquad* s) { WORLD.GetSquadNB().Add(s); }
void RemoveSquadFromWorld(CSquad* s) { WORLD.GetSquadNB().Remove(s); }

void TestLiveAndDyingUnitDestroyedLifecycle() {
    CeEntityHandleResetWorld();
    WORLD.Clear();

    alignas(CUnit) unsigned char rawSlot[sizeof(CUnit)];
    std::memset(rawSlot, 0, sizeof(rawSlot));
    CUnit* u1 = new (rawSlot) CUnit(THING_TYPE_UNIT, 101, 100.f);
    AddUnitToWorld(u1);

    // 1. Spawn hook registers u1; live handle resolves to exact pointer.
    PortCeEntityHandlesUnitSpawn(u1, nullptr);
    const CeEntityHandle h1 = CeEntityHandleLookup(u1);
    const uint32_t seq1 = CeEntitySpawnSeqLookup(u1);
    Check(h1 != kCeEntityHandleInvalid, "live_spawn_handle_valid");
    Check(seq1 > 0u, "live_spawn_seq_nonzero");
    Check(CeEntityHandleFor(u1) == h1, "live_handle_for_matches_lookup");
    Check(CeEntityHandleResolve(h1) == u1, "live_resolve_exact_ptr");
    Check(CeEntityHandleResolveUnit(h1) == u1, "live_resolve_unit_exact_ptr");
    Check(CeEntityHandleMatches(u1, h1), "live_handle_matches");

    // 2. Unit enters StartDieProcess -> unit_destroyed hook phase (priorities 10..50)
    //    BEFORE priority 90 PortCeEntityHandlesUnitDestroyed runs.
    //    Unit is marked dying and life=0, still in WORLD.GetThingNB().
    u1->SetDying(true);
    u1->SetLife(0.f);

    // Gameplay Resolve/For refuse dying units, WITHOUT prematurely wiping the slot!
    Check(CeEntityHandleResolve(h1) == nullptr, "dying_resolve_refuses_corpse");
    Check(CeEntityHandleFor(u1) == kCeEntityHandleInvalid, "dying_handle_for_refuses_corpse");

    // unit_destroyed callbacks (Carrier Clash, Flagship Duel, Living Sandbox) MUST
    // still retrieve the exact handle and spawnSeq via CeEntityHandleLookup!
    Check(CeEntityHandleLookup(u1) == h1, "unit_destroyed_hook_lookup_preserved");
    Check(CeEntitySpawnSeqLookup(u1) == seq1, "unit_destroyed_hook_spawnseq_preserved");

    // Simulate multiple sequential unit_destroyed hooks calling Lookup before priority 90.
    Check(CeEntityHandleLookup(u1) == h1, "unit_destroyed_second_hook_lookup_preserved");

    // 3. Priority 90 PortCeEntityHandlesUnitDestroyed runs: final unregistration.
    PortCeEntityHandlesUnitDestroyed(u1);
    Check(CeEntityHandleLookup(u1) == kCeEntityHandleInvalid, "post_unregister_lookup_invalid");
    Check(CeEntitySpawnSeqLookup(u1) == 0u, "post_unregister_spawnseq_zero");
    Check(CeEntityHandleResolve(h1) == nullptr, "post_unregister_resolve_null");
    Check(CeEntityHandleResolveUnit(h1) == nullptr, "post_unregister_resolve_unit_null");

    // Remove u1 from WORLD and destroy in place.
    RemoveUnitFromWorld(u1);
    u1->~CUnit();

    // 4. Classic ABA: allocate brand-new CUnit at the EXACT SAME memory address!
    //    Even with the EXACT SAME thingNumber (16-bit wrap scenario), h1 MUST stay dead
    //    and u2 MUST receive a strictly distinct handle/generation.
    CUnit* u2 = new (rawSlot) CUnit(THING_TYPE_UNIT, 101, 100.f);
    Check(reinterpret_cast<uintptr_t>(u2) == reinterpret_cast<uintptr_t>(u1), "aba_same_address");
    AddUnitToWorld(u2);

    // Before u2 is registered, old handle h1 is still dead and Lookup(u2) is invalid.
    Check(CeEntityHandleResolve(h1) == nullptr, "aba_before_reg_old_handle_null");
    Check(CeEntityHandleLookup(u2) == kCeEntityHandleInvalid, "aba_before_reg_lookup_invalid");

    // Register u2 via spawn hook.
    PortCeEntityHandlesUnitSpawn(u2, nullptr);
    const CeEntityHandle h2 = CeEntityHandleLookup(u2);
    Check(h2 != kCeEntityHandleInvalid, "aba_new_handle_valid");
    Check(h2 != h1, "aba_new_handle_distinct");
    Check(CeEntityHandleResolve(h1) == nullptr, "aba_old_handle_still_null_after_new_reg");
    Check(CeEntityHandleResolveUnit(h1) == nullptr, "aba_old_handle_unit_still_null");
    Check(!CeEntityHandleMatches(u2, h1), "aba_old_handle_never_matches_new_unit");
    Check(CeEntityHandleResolve(h2) == u2, "aba_new_handle_resolves_new_unit");
    Check(CeEntityHandleResolveUnit(h2) == u2, "aba_new_handle_resolves_unit_ptr");
    Check(CeEntityHandleLookup(u2) == h2, "aba_new_lookup_returns_new_handle");

    PortCeEntityHandlesUnitDestroyed(u2);
    RemoveUnitFromWorld(u2);
    u2->~CUnit();
}

void TestUntrackedDestructionAbaAndDanglingPointer() {
    CeEntityHandleResetWorld();
    WORLD.Clear();

    // Squads / non-unit CThings have no unit_destroyed hook.
    // Simulate a squad removed from WORLD and freed WITHOUT calling Unregister,
    // followed by: (a) dangling pointer lookup, and (b) placement-new ABA reuse!
    alignas(CSquad) unsigned char squadSlot[sizeof(CSquad)];
    std::memset(squadSlot, 0, sizeof(squadSlot));
    CSquad* s1 = new (squadSlot) CSquad(THING_TYPE_SQUAD, 200);
    AddSquadToWorld(s1);

    const CeEntityHandle hs1 = CeEntityHandleFor(s1);
    Check(hs1 != kCeEntityHandleInvalid, "untracked_s1_registered");
    Check(CeEntityHandleLookup(s1) == hs1, "untracked_s1_lookup_ok");
    Check(CeEntityHandleResolveSquad(hs1) == s1, "untracked_s1_resolve_ok");

    // (a) Remove s1 from WORLD and free heap copy WITHOUT calling CeEntityHandleUnregister.
    //     Use a real heap allocation so ASan catches any illegal dereference!
    CSquad* heapSquad = new CSquad(THING_TYPE_SQUAD, 201);
    AddSquadToWorld(heapSquad);
    const CeEntityHandle hHeap = CeEntityHandleFor(heapSquad);
    Check(hHeap != kCeEntityHandleInvalid, "dangling_heap_registered");
    RemoveSquadFromWorld(heapSquad);
    delete heapSquad;  // heapSquad is now a truly freed dangling pointer!
    // CeEntityHandleLookup MUST NOT dereference heapSquad (ASan verifies!) and must return invalid.
    Check(CeEntityHandleLookup(heapSquad) == kCeEntityHandleInvalid, "dangling_lookup_safe_and_invalid");
    Check(CeEntityHandleResolveSquad(hHeap) == nullptr, "dangling_resolve_null");

    // (b) Now simulate untracked free of s1 + immediate placement-new of s2 at the EXACT SAME address
    //     with a new ThingNumber (202 != 200), WITHOUT ever unregistering s1!
    RemoveSquadFromWorld(s1);
    s1->~CSquad();
    CSquad* s2 = new (squadSlot) CSquad(THING_TYPE_SQUAD, 202);
    Check(reinterpret_cast<uintptr_t>(s2) == reinterpret_cast<uintptr_t>(s1), "untracked_aba_same_addr");
    AddSquadToWorld(s2);

    // CRITICAL: CeEntityHandleLookup(s2) MUST NOT return s1's stale handle hs1!
    Check(CeEntityHandleLookup(s2) == kCeEntityHandleInvalid, "untracked_aba_lookup_rejects_stale_stamp");
    Check(CeEntitySpawnSeqLookup(s2) == 0u, "untracked_aba_spawnseq_zero");
    Check(CeEntityHandleResolveSquad(hs1) == nullptr, "untracked_aba_old_handle_null");

    // Registering s2 now issues a strictly distinct handle hs2 != hs1.
    const CeEntityHandle hs2 = CeEntityHandleFor(s2);
    Check(hs2 != kCeEntityHandleInvalid, "untracked_aba_s2_new_handle_valid");
    Check(hs2 != hs1, "untracked_aba_s2_handle_distinct");
    Check(CeEntityHandleLookup(s2) == hs2, "untracked_aba_s2_lookup_returns_new");
    Check(CeEntityHandleResolveSquad(hs1) == nullptr, "untracked_aba_hs1_stays_null");
    Check(CeEntityHandleResolveSquad(hs2) == s2, "untracked_aba_hs2_resolves_s2");

    RemoveSquadFromWorld(s2);
    s2->~CSquad();
}

std::vector<CeEntityHandle> RunRapidRecycleAndLevelResetTrace() {
    std::vector<CeEntityHandle> trace;
    std::set<CeEntityHandle> seen;
    alignas(CUnit) unsigned char slot[sizeof(CUnit)];
    std::memset(slot, 0, sizeof(slot));

    // World 1: 128 rapid spawn -> die -> unit_destroyed lookup -> unregister -> placement-new cycles
    // at the exact same address.
    CeEntityHandleResetWorld();
    WORLD.Clear();
    for (int i = 0; i < 128; ++i) {
        CUnit* u = new (slot) CUnit(THING_TYPE_UNIT, static_cast<short>(i + 1), 50.f);
        AddUnitToWorld(u);
        PortCeEntityHandlesUnitSpawn(u, nullptr);
        const CeEntityHandle h = CeEntityHandleLookup(u);
        Check(h != kCeEntityHandleInvalid, "rapid_handle_valid");
        Check(seen.insert(h).second, "rapid_handle_strictly_unique");
        Check(CeEntityHandleResolveUnit(h) == u, "rapid_resolve_live");
        trace.push_back(h);

        // Dying hook check
        u->SetDying(true);
        u->SetLife(0.f);
        Check(CeEntityHandleLookup(u) == h, "rapid_dying_lookup_ok");
        PortCeEntityHandlesUnitDestroyed(u);
        Check(CeEntityHandleLookup(u) == kCeEntityHandleInvalid, "rapid_post_destroy_invalid");
        Check(CeEntityHandleResolveUnit(h) == nullptr, "rapid_post_destroy_resolve_null");
        RemoveUnitFromWorld(u);
        u->~CUnit();
    }

    // Verify every historical handle from World 1 stays dead while a live unit occupies `slot`.
    CUnit* survivor = new (slot) CUnit(THING_TYPE_UNIT, 999, 50.f);
    AddUnitToWorld(survivor);
    PortCeEntityHandlesUnitSpawn(survivor, nullptr);
    const CeEntityHandle hSurvivor = CeEntityHandleLookup(survivor);
    Check(hSurvivor != kCeEntityHandleInvalid && seen.insert(hSurvivor).second, "survivor_unique");
    for (CeEntityHandle oldH : trace) {
        Check(CeEntityHandleResolve(oldH) == nullptr, "historical_handle_stays_null");
    }
    trace.push_back(hSurvivor);

    // Level end reset boundary: must invalidate hSurvivor and advance generation so
    // re-allocating at the same address in World 2 produces a strictly new generation tag!
    PortCeEntityHandlesLevelEnd(1, 0);
    Check(CeEntityHandleLiveCount() == 0u, "level_end_live_count_zero");
    Check(CeEntityHandleResolve(hSurvivor) == nullptr, "level_end_invalidates_survivor");
    Check(CeEntityHandleLookup(survivor) == kCeEntityHandleInvalid, "level_end_lookup_invalid");
    RemoveUnitFromWorld(survivor);
    survivor->~CUnit();

    CUnit* w2 = new (slot) CUnit(THING_TYPE_UNIT, 999, 50.f);
    AddUnitToWorld(w2);
    PortCeEntityHandlesUnitSpawn(w2, nullptr);
    const CeEntityHandle hW2 = CeEntityHandleLookup(w2);
    Check(hW2 != kCeEntityHandleInvalid, "world2_handle_valid");
    Check(hW2 != hSurvivor, "world2_handle_distinct_from_world1");
    Check(seen.insert(hW2).second, "world2_handle_never_collides_with_world1");
    Check(CeEntityHandleResolve(hSurvivor) == nullptr, "world1_survivor_stays_null_in_world2");
    Check(CeEntityHandleResolve(hW2) == w2, "world2_handle_resolves_w2");
    trace.push_back(hW2);

    PortCeEntityHandlesUnitDestroyed(w2);
    RemoveUnitFromWorld(w2);
    w2->~CUnit();
    return trace;
}

void TestRapidCyclesAndDeterminism() {
    // Run the full rapid-recycle + level-reset sequence and check every invariant.
    const std::vector<CeEntityHandle> trace1 = RunRapidRecycleAndLevelResetTrace();
    const std::vector<CeEntityHandle> trace2 = RunRapidRecycleAndLevelResetTrace();
    Check(trace1.size() == trace2.size() && trace1.size() == 130u, "trace_length_expected");
    // Slot indices and relative generation deltas must be 100% deterministic across worlds.
    for (size_t i = 0; i < trace1.size(); ++i) {
        Check(CeEntityHandleSlot(trace1[i]) == CeEntityHandleSlot(trace2[i]),
              "deterministic_slot_across_runs");
        Check(trace1[i] != trace2[i], "generation_advances_across_world_resets");
    }
    // Check spawnSeq resets cleanly to 1 after each level reset (lockstep-deterministic).
    CeEntityHandleResetWorld();
    WORLD.Clear();
    alignas(CUnit) unsigned char s[sizeof(CUnit)];
    std::memset(s, 0, sizeof(s));
    CUnit* a = new (s) CUnit(THING_TYPE_UNIT, 1, 10.f);
    AddUnitToWorld(a);
    PortCeEntityHandlesUnitSpawn(a, nullptr);
    Check(CeEntitySpawnSeqLookup(a) == 1u, "spawn_seq_deterministic_after_reset");
    PortCeEntityHandlesUnitDestroyed(a);
    RemoveUnitFromWorld(a);
    a->~CUnit();
}


void TestBattleEngineTransformPreservesHandle() {
    CeEntityHandleResetWorld();
    WORLD.Clear();

    // Exact retail CBattleEngine::SetThingType(0) bitmask from src/BattleEngine.h:141-146:
    // sets BOTH ground/vehicle AND air bits at Init before ce_hook_unit_spawn.
    const unsigned long initialBeType =
        THING_TYPE_THING | THING_TYPE_UNIT | THING_TYPE_BATTLE_ENGINE |
        THING_TYPE_GROUND_UNIT | THING_TYPE_AIR_UNIT | THING_TYPE_MECH |
        THING_TYPE_CAN_DESTROY_TREES | THING_TYPE_VEHICLE;

    alignas(CUnit) unsigned char rawBe[sizeof(CUnit)];
    std::memset(rawBe, 0, sizeof(rawBe));
    CUnit* be = new (rawBe) CUnit(initialBeType, 42, 500.f);
    AddUnitToWorld(be);

    PortCeEntityHandlesUnitSpawn(be, nullptr);
    const CeEntityHandle hBe = CeEntityHandleLookup(be);
    const uint32_t seqBe = CeEntitySpawnSeqLookup(be);
    Check(hBe != kCeEntityHandleInvalid, "be_spawn_handle_valid");
    Check(seqBe == 1u, "be_spawn_seq_one");
    Check(CeEntityHandleLiveCount() == 1u, "be_spawn_live_count_one");

    // Frame 1 CBattleEngine::Move() (src/BattleEngine.cpp:1583-1587): Walker mode clears AIR_UNIT.
    be->GetThingType() |= THING_TYPE_GROUND_UNIT;
    be->GetThingType() |= THING_TYPE_VEHICLE;
    be->GetThingType() &= ~THING_TYPE_AIR_UNIT;
    Check(CeEntityHandleLookup(be) == hBe, "be_frame1_walker_lookup_preserved");
    Check(CeEntitySpawnSeqLookup(be) == seqBe, "be_frame1_walker_spawnseq_preserved");
    Check(CeEntityHandleFor(be) == hBe, "be_frame1_walker_for_preserved");
    Check(CeEntityHandleResolve(hBe) == be, "be_frame1_walker_resolve_preserved");
    Check(CeEntityHandleResolveUnit(hBe) == be, "be_frame1_walker_resolve_unit_preserved");
    Check(CeEntityHandleMatches(be, hBe), "be_frame1_walker_matches_preserved");
    Check(CeEntityHandleLiveCount() == 1u, "be_frame1_walker_no_unregister");

    // Walker -> Jet transform (src/BattleEngine.cpp:1591-1593): sets AIR_UNIT, clears GROUND_UNIT|VEHICLE.
    be->GetThingType() |= THING_TYPE_AIR_UNIT;
    be->GetThingType() &= ~THING_TYPE_GROUND_UNIT;
    be->GetThingType() &= ~THING_TYPE_VEHICLE;
    Check(CeEntityHandleLookup(be) == hBe, "be_jet_lookup_preserved");
    Check(CeEntitySpawnSeqLookup(be) == seqBe, "be_jet_spawnseq_preserved");
    Check(CeEntityHandleFor(be) == hBe, "be_jet_for_preserved");
    Check(CeEntityHandleResolve(hBe) == be, "be_jet_resolve_preserved");
    Check(CeEntityHandleResolveUnit(hBe) == be, "be_jet_resolve_unit_preserved");
    Check(CeEntityHandleMatches(be, hBe), "be_jet_matches_preserved");
    Check(CeEntityHandleLiveCount() == 1u, "be_jet_no_unregister");

    // Jet -> Walker transform back again.
    be->GetThingType() |= THING_TYPE_GROUND_UNIT;
    be->GetThingType() |= THING_TYPE_VEHICLE;
    be->GetThingType() &= ~THING_TYPE_AIR_UNIT;
    Check(CeEntityHandleLookup(be) == hBe, "be_walker_again_lookup_preserved");
    Check(CeEntitySpawnSeqLookup(be) == seqBe, "be_walker_again_spawnseq_preserved");
    Check(CeEntityHandleResolveUnit(hBe) == be, "be_walker_again_resolve_preserved");
    Check(CeEntityHandleLiveCount() == 1u, "be_walker_again_no_unregister");

    // Death in Jet mode: unit_destroyed hooks must still recover hBe and seqBe before priority-90 teardown.
    be->GetThingType() |= THING_TYPE_AIR_UNIT;
    be->GetThingType() &= ~(THING_TYPE_GROUND_UNIT | THING_TYPE_VEHICLE);
    be->SetDying(true);
    be->SetLife(0.f);
    Check(CeEntityHandleLookup(be) == hBe, "be_death_jet_lookup_preserved");
    Check(CeEntitySpawnSeqLookup(be) == seqBe, "be_death_jet_spawnseq_preserved");

    PortCeEntityHandlesUnitDestroyed(be);
    Check(CeEntityHandleLiveCount() == 0u, "be_destroyed_live_count_zero");
    Check(CeEntityHandleLookup(be) == kCeEntityHandleInvalid, "be_destroyed_lookup_invalid");
    Check(CeEntityHandleResolve(hBe) == nullptr, "be_destroyed_resolve_null");

    RemoveUnitFromWorld(be);
    be->~CUnit();
}

void TestWalkableComponentPreservesHandle() {
    CeEntityHandleResetWorld();
    WORLD.Clear();

    // Retail CUnit::Init (src/Unit.cpp:357-358):
    //   component->Init(ci);                 // fires ce_hook_unit_spawn WITHOUT THING_TYPE_CAN_BE_WALKED_ON
    //   component->Unknown428b50(this, ...); // src/Component.cpp:309 ORs THING_TYPE_CAN_BE_WALKED_ON
    const unsigned long initialCompType =
        THING_TYPE_THING | THING_TYPE_UNIT | THING_TYPE_COMPONENT;

    alignas(CUnit) unsigned char rawComp[sizeof(CUnit)];
    std::memset(rawComp, 0, sizeof(rawComp));
    CUnit* comp = new (rawComp) CUnit(initialCompType, 77, 250.f);
    AddUnitToWorld(comp);

    PortCeEntityHandlesUnitSpawn(comp, nullptr);
    const CeEntityHandle hComp = CeEntityHandleLookup(comp);
    const uint32_t seqComp = CeEntitySpawnSeqLookup(comp);
    Check(hComp != kCeEntityHandleInvalid, "walkable_comp_spawn_handle_valid");
    Check(seqComp == 1u, "walkable_comp_spawn_seq_one");
    Check(CeEntityHandleLiveCount() == 1u, "walkable_comp_live_count_one");

    // Mount on walkable parent (Carrier / Venturer / Fenrir / Building).
    comp->GetThingType() |= THING_TYPE_CAN_BE_WALKED_ON;
    Check(CeEntityHandleLookup(comp) == hComp, "walkable_comp_lookup_preserved");
    Check(CeEntitySpawnSeqLookup(comp) == seqComp, "walkable_comp_spawnseq_preserved");
    Check(CeEntityHandleFor(comp) == hComp, "walkable_comp_for_preserved");
    Check(CeEntityHandleResolve(hComp) == comp, "walkable_comp_resolve_preserved");
    Check(CeEntityHandleResolveUnit(hComp) == comp, "walkable_comp_resolve_unit_preserved");
    Check(CeEntityHandleMatches(comp, hComp), "walkable_comp_matches_preserved");
    Check(CeEntityHandleLiveCount() == 1u, "walkable_comp_no_unregister");

    PortCeEntityHandlesUnitDestroyed(comp);
    Check(CeEntityHandleLiveCount() == 0u, "walkable_comp_destroyed_live_count_zero");
    Check(CeEntityHandleResolve(hComp) == nullptr, "walkable_comp_destroyed_resolve_null");

    RemoveUnitFromWorld(comp);
    comp->~CUnit();
}

void TestLookupStrictlyReadOnlyOnStaleAndAba() {
    CeEntityHandleResetWorld();
    WORLD.Clear();

    // Case 1: Dangling pointer (removed & freed without Unregister).
    CSquad* dangling = new CSquad(THING_TYPE_THING | THING_TYPE_SQUAD, 301);
    AddSquadToWorld(dangling);
    const CeEntityHandle hDangling = CeEntityHandleFor(dangling);
    Check(hDangling != kCeEntityHandleInvalid, "ro_dangling_registered");
    Check(CeEntityHandleLiveCount() == 1u, "ro_dangling_live_count_one");

    RemoveSquadFromWorld(dangling);
    delete dangling;

    // Lookup and SpawnSeqLookup MUST return invalid/0 WITHOUT mutating liveCount or slot state.
    const uint32_t liveBeforeDangling = CeEntityHandleLiveCount();
    Check(CeEntityHandleLookup(dangling) == kCeEntityHandleInvalid, "ro_dangling_lookup_invalid");
    Check(CeEntitySpawnSeqLookup(dangling) == 0u, "ro_dangling_spawnseq_zero");
    Check(CeEntityHandleLiveCount() == liveBeforeDangling, "ro_dangling_lookup_no_state_mutation");

    // Same inside CeEntityWorldLookupScope.
    {
        CeEntityWorldLookupScope scope;
        Check(CeEntityHandleLookup(dangling) == kCeEntityHandleInvalid, "ro_dangling_scoped_lookup_invalid");
        Check(CeEntityHandleLiveCount() == liveBeforeDangling, "ro_dangling_scoped_no_state_mutation");
    }

    // Mutating Resolve retires the stale slot cleanly.
    Check(CeEntityHandleResolveSquad(hDangling) == nullptr, "ro_dangling_resolve_retires");
    Check(CeEntityHandleLiveCount() == 0u, "ro_dangling_resolve_decrements_live_count");

    // Case 2: Untracked placement-new ABA reuse at the exact same address.
    alignas(CSquad) unsigned char rawSquad[sizeof(CSquad)];
    std::memset(rawSquad, 0, sizeof(rawSquad));
    CSquad* s1 = new (rawSquad) CSquad(THING_TYPE_THING | THING_TYPE_SQUAD, 401);
    AddSquadToWorld(s1);
    const CeEntityHandle hs1 = CeEntityHandleFor(s1);
    const uint32_t seq1 = CeEntitySpawnSeqOfHandle(hs1);
    Check(hs1 != kCeEntityHandleInvalid && seq1 > 0u, "ro_aba_s1_registered");
    Check(CeEntityHandleLiveCount() == 1u, "ro_aba_live_count_one");

    RemoveSquadFromWorld(s1);
    s1->~CSquad();
    CSquad* s2 = new (rawSquad) CSquad(THING_TYPE_THING | THING_TYPE_SQUAD, 402);
    AddSquadToWorld(s2);

    // Lookup on stale ABA slot MUST return invalid WITHOUT unregistering or mutating liveCount/spawnSeqOfHandle!
    Check(CeEntityHandleLookup(s2) == kCeEntityHandleInvalid, "ro_aba_lookup_invalid");
    Check(CeEntitySpawnSeqLookup(s2) == 0u, "ro_aba_spawnseq_zero");
    Check(CeEntityHandleLiveCount() == 1u, "ro_aba_lookup_no_livecount_mutation");
    Check(CeEntitySpawnSeqOfHandle(hs1) == seq1, "ro_aba_lookup_no_slot_mutation");

    // CeEntityHandleFor(s2) (SIM path) retires hs1 and issues a strictly new handle hs2 != hs1.
    const CeEntityHandle hs2 = CeEntityHandleFor(s2);
    Check(hs2 != kCeEntityHandleInvalid && hs2 != hs1, "ro_aba_for_issues_fresh_handle");
    Check(CeEntityHandleResolveSquad(hs1) == nullptr, "ro_aba_old_handle_dead");
    Check(CeEntityHandleResolveSquad(hs2) == s2, "ro_aba_new_handle_resolves");
    Check(CeEntityHandleLiveCount() == 1u, "ro_aba_final_live_count_one");

    RemoveSquadFromWorld(s2);
    s2->~CSquad();
}

void TestWorldLookupScopeO1AndInvalidation() {
    CeEntityHandleResetWorld();
    WORLD.Clear();

    constexpr int kUnits = 512;
    constexpr int kSquads = 64;
    std::vector<CUnit*> units;
    std::vector<CeEntityHandle> unitHandles;
    std::vector<uint32_t> unitSeqs;
    std::vector<CSquad*> squads;
    std::vector<CeEntityHandle> squadHandles;

    units.reserve(kUnits);
    unitHandles.reserve(kUnits);
    unitSeqs.reserve(kUnits);
    squads.reserve(kSquads);
    squadHandles.reserve(kSquads);

    for (int i = 0; i < kUnits; ++i) {
        CUnit* u = new CUnit(THING_TYPE_THING | THING_TYPE_UNIT, static_cast<short>(1000 + i), 100.f);
        AddUnitToWorld(u);
        PortCeEntityHandlesUnitSpawn(u, nullptr);
        units.push_back(u);
        const CeEntityHandle h = CeEntityHandleLookup(u);
        unitHandles.push_back(h);
        unitSeqs.push_back(CeEntitySpawnSeqOfHandle(h));
    }
    for (int i = 0; i < kSquads; ++i) {
        CSquad* s = new CSquad(THING_TYPE_THING | THING_TYPE_SQUAD, static_cast<short>(2000 + i));
        AddSquadToWorld(s);
        squads.push_back(s);
        squadHandles.push_back(CeEntityHandleFor(s));
    }

    // Outer + nested CeEntityWorldLookupScope must match exact handles, seqs, and pointers in O(1).
    {
        CeEntityWorldLookupScope outer;
        for (int i = 0; i < kUnits; ++i) {
            const CeEntityHandle h = CeEntityHandleLookup(units[i]);
            Check(h == unitHandles[i], "scope_unit_lookup_exact");
            Check(CeEntitySpawnSeqLookup(units[i]) == unitSeqs[i], "scope_unit_spawnseq_exact");
            Check(CeEntitySpawnSeqOfHandle(h) == unitSeqs[i], "scope_unit_seq_of_handle_exact");
            Check(CeEntityHandleResolveUnit(h) == units[i], "scope_unit_resolve_exact");
        }
        {
            CeEntityWorldLookupScope inner;
            for (int i = 0; i < kSquads; ++i) {
                Check(CeEntityHandleLookup(squads[i]) == squadHandles[i], "nested_scope_squad_lookup_exact");
                Check(CeEntityHandleResolveSquad(squadHandles[i]) == squads[i], "nested_scope_squad_resolve_exact");
            }
        }
        // Still inside outer scope: invalidating via spawn/destroy must stay exact.
        CUnit* extra = new CUnit(THING_TYPE_THING | THING_TYPE_UNIT, 3001, 50.f);
        AddUnitToWorld(extra);
        PortCeEntityHandlesUnitSpawn(extra, nullptr);
        const CeEntityHandle hExtra = CeEntityHandleLookup(extra);
        Check(hExtra != kCeEntityHandleInvalid, "scope_post_spawn_invalidation_exact");
        Check(CeEntityHandleResolveUnit(hExtra) == extra, "scope_post_spawn_resolve_exact");
        PortCeEntityHandlesUnitDestroyed(extra);
        RemoveUnitFromWorld(extra);
        delete extra;
        Check(CeEntityHandleLookup(extra) == kCeEntityHandleInvalid, "scope_post_destroy_dangling_safe");
    }

    for (CUnit* u : units) {
        PortCeEntityHandlesUnitDestroyed(u);
        RemoveUnitFromWorld(u);
        delete u;
    }
    for (CSquad* s : squads) {
        CeEntityHandleUnregister(s);
        RemoveSquadFromWorld(s);
        delete s;
    }
    Check(CeEntityHandleLiveCount() == 0u, "scope_cleanup_live_count_zero");
}

}  // namespace

int main() {
    TestLiveAndDyingUnitDestroyedLifecycle();
    TestUntrackedDestructionAbaAndDanglingPointer();
    TestRapidCyclesAndDeterminism();
    TestBattleEngineTransformPreservesHandle();
    TestWalkableComponentPreservesHandle();
    TestLookupStrictlyReadOnlyOnStaleAndAba();
    TestWorldLookupScopeO1AndInvalidation();
    if (gFails != 0) {
        std::printf("TOTAL_FAILS=%d\n", gFails);
        return 1;
    }
    std::printf("ALL_CE_ENTITY_HANDLES_ABA_CHECKS_PASSED\n");
    return 0;
}
