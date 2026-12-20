// SPDX-License-Identifier: GPL-3.0-only
// Engine-integrated 32-bit monotonic CE entity handle side table.
// Zero src/ struct modifications, zero game-heap allocations, zero faithful-replay impact.

#include "ce_entity_handles.h"

#ifdef CE_VERSION

#include "common.h"
#include "world.h"
#include "thing.h"
#include "unit.h"
#include "squad.h"

namespace {

// BSS-resident host side table: zero mThingHeap / mDefaultHeap allocations.
CeEntityHandleTable gEntityHandles;

// BSS-resident open-addressed live pointer index active ONLY during explicit
// read-only world-scan scopes (CeEntityWorldLookupScope). Preserves exact
// CThing*/CSquad* pointer provenance with zero game-heap allocations, turning
// per-unit world-membership verification in hot loops from O(N^2) into O(1)
// while keeping arbitrary outside-scope WORLD mutations 100% dangling-pointer safe.
struct LiveWorldIndex {
    static constexpr uint32_t kCap = 32768u;
    static constexpr uint32_t kMask = kCap - 1u;
    static constexpr uint32_t kMaxEntries = 24576u;  // 75% max load

    struct Entry {
        uintptr_t addr;
        CThing* thing;
        CSquad* squad;
        uint32_t epoch;
    };

    Entry entries[kCap];
    uint32_t epoch = 0u;
    uint32_t count = 0u;
    uint32_t depth = 0u;
    bool active = false;
    bool overflow = false;

    static uint32_t Hash(uintptr_t ptr) {
        uint64_t x = static_cast<uint64_t>(ptr);
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33;
        x *= 0xc4ceb9fe1a85ec53ull;
        x ^= x >> 33;
        return static_cast<uint32_t>(x) & kMask;
    }

    void ClearEpochs() {
        memset(entries, 0, sizeof(entries));
        epoch = 1u;
    }

    void Insert(CThing* thing, CSquad* squad) {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(thing);
        if (addr == 0u || overflow) return;
        uint32_t slot = Hash(addr);
        for (uint32_t probes = 0u; probes < kCap; ++probes) {
            Entry& e = entries[slot];
            if (e.epoch != epoch) {
                if (count >= kMaxEntries) {
                    overflow = true;
                    return;
                }
                e.addr = addr;
                e.thing = thing;
                e.squad = squad;
                e.epoch = epoch;
                ++count;
                return;
            }
            if (e.addr == addr) {
                if (squad) e.squad = squad;
                return;
            }
            slot = (slot + 1u) & kMask;
        }
        overflow = true;
    }

    void Build() {
        ++epoch;
        if (epoch == 0u) ClearEpochs();
        count = 0u;
        overflow = false;
        ListIterator<CThing> things(&WORLD.GetThingNB());
        for (CThing* t = things.First(); t; t = things.Next()) {
            Insert(t, nullptr);
        }
        ListIterator<CSquad> squads(&WORLD.GetSquadNB());
        for (CSquad* s = squads.First(); s; s = squads.Next()) {
            Insert(static_cast<CThing*>(s), s);
        }
        active = !overflow;
    }

    void Enter() {
        if (depth++ == 0u) {
            Build();
        }
    }

    void Leave() {
        if (depth == 0u) return;
        if (--depth == 0u) {
            active = false;
            overflow = false;
        }
    }

    void Invalidate() {
        active = false;
        overflow = false;
    }

    CThing* FindThing(uintptr_t addr) const {
        uint32_t slot = Hash(addr);
        for (uint32_t probes = 0u; probes < kCap; ++probes) {
            const Entry& e = entries[slot];
            if (e.epoch != epoch) return nullptr;
            if (e.addr == addr) return e.thing;
            slot = (slot + 1u) & kMask;
        }
        return nullptr;
    }

