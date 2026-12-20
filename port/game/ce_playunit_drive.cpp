// SPDX-License-Identifier: GPL-3.0-only
// Play as a unit: CeDriveGuide, all-class locomotion (tank/foot/turret/aircraft/naval/artillery/mech),
// transport cargo unload, key/gamepad bindings, prompt formatting, and Drive(). Split from ce_playunit.cpp.
#ifdef CE_VERSION

#include "ce_playunit_internal.h"

namespace ce_playunit
{

// ---- the soldier's cadence (begin)
// A soldier moves every fourth tick (CInfantryUnit::Init's move multiplier), so a key waited up to two of his moves (eight ticks) before he stepped, and
// as long before he stopped. While he is driven he moves every tick, as a driven tank does (patch 0242); his own cadence comes back at the release.
CInfantryUnit *gFootCadenceUnit = NULL;
float gFootCadence = 0.f;
void FootCadenceTake(CUnit *u)
{
	if (!gOnFoot || !u || !(u->GetThingType() & THING_TYPE_INFANTRY)) return;
	CInfantryUnit *foot = (CInfantryUnit *)u;
	gFootCadenceUnit = foot;
	gFootCadence = foot->mMoveMultiplier;
	foot->mMoveMultiplier = 1.f;
}
void FootCadenceRelease(CUnit *u)
{
	if (gFootCadenceUnit && (CUnit *)gFootCadenceUnit == u && gFootCadence > 0.f) gFootCadenceUnit->mMoveMultiplier = gFootCadence;
	gFootCadenceUnit = NULL;
	gFootCadence = 0.f;
}
// ---- the soldier's cadence (end)

// ---- the direct law's guide (begin) ----------------------------------------------------------------------------------------------------
// While a unit is driven by the direct law its guide is this one; the unit's own guide is kept aside and restored on release. Each update the
// unit's move (CUnit::Move) asks its guide to steer: this one sets the two things the stock guide sets when it follows a path (CGroundVehicleGuide::Unknown3: the
// heading, then a velocity request along its facing), from what the player's keys ask (ce_playunit_rules.h, CePlayUnitTankMotionOf: speed, reverse, steering while
// it moves) eased in and out over a few ticks (CePlayUnitTankEaseLaw). The request is solved from the mover's own rule (CePlayUnitMoverRequest), so the hull moves at
// the eased speed along its facing after its next move; the heading is placed where the hull's own turning (CUnit::Unknown77: a tenth of the gap a move, at most
// its turn rate) gives the eased turn. Like the stock guide
// Player steering sets aside movement orders only while the player still owns the unit.
// weapon's own arming still holds the unit still (CUnit::Unknown76), as the original's units stop to shoot. When the unit is shut down with this guide in it (destroyed,
// the level cleared), the unit deletes it, and it deletes the kept guide with it.

class CeDriveGuide;
CeDriveGuide *gDriveGuide;				// the guide in the driven unit, NULL when there is none (cleared by its destructor)
void (*gClassDriveFn)(CUnit *) = NULL;	// optional class-specific motion handler (turret, aircraft, naval, artillery)
unsigned gOrdersSetAside;
CePlayUnitTankMotion gMotion;			// what the guide last applied (the probe prints it)
float gFootWalkX = 0.f, gFootWalkY = 0.f;	// the soldier's last walk direction: a glide to a stop keeps it

// Whether the grid lets a unit stand at p: a place off the grid's map is closed.
bool GridOpen(COccupancyGrid *grid, const FVector &p)
{
	if (!grid || !(p.X >= 0.f && p.X < 512.f && p.Y >= 0.f && p.Y < 512.f)) return false;
	return grid->UnknownCell(p) != FALSE;
}

// Walk with the view. The native infantry mover owns terrain and animation. The speed eases toward the soldier's own cruise, the speed the game's own
// infantry guide gives him (CInfantryGuide asks a fifth of his top speed a move, which the mover settles at), with the tank's ease law (CePlayUnitTankEaseLaw):
// most of it in two ticks, the walker's glide when the keys are let go. On the ground the eased speed is this tick's velocity along the walk, and the request
// is the one that holds it through his next move (CePlayUnitMoverRequest).
void WalkFoot(CUnit *unit)
{
	float x, y;
	const bool moving = CePlayUnitFootDirection(gLookYaw, gApplied.forward, gApplied.back, gApplied.turn, x, y);
	unit->mUnknown120.mYaw = gLookYaw;
	const FVector pos = unit->GetPos(), v = unit->GetVelocity();
	COccupancyGrid *grid = unit->GetOccupancyGrid();
	const bool blocked = moving && grid && GridOpen(grid, pos) && !GridOpen(grid, pos + FVector(x, y, 0.f));
	const float now = sqrtf(v.X * v.X + v.Y * v.Y);
	if (moving && !blocked) { gFootWalkX = x; gFootWalkY = y; }
	if (!moving && now < 1e-5f) return;
	const float top = unit->Unknown111() / 20.f, friction = unit->Unknown72();
	const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	const float speed = blocked ? 0.f : CePlayUnitEaseToward(now, moving ? cruise : 0.f, ease.speedRise, ease.speedFall, ease.settle * top);
	const FVector want(gFootWalkX * speed, gFootWalkY * speed, 0.f);
	FVector from = v;
	if ((unit->IsOnGround() || unit->IsInWater()) && unit->Unknown76())
	{
		from.X = want.X;
		from.Y = want.Y;
		unit->SetVelocity(from);
	}
	float rx, ry;
	if (CePlayUnitMoverRequest(from.X, want.X, friction, 1, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, 1, ry))
		unit->SetUnknown14C(FVector(rx, ry, 0.f));
	else if (moving && !blocked)
		unit->SetUnknown14C(FVector(x * top * 4.f, y * top * 4.f, 0.f));
}

// A new AI state, allegiance, or squad can reclaim the unit before the next input tick.
bool AnotherUnitOwner(CUnit *unit)
{
	return unit->GetAllegiance() != gPossessedAllegiance || unit->GetAIState() != AI_OFF ||
		(((gOnFoot && !gFootNormalSquad) || gDeliveryAssigned || gRelaxedAssigned) ? !FootKeepsAssignment(unit) : unit->GetSquad() != NULL);
}

class CeDriveGuide : public CGuide
{
public:
	CGuide *mStock;
	bool mSuccessorOrder = false;
	float mTurn;	// the eased turn, radians a tick, left positive
	CeDriveGuide(CUnit *unit, CGuide *stock) : CGuide(unit), mStock(stock), mTurn(0.f) {}
	virtual ~CeDriveGuide()
	{
		if (gDriveGuide == this) gDriveGuide = NULL;
		if (gFootCadenceUnit && (CUnit *)gFootCadenceUnit == mUnit) { gFootCadenceUnit = NULL; gFootCadence = 0.f; }
		CGuide *stock = mStock;
		mStock = NULL;
		if (stock) delete stock;
	}
	virtual void Unknown3()
	{
		CUnit *u = GetUnit();
		if (u->IsDying()) { u->Stop(); return; }
		u->SetUnknown14C(FVector(0, 0, 0));
		if (gOnFoot) { WalkFoot(u); return; }
		if (gClassDriveFn) { gClassDriveFn(u); return; }
		const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_TANK].law;
		CePlayUnitTankMotion m = CePlayUnitTankMotionOf(u->GetCurrentOrientation().mYaw, gApplied.forward, gApplied.back, gApplied.turn, law.steerLead, law.reverseShare, law.turnSlow);
		const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
		const float yaw = u->GetCurrentOrientation().mYaw;
		const float mult = u->GetMoveMultiplier() > 1.f ? u->GetMoveMultiplier() : 1.f;
		const float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.f;
		const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
		mTurn = CePlayUnitEaseToward(mTurn, -steer * rate, ease.turnRise, ease.turnFall, ease.settle * rate);
		m.yaw = CePlayUnitWrap(yaw + mTurn / (0.1f * mult));
		u->mUnknown120.mYaw = m.yaw;
		const FVector ahead(-sinf(yaw), cosf(yaw), 0.f);
		bool blocked = false;
		if (m.share != 0.f)
		{
			const FVector pos = u->GetPos();
			COccupancyGrid *grid = u->GetOccupancyGrid();
			if (grid)
			{
				const float guarded = CePlayUnitTankGuard(m.share, GridOpen(grid, pos), GridOpen(grid, pos + ahead), GridOpen(grid, pos - ahead));
				blocked = guarded != m.share;
				m.share = guarded;
			}
		}
		gMotion = m;
		const float top = u->Unknown111() / 20.f;
		const float friction = u->Unknown72();
		const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);	// the class's own speed under the stock guide's request
		const FVector v = u->GetVelocity();
		const float along = v.X * ahead.X + v.Y * ahead.Y;
		// a closed cell stops the tank at once, as the stock guide does; otherwise the speed eases from what the hull is doing now toward the share of its cruise
		const float speed = blocked ? 0.f : CePlayUnitEaseToward(along, cruise * m.share, ease.speedRise, ease.speedFall, ease.settle * top);
		const FVector want = u->GetOrientation() * FVector(0.f, speed, 0.f);
		const int steps = (int)mult;
		// The mover has already used last tick's request this tick (CGroundUnit::Move runs before CUnit::Move asks the guide), so on the ground, where that
		// request is all that drives the hull, the eased speed is this tick's velocity, and the request is the one that holds it through the next move. In the
		// air (a bump, a fall) the mover's own physics stand and only the request is set.
		const bool grounded = (u->IsOnGround() || u->IsInWater() || !u->ObeyGravity()) && u->Unknown76();
		FVector from = v;
		if (grounded)
		{
			from.X = want.X;
			from.Y = want.Y;
			u->SetVelocity(from);
		}
		float rx, ry;
		if (CePlayUnitMoverRequest(from.X, want.X, friction, steps, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, steps, ry))
			u->SetUnknown14C(FVector(rx, ry, 0.f));
		else if (m.share != 0.f)
			u->SetUnknown14C(u->GetOrientation() * FVector(0.f, top * 4.f * m.share, 0.f));
	}
	virtual void GoToPoint(FVector destination, BOOL how)
	{
		if (mStock && AnotherUnitOwner(mUnit))
		{
			mStock->GoToPoint(destination, how);
			mSuccessorOrder = true;
		}
		else ++gOrdersSetAside;
	}
	virtual void Unknown5(FVector) { ++gOrdersSetAside; }
	virtual void Unknown6(FVector) { ++gOrdersSetAside; }
	virtual void Unknown7(FVector) { ++gOrdersSetAside; }
	virtual void Stop()
	{
		if (mStock && AnotherUnitOwner(mUnit))
		{
			mStock->Stop();
			mSuccessorOrder = true;
		}
		mMode = 0; mDestination = mUnit->GetPos(); mUnit->mUnknown14C = FVector(0, 0, 0);
	}
	virtual CNormalSquadUnknownD4 *GetPath() { return mStock ? mStock->GetPath() : NULL; }
};

