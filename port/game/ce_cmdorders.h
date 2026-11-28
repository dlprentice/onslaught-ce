#ifndef CE_CMDORDERS_H
#define CE_CMDORDERS_H

#include "ce_command_lifetime.h"

class CUnit;
class CGuide;

// Native pointers stay in this adapter. UI selections retain only lifetime keys.
struct CeCmdUnitAuthority {
    const void* squad;
    int ordinal;
    int why;
    int number;
    unsigned kind;
    bool found;
    bool commandable;
    bool groundPoint;
    bool friendly;
    bool scripted;
    bool airUnit;
    bool navalUnit;
    bool turretUnit;
    bool deploys;
};

// This intermediate record never leaves the native adapter. Collection checks
// current membership before reading a unit, once per snapshot.
struct CeCmdUnitNativeRecord {
    CUnit* unit;
    CeCmdUnitAuthority authority;
    int squadNumber;
    unsigned squadKind;
    int members;
    float position[3];
    char name[32];
    float life;
    float maxLife;
};

// Outbound UI facts contain no native addresses. Both the unit and its squad
// use destruction-aware lifetime keys, independent of list ordinals.
struct CeCmdUnitSnapshot {
    CeCommandLifetimeKey key;
    CeCommandLifetimeKey squadKey;
    int ordinal;
    int members;
    int why;
    float position[3];
    char name[32];
    bool friendly;
    bool scripted;
    bool commandable;
    bool groundPoint;
    bool orderOwned;
    float life;
    float maxLife;
    bool airUnit;
    bool navalUnit;
    bool turretUnit;
    bool deploys;
};

enum CeCmdUnitOrderKind {
    CE_UNIT_ORDER_NONE,
    CE_UNIT_ORDER_MOVE,
    CE_UNIT_ORDER_HOLD,
    CE_UNIT_ORDER_ADVANCE,
    CE_UNIT_ORDER_ATTACK,
    CE_UNIT_ORDER_FALLBACK,
    CE_UNIT_ORDER_PATROL
};

struct CeCmdUnitOrderView {
    CeCommandLifetimeKey key;
    CeCmdUnitOrderKind order;
    float destination[3];
    bool owned;
    unsigned targetHandle;
    float patrolOrigin[3];
    bool followBe;
    int waypointCount;
};

bool CeCmdUnitWatch(CUnit*, CeCommandLifetimeKey*, CeCmdUnitAuthority*);
// The world renderer supplies a live unit from its current registry traversal.
// This records identity only; it grants no command or selection authority.
bool CeCmdUnitVisibleKey(CUnit*, CeCommandLifetimeKey*);
uint64_t CeCmdUnitWorld();
int CeCmdUnitCollect(CeCmdUnitSnapshot*, int capacity, bool* complete);
bool CeCmdUnitInspect(const CeCommandLifetimeKey&, CeCmdUnitSnapshot*);
// A synchronous native bridge only. The visitor must not retain the pointer.
bool CeCmdUnitVisit(const CeCommandLifetimeKey&,
    bool (*visitor)(CUnit*, int number, void*), void* user);
bool CeCmdUnitOrderRead(const CeCommandLifetimeKey&, CeCmdUnitOrderView*);
// Re-read after any refusal: pre-dispatch refusals preserve an old order,
// while a superseding callback may retire or replace it during dispatch.
bool CeCmdUnitMove(const CeCommandLifetimeKey&, float x, float y);
bool CeCmdUnitHold(const CeCommandLifetimeKey&);
bool CeCmdUnitReturnAI(const CeCommandLifetimeKey&);
void CeCmdUnitOrderRelease(CUnit*);
void CeCmdUnitOrdersWorldEnd();

// Extended per-unit / squadless RTS orders (weak so host camera drivers that stub only Move/Hold link cleanly).
bool CeCmdUnitAdvance(const CeCommandLifetimeKey&, float x, float y) __attribute__((weak));
bool CeCmdUnitAttackTarget(const CeCommandLifetimeKey&, unsigned targetHandle) __attribute__((weak));
bool CeCmdUnitFallback(const CeCommandLifetimeKey&) __attribute__((weak));
bool CeCmdUnitPatrol(const CeCommandLifetimeKey&, float x, float y) __attribute__((weak));
bool CeCmdUnitPackMove(const CeCommandLifetimeKey&, float x, float y) __attribute__((weak));
bool CeCmdUnitAppendWaypoint(const CeCommandLifetimeKey&, bool advance, float x, float y) __attribute__((weak));
int CeCmdUnitWaypoints(const CeCommandLifetimeKey&, float outXY[][2], int max) __attribute__((weak));
bool CeCmdUnitFollowBe(const CeCommandLifetimeKey&, float rx, float ry) __attribute__((weak));
void CeCmdUnitTickOrders(unsigned tick, bool hasPilot, float pilotX, float pilotY, float pilotHX, float pilotHY) __attribute__((weak));

// The caller supplies the existing ordinary-solo gate, without camera ownership.
bool CeCmdUnitOrdersEligible();

// Native hooks are inert when no CE lifetime or order is being tracked.
extern "C" void PortCeCmdThingGone(const void*);
extern "C" bool PortCeCmdGuidePoint(CGuide*, bool nativeOverride);

#endif