    CSquad* FindSquad(uintptr_t addr) const {
        uint32_t slot = Hash(addr);
        for (uint32_t probes = 0u; probes < kCap; ++probes) {
            const Entry& e = entries[slot];
            if (e.epoch != epoch) return nullptr;
            if (e.addr == addr) return e.squad;
            slot = (slot + 1u) & kMask;
        }
        return nullptr;
    }
};

LiveWorldIndex gLiveWorldIndex;

CThing* FindLiveThingInWorld(uintptr_t addr) {
    if (addr == 0u) return nullptr;
    if (gLiveWorldIndex.active) {
        return gLiveWorldIndex.FindThing(addr);
    }
    ListIterator<CThing> things(&WORLD.GetThingNB());
    for (CThing* t = things.First(); t; t = things.Next()) {
        if (reinterpret_cast<uintptr_t>(t) == addr) return t;
    }
    ListIterator<CSquad> squads(&WORLD.GetSquadNB());
    for (CSquad* s = squads.First(); s; s = squads.Next()) {
        if (reinterpret_cast<uintptr_t>(s) == addr) return static_cast<CThing*>(s);
    }
    return nullptr;
}

CSquad* FindLiveSquadInWorld(uintptr_t addr) {
    if (addr == 0u) return nullptr;
    if (gLiveWorldIndex.active) {
        return gLiveWorldIndex.FindSquad(addr);
    }
    ListIterator<CSquad> squads(&WORLD.GetSquadNB());
    for (CSquad* s = squads.First(); s; s = squads.Next()) {
        if (reinterpret_cast<uintptr_t>(s) == addr) return s;
    }
    return nullptr;
}

uint32_t CanonicalThingType(uint32_t typeBits) {
    // Retail src/ mutates two sets of mThingType bits AFTER ce_hook_unit_spawn:
    //  1) CComponent::Unknown428b50 (src/Component.cpp:309, called right after
    //     component->Init at src/Unit.cpp:358) ORs THING_TYPE_CAN_BE_WALKED_ON
    //     when mounted on a walkable parent (Carriers/Venturer/Fenrir/Buildings).
    //  2) CBattleEngine::Move (src/BattleEngine.cpp:1583-1594) flips
    //     THING_TYPE_GROUND_UNIT | THING_TYPE_VEHICLE | THING_TYPE_AIR_UNIT on
    //     Frame 1 and on every Walker <-> Jet transform.
    // Masking these post-spawn mutable bits keeps ThingStamp() invariant for the
    // full lifetime of every live entity while still catching cross-type ABA reuse.
    typeBits &= ~static_cast<uint32_t>(THING_TYPE_CAN_BE_WALKED_ON);
    if ((typeBits & static_cast<uint32_t>(THING_TYPE_BATTLE_ENGINE)) != 0u) {
        typeBits &= ~static_cast<uint32_t>(
            THING_TYPE_GROUND_UNIT | THING_TYPE_VEHICLE | THING_TYPE_AIR_UNIT);
    }
    return typeBits;
}

uint64_t ThingStamp(const CThing* thing) {
    CThing* mutableThing = const_cast<CThing*>(thing);
    const uint64_t typeBits = static_cast<uint64_t>(
        CanonicalThingType(static_cast<uint32_t>(mutableThing->GetThingType())));
    const uint64_t numBits = static_cast<uint64_t>(static_cast<uint16_t>(mutableThing->GetThingNumber()));
    return (typeBits << 16) | numBits;
}

bool IsThingDying(CThing* thing) {
    if (!thing) return true;
    if (thing->IsDying() || thing->IsShuttingDown()) return true;
    if (thing->GetThingType() & THING_TYPE_UNIT) {
        CUnit* u = static_cast<CUnit*>(thing);
        if (u->GetLife() <= 0.f) return true;
    }
    return false;
}

}  // namespace

void CeEntityWorldIndexEnter() {
    gLiveWorldIndex.Enter();
}

void CeEntityWorldIndexLeave() {
    gLiveWorldIndex.Leave();
}