// The direct law's guide goes into the unit (it keeps the unit's own); false when the unit has no guide of its own, which leaves the first experiment's law.
bool InstallDriveGuide(CUnit *u)
{
	if (gPathDrive || gDriveGuide || !u->mGuide) return false;
	CeDriveGuide *g = new (MEMTYPE_GUIDE) CeDriveGuide(u, u->mGuide);
	u->mGuide = g;
	gDriveGuide = g;
	FootCadenceTake(u);
	gOrdersSetAside = 0;
	memset(&gMotion, 0, sizeof(gMotion));
	return true;
}

// Restore the stock guide. Stop player motion unless a new AI owner already gave it an order.
void RemoveDriveGuide()
{
	gClassDriveFn = NULL;
	CeDriveGuide *g = gDriveGuide;
	if (!g) return;
	gDriveGuide = NULL;
	CUnit *u = g->GetUnit();
	FootCadenceRelease(u);
	if (u && u->mGuide == g)
	{
		u->mGuide = g->mStock;
		g->mStock = NULL;
		if (u->mGuide && !gOnFoot && !g->mSuccessorOrder) u->mGuide->Stop();
	}
	delete g;
}
// ---- the direct law's guide (end) ------------------------------------------------------------------------------------------------------

// ---- all-class locomotion, transport unload, ballistic arc & spotter helpers -----------------------------------------------------------

CePlayUnitFlightParams FlightParamsFor(CUnit *u)
{
	if (!u) return CePlayUnitFighterParams();
	const char *cls = u->_GetClassName();
	if (!strcmp(cls, "CCarrier") || !strcmp(cls, "CFenrir"))
		return CePlayUnitCarrierParams();
	if (!strcmp(cls, "CDropship"))
		return CePlayUnitDropshipParams();
	if (!strcmp(cls, "CBomber") || !strcmp(cls, "CDiveBomber") || !strcmp(cls, "CGroundAttackAircraft"))
		return CePlayUnitBomberParams();
	return CePlayUnitFighterParams();
}

void DriveTurret(CUnit *u)
{
	// Stationary gun turret / emplacement: zero linear motion, native turret slew tracks player aim point.
	u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
	u->SetVelocity(FVector(0.f, 0.f, 0.f));
}

