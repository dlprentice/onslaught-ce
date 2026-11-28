#include "common.h"
#include "unit.h"
#include "squad.h"
#include "Guide.h"
#include "ce_commander.h"
#include "ce_cmdorders.h"
#include "ce_cmdrules.h"
#if !defined(CE_CMDUNIT_ORDERS_FIXTURE_H)
#include "ce_entity_handles.h"
#include "WorldPhysicsManager.h"
#include "UnitAI.h"
#include "map.h"
#endif

// The unit order adapter belongs to the CE layer (CE_VERSION), as the rest of the Commander does (ce_commander.h). Patch 0278 calls its two native
// hooks from every build, so a build without the layer (the private, faithful one) gets them inert at the end of this file: nothing is tracked there,
// a guide always takes its point and a thing that goes needs no forgetting.
#ifdef CE_VERSION

#if defined(CE_COMMANDER_TEST) && defined(__linux__)
// A test build keeps the order adapter's own records (its identity table, its watch flag, its collect buffer) in the Commander's sections, which
// the live view's footprint audit leaves out (ce_cmdview_audit.cpp), as ce_cmdmap.cpp's and ce_cmdview.cpp's are.
#pragma clang section bss = "cecmdb" data = "cecmdd"
#endif

namespace {
constexpr unsigned kIdentities = 2048;
constexpr unsigned kOrders = 64;
CeCommandLifetimeTable<kIdentities> gIdentities;
bool gWatching = false;
struct Applying;
Applying* gApplying = NULL;
uint64_t gNextOrderSerial = 1;

struct UnitOrder {
    bool used;
    CeCommandLifetimeKey key;
    uint64_t serial;
    CUnit* unit;
    CGuide* guide;
    const void* squad;
    const void* script;
    int allegiance;
    int aiState;
    unsigned kind;
    CeCmdUnitOrderKind order;
    float point[3] = {};
    unsigned targetHandle = 0;
    CeCmdPatrolState patrol = {};
    CeCmdWaypointQueue waypoints = {};
    bool followBe = false;
    bool followIssued = false;
    unsigned followLastTick = 0;
    float followLastBeX = 0.f;
    float followLastBeY = 0.f;
    unsigned lastTargetAssertTick = 0;
    bool airUnit = false;
    bool navalUnit = false;
    bool turretUnit = false;
    bool deploys = false;
    bool hasSavedAIState = false;
    int savedAIState = 0;
};
UnitOrder gOrders[kOrders] = {};
unsigned gOrderCount = 0;
unsigned gLastUnitTick = 0;

bool SameKey(const CeCommandLifetimeKey& a, const CeCommandLifetimeKey& b) {
    return a.world == b.world && a.id == b.id && a.generation == b.generation;
}
uint64_t ThingIdentityId(int number) {
    return static_cast<uint64_t>(static_cast<uint32_t>(number));
}
#if !defined(CE_CMDUNIT_ORDERS_FIXTURE_H)
uint64_t UnitIdentityId(const CUnit* unit, int fallbackNumber) {
    const CeEntityHandle h = CeEntityHandleFor(unit);
    return h != kCeEntityHandleInvalid ? static_cast<uint64_t>(h) : ThingIdentityId(fallbackNumber);
}
uint64_t SquadIdentityId(const void* squad, int fallbackNumber) {
    const CeEntityHandle h = CeEntityHandleFor(static_cast<const CSquad*>(squad));
    return h != kCeEntityHandleInvalid ? static_cast<uint64_t>(h) : ThingIdentityId(fallbackNumber);
}
#else
uint64_t UnitIdentityId(const CUnit*, int fallbackNumber) {
    return ThingIdentityId(fallbackNumber);
}
uint64_t SquadIdentityId(const void*, int fallbackNumber) {
    return ThingIdentityId(fallbackNumber);
}
#endif
void Clear(UnitOrder& order) {
    if (!order.used) return;
    order.used = false;
    order.targetHandle = 0;
    order.followBe = false;
    order.followIssued = false;
    order.hasSavedAIState = false;
    order.savedAIState = 0;
    CeCmdPatrolClear(order.patrol);
    CeCmdWaypointsClear(order.waypoints);
    if (gOrderCount) --gOrderCount;
}
UnitOrder* Find(const CeCommandLifetimeKey& key) {
    for (unsigned i = 0; i != kOrders; ++i)
        if (gOrders[i].used && SameKey(gOrders[i].key, key)) return &gOrders[i];
    return NULL;
}
CUnit* Resolve(const CeCommandLifetimeKey& key, CeCmdUnitAuthority* authority) {
    CeCommandLifetimeRef ref = {};
    if (!gWatching || !CeCmdUnitOrdersEligible() ||
        !gIdentities.Resolve(key, &ref)) return NULL;
    CUnit* candidate = reinterpret_cast<CUnit*>(ref.address);
    CeCmdUnitAuthority current = {};
    // This query finds the exact pointer in current native membership before
    // reading it. The destruction hook separately rejects reused lifetimes.
    if (!CeCmdUnitAuthorityNow(candidate, &current) || !current.found ||
        UnitIdentityId(candidate, current.number) != key.id ||
        current.kind != ref.kind || candidate->IsDying() ||
        candidate->GetLife() <= 0) return NULL;
    if (authority) *authority = current;
    return candidate;
}
bool Current(const UnitOrder& order, CUnit* unit) {
    if (!order.used || !unit) return false;
    CeCommandLifetimeRef ref = {};
    const bool squadOk = !order.squad
        ? (unit->GetSquad() == NULL)
        : (unit->GetSquad() == order.squad && unit->GetSquad() &&
           !unit->GetSquad()->IsShuttingDown() && true);
    const bool guideOk = order.guide
        ? (order.guide->GetUnit() == unit)
        : (order.order == CE_UNIT_ORDER_ATTACK);
    return gIdentities.Resolve(order.key, &ref) &&
        ref.address == reinterpret_cast<uintptr_t>(unit) &&
        unit == order.unit && !unit->IsShuttingDown() && unit->mGuide == order.guide &&
        guideOk &&
        !unit->IsDying() && unit->GetLife() > 0 &&
        UnitIdentityId(unit, unit->GetThingNumber()) == order.key.id &&
        static_cast<unsigned>(unit->GetThingType()) == order.kind &&
        squadOk &&
        unit->GetMissionScript() == order.script &&
        unit->GetAllegiance() == order.allegiance &&
        static_cast<int>(unit->GetAIState()) == order.aiState;
}
UnitOrder* Space(const CeCommandLifetimeKey& key) {
    UnitOrder* existing = Find(key);
    if (existing) return existing;
    for (unsigned i = 0; i != kOrders; ++i)
        if (!gOrders[i].used) return &gOrders[i];
    // Resolve through current membership before reading an old native pointer.
    for (unsigned i = 0; i != kOrders; ++i) {
        CeCmdUnitAuthority authority = {};
        CUnit* unit = Resolve(gOrders[i].key, &authority);
        if (!unit || !authority.commandable || !Current(gOrders[i], unit)) {
            Clear(gOrders[i]);
            return &gOrders[i];
        }
    }
    return NULL;
}
bool Assign(UnitOrder& order, const CeCommandLifetimeKey& key, CUnit* unit,
            CeCmdUnitOrderKind kind, const float point[3]) {
    if (!gNextOrderSerial) return false;
    const bool sameLiveOrder = order.used && SameKey(order.key, key);
    const bool keepSaved = sameLiveOrder && order.hasSavedAIState;
    const int keptState = order.savedAIState;
    if (!order.used) ++gOrderCount;
    order.used = true;
    order.key = key;
    order.serial = gNextOrderSerial++;
    order.unit = unit;
    order.guide = unit->mGuide;
    order.squad = unit->GetSquad();
    order.script = unit->GetMissionScript();
    order.allegiance = unit->GetAllegiance();
    order.aiState = static_cast<int>(unit->GetAIState());
    order.kind = static_cast<unsigned>(unit->GetThingType());
    order.order = kind;
    for (unsigned i = 0; i != 3; ++i) order.point[i] = point[i];
    order.targetHandle = 0;
    CeCmdPatrolClear(order.patrol);
    CeCmdWaypointsClear(order.waypoints);
    order.followBe = false;
    order.followIssued = false;
    order.followLastTick = 0;
    order.followLastBeX = 0.f;
    order.followLastBeY = 0.f;
    order.lastTargetAssertTick = 0;
    order.airUnit = false;
    order.navalUnit = false;
    order.turretUnit = false;
    order.deploys = false;
    order.hasSavedAIState = keepSaved;
    order.savedAIState = keepSaved ? keptState : 0;
    return true;
}
bool Complete(UnitOrder& order, const CeCommandLifetimeKey& key,
              uint64_t serial, CUnit* unit, bool observed) {
    if (!order.used || !SameKey(order.key, key) || order.serial != serial)
        return false;
    if (observed && CeCmdUnitOrdersEligible() && Current(order, unit))
        return true;
    Clear(order);
    return false;
}
struct Applying {
    Applying* previous;
    CGuide* guide;
    CeCommandLifetimeKey key;
    uint64_t serial;
    bool consumed;
    Applying(CGuide* value, const CeCommandLifetimeKey& identity, uint64_t revision)
        : previous(gApplying), guide(value), key(identity), serial(revision),
          consumed(false) { gApplying = this; }
    ~Applying() {
        if (gApplying != this) return;
        CeCommandLifetimeRef ref = {};
        gApplying = previous && gIdentities.Resolve(previous->key, &ref)
            ? previous : NULL;
    }
};
} // namespace