CeEntityHandle CeEntityHandleFor(const CThing* thing) {
    if (!thing) return kCeEntityHandleInvalid;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(thing);
    const CeEntityHandle existing = gEntityHandles.Lookup(addr);
    CThing* live = FindLiveThingInWorld(addr);
    if (!live) {
        if (existing != kCeEntityHandleInvalid) gEntityHandles.UnregisterHandle(existing);
        return kCeEntityHandleInvalid;
    }
    const uint64_t stamp = ThingStamp(live);
    if (IsThingDying(live)) {
        if (existing != kCeEntityHandleInvalid && gEntityHandles.StampOf(existing) != stamp) {
            gEntityHandles.UnregisterHandle(existing);
        }
        return kCeEntityHandleInvalid;
    }
    if (existing != kCeEntityHandleInvalid) {
        if (gEntityHandles.StampOf(existing) == stamp) return existing;
        return gEntityHandles.RegisterFresh(addr, stamp);
    }
    return gEntityHandles.Register(addr, stamp);
}

CeEntityHandle CeEntityHandleLookup(const CThing* thing) {
    if (!thing) return kCeEntityHandleInvalid;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(thing);
    const CeEntityHandle h = gEntityHandles.Lookup(addr);
    if (h == kCeEntityHandleInvalid) return kCeEntityHandleInvalid;
    // Strictly READ-ONLY: called from CE_HOOK_RENDER paths (e.g. ce_cmdmap.cpp
    // StrategicContext) as well as SIM observation/death hooks. Never mutate
    // gEntityHandles (liveCount_, slots_, or FIFO free list) from Lookup!
    // Validate world membership before dereferencing `thing` (dangling-pointer safe),
    // and verify the canonical identity stamp to catch untracked ABA address reuse.
    // Deliberately allows IsThingDying(live) so unit_destroyed hooks (priorities 10..50)
    // still resolve the dying unit handle before priority 90 unregisters it.
    CThing* live = FindLiveThingInWorld(addr);
    if (!live || gEntityHandles.StampOf(h) != ThingStamp(live)) {
        return kCeEntityHandleInvalid;
    }
    return h;
}

uint32_t CeEntitySpawnSeqOfHandle(CeEntityHandle handle) {
    return gEntityHandles.SpawnSeqOfHandle(handle);
}

uint32_t CeEntitySpawnSeqLookup(const CThing* thing) {
    const CeEntityHandle h = CeEntityHandleLookup(thing);
    if (h == kCeEntityHandleInvalid) return 0u;
    return gEntityHandles.SpawnSeqOfHandle(h);
}

CThing* CeEntityHandleResolve(CeEntityHandle handle) {
    const uintptr_t addr = gEntityHandles.Resolve(handle);
    if (addr == 0u) return nullptr;
    CThing* live = FindLiveThingInWorld(addr);
    if (!live || gEntityHandles.StampOf(handle) != ThingStamp(live)) {
        gEntityHandles.UnregisterHandle(handle);
        return nullptr;
    }
    if (IsThingDying(live)) return nullptr;
    return live;
}

CUnit* CeEntityHandleResolveUnit(CeEntityHandle handle) {
    CThing* live = CeEntityHandleResolve(handle);
    if (!live || !(live->GetThingType() & THING_TYPE_UNIT)) return nullptr;
    return static_cast<CUnit*>(live);
}

CSquad* CeEntityHandleResolveSquad(CeEntityHandle handle) {
    const uintptr_t addr = gEntityHandles.Resolve(handle);
    if (addr == 0u) return nullptr;
    CSquad* live = FindLiveSquadInWorld(addr);
    if (!live || gEntityHandles.StampOf(handle) != ThingStamp(live)) {
        if (live || FindLiveThingInWorld(addr) == nullptr) gEntityHandles.UnregisterHandle(handle);
        return nullptr;
    }
    if (IsThingDying(live)) return nullptr;
    return live;
}

bool CeEntityHandleMatches(const CThing* thing, CeEntityHandle handle) {
    if (!thing || handle == kCeEntityHandleInvalid) return false;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(thing);
    if (!gEntityHandles.Matches(addr, handle)) return false;
    CThing* live = FindLiveThingInWorld(addr);
    if (!live || gEntityHandles.StampOf(handle) != ThingStamp(live)) {
        gEntityHandles.UnregisterHandle(handle);
        return false;
    }
    if (IsThingDying(live)) return false;
    return true;
}