void DriveAircraft(CUnit *u)
{
	const CePlayUnitFlightParams params = FlightParamsFor(u);
	const FVector pos = u->GetPos();
	const float groundZ = MAP.Collide(pos);
	const float waterZ = MAP.GetWaterLevel();
	const float surfaceZ = groundZ < waterZ ? groundZ : waterZ;
	float velTick[3] = {0.f, 0.f, 0.f};
	CePlayUnitFlightStep(&gFlightState, params, 0.05f, gApplied.forward, gApplied.back, gApplied.turn,
	                     gLookYaw, gLookPitch, gBoostHeld, pos.Z, surfaceZ, velTick);
	// Keep aircraft safely inside the playable 512x512 sector.
	if (pos.X < 14.f && velTick[0] < 0.f) velTick[0] = 0.f;
	if (pos.X > 498.f && velTick[0] > 0.f) velTick[0] = 0.f;
	if (pos.Y < 14.f && velTick[1] < 0.f) velTick[1] = 0.f;
	if (pos.Y > 498.f && velTick[1] > 0.f) velTick[1] = 0.f;

	u->mUnknown120 = CEulerAngles(gFlightState.yaw, gFlightState.pitch, gFlightState.roll);
	u->mCurrentOrientation = u->mUnknown120;
	u->GetOrientation() = FMatrix(gFlightState.yaw, gFlightState.pitch, gFlightState.roll);
	u->SetVelocity(FVector(velTick[0], velTick[1], velTick[2]));
	u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
	u->SetUnknown174(fabsf(gFlightState.roll) > 0.12f || gBoostHeld ? 1.f : 0.f);
	if (!strcmp(u->_GetClassName(), "CPlane")) ((CPlane *)u)->OpenWings();
	else if (!strcmp(u->_GetClassName(), "CCarver")) ((CCarver *)u)->OpenWings();
	else if (!strcmp(u->_GetClassName(), "CDiveBomber")) ((CDiveBomber *)u)->OpenBay();
	else if (!strcmp(u->_GetClassName(), "CGroundAttackAircraft")) ((CGroundAttackAircraft *)u)->OpenBay();
	else if (!strcmp(u->_GetClassName(), "CDropship"))
	{
		CDropship *ship = (CDropship *)u;
		if (ship->mDoorState == 5 && ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh() &&
		    ship->GetRenderAnimation() == ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("wingflat"))
			ship->mDoorState = 0;
	}
}

void DriveNaval(CUnit *u)
{
	const bool isBoat = !strcmp(u->_GetClassName(), "CBoat");
	const bool isSub = !strcmp(u->_GetClassName(), "CSubmarine");
	CBoat *boat = isBoat ? (CBoat *)u : NULL;
	const float yaw = u->GetCurrentOrientation().mYaw;
	const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_NAVAL].law;
	const CePlayUnitTankMotion m = CePlayUnitTankMotionOf(yaw, gApplied.forward, gApplied.back, gApplied.turn,
	                                                      law.steerLead, law.reverseShare, law.turnSlow);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.03f;
	const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
	// If already beached/landed, clear stale open-water event 8000 landings immediately and allow reverse off beaches once ramp is closed or cargo is empty.
	if (boat && boat->mLanded)
	{
		const FVector bowDir = u->GetOrientation().GetColumnY();
		const FVector bowPos = u->GetPos() + bowDir * (u->GetRadius() > 3.f ? u->GetRadius() : 6.f);
		const bool bowInOpenWater = MAP.Collide(bowPos) >= MAP.GetWaterLevel() + 1.2f &&
		                            MAP.Collide(u->GetPos()) >= MAP.GetWaterLevel() + 1.2f;
		if ((!gUnloadPending && bowInOpenWater) ||
		    (gApplied.back > 0.1f && (!boat->mDeploying || TransportCargoCount(u) <= 0)))
		{
			if (boat->mDeploying)
			{
				if (boat->mUnknown1F0 != 0) boat->Unknown83();
				boat->mDeploying = FALSE;
			}
			boat->mLanded = FALSE;
			boat->mBeachCount = 0;
			if (u->mUnitData) u->mUnknown12C.mYaw = u->mUnitData->mTurnRate;
			rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.03f;
		}
		else
		{
			u->SetVelocity(FVector(0.f, 0.f, 0.f));
			u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
			return;
		}
	}
	const float nextYaw = CePlayUnitWrap(yaw - steer * rate);
	u->mUnknown120.mYaw = nextYaw;
	u->mCurrentOrientation.mYaw = nextYaw;
	u->GetOrientation() = FMatrix(nextYaw, u->mCurrentOrientation.mPitch, u->mCurrentOrientation.mRoll);

	const FVector ahead(-sinf(nextYaw), cosf(nextYaw), 0.f);
	const FVector pos = u->GetPos();
	float share = m.share;
	// Prevent driving deep inland over hills while still letting the bow nose right up onto beaches.
	const float waterZ = MAP.GetWaterLevel();
	const float shoreGuard = isSub ? (waterZ + 1.5f) : (waterZ - 1.4f);
	if (share > 0.f)
	{
		FVector probe = pos + ahead * 6.f;
		const float aheadGround = MAP.Collide(probe);
		if (aheadGround < shoreGuard) share = 0.f;
	}
	else if (share < 0.f)
	{
		FVector probe = pos - ahead * 6.f;
		const float backGround = MAP.Collide(probe);
		if (backGround < shoreGuard) share = 0.f;
	}
	if (pos.X + ahead.X * share * 6.f < 10.f || pos.X + ahead.X * share * 6.f > 502.f
		|| pos.Y + ahead.Y * share * 6.f < 10.f || pos.Y + ahead.Y * share * 6.f > 502.f)
		share = 0.f;

	const float top = u->Unknown111() / 20.f;
	const FVector v = u->GetVelocity();
	const float along = v.X * ahead.X + v.Y * ahead.Y;
	const float speed = CePlayUnitEaseToward(along, top * share, ease.speedRise, ease.speedFall, ease.settle * top);
	float vz = isBoat ? 0.f : (isfinite(v.Z) ? v.Z : 0.f);
	if (isSub)
	{
		CSubmarine *sub = (CSubmarine *)u;
		const int prevState = sub->mDiveState;
		int wantState = prevState;
		CePlayUnitSubmarineDepthStep(pos.Z, waterZ, MAP.Collide(pos), gSubAscendHeld, gSubDescendHeld, 0.05f, &vz, &wantState);
		if (wantState == 1 && prevState != 1 && prevState != 0)
			sub->Dive();
		else if (wantState == 3 && prevState != 3 && prevState != 2)
			sub->Surface();
		sub->mDiveState = wantState;
		// CSubmarine::Dive() deactivates attached deck guns while CSubmarine::Surface() does not reactivate them.
		// Reactivate only on the surfacing edge (prevState != 2) so CComponent::Activate() is never restarted
		// mid-animation every tick while free fire is off, and keep children under AI_OFF while piloted.
		if (wantState == 2 && prevState != 2)
		{
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (child && !child->IsDying())
				{
					if (!child->Active()) child->Activate();
					child->SetAIState(AI_OFF);
					if (child->mUnknown168 == 1)
					{
						child->mUnknown168 = 0;
						child->mUnknown1E8 = 0;
						child->mUnknown1EC = 0;
					}
				}
			}
		}
	}
	u->SetVelocity(FVector(ahead.X * speed, ahead.Y * speed, vz));
	u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
}