bool CeCmdUnitWatch(CUnit* unit, CeCommandLifetimeKey* key,
                    CeCmdUnitAuthority* authority) {
    if (!key || !CeCmdUnitOrdersEligible()) return false;
    CeCmdUnitAuthority current = {};
    if (!CeCmdUnitAuthorityNow(unit, &current) || !current.found) return false;
    CeCommandLifetimeKey candidate = {};
    if (!gIdentities.Observe(reinterpret_cast<uintptr_t>(unit),
            UnitIdentityId(unit, current.number), current.kind, &candidate))
        return false;
    gWatching = true;
    *key = candidate;
    if (authority) *authority = current;
    return true;
}

uint64_t CeCmdUnitWorld() { return gIdentities.World(); }

bool CeCmdUnitVisibleKey(CUnit* unit, CeCommandLifetimeKey* key) {
    if (!unit || !key || !CeCmdUnitOrdersEligible() || unit->IsShuttingDown() || unit->IsDying() ||
        unit->GetLife() <= 0) return false;
    if (!gIdentities.Observe(reinterpret_cast<uintptr_t>(unit),
            UnitIdentityId(unit, unit->GetThingNumber()),
            static_cast<unsigned>(unit->GetThingType()), key)) return false;
    gWatching = true;
    return true;
}