CeEntityHandle CeEntityHandleRegister(CThing* thing) {
    if (!thing || IsThingDying(thing)) return kCeEntityHandleInvalid;
    return gEntityHandles.RegisterFresh(reinterpret_cast<uintptr_t>(thing), ThingStamp(thing));
}

void CeEntityHandleUnregister(const CThing* thing) {
    if (!thing) return;
    gEntityHandles.Unregister(reinterpret_cast<uintptr_t>(thing));
}

void CeEntityHandleUnregisterHandle(CeEntityHandle handle) {
    if (handle == kCeEntityHandleInvalid) return;
    gEntityHandles.UnregisterHandle(handle);
}

void CeEntityHandleResetWorld() {
    gLiveWorldIndex.Invalidate();
    gEntityHandles.ResetWorld();
}

uint32_t CeEntityHandleLiveCount() {
    return gEntityHandles.LiveCount();
}

uint64_t CeEntityHandleTotalSpawns() {
    return gEntityHandles.TotalSpawns();
}

uint32_t CeEntityHandleWorldEpoch() {
    return gEntityHandles.WorldEpoch();
}

extern "C" void PortCeEntityHandlesUnitSpawn(CUnit* unit, CInitThing*) {
    gLiveWorldIndex.Invalidate();
    if (!unit) return;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(unit);
    if (unit->IsDying() || unit->IsShuttingDown()) {
        gEntityHandles.Unregister(addr);
        return;
    }
    gEntityHandles.RegisterFresh(addr, ThingStamp(unit));
}

extern "C" void PortCeEntityHandlesUnitDestroyed(CUnit* unit) {
    gLiveWorldIndex.Invalidate();
    if (!unit) return;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(unit);
    const CeEntityHandle h = gEntityHandles.Lookup(addr);
    if (h == kCeEntityHandleInvalid) return;
    CThing* live = FindLiveThingInWorld(addr);
    if (!live || gEntityHandles.StampOf(h) == ThingStamp(unit)) {
        gEntityHandles.UnregisterHandle(h);
    }
}

extern "C" void PortCeEntityHandlesLevelEnd(int, int) {
    gLiveWorldIndex.Invalidate();
    gEntityHandles.ResetWorld();
}

#else

void CeEntityWorldIndexEnter() {}
void CeEntityWorldIndexLeave() {}
CeEntityHandle CeEntityHandleFor(const CThing*) { return kCeEntityHandleInvalid; }
CeEntityHandle CeEntityHandleLookup(const CThing*) { return kCeEntityHandleInvalid; }
uint32_t CeEntitySpawnSeqOfHandle(CeEntityHandle) { return 0u; }
uint32_t CeEntitySpawnSeqLookup(const CThing*) { return 0u; }
CThing* CeEntityHandleResolve(CeEntityHandle) { return nullptr; }
CUnit* CeEntityHandleResolveUnit(CeEntityHandle) { return nullptr; }
CSquad* CeEntityHandleResolveSquad(CeEntityHandle) { return nullptr; }
bool CeEntityHandleMatches(const CThing*, CeEntityHandle) { return false; }
CeEntityHandle CeEntityHandleRegister(CThing*) { return kCeEntityHandleInvalid; }
void CeEntityHandleUnregister(const CThing*) {}
void CeEntityHandleUnregisterHandle(CeEntityHandle) {}
void CeEntityHandleResetWorld() {}
uint32_t CeEntityHandleLiveCount() { return 0u; }
uint64_t CeEntityHandleTotalSpawns() { return 0u; }
uint32_t CeEntityHandleWorldEpoch() { return 0u; }

extern "C" void PortCeEntityHandlesUnitSpawn(CUnit*, CInitThing*) {}
extern "C" void PortCeEntityHandlesUnitDestroyed(CUnit*) {}
extern "C" void PortCeEntityHandlesLevelEnd(int, int) {}

#endif