void DriveArtillery(CUnit *u)
{
	// Deployed artillery holds firm while firing; W/S automatically packs up so the player can relocate.
	if (u->mUnitData && u->mUnitData->mUnknown108 && u->mDeployState != 0)
	{
		if (u->mDeployState == 4 && (gApplied.forward > 0.25f || gApplied.back > 0.25f))
			u->StartUndeploying();
		u->SetVelocity(FVector(0.f, 0.f, 0.f));
		u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
		return;
	}
	// Mobile artillery uses the standard tracked vehicle direct law.
	const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_ARTILLERY].law;
	CePlayUnitTankMotion m = CePlayUnitTankMotionOf(u->GetCurrentOrientation().mYaw, gApplied.forward, gApplied.back, gApplied.turn, law.steerLead, law.reverseShare, law.turnSlow);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	const float yaw = u->GetCurrentOrientation().mYaw;
	const float mult = u->GetMoveMultiplier() > 1.f ? u->GetMoveMultiplier() : 1.f;
	const float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.f;
	const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
	const float turnStep = -steer * rate;
	m.yaw = CePlayUnitWrap(yaw + turnStep / (0.1f * mult));
	u->mUnknown120.mYaw = m.yaw;
	const FVector ahead(-sinf(yaw), cosf(yaw), 0.f);
	bool blocked = false;
	if (m.share != 0.f)
	{
		const FVector pos = u->GetPos();
		COccupancyGrid *grid = u->GetOccupancyGrid();
		if (grid)
		{
			const float guarded = CePlayUnitTankGuard(m.share, GridOpen(grid, pos), GridOpen(grid, pos + ahead), GridOpen(grid, pos - ahead));
			blocked = guarded != m.share;
			m.share = guarded;
		}
	}
	gMotion = m;
	const float top = u->Unknown111() / 20.f;
	const float friction = u->Unknown72();
	const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);
	const FVector v = u->GetVelocity();
	const float along = v.X * ahead.X + v.Y * ahead.Y;
	const float speed = blocked ? 0.f : CePlayUnitEaseToward(along, cruise * m.share, ease.speedRise, ease.speedFall, ease.settle * top);
	const FVector want = u->GetOrientation() * FVector(0.f, speed, 0.f);
	const int steps = (int)mult;
	const bool grounded = (u->IsOnGround() || u->IsInWater() || !u->ObeyGravity()) && u->Unknown76();
	FVector from = v;
	if (grounded) { from.X = want.X; from.Y = want.Y; u->SetVelocity(from); }
	float rx, ry;
	if (CePlayUnitMoverRequest(from.X, want.X, friction, steps, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, steps, ry))
		u->SetUnknown14C(FVector(rx, ry, 0.f));
	else if (m.share != 0.f)
		u->SetUnknown14C(u->GetOrientation() * FVector(0.f, top * 4.f * m.share, 0.f));
}

void DriveMech(CUnit *u)
{
	// Walkers & mechs (CMech, CWarspite, CThunderHead, CGillM): direct leg-driven locomotion plus torso/pitch aim tracking.
	const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_MECH].law;
	const float yaw = u->GetCurrentOrientation().mYaw;
	CePlayUnitTankMotion m = CePlayUnitTankMotionOf(yaw, gApplied.forward, gApplied.back, gApplied.turn, law.steerLead, law.reverseShare, law.turnSlow);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	const float mult = u->GetMoveMultiplier() > 1.f ? u->GetMoveMultiplier() : 1.f;
	const float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.04f;
	const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
	const float turnStep = -steer * rate;
	m.yaw = CePlayUnitWrap(yaw + turnStep / (0.1f * mult));
	u->mUnknown120.mYaw = m.yaw;

	const FVector ahead(-sinf(yaw), cosf(yaw), 0.f);
	bool blocked = false;
	if (m.share != 0.f)
	{
		const FVector pos = u->GetPos();
		COccupancyGrid *grid = u->GetOccupancyGrid();
		if (grid)
		{
			const float guarded = CePlayUnitTankGuard(m.share, GridOpen(grid, pos), GridOpen(grid, pos + ahead), GridOpen(grid, pos - ahead));
			blocked = guarded != m.share;
			m.share = guarded;
		}
	}
	gMotion = m;
	const float top = u->Unknown111() / 20.f;
	const float friction = u->Unknown72();
	const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);
	const FVector v = u->GetVelocity();
	const float along = v.X * ahead.X + v.Y * ahead.Y;
	const float speed = blocked ? 0.f : CePlayUnitEaseToward(along, cruise * m.share, ease.speedRise, ease.speedFall, ease.settle * top);
	const FVector want = u->GetOrientation() * FVector(0.f, speed, 0.f);
	const int steps = (int)mult;
	const bool grounded = (u->IsOnGround() || u->IsInWater() || !u->ObeyGravity()) && u->Unknown76();
	FVector from = v;
	if (grounded) { from.X = want.X; from.Y = want.Y; u->SetVelocity(from); }
	float rx, ry;
	if (CePlayUnitMoverRequest(from.X, want.X, friction, steps, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, steps, ry))
		u->SetUnknown14C(FVector(rx, ry, 0.f));
	else if (m.share != 0.f)
		u->SetUnknown14C(u->GetOrientation() * FVector(0.f, top * 4.f * m.share, 0.f));

	// CThunderHead tracks torso elevation toward player aim point so its child weapon mounts align cleanly.
	if (!strcmp(u->_GetClassName(), "CThunderHead") && gAimValid)
	{
		CThunderHead *th = (CThunderHead *)u;
		const FVector d = gAimPoint - u->GetPos();
		const float horiz = sqrtf(d.X * d.X + d.Y * d.Y);
		if (horiz > 1.f)
			th->mTargetPitch = CePlayUnitClamp(atan2f(d.Z, horiz), -0.75f, 0.55f);
	}
}

int EvaluateUnloadFor(CUnit *u)
{
	if (!u) return CE_NAVAL_NO_CARGO;
	const int cargo = TransportCargoCount(u);
	if (!strcmp(u->_GetClassName(), "CBoat"))
	{
		CBoat *boat = (CBoat *)u;
		const FVector ahead = u->GetOrientation().GetColumnY();
		const FVector bowProbe = u->GetPos() + ahead * (u->GetRadius() > 3.f ? u->GetRadius() : 6.f);
		const float bowGround = MAP.Collide(bowProbe);
		return CePlayUnitNavalEvaluateUnload(cargo, boat->mDeploying != FALSE, boat->mLanded != FALSE,
		                                     boat->mUnknown1F0 != 0, bowGround, MAP.GetWaterLevel());
	}
	if (!strcmp(u->_GetClassName(), "CDropship"))
	{
		CDropship *ship = (CDropship *)u;
		const FVector pos = u->GetPos();
		const float groundZ = MAP.Collide(pos);
		const float alt = groundZ - pos.Z;
		return CePlayUnitDropshipEvaluateUnload(cargo, ship->mDoorState == 4, alt, groundZ, MAP.GetWaterLevel());
	}
	return CE_NAVAL_NO_CARGO;
}