int CeCmdUnitCollect(CeCmdUnitSnapshot* out, int capacity, bool* complete) {
    if (complete) *complete = false;
    if (!out || capacity <= 0 || !complete || !CeCmdUnitOrdersEligible()) return 0;
    // One native walk produces all current facts; no UI pointer survives it.
    static CeCmdUnitNativeRecord native[1024];
    bool all = false;
    const int limit = capacity < 1024 ? capacity : 1024;
    const int count = CeCmdUnitCollectNative(native, limit, &all);
    if (count < 0 || count > limit) return 0;
    int accepted = 0;
    for (int i = 0; i < count; ++i) {
        const CeCmdUnitNativeRecord& item = native[i];
        const CeCmdUnitAuthority& authority = item.authority;
        if (!item.unit || !authority.found || (!authority.squad && authority.ordinal >= 0)) { all = false; continue; }
        CeCmdUnitSnapshot result = {};
        if (!gIdentities.Observe(reinterpret_cast<uintptr_t>(item.unit),
                UnitIdentityId(item.unit, authority.number), authority.kind, &result.key)) {
            all = false; continue;
        }
        gWatching = true;
        if (authority.squad) {
            if (!gIdentities.Observe(reinterpret_cast<uintptr_t>(authority.squad),
                    SquadIdentityId(authority.squad, item.squadNumber), item.squadKind, &result.squadKey)) {
                all = false; continue;
            }
        }
        result.ordinal = authority.ordinal;
        result.members = item.members;
        result.why = authority.why;
        result.friendly = authority.friendly;
        result.scripted = authority.scripted;
        result.commandable = authority.commandable;
        result.groundPoint = authority.groundPoint;
        result.airUnit = authority.airUnit;
        result.navalUnit = authority.navalUnit;
        result.turretUnit = authority.turretUnit;
        result.deploys = authority.deploys;
        for (unsigned j = 0; j < 3; ++j) result.position[j] = item.position[j];
        for (unsigned j = 0; j < sizeof(result.name); ++j) result.name[j] = item.name[j];
        result.name[sizeof(result.name) - 1] = 0;
        result.life = item.life;
        result.maxLife = item.maxLife;
        UnitOrder* order = Find(result.key);
        if (order && (!authority.commandable || !Current(*order, item.unit))) {
            Clear(*order); order = NULL;
        }
        result.orderOwned = order != NULL;
        out[accepted++] = result;
    }
    *complete = all;
    return accepted;
}

bool CeCmdUnitInspect(const CeCommandLifetimeKey& key, CeCmdUnitSnapshot* out) {
    if (!out) return false;
    static CeCmdUnitSnapshot current[1024];
    bool complete = false;
    const int count = CeCmdUnitCollect(current, 1024, &complete);
    if (!complete) return false;
    for (int i = 0; i < count; ++i)
        if (SameKey(current[i].key, key)) { *out = current[i]; return true; }
    return false;
}

bool CeCmdUnitVisit(const CeCommandLifetimeKey& key,
                    bool (*visitor)(CUnit*, int, void*), void* user) {
    if (!visitor) return false;
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    return unit && visitor(unit, authority.number, user);
}

bool CeCmdUnitOrderRead(const CeCommandLifetimeKey& key, CeCmdUnitOrderView* out) {
    if (!out) return false;
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    if (!unit) {
        if (UnitOrder* stale = Find(key)) Clear(*stale);
        return false;
    }
    CeCmdUnitOrderView result = {};
    result.key = key;
    UnitOrder* order = Find(key);
    if (order && (!authority.commandable || !Current(*order, unit))) {
        Clear(*order);
        order = NULL;
    }
    if (order) {
        result.owned = true;
        result.order = order->order;
        for (unsigned i = 0; i != 3; ++i) result.destination[i] = order->point[i];
        result.targetHandle = order->targetHandle;
        result.patrolOrigin[0] = order->patrol.ax;
        result.patrolOrigin[1] = order->patrol.ay;
        result.patrolOrigin[2] = order->point[2];
        result.followBe = order->followBe;
        result.waypointCount = order->waypoints.count;
    }
    *out = result;
    return true;
}

bool CeCmdUnitMove(const CeCommandLifetimeKey& key, float x, float y) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    float point[3] = {};
    bool pointOk = false;
#if !defined(CE_CMDUNIT_ORDERS_FIXTURE_H)
    if (unit && authority.commandable && !authority.groundPoint &&
        (authority.airUnit || authority.navalUnit)) {
        pointOk = CeCmdUnitAirNavalPoint &&
            CeCmdUnitAirNavalPoint(x, y, authority.airUnit, authority.navalUnit, point);
        if (!pointOk || !unit->mGuide || unit->mGuide->GetUnit() != unit) return false;
    } else
#endif
    {
        if (!unit || !authority.commandable || !authority.groundPoint ||
            !unit->mGuide || unit->mGuide->GetUnit() != unit ||
            !CeCmdUnitGroundPoint(x, y, point)) return false;
        pointOk = true;
    }
    if (!pointOk) return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_MOVE, point)) return false;
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->turretUnit = authority.turretUnit;
    order->deploys = authority.deploys;
    const uint64_t serial = order->serial;
    Applying applying(unit->mGuide, key, serial);
    unit->GoToPoint(FVector(point[0], point[1], point[2]), TRUE);
    return Complete(*order, key, serial, unit, applying.consumed);
}

bool CeCmdUnitHold(const CeCommandLifetimeKey& key) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    const bool holdable = authority.groundPoint || authority.airUnit || authority.navalUnit || authority.turretUnit;
    if (!unit || !authority.commandable || !holdable ||
        !unit->mGuide || unit->mGuide->GetUnit() != unit) return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    const FVector position = unit->GetPos();
    const float point[3] = {position.X, position.Y, position.Z};
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_HOLD, point)) return false;
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->turretUnit = authority.turretUnit;
    order->deploys = authority.deploys;
    const uint64_t serial = order->serial;
    unit->Stop();
    return Complete(*order, key, serial, unit, true);
}

bool CeCmdUnitReturnAI(const CeCommandLifetimeKey& key) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    UnitOrder* order = Find(key);
    if (!order) return false;
    if (!unit) { Clear(*order); return false; }
    const bool current = authority.commandable && Current(*order, unit);
    const UnitOrder previous = *order;
    Clear(*order);
    if (!current) return false;
    // Stop only this temporary guide destination. The unit stays in its current
    // native squad and keeps its current AI state and any later squad order.
#if !defined(CE_CMDUNIT_ORDERS_FIXTURE_H)
    if (unit->mAI) unit->mAI->Unknown4ffdd0(NULL, FALSE);
    if (previous.hasSavedAIState) unit->SetAIState(static_cast<EAIState>(previous.savedAIState));
#endif
    unit->Stop();
    CUnit* after = Resolve(key, &authority);
    if (!after || Find(key) || !authority.commandable) return false;
#if !defined(CE_CMDUNIT_ORDERS_FIXTURE_H)
    if (previous.hasSavedAIState) return true;
#endif
    return Current(previous, after);
}

#if !defined(CE_CMDUNIT_ORDERS_FIXTURE_H)
namespace {
bool ResolveUnitDestination(const CeCmdUnitAuthority& auth, float x, float y, float out[3]) {
    if (auth.airUnit || auth.navalUnit)
        return CeCmdUnitAirNavalPoint && CeCmdUnitAirNavalPoint(x, y, auth.airUnit, auth.navalUnit, out);
    if (auth.groundPoint) return CeCmdUnitGroundPoint(x, y, out);
    return false;
}

bool DispatchUnitLeg(UnitOrder& order, CUnit* unit, const float point[3], EAIState desiredState, bool packArtillery) {
    if (!unit || !unit->mGuide || unit->mGuide->GetUnit() != unit) return false;
    if (!order.hasSavedAIState) {
        order.hasSavedAIState = true;
        order.savedAIState = static_cast<int>(unit->GetAIState());
    }
    if (packArtillery) {
        if (unit->mAI) unit->mAI->Unknown4ffdd0(NULL, FALSE);
        if (unit->mDeployState == 4 || unit->mDeployState == 3) unit->StartUndeploying();
    }
    unit->SetAIState(desiredState);
    order.aiState = static_cast<int>(unit->GetAIState());
    for (unsigned i = 0; i != 3; ++i) order.point[i] = point[i];
    Applying applying(unit->mGuide, order.key, order.serial);
    unit->GoToPoint(FVector(point[0], point[1], point[2]), TRUE);
    return applying.consumed;
}
} // namespace