bool SpawnEmbarkedCargo(CUnit *u)
{
	if (!u) return false;
	bool spawnedAny = false;
	const float now = EVENT_MANAGER.GetTime();
	ListIterator<CSpawner> spawners(&u->mSpawners);
	for (CSpawner *s = spawners.First(); s; s = spawners.Next())
	{
		if (!s->mData) continue;
		if (s->mUnknown3D8 >= s->mData->mAmount) continue;
		if (s->Unknown4e4420()) continue;
		s->mEnabled = TRUE;
		if (s->mUnknown3E0 >= now) s->mUnknown3E0 = now - 0.05f;
		if (s->DoSpawn()) spawnedAny = true;
	}
	return spawnedAny;
}

bool HandleManualUnload(CUnit *u, bool pressed)
{
	if (!u) return false;
	const int status = EvaluateUnloadFor(u);
	if (pressed)
	{
		if (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY && u->mUnitData && u->mUnitData->mUnknown108)
		{
			if (u->mDeployState == 4) { u->StartUndeploying(); CePlayUnitNotice("Packing artillery.", NULL); }
			else if (u->mDeployState == 0) { u->StartDeploying(); CePlayUnitNotice("Deploying artillery.", NULL); }
			CFrontEnd::PlaySound(FES_SELECT);
			return true;
		}
		if (!strcmp(u->_GetClassName(), "CBoat"))
		{
			if (TransportCargoCount(u) <= 0) { CePlayUnitNotice("No embarked troops left.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			if (status == CE_NAVAL_AT_SEA) { CePlayUnitNotice("Move closer to shore to unload.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			CBoat *boat = (CBoat *)u;
			if (!boat->mLanded) boat->Unknown93();
			if (!boat->mDeploying) boat->Unknown82();
			gUnloadPending = true;
			gUnloadWaitTicks = 0;
			CePlayUnitNotice("Lowering landing ramp.", "Deploying embarked troops.");
			CFrontEnd::PlaySound(FES_SELECT);
			return true;
		}
		if (!strcmp(u->_GetClassName(), "CDropship"))
		{
			if (TransportCargoCount(u) <= 0) { CePlayUnitNotice("No embarked troops left.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			if (status == CE_NAVAL_AT_SEA) { CePlayUnitNotice("Descend over land to drop cargo.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			CDropship *ship = (CDropship *)u;
			ship->mDoorState = 4;
			ship->mUnknown2A4 = 1.0f;
			if (ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh())
			{
				EAnimMode anim = ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("dooropen");
				if (anim != AM_INVALID) ship->SetAnimMode(anim, TRUE, TRUE);
			}
			gUnloadPending = true;
			gUnloadWaitTicks = 0;
			CePlayUnitNotice("Opening bay doors.", "Deploying embarked troops.");
			CFrontEnd::PlaySound(FES_SELECT);
			return true;
		}
	}
	if (gUnloadPending)
	{
		++gUnloadWaitTicks;
		const bool isDropship = !strcmp(u->_GetClassName(), "CDropship");
		const bool readyNow = (isDropship ? (((CDropship *)u)->mDoorState == 4) : (u->mUnknown1F0 != 0)) || gUnloadWaitTicks >= 24;
		if (readyNow)
		{
			if (TransportCargoCount(u) <= 0)
			{
				if (isDropship && ((CDropship *)u)->AnySpawnerUnknown4e4420())
					return false;
				gUnloadPending = false;
				if (!strcmp(u->_GetClassName(), "CBoat"))
				{
					CBoat *boat = (CBoat *)u;
					if (boat->mDeploying) boat->Unknown83();
				}
				else if (isDropship)
				{
					CDropship *ship = (CDropship *)u;
					ship->mUnknown1F0 = 0;
					if (ship->mDoorState == 4)
					{
						if (ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh() &&
						    ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("doorclosing") != AM_INVALID)
						{
							ship->Unknown448120();
						}
						else
						{
							ship->mDoorState = 0;
							if (ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh())
							{
								EAnimMode anim = ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("wingflat");
								if (anim != AM_INVALID) ship->SetAnimMode(anim, TRUE, TRUE);
							}
						}
					}
				}
			}
			else if (gUnloadWaitTicks % 10 == 0 || gUnloadWaitTicks == 1)
			{
				SpawnEmbarkedCargo(u);
			}
		}
	}
	return false;
}

// Resolves a weapon's real launch emitter position and orientation (zero-seeded so CUnit::GetLaunchPosition's
// own fallback runs cleanly; falls back to w->GetPrimaryPosition()/Orientation() and finally root + lift).

void UnitKeyName(char *out, int n, int action, const char *fallback)
{
	snprintf(out, n, "%s", fallback);
	for (SControlBinding *b = CONTROL_BINDINGS; b->mId != -1; b++)
	{
		if (b->mId != action) continue;
		for (int i = 0; i < 2; i++)
		{
			const SControlInput &in = b->mInput[i];
			if (in.mPad == -1) continue;
			if (in.mType == MOUSE_BUTTON_ON || in.mType == MOUSE_BUTTON_ONCE ||
            in.mType == MOUSE_BUTTON_RELEASE) {
            const char *mouse[] = {"Left mouse", "Middle mouse", "Right mouse",
                                   "Wheel up", "Wheel down"};
            if (in.mKey >= 0 && in.mKey < (int)(sizeof(mouse) / sizeof(mouse[0]))) {
                snprintf(out, n, "%s", mouse[in.mKey]);
                return;
            }
        }
        if (in.mType != KEY_ON && in.mType != KEY_ONCE && in.mType != KEY_RELEASE) continue;
			const char *name = NULL;
			switch (in.mKey)
			{
			case DIK_SPACE: name = "Space"; break;
        case DIK_UP: name = "Up arrow"; break;
        case DIK_DOWN: name = "Down arrow"; break;
        case DIK_LEFT: name = "Left arrow"; break;
        case DIK_RIGHT: name = "Right arrow"; break;
        case DIK_ESCAPE: name = "Escape"; break;
        case DIK_MINUS: name = "-"; break;
        case DIK_EQUALS: name = "="; break;
        case DIK_COMMA: name = ","; break;
        case DIK_PERIOD: name = "."; break;
        case DIK_SLASH: name = "/"; break;
        case DIK_SEMICOLON: name = ";"; break;
        case DIK_APOSTROPHE: name = "'"; break;
        case DIK_LBRACKET: name = "Left Bracket"; break;
        case DIK_RBRACKET: name = "Right Bracket"; break;
        case DIK_BACKSLASH: name = "Backslash"; break;
        case DIK_GRAVE: name = "Backtick"; break;
        case DIK_HOME: name = "Home"; break;
        case DIK_END: name = "End"; break;
        case DIK_INSERT: name = "Insert"; break;
        case DIK_DELETE: name = "Delete"; break;
        case DIK_PRIOR: name = "Page Up"; break;
        case DIK_NEXT: name = "Page Down"; break;
			case DIK_TAB: name = "Tab"; break;
			case DIK_RETURN: name = "Enter"; break;
			case DIK_BACK: name = "Backspace"; break;
			case DIK_LSHIFT: name = "Left Shift"; break;
			case DIK_RSHIFT: name = "Right Shift"; break;
			case DIK_LCONTROL: name = "Left Ctrl"; break;
			case DIK_RCONTROL: name = "Right Ctrl"; break;
			case DIK_LMENU: name = "Left Alt"; break;
			case DIK_RMENU: name = "Right Alt"; break;
			default: break;
			}
			if (name) { snprintf(out, n, "%s", name); return; }
			if (in.mVKey >= VK_F1 && in.mVKey <= VK_F12) {
            snprintf(out, n, "F%d", in.mVKey - VK_F1 + 1);
            return;
        }
        if (in.mVKey >= '0' && in.mVKey <= '9') {
            snprintf(out, n, "%c", (char)in.mVKey);
            return;
        }
        if ((in.mVKey >= 'A' && in.mVKey <= 'Z') || (in.mVKey >= '0' && in.mVKey <= '9')) { snprintf(out, n, "%c", (char)in.mVKey); return; }
		}
	}
}
void MorphKeyName(char *out, int n)
{
    UnitKeyName(out, n, BUTTON_MECH_MORPH, "Morph");
}

// Whether the take key is the module's: the player has not bound it to one of the game's own controls.
bool TakeKeyFree()
{
	return !PortCeActionConflict(CeControlAction::TakeUnit, (int)TakeKey());
}
void UnitViewHelp(char *out, int n)
{
    char closer[24], wider[24], back[24], zoom[52];
    UnitKeyName(closer, sizeof(closer), BUTTON_MECH_CHANGE_ZOOM_IN, "Zoom In");
    UnitKeyName(wider, sizeof(wider), BUTTON_MECH_CHANGE_ZOOM_OUT, "Zoom Out");
    MorphKeyName(back, sizeof(back));
    const char *gap = strchr(closer, ' ');
    const size_t word = gap ? (size_t)(gap - closer) : 0;
    if (word && !strncmp(closer, wider, word) && wider[word] == ' ' && !strncmp(closer, "Wheel ", 6))
        snprintf(zoom, sizeof(zoom), "%.*s", (int)word, closer);
    else
        snprintf(zoom, sizeof(zoom), "%s/%s", closer, wider);
    const bool first = (gUnitViewMade && gUnitViewRig.valid) ? gUnitViewRig.firstPerson : true;
    const char *views = first ? "Wide/Close/First" : "Wide/Close";
    if (TakeKeyFree())
        snprintf(out, n, "%s: %s  %s: Return  %s: Take", zoom,
                 views, back, PortCeActionName(CeControlAction::TakeUnit));
    else
        snprintf(out, n, "%s: %s  %s: Return", zoom, views, back);
}

// Whether a class-specific shortcut key (V view, U unload, C spotter) is unbound by the player's own controls and CE action bindings.
bool ClassKeyFree(int dik)
{
    for (SControlBinding *b = CONTROL_BINDINGS; b->mId != -1; b++)
        if (b->mConfigurable)
            for (int i = 0; i < 2; ++i)
            {
                const SControlInput &in = b->mInput[i];
                if (in.mPad != -1 && (in.mType == KEY_ON || in.mType == KEY_ONCE || in.mType == KEY_RELEASE) && in.mKey == dik)
                    return false;
            }
    return !(PortCeActionEnabled(CeControlAction::TakeUnit) && PortCeActionKey(CeControlAction::TakeUnit) == dik)
        && !(PortCeActionEnabled(CeControlAction::Dodge) && PortCeActionKey(CeControlAction::Dodge) == dik)
        && !(PortCeActionEnabled(CeControlAction::Commander) && PortCeActionKey(CeControlAction::Commander) == dik);
}

// Whether V is free to toggle between third-person and first-person while driving a unit.
bool ViewToggleKeyFree()
{
    return ClassKeyFree(DIK_V);
}

bool GamepadDefaultActive()
{
    if (PortCeGamepadIsStick(0)) return false;
    SControlInput extra[2];
    return PortCeGamepadInputs(BUTTON_MECH_CHANGE_ZOOM_IN, 0, extra) > 0;
}

// Gamepad Y (bound to cloak under default gamepad layout, unused by driven units) toggles 3rd-person <-> 1st-person.
bool GamepadViewToggleEdge()
{
    if (LT.GetKeytrap() || PortCeCmdMapOpen() || GAME.IsFreeCameraOn(0) || GAME.IsPaused() || GAME.GetGameState() != GAME_STATE_PLAYING || PortCeGamepadIsStick(0))
        return false;
    SControlInput extra[2];
    const int n = PortCeGamepadInputs(BUTTON_MECH_CLOAK, 0, extra);
    for (int i = 0; i < n; ++i)
        if (extra[i].mType == BUTTON_ONCE && PortCeGamepadEdge(0, extra[i].mKey, false) > 0)
            return true;
    return false;
}

bool GamepadActionActive(int actionId)
{
    SControlInput extra[2];
    const int n = PortCeGamepadInputs(actionId, 0, extra);
    for (int i = 0; i < n; ++i)
        if (PortCeGamepadOn(0, extra[i].mKey) > 0 || PortCeGamepadEdge(0, extra[i].mKey, false) > 0)
            return true;
    return false;
}

bool GamepadDrivingActive()
{
    if (!GamepadDefaultActive()) return false;
    if (LT.mJoypads > 0 && LT.JoyState(0))
    {
        const DIJOYSTATE2 *js = LT.JoyState(0);
        const float lx = float(js->lX) / 1000.f;
        const float ly = float(js->lY) / 1000.f;
        const float rx = float(js->lZ) / 1000.f;
        const float ry = LT.mJoypadHasRz[0] ? float(js->lRz) / 1000.f : 0.f;
        if (fabsf(lx) > 0.25f || fabsf(ly) > 0.25f || fabsf(rx) > 0.25f || fabsf(ry) > 0.25f)
            return true;
    }
    return GamepadActionActive(BUTTON_MECH_CHANGE_ZOOM_IN)
        || GamepadActionActive(BUTTON_MECH_CHANGE_ZOOM_OUT)
        || GamepadActionActive(BUTTON_MECH_CHARGE_GUN_POD);
}

// The standing prompt while a unit is held: "AV-14B Sabre Pulse Tank | Space: Return | Wheel: Zoom | V: View". The two zoom keys are named once when they are one
// control's two ways (a wheel, a pad's shoulder pair: the same first word), else both.
void UnitPromptLine(char *out, int n, const char *name)
{
    char closer[24], wider[24], back[24], zoom[52];
    UnitKeyName(closer, sizeof(closer), BUTTON_MECH_CHANGE_ZOOM_IN, "Zoom In");
    UnitKeyName(wider, sizeof(wider), BUTTON_MECH_CHANGE_ZOOM_OUT, "Zoom Out");
    MorphKeyName(back, sizeof(back));
    const char *gap = strchr(closer, ' ');
    const size_t word = gap ? (size_t)(gap - closer) : 0;
    if (word && !strncmp(closer, wider, word) && wider[word] == ' ') snprintf(zoom, sizeof(zoom), "%.*s", (int)word, closer);
    else snprintf(zoom, sizeof(zoom), "%s/%s", closer, wider);
    const bool first = (gUnitViewMade && gUnitViewRig.valid) ? gUnitViewRig.firstPerson : true;
    const char *views = "Zoom";
    if (gUsedGamepad && GamepadDefaultActive())
    {
        snprintf(out, n, "%s | A: Return | RB/LB: %s", name, views);
        if (first)
        {
            const size_t len = strlen(out);
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | Y: View");
        }
    }
    else
    {
        snprintf(out, n, "%s | %s: Return | %s: %s", name, back, zoom, views);
        if (first && ViewToggleKeyFree())
        {
            const size_t len = strlen(out);
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | V: View");
        }
    }
    if (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY && ClassKeyFree(DIK_C))
    {
        const size_t len = strlen(out);
        snprintf(out + len, n > (int)len ? n - (int)len : 0, " | C: Spot");
    }
    else if (gIsSubmarine && ClassKeyFree(DIK_Q) && ClassKeyFree(DIK_Z))
    {
        const size_t len = strlen(out);
        snprintf(out + len, n > (int)len ? n - (int)len : 0, " | Q/Z: Depth");
    }
    else if ((gDrivenClass == CE_PLAYUNIT_CLASS_NAVAL || gIsDropship) && ClassKeyFree(DIK_U))
    {
        const size_t len = strlen(out);
        snprintf(out + len, n > (int)len ? n - (int)len : 0, " | U: Unload");
    }
    else if (gOnFoot && gInfantryWeaponSlot.usableCount > 1)
    {
        const size_t len = strlen(out);
        if (gUsedGamepad && GamepadDefaultActive())
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | X: Weapon");
        else if (ClassKeyFree(DIK_Q))
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | Q: Weapon");
        else
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | RMB: Weapon");
    }
}

void RefreshUnitPrompt(CUnit *u)
{
    if (!gDriving || !u || !gHintState.visible) return;
    const char *name = u->GetUnitData() && u->GetUnitData()->mName ? u->GetUnitData()->mName : (gOnFoot ? "soldier" : "tank");
    char standing[160];
    UnitPromptLine(standing, sizeof(standing), name);
    CePlayUnitPrompt(standing);
}

// Selects an infantry unit's primary firearm (preferring rifle/gun over thrown plasma grenade or wrist blade)
// so takeover defaults cleanly to the carried firearm.

void Drive(CUnit *u, CPlayer *player, CBattleEngine *engine)
{
	(void)player;
	(void)engine;
	CePlayUnitDrive in = gIn;
	bool zoomIn = gFootZoomIn, zoomOut = gFootZoomOut;
	const bool unloadPressed = gUnloadPressed;
	const bool spotPressed = gSpotPressed;
	const bool weaponSwitchReq = gOnFoot && (gWeaponSwitchPressed || gFootWeaponSwitch);
	gBoostHeld = !LT.GetKeytrap() && !PortCeCmdMapOpen() && !GAME.IsPaused()
		&& (PortKeyHeldNow(DIK_LSHIFT) > 0 || PortKeyHeldNow(DIK_RSHIFT) > 0
		    || GamepadActionActive(BUTTON_MECH_JET_AFTERBURNER)
		    || GamepadActionActive(BUTTON_MECH_LANDING_JETS));
	const bool subKeysOk = !LT.GetKeytrap() && !PortCeCmdMapOpen() && !GAME.IsPaused() && !gOnFoot && gIsSubmarine;
	gSubAscendHeld = subKeysOk && ClassKeyFree(DIK_Q) && PortKeyHeldNow(DIK_Q) > 0;
	gSubDescendHeld = subKeysOk && ClassKeyFree(DIK_Z) && PortKeyHeldNow(DIK_Z) > 0;
	const bool padToggle = gViewMode == kViewLook && GamepadViewToggleEdge();
	const bool keyToggle = gViewTogglePressed;
	const bool toggleView = keyToggle || padToggle;
	const bool padActive = padToggle || GamepadDrivingActive();
	if (padActive && !gUsedGamepad) { gUsedGamepad = true; RefreshUnitPrompt(u); }
	else if ((keyToggle || (!padActive && (in.forward > 0.f || in.back > 0.f || in.turn != 0.f || zoomIn || zoomOut))) && gUsedGamepad) { gUsedGamepad = false; RefreshUnitPrompt(u); }
	TestPollZoomEnv(&zoomIn, &zoomOut);
	ClearInput();
	in.forward = CePlayUnitClamp(in.forward, 0.f, 1.f);
	in.back = CePlayUnitClamp(in.back, 0.f, 1.f);
	in.turn = CePlayUnitClamp(in.turn, -1.f, 1.f);
	in.look = CePlayUnitClamp(in.look, -1.f, 1.f);
	in.pitch = CePlayUnitClamp(in.pitch, -1.f, 1.f);
	gApplied = in;
	// The stick turns and tilts the look when the mouse has been still for a moment: the game's own filtered copy of the mouse arrives on the same actions and dies away
	// after it.
	if (gViewMode == kViewLook)
	{
		if (gMouseQuiet == 0 && !padActive && gUsedGamepad) { gUsedGamepad = false; RefreshUnitPrompt(u); }
		if (gMouseQuiet < kLookStickQuiet) ++gMouseQuiet;
		if (gMouseQuiet >= kLookStickQuiet && (in.look != 0.f || in.pitch != 0.f))
			CePlayUnitLookStick(&gLookYaw, &gLookPitch, in.look, in.pitch, kLookTickSeconds, UnitLookLaw());
	}
	if (in.leave)
	{
		Release("the Morph key", "Back in your Battle Engine.");
		return;
	}
	// Free-camera and external view changes end this first possession experiment. Restore ownership without overriding the external camera or commandeering its input.
	if (GAME.IsFreeCameraOn(0)) { Release("free camera", "Back in your Battle Engine."); return; }
	if (!gCamera || GAME.GetCamera(0) != gCamera) { Release("another camera"); gBackPending = true; return; }
	// A changed side, a squad assignment, or resumed AI is a newer owner. Relinquish the
	// lease instead of repeatedly detaching the unit or overwriting that owner's orders.
	if (!TestKeepAi())
	{
		if (AnotherUnitOwner(u))
		{
			Release("another owner or AI took control of the unit", "Your unit has new orders.");
			return;
		}
	}
	gUnitViewModeChanged = false;
    if (gViewMode == kViewLook && zoomIn != zoomOut) {
        const bool ready = MakeUnitView(u);
        const int previous = ready ? gUnitViewState.view :
            (gFootFirstPerson ? kCePlayUnitCameraFirst : kCePlayUnitCameraClose);
        const int view = ready ? CePlayUnitCameraZoom(&gUnitViewState, gUnitViewRig, zoomIn, zoomOut) :
            (gOnFoot ? (zoomIn ? kCePlayUnitCameraFirst : kCePlayUnitCameraClose) : previous);
        if (view != previous) {
            gUnitViewModeChanged = true;
            if (view != kCePlayUnitCameraFirst) gUnitViewThird = view;
            gFootFirstPerson = view == kCePlayUnitCameraFirst;
            gFootRenderedView = NULL;
            if (gFootFirstPerson && gSpotter.enabled) CePlayUnitSpotterReset(&gSpotter);
            char tip[96];
            UnitViewHelp(tip, sizeof(tip));
            CePlayUnitNotice(UnitViewName(view), tip, true);
        }
    }
    else if (gViewMode == kViewLook && toggleView) {
        const bool ready = MakeUnitView(u);
        const int previous = ready ? gUnitViewState.view :
            (gFootFirstPerson ? kCePlayUnitCameraFirst : kCePlayUnitCameraClose);
        const int view = ready ? CePlayUnitCameraToggleFirst(&gUnitViewState, gUnitViewRig, &gUnitViewThird) :
            (gOnFoot ? (gFootFirstPerson ? kCePlayUnitCameraClose : kCePlayUnitCameraFirst) : previous);
        if (view != previous) {
            gUnitViewModeChanged = true;
            gFootFirstPerson = view == kCePlayUnitCameraFirst;
            gFootRenderedView = NULL;
            if (gFootFirstPerson && gSpotter.enabled) CePlayUnitSpotterReset(&gSpotter);
            char tip[96];
            UnitViewHelp(tip, sizeof(tip));
            CePlayUnitNotice(UnitViewName(view), tip, true);
        }
    }
    const bool helpPressed = CePlayUnitPressed(&gHelpHintKey, PortKeyHeldNow(DIK_F1) > 0, !LT.GetKeytrap() && !GAME.IsPaused() && !PortCeCmdMapOpen());
    if (CePlayUnitHintStep(&gHintState, gUnitViewModeChanged, helpPressed))
    {
        if (gHintState.visible)
        {
            RefreshUnitPrompt(u);
            if (helpPressed)
            {
                const int curView = (gUnitViewMade && gUnitViewRig.valid) ? gUnitViewState.view
                    : (gFootFirstPerson ? kCePlayUnitCameraFirst : kCePlayUnitCameraWide);
                char tip[96];
                UnitViewHelp(tip, sizeof(tip));
                CePlayUnitNotice(UnitViewName(curView), tip, true);
            }
        }
        else
        {
            CePlayUnitPrompt(NULL);
        }
    }
    if (spotPressed && (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY || UnitHasBallisticWeapon(u, NULL)))
    {
        const bool nowOn = CePlayUnitSpotterToggle(&gSpotter, gBallisticArc.valid && gBallisticArc.hitsGround, gBallisticArc.impact);
        if (nowOn) { gUnitViewHideBody = false; gFootFirstPerson = false; }
        else if (gUnitViewMade && gUnitViewRig.valid) { gFootFirstPerson = (gUnitViewState.view == kCePlayUnitCameraFirst); }
        gFootRenderedView = NULL;
        CePlayUnitNotice(nowOn ? "Spotter camera active." : "Spotter camera off.", nowOn ? "Press C to return to gun view." : NULL);
        CFrontEnd::PlaySound(FES_SELECT);
    }
    HandleManualUnload(u, unloadPressed);
    if (weaponSwitchReq)
    {
        bool switched = false;
        CWeapon *picked = CycleInfantryWeapon(u, &switched);
        if (switched && picked)
        {
            CePlayUnitWeaponViewTriggerSwitch(&gWeaponView);
            const char *wname = (picked->mData && picked->mData->mName) ? picked->mData->mName : "Weapon";
            char cleanWpn[36], wpnNotice[64];
            CePlayUnitSanitizeHudText(wname, cleanWpn, sizeof(cleanWpn));
            snprintf(wpnNotice, sizeof(wpnNotice), "Weapon %d/%d: %s",
                     gInfantryWeaponSlot.usableRank, gInfantryWeaponSlot.usableCount, cleanWpn);
            CePlayUnitNotice(wpnNotice, NULL);
            RefreshUnitPrompt(u);
            CFrontEnd::PlaySound(FES_SELECT);
        }
    }

	const FVector pos = u->GetPos();
	const FVector heading = u->GetOrientation().GetColumnY();
	const float actual = atan2f(heading.Y, heading.X);
	const float now = EVENT_MANAGER.GetTime();
	float dt = gHaveTime ? now - gLastTime : 0.f;
	if (!(dt > 0.f)) dt = 0.f;
	if (dt > 0.1f) dt = 0.1f;
	gLastTime = now;
	gHaveTime = true;
	const bool pivot = in.forward <= 0.1f && fabsf(in.turn) > 0.05f;
	// The direct law: the drive guide in the unit reads this tick's wishes (gApplied) when the unit moves (CeDriveGuide).
	if (gDriveGuide && gDriveGuide->GetUnit() == u && u->mGuide == gDriveGuide)
	{
		gMoving = in.forward > 0.f || in.back > 0.f || in.turn != 0.f;
	}
	// The first experiment's law (BEA_PORT_TANK_DRIVE=path, or a unit with no guide of its own): go-to-points through the stock guide.
	else if (in.forward > 0.1f || pivot)
	{
		gDesired = CePlayUnitSteer(gMoving ? gDesired : actual, actual, in.turn, dt, gLaw->turnRate, gLaw->maxLead);
		float tx, ty;
		if (CePlayUnitPoint(pos.X, pos.Y, gDesired, pivot ? gLaw->pivotReach : gLaw->reach, &tx, &ty))
		{
			const bool changed = !gMoving || fabsf(CePlayUnitWrap(gDesired - gLastAngle)) > 0.05f;
			const float dx = gLastPoint.X - pos.X, dy = gLastPoint.Y - pos.Y;
			if (CePlayUnitReissue(changed, gTick, gLastIssue, pivot ? gLaw->pivotReissue : gLaw->reissue, sqrtf(dx * dx + dy * dy), pivot ? gLaw->pivotNear : gLaw->nearRadius))
			{
				gLastPoint = Ground(tx, ty);
				u->GoToPoint(gLastPoint, FALSE);
				gLastIssue = gTick;
				// Compare future turns with the heading actually issued, so small per-tick turns accumulate.
				gLastAngle = gDesired;
			}
			gMoving = true;
		}
	}
	else
	{
		gDesired = actual;
		if (gMoving)
		{
			u->GoToPoint(pos, FALSE);
			gMoving = false;
		}
	}
	if (TestForceFireActive()) in.fire = true;
	if (gBenchForceFire && PortCeTestBenchActive && PortCeTestBenchActive()) in.fire = true;
	gApplied.fire = in.fire;
	FireTick(u, in.fire);
}


}  // namespace ce_playunit

using namespace ce_playunit;

// While a player steers, the tank needs a new heading each simulation tick.
// With the normal ground vehicle cadence the renderer keeps showing the
// old turn until the next full move, even after the keys have reversed.
float CGroundVehicle::GetMoveMultiplier()
{
	return gDriving && !gOnFoot && this == gUnit && gDriveGuide ? 1.f : CGroundUnit::GetMoveMultiplier();
}


#endif