bool CeCmdUnitAdvance(const CeCommandLifetimeKey& key, float x, float y) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    float point[3] = {};
    if (!unit || !authority.commandable || authority.turretUnit ||
        !unit->mGuide || unit->mGuide->GetUnit() != unit ||
        !ResolveUnitDestination(authority, x, y, point)) return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_ADVANCE, point)) return false;
    if (!order->hasSavedAIState) {
        order->hasSavedAIState = true;
        order->savedAIState = static_cast<int>(unit->GetAIState());
    }
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->turretUnit = authority.turretUnit;
    order->deploys = authority.deploys;
    const uint64_t serial = order->serial;
    const bool obs = DispatchUnitLeg(*order, unit, point, AI_ONF, false);
    return Complete(*order, key, serial, unit, obs);
}

bool CeCmdUnitPackMove(const CeCommandLifetimeKey& key, float x, float y) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    float point[3] = {};
    if (!unit || !authority.commandable || authority.turretUnit ||
        !unit->mGuide || unit->mGuide->GetUnit() != unit ||
        !ResolveUnitDestination(authority, x, y, point)) return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_MOVE, point)) return false;
    if (!order->hasSavedAIState) {
        order->hasSavedAIState = true;
        order->savedAIState = static_cast<int>(unit->GetAIState());
    }
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->deploys = true;
    const uint64_t serial = order->serial;
    const bool obs = DispatchUnitLeg(*order, unit, point, AI_OFF, true);
    return Complete(*order, key, serial, unit, obs);
}

bool CeCmdUnitAttackTarget(const CeCommandLifetimeKey& key, unsigned targetHandle) {
    if (targetHandle == kCeEntityHandleInvalid) return false;
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    if (!unit || !authority.commandable) return false;
    CUnit* victim = CeEntityHandleResolveUnit(static_cast<CeEntityHandle>(targetHandle));
    if (!victim || victim->IsDying() || victim->IsShuttingDown() || victim->GetLife() <= 0.f ||
        victim->GetAllegiance() == unit->GetAllegiance() || victim->GetAllegiance() == kNeutralAllegiance)
        return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    const FVector vpos = victim->GetPos();
    const float vpt[3] = {vpos.X, vpos.Y, vpos.Z};
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_ATTACK, vpt)) return false;
    if (!order->hasSavedAIState) {
        order->hasSavedAIState = true;
        order->savedAIState = static_cast<int>(unit->GetAIState());
    }
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->turretUnit = authority.turretUnit;
    order->deploys = authority.deploys;
    order->targetHandle = targetHandle;
    order->lastTargetAssertTick = gLastUnitTick;
    unit->SetAIState(AI_ONF);
    order->aiState = static_cast<int>(unit->GetAIState());
    if (unit->mAI) unit->mAI->Unknown4ffdd0(victim, TRUE);
    unit->SetSquadTarget(victim);

    const float maxRange = unit->GetMaxRange(vpos);
    const float engageRange = maxRange > 12.f ? (maxRange * 0.85f) : 24.f;
    const float dx = unit->GetPos().X - vpos.X, dy = unit->GetPos().Y - vpos.Y;
    const float dist = sqrtf(dx * dx + dy * dy);
    if (dist > engageRange && !authority.turretUnit && !authority.deploys &&
        unit->mGuide && unit->mGuide->GetUnit() == unit) {
        float dest[3] = {};
        float gx = vpos.X, gy = vpos.Y;
        if (!authority.airUnit && !authority.navalUnit && !CeCmdMarchLand(gx, gy)) {
            for (int step = 1; step <= 10; ++step) {
                const float f = float(step) / 10.f;
                const float tx = vpos.X + (unit->GetPos().X - vpos.X) * f;
                const float ty = vpos.Y + (unit->GetPos().Y - vpos.Y) * f;
                if (CeCmdMarchLand(tx, ty)) { gx = tx; gy = ty; break; }
            }
        }
        if (ResolveUnitDestination(authority, gx, gy, dest)) {
            DispatchUnitLeg(*order, unit, dest, AI_ONF, false);
        }
    }
    return Complete(*order, key, order->serial, unit, true);
}

bool CeCmdUnitFallback(const CeCommandLifetimeKey& key) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    if (!unit || !authority.commandable || authority.turretUnit ||
        !unit->mGuide || unit->mGuide->GetUnit() != unit || !CeCmdUnitFallbackPoint)
        return false;
    const FVector pos = unit->GetPos();
    float point[3] = {};
    if (!CeCmdUnitFallbackPoint(pos.X, pos.Y, authority.airUnit, authority.navalUnit, point))
        return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_FALLBACK, point)) return false;
    if (!order->hasSavedAIState) {
        order->hasSavedAIState = true;
        order->savedAIState = static_cast<int>(unit->GetAIState());
    }
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->deploys = authority.deploys;
    const uint64_t serial = order->serial;
    const bool obs = DispatchUnitLeg(*order, unit, point, AI_OFF, authority.deploys);
    return Complete(*order, key, serial, unit, obs);
}

bool CeCmdUnitPatrol(const CeCommandLifetimeKey& key, float x, float y) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    float point[3] = {};
    if (!unit || !authority.commandable || authority.turretUnit || authority.deploys ||
        !unit->mGuide || unit->mGuide->GetUnit() != unit ||
        !ResolveUnitDestination(authority, x, y, point)) return false;
    const FVector pos = unit->GetPos();
    CeCmdPatrolState pat = {};
    if (!CeCmdPatrolStart(pat, pos.X, pos.Y, point[0], point[1])) return false;
    UnitOrder* order = Space(key);
    if (!order) return false;
    if (!Assign(*order, key, unit, CE_UNIT_ORDER_PATROL, point)) return false;
    if (!order->hasSavedAIState) {
        order->hasSavedAIState = true;
        order->savedAIState = static_cast<int>(unit->GetAIState());
    }
    order->airUnit = authority.airUnit;
    order->navalUnit = authority.navalUnit;
    order->patrol = pat;
    const uint64_t serial = order->serial;
    const bool obs = DispatchUnitLeg(*order, unit, point, AI_ONF, false);
    return Complete(*order, key, serial, unit, obs);
}

bool CeCmdUnitAppendWaypoint(const CeCommandLifetimeKey& key, bool advance, float x, float y) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    float point[3] = {};
    if (!unit || !authority.commandable || authority.turretUnit ||
        !ResolveUnitDestination(authority, x, y, point)) return false;
    UnitOrder* order = Find(key);
    if (!order || !Current(*order, unit) ||
        (order->order != CE_UNIT_ORDER_MOVE && order->order != CE_UNIT_ORDER_ADVANCE)) {
        if (authority.deploys) return CeCmdUnitPackMove(key, x, y);
        return advance ? CeCmdUnitAdvance(key, x, y) : CeCmdUnitMove(key, x, y);
    }
    const int wpVerb = authority.deploys ? CE_RULE_PACK_MOVE : (advance ? CE_RULE_ADVANCE : CE_RULE_MOVE);
    if (!CeCmdWaypointsPush(order->waypoints, point[0], point[1], wpVerb)) return false;
    order->followBe = false;
    return true;
}

int CeCmdUnitWaypoints(const CeCommandLifetimeKey& key, float outXY[][2], int max) {
    if (!outXY || max <= 0) return 0;
    UnitOrder* order = Find(key);
    if (!order || !order->used) return 0;
    const int n = order->waypoints.count < max ? order->waypoints.count : max;
    for (int i = 0; i < n; ++i) {
        outXY[i][0] = order->waypoints.items[i].x;
        outXY[i][1] = order->waypoints.items[i].y;
    }
    return n;
}

bool CeCmdUnitFollowBe(const CeCommandLifetimeKey& key, float rx, float ry) {
    CeCmdUnitAuthority authority = {};
    CUnit* unit = Resolve(key, &authority);
    if (!unit || !authority.commandable || authority.turretUnit || authority.deploys) return false;
    float destX = rx, destY = ry, point[3] = {};
    if (!ResolveUnitDestination(authority, destX, destY, point)) {
        static const float kDirs[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{0.707f,0.707f},{-0.707f,0.707f},{0.707f,-0.707f},{-0.707f,-0.707f}};
        bool found = false;
        for (float rad = 10.f; rad <= 40.f && !found; rad += 10.f) {
            for (int d = 0; d < 8; ++d) {
                if (ResolveUnitDestination(authority, rx + kDirs[d][0] * rad, ry + kDirs[d][1] * rad, point)) {
                    destX = point[0]; destY = point[1]; found = true; break;
                }
            }
        }
        if (!found) return false;
    }
    if (!CeCmdUnitAdvance(key, destX, destY)) return false;
    UnitOrder* order = Find(key);
    if (!order) return false;
    order->followBe = true;
    order->followIssued = true;
    order->followLastTick = gLastUnitTick;
    order->followLastBeX = rx;
    order->followLastBeY = ry;
    return true;
}

void CeCmdUnitTickOrders(unsigned tick, bool hasPilot, float pilotX, float pilotY, float pilotHX, float pilotHY) {
    gLastUnitTick = tick;
    if (!gOrderCount || !CeCmdUnitOrdersEligible()) return;
    for (unsigned i = 0; i != kOrders; ++i) {
        UnitOrder& order = gOrders[i];
        if (!order.used) continue;
        CeCmdUnitAuthority auth = {};
        CUnit* unit = Resolve(order.key, &auth);
        if (!unit || !auth.commandable || !Current(order, unit)) {
            Clear(order);
            continue;
        }
        const FVector pos = unit->GetPos();

        // 1. Focus-fire target lock
        if (order.order == CE_UNIT_ORDER_ATTACK) {
            CUnit* victim = order.targetHandle != kCeEntityHandleInvalid
                ? CeEntityHandleResolveUnit(static_cast<CeEntityHandle>(order.targetHandle)) : NULL;
            if (!victim || victim->IsDying() || victim->IsShuttingDown() || victim->GetLife() <= 0.f) {
                order.targetHandle = 0;
                if (unit->mAI) unit->mAI->Unknown4ffdd0(NULL, FALSE);
                unit->SetSquadTarget(NULL);
                if (order.hasSavedAIState) {
                    unit->SetAIState(static_cast<EAIState>(order.savedAIState));
                    order.hasSavedAIState = false;
                }
                if (unit->mGuide && unit->mGuide->GetUnit() == unit) {
                    order.order = CE_UNIT_ORDER_HOLD;
                    order.point[0] = pos.X; order.point[1] = pos.Y; order.point[2] = pos.Z;
                    order.aiState = static_cast<int>(unit->GetAIState());
                    unit->Stop();
                } else {
                    Clear(order);
                }
                continue;
            }
            const FVector vpos = victim->GetPos();
            order.point[0] = vpos.X; order.point[1] = vpos.Y; order.point[2] = vpos.Z;
            if (tick - order.lastTargetAssertTick >= 10u) {
                order.lastTargetAssertTick = tick;
                if (unit->mAI) unit->mAI->Unknown4ffdd0(victim, TRUE);
                unit->SetSquadTarget(victim);
                const float maxRange = unit->GetMaxRange(vpos);
                const float engageRange = maxRange > 12.f ? (maxRange * 0.85f) : 24.f;
                const float dx = pos.X - vpos.X, dy = pos.Y - vpos.Y;
                if (sqrtf(dx * dx + dy * dy) > engageRange && !order.turretUnit && !order.deploys &&
                    unit->mGuide && unit->mGuide->GetUnit() == unit) {
                    float dest[3] = {};
                    float gx = vpos.X, gy = vpos.Y;
                    if (!order.airUnit && !order.navalUnit && !CeCmdMarchLand(gx, gy)) {
                        for (int step = 1; step <= 10; ++step) {
                            const float f = float(step) / 10.f;
                            const float tx = vpos.X + (pos.X - vpos.X) * f;
                            const float ty = vpos.Y + (pos.Y - vpos.Y) * f;
                            if (CeCmdMarchLand(tx, ty)) { gx = tx; gy = ty; break; }
                        }
                    }
                    if (ResolveUnitDestination(auth, gx, gy, dest))
                        DispatchUnitLeg(order, unit, dest, AI_ONF, false);
                }
            }
            continue;
        }

        // 2. Continuous Follow Battle Engine (~1.5s cadence when BE moved > 18m)
        if (order.followBe && hasPilot && unit->mGuide && unit->mGuide->GetUnit() == unit) {
            if (CeCmdShouldReissueFollow(true, tick, order.followLastTick, pilotX, pilotY,
                                         order.followLastBeX, order.followLastBeY, order.followIssued)) {
                float rx = pilotX, ry = pilotY;
                CeCmdFollowRallyOffset(pilotX, pilotY, pilotHX, pilotHY, int(i), 14.f, &rx, &ry);
                float dest[3] = {};
                if (ResolveUnitDestination(auth, rx, ry, dest) || ResolveUnitDestination(auth, pilotX, pilotY, dest)) {
                    order.followLastTick = tick;
                    order.followLastBeX = pilotX;
                    order.followLastBeY = pilotY;
                    order.followIssued = true;
                    DispatchUnitLeg(order, unit, dest, AI_ONF, false);
                }
            }
        }

        // 3. Artillery pack-and-move periodic nudge
        if (order.deploys && order.order == CE_UNIT_ORDER_MOVE && (tick % 15u) == 0u) {
            if (unit->mDeployState == 4 || unit->mDeployState == 3) unit->StartUndeploying();
            if (unit->mGuide && unit->mGuide->GetUnit() == unit)
                DispatchUnitLeg(order, unit, order.point, AI_OFF, true);
        }

        const float arriveR = order.airUnit ? 14.0f : 6.0f;
        const float dx = pos.X - order.point[0], dy = pos.Y - order.point[1];
        const bool arrived = (dx * dx + dy * dy) <= (arriveR * arriveR);

        // 4. 2-point loop Patrol
        if (order.order == CE_UNIT_ORDER_PATROL && order.patrol.active &&
            unit->mGuide && unit->mGuide->GetUnit() == unit) {
            float nx = 0.f, ny = 0.f;
            if (CeCmdPatrolStep(order.patrol, pos.X, pos.Y, arriveR, &nx, &ny)) {
                float dest[3] = {};
                if (ResolveUnitDestination(auth, nx, ny, dest))
                    DispatchUnitLeg(order, unit, dest, AI_ONF, false);
            }
            continue;
        }

        // 5. Shift-queued waypoint progression
        if (arrived && order.waypoints.count > 0 && unit->mGuide && unit->mGuide->GetUnit() == unit) {
            CeCmdWaypoint nextWp = {};
            if (CeCmdWaypointsPop(order.waypoints, &nextWp)) {
                float dest[3] = {};
                if (ResolveUnitDestination(auth, nextWp.x, nextWp.y, dest)) {
                    const bool isAdv = nextWp.verb == CE_RULE_ADVANCE;
                    const bool isPack = nextWp.verb == CE_RULE_PACK_MOVE;
                    order.order = isAdv ? CE_UNIT_ORDER_ADVANCE : CE_UNIT_ORDER_MOVE;
                    DispatchUnitLeg(order, unit, dest, isAdv ? AI_ONF : AI_OFF, isPack);
                    continue;
                }
            }
        }

        // 6. Passive Move / Fallback / Pack-move transitions to defensive Hold on arrival
        if (arrived && (order.order == CE_UNIT_ORDER_FALLBACK ||
                        (order.order == CE_UNIT_ORDER_MOVE && (order.deploys || order.hasSavedAIState)))) {
            order.order = CE_UNIT_ORDER_HOLD;
            unit->SetAIState(AI_ONF);
            order.aiState = static_cast<int>(unit->GetAIState());
            unit->Stop();
        }
    }
}
#endif

void CeCmdUnitOrderRelease(CUnit* unit) {
    if (!gOrderCount || !unit) return;
    for (unsigned i = 0; i != kOrders; ++i)
        if (gOrders[i].used && gOrders[i].unit == unit) Clear(gOrders[i]);
}

extern "C" bool PortCeCmdGuidePoint(CGuide* guide, bool nativeOverride) {
    if (!gOrderCount || !guide) return true;
    for (unsigned i = 0; i != kOrders; ++i) {
        UnitOrder& order = gOrders[i];
        if (!order.used || order.guide != guide) continue;
        if (!CeCmdUnitOrdersEligible() || !Current(order, guide->GetUnit())) {
            Clear(order);
            continue;
        }
        // Only the adapter's first guide write is admitted by its dispatch.
        // Reentrant callbacks then obey ordinary ownership and override rules.
        if (gApplying && !gApplying->consumed && gApplying->guide == guide &&
            SameKey(gApplying->key, order.key) && gApplying->serial == order.serial) {
            gApplying->consumed = true;
            return true;
        }
        // An explicit native/script override supersedes this temporary order.
        if (nativeOverride) { Clear(order); return true; }
        return false;
    }
    return true;
}

extern "C" void PortCeCmdThingGone(const void* thing) {
    if (!thing) return;
    CeCmdSquadGone(thing);
    if (!gWatching) return;
    gIdentities.Forget(reinterpret_cast<uintptr_t>(thing));
    for (unsigned i = 0; i != kOrders; ++i)
        if (gOrders[i].used &&
            (gOrders[i].unit == thing || gOrders[i].squad == thing))
            Clear(gOrders[i]);
}

void CeCmdUnitOrdersWorldEnd() {
    gWatching = false;
    gApplying = NULL;
    gLastUnitTick = 0;
    for (unsigned i = 0; i != kOrders; ++i) Clear(gOrders[i]);
    gIdentities.EndWorld();
    gNextOrderSerial = 1;
}

#else

extern "C" bool PortCeCmdGuidePoint(CGuide*, bool) { return true; }
extern "C" void PortCeCmdThingGone(const void*) {}

#endif
