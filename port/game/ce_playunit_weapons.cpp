// SPDX-License-Identifier: GPL-3.0-only
// Play as a unit: weapon selection, ballistic arc/spotter tracking, aim raycasting,
// straight-fire convergence, homing lock-on, and FireTick(). Split from ce_playunit.cpp.
#ifdef CE_VERSION

#include "ce_playunit_internal.h"

namespace ce_playunit
{

void WeaponMuzzle(CUnit *u, CWeapon *w, float fallbackLift, bool renderPos, FVector *outPos, FMatrix *outOri)
{
	FVector pos(0.f, 0.f, 0.f);
	FMatrix ori = ID_FMATRIX;
	if (u && w)
	{
		u->GetLaunchPosition(w, 0, pos, ori, renderPos ? TRUE : FALSE);
		if (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f)
		{
			pos = w->GetPrimaryPosition();
			ori = w->GetPrimaryOrientation();
			if (renderPos && u)
				pos = pos + (u->GetRenderPos() - u->GetPos());
		}
	}
	if (!isfinite(pos.X) || !isfinite(pos.Y) || !isfinite(pos.Z) || (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f))
	{
		if (u)
		{
			pos = (renderPos ? u->GetRenderPos() : u->GetPos()) + FVector(0.f, 0.f, -fallbackLift);
			ori = renderPos ? u->GetRenderOrientation() : u->GetOrientation();
		}
	}
	if (outPos) *outPos = pos;
	if (outOri) *outOri = ori;
}

// Matches CWeapon::Unknown509140 (src/weapon.cpp:1090-1114): in BEA +Z-down, mMaxDeflection is the lower
// (more negative / higher-elevation) bound and mMinDeflection is the upper bound; unless mUnknown98 is set,
// both are relative to GetPrimaryOrientation()'s elevation. Returns false when the deflection band is empty.
bool WeaponBallisticBounds(CWeapon *w, float speed, float *outMinPitch, float *outMaxPitch)
{
	float lo = -1.22f, hi = 0.35f;
	if (w && w->mMode)
	{
		float loRaw = w->mMode->mMaxDeflection;
		float hiRaw = w->mMode->mMinDeflection;
		if (isfinite(loRaw) && isfinite(hiRaw))
		{
			if (!w->mUnknown98)
			{
				const FVector baseVel = w->GetPrimaryOrientation() * FVector(0.f, speed, 0.f);
				const float el = baseVel.Elevation();
				if (isfinite(el)) { loRaw += el; hiRaw += el; }
			}
			if (loRaw >= hiRaw) return false; // empty deflection band: native pitch is undefined
			lo = loRaw;
			hi = hiRaw;
		}
	}
	if (lo < -1.50f) lo = -1.50f;
	if (hi >  1.50f) hi =  1.50f;
	if (!(lo < hi)) return false;
	if (outMinPitch) *outMinPitch = lo;
	if (outMaxPitch) *outMaxPitch = hi;
	return true;
}

CWeapon *FireWeapon(CUnit *u, bool assign);

bool UnitHasBallisticWeapon(CUnit *u, CWeapon **outWeapon)
{
	if (outWeapon) *outWeapon = NULL;
	if (!u || (gDrivenClass != CE_PLAYUNIT_CLASS_ARTILLERY && gDrivenClass != CE_PLAYUNIT_CLASS_TURRET && gDrivenClass != CE_PLAYUNIT_CLASS_AIRCRAFT))
		return false;
	CWeapon *w = u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false);
	if (gDrivenClass == CE_PLAYUNIT_CLASS_TURRET)
	{
		// Only show a ballistic arc when the turret's active weapon itself fires ballistic shells
		// (e.g. Warspite Pulse Laser is straight-line; do not fall back to its secondary Warspite Shell).
		if (!w || !w->mMode || !w->mMode->mRound) return false;
		if (!w->mMode->mRound->IsBallistic()) return false;
		if (outWeapon) *outWeapon = w;
		return true;
	}
	if (!w || !w->mMode || !w->mMode->mRound || (!w->mMode->mRound->IsBallistic() && !(w->mMode->mRound->mGravity > 0.01f)))
	{
		ListIterator<CWeapon> weapons(&u->mWeapons);
		for (CWeapon *cand = weapons.First(); cand; cand = weapons.Next())
			if (cand->mMode && cand->mMode->mRound)
			{
				if (cand->mMode->mRound->IsBallistic() || cand->mMode->mRound->mGravity > 0.01f) { w = cand; break; }
				if (!w) w = cand;
			}
	}
	if (!w || !w->mMode || !w->mMode->mRound) return false;
	if (outWeapon) *outWeapon = w;
	if (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
		return w->mMode->mRound->IsBallistic() != FALSE || w->mMode->mRound->mGravity > 0.01f;
	return w->mMode->mRound->IsBallistic() != FALSE || gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY;
}

void UpdateBallisticAndSpotter(CUnit *u)
{
	memset(&gBallisticArc, 0, sizeof(gBallisticArc));
	CWeapon *w = NULL;
	if (!u || !UnitHasBallisticWeapon(u, &w) || !w || !w->mMode || !w->mMode->mRound)
	{
		CePlayUnitSpotterUpdate(&gSpotter, 0.05f, false, NULL, NULL, false, NULL);
		return;
	}
	CRoundData *rd = w->mMode->mRound;
	FVector muzzlePos;
	FMatrix muzzleOri;
	WeaponMuzzle(u, w, gLaw ? gLaw->muzzleLift : 2.f, false, &muzzlePos, &muzzleOri);

	const float speed = rd->mSpeed > 1.f ? rd->mSpeed : 60.f;
	const float grav = rd->mGravity > 0.f ? rd->mGravity : 1.0f;
	const float life = rd->mLifeSpan > 0.5f ? rd->mLifeSpan : 12.f;

	if (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
	{
		// CCIP bomb sight: center along the bomber fuselage belly (instead of lopsided Emitter 0)
		// matching native SpawnRound release velocity (pos + unit->GetVelocity(), orient * (0, mSpeed/20, 0)).
		const FVector relPos = (gIsBomber ? (u->GetPos() + FVector(0.f, 0.f, 1.0f)) : muzzlePos) + u->GetVelocity();
		const FVector fwd = gIsBomber ? u->GetOrientation().GetColumnY() : muzzleOri.GetColumnY();
		const float relMuzzle[3] = {relPos.X, relPos.Y, relPos.Z};
		const float velPerSec[3] = {fwd.X * speed, fwd.Y * speed, fwd.Z * speed};
		CePlayUnitBallisticSolveVel(relMuzzle, velPerSec, grav, life, MAP.GetWaterLevel(), TerrainHeight, NULL, &gBallisticArc);
		CePlayUnitSpotterUpdate(&gSpotter, 0.05f, false, NULL, NULL, false, NULL);
		return;
	}

	// Artillery / ballistic turret: solve launch pitch from GetPrimaryPosition() with native deflection bounds
	// (matching CWeapon::Unknown509140), then integrate the visible arc from the real emitter muzzle.
	float minPitch = -1.22f, maxPitch = 0.35f;
	if (!WeaponBallisticBounds(w, speed, &minPitch, &maxPitch))
	{
		CePlayUnitSpotterUpdate(&gSpotter, 0.05f, false, NULL, NULL, false, NULL);
		return;
	}
	FVector solveOrigin = w->GetPrimaryPosition();
	if (!isfinite(solveOrigin.X) || !isfinite(solveOrigin.Y) || !isfinite(solveOrigin.Z) ||
	    (solveOrigin.X == 0.f && solveOrigin.Y == 0.f && solveOrigin.Z == 0.f))
		solveOrigin = muzzlePos;
	const float solveArr[3] = {solveOrigin.X, solveOrigin.Y, solveOrigin.Z};
	const float muzzle[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};

	float pitch = gLookPitch;
	if (gAimValid)
	{
		const float target[3] = {gAimPoint.X, gAimPoint.Y, gAimPoint.Z};
		CePlayUnitBallisticPitchForTarget(solveArr, target, speed, grav, minPitch, maxPitch, false, &pitch);
	}
	else
	{
		pitch = CePlayUnitClamp(gLookPitch - 0.35f, minPitch, maxPitch);
	}
	const float yaw = gAimValid ? (gAimPoint - solveOrigin).Azimuth() : gLookYaw;
	CePlayUnitBallisticSolve(muzzle, yaw, pitch, speed, grav, life, MAP.GetWaterLevel(), TerrainHeight, NULL, &gBallisticArc);

	// Track live artillery shells in flight for Aerial Spotting / Shot-Follow camera.
	bool shellAlive = false;
	float shellPos[3] = {0.f, 0.f, 0.f}, shellVel[3] = {0.f, 0.f, 0.f};
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *th = it.First(); th; th = it.Next())
	{
		if (!(th->GetThingType() & THING_TYPE_AMMUNITION)) continue;
		CRound *r = (CRound *)th;
		if (gSpotShellThing && th == gSpotShellThing
		    && (gSpotShellHandle != kCeEntityHandleInvalid ? CeEntityHandleMatches(th, gSpotShellHandle) : (th->GetThingNumber() == gSpotShellNumber)))
		{
			const FVector p = th->GetPos(), v = ((CActor *)th)->GetVelocity();
			shellPos[0] = p.X; shellPos[1] = p.Y; shellPos[2] = p.Z;
			shellVel[0] = v.X; shellVel[1] = v.Y; shellVel[2] = v.Z;
			shellAlive = true;
			break;
		}
		if (!gSpotShellThing && r->mUnknownEC.ToRead() == (CThing *)u)
		{
			gSpotShellThing = th;
			gSpotShellNumber = th->GetThingNumber();
			gSpotShellHandle = CeEntityHandleFor(th);
			const FVector p = th->GetPos(), v = ((CActor *)th)->GetVelocity();
			shellPos[0] = p.X; shellPos[1] = p.Y; shellPos[2] = p.Z;
			shellVel[0] = v.X; shellVel[1] = v.Y; shellVel[2] = v.Z;
			CePlayUnitSpotterOnShellLaunch(&gSpotter, shellPos, shellVel);
			shellAlive = true;
			break;
		}
	}
	if (!shellAlive) {
		if (gSpotShellHandle != kCeEntityHandleInvalid) CeEntityHandleUnregisterHandle(gSpotShellHandle);
		gSpotShellThing = NULL; gSpotShellNumber = -1; gSpotShellHandle = kCeEntityHandleInvalid;
	}
	CePlayUnitSpotterUpdate(&gSpotter, 0.05f, shellAlive, shellPos, shellVel,
	                        gBallisticArc.valid && gBallisticArc.hitsGround, gBallisticArc.impact);
}

// The ordinary camera slot owns this camera, just as it owns the player's control view. Do not detach a second saved camera: recreating the preferred control view releases ours.

CWeapon *SelectInfantryPrimaryWeapon(CUnit *u, bool assign)
{
    if (!u) return NULL;
    CWeapon *list[16];
    bool hasMode[16], ready[16];
    const char *names[16];
    int count = 0, curIdx = -1;
    ListIterator<CWeapon> weapons(&u->mWeapons);
    for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
    {
        if (w == u->mCurrentWeapon) curIdx = count;
        list[count] = w;
        hasMode[count] = w->mMode != NULL;
        ready[count] = w->mMode && w->ReadyToFire() != FALSE;
        names[count] = (w->mData && w->mData->mName) ? w->mData->mName : "";
        ++count;
    }
    const int pick = CePlayUnitSelectInfantryPrimaryWeapon(count, curIdx, u->mUnknown168 == 1, hasMode, ready, names);
    if (pick >= 0)
    {
        if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];
        return list[pick];
    }
    return u->mCurrentWeapon;
}

// Resolves the player's currently selected infantry weapon mount, honoring manual Q / Right-Click
// switching even while the chosen weapon recovers between shots, and synchronizing firing, HUD, and 1P viewmodel.
CWeapon *SelectInfantryWeapon(CUnit *u, bool assign)
{
    if (!u) { LockedWeaponSlot() = -1; return NULL; }
    CWeapon *list[16];
    bool hasMode[16], ready[16];
    const char *names[16];
    int count = 0, curIdx = -1;
    ListIterator<CWeapon> weapons(&u->mWeapons);
    for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
    {
        if (w == u->mCurrentWeapon) curIdx = count;
        list[count] = w;
        hasMode[count] = w->mMode != NULL;
        ready[count] = w->mMode && w->ReadyToFire() != FALSE;
        names[count] = (w->mData && w->mData->mName) ? w->mData->mName : "";
        ++count;
    }
    const int pick = CePlayUnitResolveInfantryWeapon(&gInfantryWeaponSlot, count, curIdx, u->mUnknown168 == 1, hasMode, ready, names);
    LockedWeaponSlot() = pick;
    if (pick >= 0)
    {
        if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];
        return list[pick];
    }
    return u->mCurrentWeapon;
}

CWeapon *CycleInfantryWeapon(CUnit *u, bool *changedOut)
{
    if (changedOut) *changedOut = false;
    if (!u) return NULL;
    CWeapon *list[16];
    bool hasMode[16], ready[16];
    const char *names[16];
    int count = 0, curIdx = -1;
    ListIterator<CWeapon> weapons(&u->mWeapons);
    for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
    {
        if (w == u->mCurrentWeapon) curIdx = count;
        list[count] = w;
        hasMode[count] = w->mMode != NULL;
        ready[count] = w->mMode && w->ReadyToFire() != FALSE;
        names[count] = (w->mData && w->mData->mName) ? w->mData->mName : "";
        ++count;
    }
    bool changed = false;
    const int pick = CePlayUnitCycleInfantryWeapon(&gInfantryWeaponSlot, count, curIdx, u->mUnknown168 == 1, hasMode, ready, names, 1, &changed);
    LockedWeaponSlot() = pick;
    if (changedOut) *changedOut = changed;
    if (pick >= 0)
    {
        if (changed)
        {
            u->mCurrentWeapon = list[pick];
            u->mUnknown168 = 0;
            u->mUnknown1E8 = 0;
        }
        return list[pick];
    }
    return u->mCurrentWeapon;
}

const char *DisplayUnitName(CUnit *u, const char *fallback)
{
	const char *raw = (u && u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : fallback;
	if (!raw) return "Unit";
	const char *a = raw, *b = "aircarrier";
	while (*a && *b)
	{
		unsigned char ca = (unsigned char)*a++;
		if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
		if (ca != (unsigned char)*b++) return raw;
	}
	return (*a == '\0' && *b == '\0') ? "F.S. Venturer" : raw;
}


void ApplyStraightFireConvergence(CUnit *u, const FVector &aim)
{
	if (!u || gOnFoot) return;
	CWeapon *w = u->mCurrentWeapon;
	if (!w || !w->mMode || !w->mMode->mRound) return;
	CRoundData *rd = w->mMode->mRound;
	if (rd->IsBallistic() || rd->mGravity > 0.f || rd->mUnknown28 > 0.f) return;
	SINT launchIndex = 1;
	if (w->mMode->mSet4c.Size() > 0)
	{
		SINT nextIdx = w->mUnknown70 + 1;
		if (nextIdx < 0 || nextIdx >= w->mMode->mSet4c.Size()) nextIdx = 0;
		launchIndex = w->mMode->GetLaunchSequence(nextIdx);
	}
	FVector muzzlePos(0.f, 0.f, 0.f);
	FMatrix muzzleOri = ID_FMATRIX;
	u->GetLaunchPosition(w, launchIndex, muzzlePos, muzzleOri, TRUE);
	if (muzzlePos.X == 0.f && muzzlePos.Y == 0.f && muzzlePos.Z == 0.f)
	{
		muzzlePos = w->GetPrimaryPosition();
		muzzleOri = w->GetPrimaryOrientation();
	}
	const FVector d = aim - muzzlePos;
	const float horiz = sqrtf(d.X * d.X + d.Y * d.Y);
	if (!isfinite(horiz) || horiz < 1.f) return;
	const FVector baseFwd = muzzleOri.GetColumnY();
	const float baseYaw = baseFwd.Azimuth();
	const float baseEl = baseFwd.Elevation();
	const bool hasExplicitDefl = isfinite(w->mMode->mMaxDeflection) && isfinite(w->mMode->mMinDeflection) &&
	                             w->mMode->mMaxDeflection < w->mMode->mMinDeflection;
	float wantEl = d.Elevation();
	float wantYaw = d.Azimuth();
	if (w->mData && w->mData->mAdjustAim)
	{
		// Retail mAdjustAim=TRUE non-ballistic mounts aim unconstrained in 3D unless explicit deflection limits exist.
		if (hasExplicitDefl)
		{
			const float elRef = w->mUnknown98 ? 0.f : baseEl;
			wantEl = CePlayUnitClamp(wantEl, elRef + w->mMode->mMaxDeflection, elRef + w->mMode->mMinDeflection);
		}
	}
	else
	{
		float lo = -0.35f, hi = 0.25f;
		if (hasExplicitDefl)
		{
			if (w->mMode->mMaxDeflection < lo) lo = w->mMode->mMaxDeflection;
			if (w->mMode->mMinDeflection > hi) hi = w->mMode->mMinDeflection;
		}
		const float elRef = w->mUnknown98 ? 0.f : baseEl;
		wantEl = CePlayUnitClamp(wantEl, elRef + lo, elRef + hi);
		const float dyaw = CePlayUnitClamp(CePlayUnitWrap(wantYaw - baseYaw), -0.09f, 0.09f);
		wantYaw = CePlayUnitWrap(baseYaw + dyaw);
	}
	w->mOrientation = FMatrix(wantYaw, wantEl, 0.f);
}

// ---- free fire (begin) --------------------------------------------------------------------------------------------------------------
// Held fire at the 3D target or surface point under the middle of the view, with no AI target needed, through the unit's own weapon calls:
// aim, then arm (the unit stops to shoot, as in the original) or discharge once armed. The weapon's own readiness, recovery and arming are the
// game's. The view ray starts at pose.aimStart (at/ahead of the unit plane), tests 3D entities/buildings FIRST via WORLD.FindFirstThingToHitLine
// (ignoring self and attached child/parent components), falls back to the nearer of entity hit and terrain/water heightfield, measures range and
// line of sight from the real emitter muzzle, pulls out-of-range targets cleanly along the camera ray, and honestly reports OUT_OF_RANGE when a
// real hit lies beyond maxRange (while keeping open-sky shots clampable at weapon reach along the camera ray).

float TerrainHeight(void *, float x, float y)
{
	FVector p(x, y, 0);
	return MAP.Collide(p);
}

int &LockedWeaponSlot()
{
	static int slot = -1;
	return slot;
}

bool IsOwnOrAttached(const CUnit *root, const CThing *candidate)
{
	if (!root || !candidate) return false;
	if ((const CThing *)root == candidate) return true;
#ifdef CE_VERSION
	CUnit *mutRoot = const_cast<CUnit *>(root);
	if (mutRoot->GetThingType() & THING_TYPE_COMPONENT)
	{
		CUnit *parent = ((CComponent *)mutRoot)->mParent.ToRead();
		if (parent)
		{
			if ((const CThing *)parent == candidate) return true;
			ListIterator<CActiveReader<CUnit> > pit(&parent->mChildren);
			for (CActiveReader<CUnit> *pr = pit.First(); pr; pr = pit.Next())
				if ((const CThing *)pr->ToRead() == candidate) return true;
		}
	}
#endif
	SPtrSet<CActiveReader<CUnit> > &children = const_cast<CUnit *>(root)->mChildren;
	ListIterator<CActiveReader<CUnit> > it(&children);
	for (CActiveReader<CUnit> *r = it.First(); r; r = it.Next())
	{
		CUnit *child = r->ToRead();
		if (!child) continue;
		if ((const CThing *)child == candidate) return true;
		ListIterator<CActiveReader<CUnit> > it2(&child->mChildren);
		for (CActiveReader<CUnit> *r2 = it2.First(); r2; r2 = it2.Next())
			if ((const CThing *)r2->ToRead() == candidate) return true;
	}
	return false;
}

void ResolveFireMuzzle(CUnit *u, CWeapon *w, float fallbackLift, FVector *outPos)
{
	FVector pos(0.f, 0.f, 0.f);
	FMatrix ori;
	if (u && w)
	{
		u->GetLaunchPosition(w, 0, pos, ori, FALSE);
		if (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f)
			pos = w->GetPrimaryPosition();
	}
	if (!isfinite(pos.X) || !isfinite(pos.Y) || !isfinite(pos.Z) ||
	    (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f))
	{
		const FVector root = u ? u->GetPos() : FVector(0.f, 0.f, 0.f);
		pos = FVector(root.X, root.Y, root.Z - fallbackLift);
	}
	*outPos = pos;
}

bool IsUtilityRepairWeapon(const CWeapon *w)
{
	if (!w) return false;
	if (w->mData && w->mData->mName)
	{
		const char *n = w->mData->mName;
		for (const char *p = n; *p; ++p)
		{
			if ((p[0] == 'R' || p[0] == 'r') && (p[1] == 'E' || p[1] == 'e') &&
			    (p[2] == 'P' || p[2] == 'p') && (p[3] == 'A' || p[3] == 'a') &&
			    (p[4] == 'I' || p[4] == 'i') && (p[5] == 'R' || p[5] == 'r'))
				return true;
		}
	}
	return false;
}

int FireStatePriority(int state)
{
	switch (state)
	{
	case CE_PLAYUNIT_FIRE_READY:        return 5;
	case CE_PLAYUNIT_FIRE_ARMING:       return 4;
	case CE_PLAYUNIT_FIRE_RECOVERING:   return 3;
	case CE_PLAYUNIT_FIRE_BLOCKED:      return 2;
	case CE_PLAYUNIT_FIRE_OUT_OF_RANGE: return 1;
	default:                            return 0;
	}
}

CWeapon *FireWeapon(CUnit *u, bool assign);

CWeapon *PickBestChildWeapon(CUnit *u, CUnit **outOwner)
{
	if (outOwner) *outOwner = u;
	if (!u || !u->mChildren.First()) return NULL;
	CWeapon *bestOff = NULL;
	CUnit *bestOffOwner = NULL;
	bool bestOffReady = false;
	float bestOffRange = -1.f;
	CWeapon *fallback = NULL;
	CUnit *fallbackOwner = NULL;
	ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
	for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
	{
		CUnit *child = cr->ToRead();
		if (!child || child->IsDying() || child->GetLife() <= 0.f || !child->Active()) continue;
		CWeapon *cw = child->mCurrentWeapon ? child->mCurrentWeapon : FireWeapon(child, false);
		if (!cw || !cw->mMode) continue;
		if (!fallback) { fallback = cw; fallbackOwner = child; }
		if (IsUtilityRepairWeapon(cw)) continue;
		const bool ready = cw->ReadyToFire() != FALSE;
		const float r = cw->mMode->mMaxRange;
		if (!bestOff || (ready && !bestOffReady) || (ready == bestOffReady && r > bestOffRange))
		{
			bestOff = cw;
			bestOffOwner = child;
			bestOffReady = ready;
			bestOffRange = r;
		}
	}
	if (bestOff)
	{
		if (outOwner) *outOwner = bestOffOwner;
		return bestOff;
	}
	if (fallback && outOwner) *outOwner = fallbackOwner;
	return fallback;
}

// The weapon that fires: honors an explicit player-selected slot (e.g., infantry manual weapon switching) when valid,
// otherwise the unit's current one while ready or arming, or the first ready mount with a range so a recovering secondary never locks out a ready primary.
CWeapon *FireWeapon(CUnit *u, bool assign)
{
	CWeapon *list[16];
	bool hasMode[16], ready[16];
	int count = 0, curIdx = -1;
	ListIterator<CWeapon> weapons(&u->mWeapons);
	for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
	{
		if (w == u->mCurrentWeapon) curIdx = count;
		list[count] = w;
		hasMode[count] = w->mMode != NULL;
		ready[count] = w->mMode && w->ReadyToFire() != FALSE;
		++count;
	}
	const int pick = CePlayUnitSelectLockedOrReadyWeapon(count, curIdx, LockedWeaponSlot(), u->mUnknown168 == 1, hasMode, ready);
	if (pick >= 0)
	{
		if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];
		return list[pick];
	}
	return u->mCurrentWeapon;
}

struct CePlayUnitAimRayResult
{
	float startPt[3];
	float look[3];
	float hit[3];
	CUnit *hitUnit;
	bool entityHit;
	bool surfaceHit;
	float waterZ;
	float aimStart;
};

// Casts the view ray ONCE starting from pose.aimStart: 3D entity/building collision first (hopping past self & attached
// components up to 16 times; hop exhaustion counts as no entity hit), then compares against terrain/water heightfield
// and applies CePlayUnitCameraAimPoint's aimNear convergence guard.
void CastAimWorldRay(CUnit *u, const FVector &eye, const FVector &look, const CePlayUnitLaw &law, CePlayUnitAimRayResult *out)
{
	memset(out, 0, sizeof(*out));
	const float e[3] = {eye.X, eye.Y, eye.Z}, l[3] = {look.X, look.Y, look.Z};
	out->look[0] = l[0]; out->look[1] = l[1]; out->look[2] = l[2];
	out->waterZ = MAP.GetWaterLevel();
	if (!CePlayUnitFinite3(e) || !CePlayUnitFinite3(l)) return;

	const float aimStart = (gUnitViewMade && gUnitViewRig.valid && isfinite(gUnitViewAimStart) && gUnitViewAimStart > 0.f)
		? gUnitViewAimStart : 0.f;
	out->aimStart = aimStart;
	out->startPt[0] = e[0] + l[0] * aimStart;
	out->startPt[1] = e[1] + l[1] * aimStart;
	out->startPt[2] = e[2] + l[2] * aimStart;

	const float reach = law.viewReach > 1.f ? law.viewReach : 400.f;
	float bestDist = reach + 1.f;
	float entityPt[3] = {0.f, 0.f, 0.f};
	CUnit *entityUnit = NULL;
	bool entityHit = false;

	// 1. 3D Entity / Building raycast FIRST (exact mesh collision, level = 2), hopping past self & attached components.
	float rayOffset = 0.f;
	const ULONG ignoreTypes = THING_TYPE_AMMUNITION | THING_TYPE_TREE | THING_TYPE_EXPLOSION;
	for (int hop = 0; hop < 16 && rayOffset < reach; ++hop)
	{
		const FVector segStart(out->startPt[0] + l[0] * rayOffset, out->startPt[1] + l[1] * rayOffset, out->startPt[2] + l[2] * rayOffset);
		const FVector segEnd(out->startPt[0] + l[0] * reach, out->startPt[1] + l[1] * reach, out->startPt[2] + l[2] * reach);
		CWorldLineColReport wlcr;
		const ECollisionType col = WORLD.FindFirstThingToHitLine(CLine(segStart, segEnd), u, &wlcr, FALSE, TRUE, 2, ignoreTypes, TRUE, -1);
		if (col == kCollideThing && wlcr.mHitThing && isfinite(wlcr.mDistToImpact) && wlcr.mDistToImpact >= 0.f)
		{
			if (IsOwnOrAttached(u, wlcr.mHitThing))
			{
				rayOffset += wlcr.mDistToImpact + 0.5f;
				continue;
			}
			const float d = rayOffset + wlcr.mDistToImpact;
			if (d <= reach)
			{
				entityPt[0] = out->startPt[0] + l[0] * d;
				entityPt[1] = out->startPt[1] + l[1] * d;
				entityPt[2] = out->startPt[2] + l[2] * d;
				if ((wlcr.mHitThing->GetThingType() & THING_TYPE_UNIT) && !wlcr.mHitThing->IsDying())
					entityUnit = (CUnit *)wlcr.mHitThing;
				bestDist = d;
				entityHit = true;
			}
		}
		break;
	}

	// 2. Terrain & water heightfield fallback starting at startPt; take the nearer of 3D entity hit and ground/water hit.
	float groundPt[3] = {0.f, 0.f, 0.f};
	const bool groundHit = CePlayUnitViewGround(out->startPt, l, reach, law.viewStep, TerrainHeight, NULL, groundPt, out->waterZ);
	if (groundHit && CePlayUnitFinite3(groundPt))
	{
		const float gdx = groundPt[0] - out->startPt[0];
		const float gdy = groundPt[1] - out->startPt[1];
		const float gdz = groundPt[2] - out->startPt[2];
		const float gDist = sqrtf(gdx * gdx + gdy * gdy + gdz * gdz);
		if (!entityHit || gDist + 0.25f < bestDist)
		{
			out->hit[0] = groundPt[0]; out->hit[1] = groundPt[1]; out->hit[2] = groundPt[2];
			out->hitUnit = NULL;
			out->entityHit = false;
			out->surfaceHit = true;
			bestDist = gDist;
		}
		else
		{
			out->hit[0] = entityPt[0]; out->hit[1] = entityPt[1]; out->hit[2] = entityPt[2];
			out->hitUnit = entityUnit;
			out->entityHit = true;
			out->surfaceHit = true;
		}
	}
	else if (entityHit)
	{
		out->hit[0] = entityPt[0]; out->hit[1] = entityPt[1]; out->hit[2] = entityPt[2];
		out->hitUnit = entityUnit;
		out->entityHit = true;
		out->surfaceHit = true;
	}

	// Wire up CePlayUnitCameraAimPoint so close hits right beside the hull respect pose.aimNear convergence.
	if (out->surfaceHit && gUnitViewMade && gUnitViewLastPose.valid)
	{
		const float hitFromEye = aimStart + bestDist;
		if (hitFromEye < gUnitViewLastPose.aimNear)
		{
			float conv[3] = {0.f, 0.f, 0.f};
			if (CePlayUnitCameraAimPoint(gUnitViewLastPose, hitFromEye, conv))
			{
				out->hit[0] = conv[0]; out->hit[1] = conv[1]; out->hit[2] = conv[2];
			}
		}
	}
}

int FireAimForWeapon(CUnit *u, CWeapon *w, const CePlayUnitAimRayResult &ray, const CePlayUnitLaw &law, FVector *aim, bool *haveAim)
{
	*haveAim = false;
#ifdef CE_VERSION
	gAimTooNear = false;
	gAimMinRange = 0.f;
#endif
	if (!u || !w || !w->mMode) return CE_PLAYUNIT_FIRE_NONE;
	if (!CePlayUnitFinite3(ray.startPt) || !CePlayUnitFinite3(ray.look)) return CE_PLAYUNIT_FIRE_OUT_OF_RANGE;

	FVector muzzlePos;
	ResolveFireMuzzle(u, w, law.muzzleLift, &muzzlePos);
	const float muzzle[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};
	const float waterZ = ray.waterZ;

	float hit[3] = {ray.hit[0], ray.hit[1], ray.hit[2]};
	bool surfaceHit = ray.surfaceHit;
	TestRecordReticle(hit, surfaceHit);

	// Open sky (no entity or terrain/water hit): converge cleanly along the camera ray at weapon reach so
	// aircraft, anti-air turrets, and lobbed shots can still fire skyward without false OUT_OF_RANGE.
	if (!surfaceHit)
	{
		const float reach = law.viewReach > 1.f ? law.viewReach : 400.f;
		const FVector farPt(ray.startPt[0] + ray.look[0] * reach,
		                    ray.startPt[1] + ray.look[1] * reach,
		                    ray.startPt[2] + ray.look[2] * reach);
		const float skyMaxR = w->GetMaxRange(farPt);
		const float skyR = (isfinite(skyMaxR) && skyMaxR > 0.f && skyMaxR < reach) ? (skyMaxR * 0.99f) : reach;
		if (!CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, skyR, hit, waterZ))
		{
			hit[0] = ray.startPt[0] + ray.look[0] * skyR;
			hit[1] = ray.startPt[1] + ray.look[1] * skyR;
			hit[2] = ray.startPt[2] + ray.look[2] * skyR;
		}
	}

	float shot[3] = {0.f, 0.f, 0.f};
	int range = CE_PLAYUNIT_RANGE_NONE;
	bool line = false;
	if (CePlayUnitFinite3(hit))
	{
		const FVector target(hit[0], hit[1], hit[2]);
		const float minR = w->GetMinRange(target);
		const float maxR = w->GetMaxRange(target);
		const bool submerged = isfinite(waterZ) && muzzle[2] > waterZ + 0.5f;
		const float effWaterZ = submerged ? NAN : waterZ;
		const bool isGravityBomb = gIsBomber && !submerged && w->mMode && w->mMode->mRound &&
		                           w->mMode->mRound->mGravity > 0.f && maxR <= 20.f;
		if (isGravityBomb)
		{
			// Gravity bombs release from the underside bomb bay onto the live CCIP ground impact point:
			// retail's tiny mMaxRange (~1m) is the AI overflight trigger radius, not a firing range limit.
			if (gBallisticArc.valid)
			{
				shot[0] = gBallisticArc.impact[0];
				shot[1] = gBallisticArc.impact[1];
				shot[2] = gBallisticArc.impact[2];
			}
			else
			{
				shot[0] = muzzle[0];
				shot[1] = muzzle[1];
				shot[2] = TerrainHeight(NULL, muzzle[0], muzzle[1]);
			}
			range = CE_PLAYUNIT_RANGE_OK;
			line = true;
		}
		else
		{
			range = CePlayUnitRange(muzzle, hit, minR, maxR, shot, effWaterZ);
			if (range == CE_PLAYUNIT_RANGE_TOO_FAR)
			{
				float rayShot[3] = {0.f, 0.f, 0.f};
				if (CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, maxR, rayShot, effWaterZ))
				{
					shot[0] = rayShot[0]; shot[1] = rayShot[1]; shot[2] = rayShot[2];
				}
			}
			// Waterline mounts (naval guns/torpedo tubes near waterZ) must not falsely self-block against the flat water surface.
			float losFrom[3] = {muzzle[0], muzzle[1], muzzle[2]};
			if (!submerged && isfinite(waterZ) && losFrom[2] >= waterZ - 0.5f)
				losFrom[2] = waterZ - 0.6f;
			line = CePlayUnitLineClear(losFrom, range == CE_PLAYUNIT_RANGE_TOO_FAR ? shot : hit, law.lineSamples, law.lineTolerance, TerrainHeight, NULL, effWaterZ);
#ifdef CE_VERSION
			// Matches CWeapon::Unknown507ab0 (src/weapon.cpp:703): submerged surface-only weapons cannot fire underwater.
			if (submerged && w->mMode && w->mMode->mRound && !w->mMode->mRound->mCanGoUnderWater)
				line = false;
#endif
		}
#ifdef CE_VERSION
		gAimTooNear = (range == CE_PLAYUNIT_RANGE_TOO_NEAR);
		gAimMinRange = (isfinite(minR) && minR > 0.f) ? minR : 0.f;
#endif
		if (range != CE_PLAYUNIT_RANGE_NONE)
		{
			*aim = FVector(shot[0], shot[1], shot[2]);
			*haveAim = true;
		}
	}
#ifdef CE_VERSION
	gLastMuzzlePos = muzzlePos;
#endif
	// mUnknown168: 1 = arming/pre-fire delay; 2/3 = post-fire recovery/stow cooldown (not arming).
	const bool weaponReady = (w->ReadyToFire() != FALSE) && (u->mUnknown168 != 2) && (u->mUnknown168 != 3);
	const bool weaponArming = (u->mUnknown168 == 1);
	return CePlayUnitFireStateOf(true, *haveAim, range, line, weaponReady, u->Unknown84() != FALSE, weaponArming);
}

int FireAimForRay(CUnit *u, const CePlayUnitAimRayResult &ray, const CePlayUnitLaw &law, FVector *aim, bool *haveAim)
{
	return FireAimForWeapon(u, u ? FireWeapon(u, false) : NULL, ray, law, aim, haveAim);
}

// What the middle of the view is on and what the unit can do about it: the state the reticle shows, and where the gun is turned when there is such a point.
int FireAim(CUnit *u, const FVector &eye, const FVector &look, const CePlayUnitLaw &law, FVector *aim, bool *haveAim)
{
	CePlayUnitAimRayResult ray;
	CastAimWorldRay(u, eye, look, law, &ray);
	return FireAimForRay(u, ray, law, aim, haveAim);
}

// The native calls of one held tick, in the stock handler's order: aim, then discharge if the unit stands armed, otherwise arm.
void DriveFire(CUnit *u, const FVector &aim, bool haveAim, int state, bool held)
{
    gAimValid = haveAim;
    if (haveAim) gAimPoint = aim;
	if (!haveAim || !CePlayUnitFireAims(held, state)) return;
#ifdef CE_VERSION
	if (gDriveFireKeepWeapon) { if (!u->mCurrentWeapon || !u->mCurrentWeapon->mMode) return; }
	else
#endif
	if (!FireWeapon(u, true)) return;
	gAimPoint = aim;
	u->WeaponUnknown509140(0, (SINT)&gAimPoint);
	if (!CePlayUnitFireActs(held, state)) return;
#ifdef CE_VERSION
	ApplyStraightFireConvergence(u, gAimPoint);
#endif
	if (u->Unknown84()) u->Unknown74();
	else u->Unknown86();
}
// ---- free fire (end) ----------------------------------------------------------------------------------------------------------------

// For homing missiles (CRoundData::mUnknown28 > 0, e.g. Super Sub vertical VLS missiles), CWeapon::SpawnRound reads
// GetAttachedTo()->GetCurrentTarget() (u->mAI->mTarget) to guide the missile onto a live hostile unit.
// CRound::Move() immediately calls ReleaseTarget() if !target->CanBeLocked(), and several capital/boss hulls
// (e.g. Manticore BB, Super Sub) have Lockable=FALSE while their mounted weapon components are lockable.
bool IsLockableHomingHostile(CUnit *cand, int ownSide)
{
	return cand && !cand->IsDying() && !cand->IsShuttingDown() &&
	       cand->GetLife() > 0.f && (int)cand->GetAllegiance() != ownSide &&
	       cand->CanBeLocked() != FALSE;
}

CUnit *PickNearestLockableChild(CUnit *parent, int ownSide, const FVector &aim, const FVector &origin, float maxR)
{
	if (!parent || !parent->mChildren.First()) return NULL;
	CUnit *best = NULL;
	float bestD2 = 1e30f;
	ListIterator<CActiveReader<CUnit> > cit(&parent->mChildren);
	for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
	{
		CUnit *child = cr->ToRead();
		if (!IsLockableHomingHostile(child, ownSide)) continue;
		const FVector p = child->GetPos();
		const float rdx = p.X - origin.X, rdy = p.Y - origin.Y, rdz = p.Z - origin.Z;
		if (isfinite(maxR) && maxR > 0.f && (rdx * rdx + rdy * rdy + rdz * rdz) > maxR * maxR) continue;
		const float dx = p.X - aim.X, dy = p.Y - aim.Y, dz = p.Z - aim.Z;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < bestD2) { bestD2 = d2; best = child; }
	}
	return best;
}

CUnit *ResolveHomingTarget(CUnit *u, const CePlayUnitAimRayResult &ray, const FVector &aim, CWeapon *w)
{
	if (!u || !w || !w->mMode || !w->mMode->mRound || !(w->mMode->mRound->mUnknown28 > 0.f)) return NULL;
	const int ownSide = (int)u->GetAllegiance();
	const float maxR = w->GetMaxRange(aim);
	const FVector origin = u->GetPos();
	if (ray.hitUnit && !ray.hitUnit->IsDying() && !ray.hitUnit->IsShuttingDown() &&
	    ray.hitUnit->GetLife() > 0.f && (int)ray.hitUnit->GetAllegiance() != ownSide)
	{
		CUnit *hit = ray.hitUnit;
#ifdef CE_VERSION
		if (hit->GetThingType() & THING_TYPE_COMPONENT)
		{
			CUnit *parent = ((CComponent *)hit)->mParent.ToRead();
			if (IsLockableHomingHostile(parent, ownSide))
				return parent;
			if (IsLockableHomingHostile(hit, ownSide))
				return hit;
			if (CUnit *sib = PickNearestLockableChild(parent, ownSide, aim, origin, maxR))
				return sib;
		}
		else
#endif
		{
			if (IsLockableHomingHostile(hit, ownSide))
				return hit;
			if (CUnit *child = PickNearestLockableChild(hit, ownSide, aim, origin, maxR))
				return child;
		}
	}
	CUnit *bestHull = NULL;
	float bestHullD2 = 40.f * 40.f;
	CUnit *bestComp = NULL;
	float bestCompD2 = 40.f * 40.f;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *cand = it.First(); cand; cand = it.Next())
	{
		if (cand == u || !IsLockableHomingHostile(cand, ownSide)) continue;
		const FVector p = cand->GetPos();
		const float rdx = p.X - origin.X, rdy = p.Y - origin.Y, rdz = p.Z - origin.Z;
		if (isfinite(maxR) && maxR > 0.f && (rdx * rdx + rdy * rdy + rdz * rdz) > maxR * maxR) continue;
		const float dx = p.X - aim.X, dy = p.Y - aim.Y, dz = p.Z - aim.Z;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (cand->GetThingType() & THING_TYPE_COMPONENT)
		{
			if (d2 < bestCompD2) { bestCompD2 = d2; bestComp = cand; }
		}
		else
		{
			if (d2 < bestHullD2) { bestHullD2 = d2; bestHull = cand; }
		}
	}
	return bestHull ? bestHull : bestComp;
}

void UpdateHomingTarget(CUnit *u, CWeapon *w, const CePlayUnitAimRayResult &ray, const FVector &aim)
{
	if (!u || !u->mAI || !w || !w->mMode || !w->mMode->mRound || !(w->mMode->mRound->mUnknown28 > 0.f)) return;
	u->mAI->mTarget = ResolveHomingTarget(u, ray, aim, w);
}

void KeepPilotedComponentOpen(CUnit *unit, bool allowSubSurfaceReactivate)
{
	if (!unit || unit->IsDying() || unit->GetLife() <= 0.f) return;
	if (!(unit->GetThingType() & THING_TYPE_COMPONENT)) return;
	CComponent *comp = (CComponent *)unit;
	// Respect mission-script Deactivate() (which leaves mActive == FALSE with mUnknown264 == FALSE)
	// except when a surfaced CSubmarine is recovering from CSubmarine::Dive().
	const bool selfClosed = (comp->mUnknown264 != 0);
	if (!comp->Active() && !selfClosed && !allowSubSurfaceReactivate) return;
	// CComponent::Move() auto-closes & deactivates pop-up mounts 2.0s after mAI->mTarget becomes NULL
	// (which happens while piloted under AI_OFF). Keep the dwell clock fresh and the mount deployed.
	comp->mUnknown268 = EVENT_MANAGER.GetTime();
	if (!comp->Active() || selfClosed)
	{
		comp->mUnknown264 = FALSE;
		comp->CUnit::Activate();
		if (comp->GetRenderThing() && comp->GetRenderThing()->GetRTMesh())
		{
			EAnimMode anim = comp->GetRenderThing()->GetRTMesh()->GetAnimModeByName("Activated");
			if (anim != AM_INVALID && comp->GetRenderAnimation() != anim)
				comp->SetAnimMode(anim, TRUE, TRUE);
		}
		comp->SetAIState(AI_OFF);
		if (comp->mUnknown168 == 1)
		{
			comp->mUnknown168 = 0;
			comp->mUnknown1E8 = 0;
			comp->mUnknown1EC = 0;
		}
	}
}

// One tick of fire. A class with free fire, where the option's gate allows it, aims at the view's target/ground point; otherwise (and for the fallback a test build can force) the held
// fire is what the first experiment did, the stock ground vehicle handler on the unit's own target.
void FireTick(CUnit *u, bool held)
{
    gAimValid = false;
	gFireState = CE_PLAYUNIT_FIRE_NONE;
	const unsigned before = TestRoundsBefore();
	const bool stockOnly = TestStockFireOnly();
	if (!stockOnly && gCamera && CePlayUnitFreeFireAllowed(FillGate(true), gLaw->freeFire, PortCeCmdMapOpen()))
	{
		if (u->GetThingType() & THING_TYPE_COMPONENT)
			KeepPilotedComponentOpen(u, false);
		if (u->mChildren.First())
		{
			const bool allowChildOpen = !gIsSubmarine ||
			                            (u->GetPos().Z <= MAP.GetWaterLevel() + 1.5f && ((CSubmarine *)u)->mDiveState != 1);
			if (allowChildOpen)
			{
				ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
				for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
					KeepPilotedComponentOpen(cr->ToRead(), gIsSubmarine);
			}
		}
		if (gOnFoot)
			SelectInfantryWeapon(u, u->mUnknown168 == 0);
		const FVector eye = (gOnFoot && gViewMode != kViewLook) ? FootAimEye(u->GetPos()) : gCamera->GetPos();
		const FVector look = gCamera->GetOrientation().GetColumnY();
		CePlayUnitAimRayResult ray;
		CastAimWorldRay(u, eye, look, *gLaw, &ray);
		FVector aim;
		bool haveAim = false;
		const bool multiMount = (gDrivenClass == CE_PLAYUNIT_CLASS_TURRET || gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT ||
		                         gDrivenClass == CE_PLAYUNIT_CLASS_NAVAL || gDrivenClass == CE_PLAYUNIT_CLASS_TANK ||
		                         gDrivenClass == CE_PLAYUNIT_CLASS_MECH);
		const bool armingOrArmed = (u->mUnknown168 == 1 || u->Unknown84() != FALSE);
		CWeapon *promotedWeapon = NULL;

		if (multiMount && !gOnFoot && !armingOrArmed && u->mWeapons.First())
		{
			// Multi-mount vehicles/turrets/ships/aircraft/mechs: evaluate every mount individually via
			// FireAimForWeapon so a ready-but-out-of-range secondary (e.g. Warspite Main Gun min 205m)
			// never masks an in-range primary (e.g. Warspite Pulse Laser), keeping reticle, HUD label, and fire aligned.
			CWeapon *bestW = NULL;
			int bestState = CE_PLAYUNIT_FIRE_NONE;
			FVector bestAim(0.f, 0.f, 0.f);
			bool bestHave = false;
#ifdef CE_VERSION
			FVector winMuzzle(0.f, 0.f, 0.f);
			bool winTooNear = false;
			float winMinRange = 0.f;
#endif
			// Seed with current weapon first so ties stay sticky on the active mount.
			if (u->mCurrentWeapon && u->mCurrentWeapon->mMode)
			{
				bestW = u->mCurrentWeapon;
				bestState = FireAimForWeapon(u, bestW, ray, *gLaw, &bestAim, &bestHave);
#ifdef CE_VERSION
				winMuzzle = gLastMuzzlePos;
				winTooNear = gAimTooNear;
				winMinRange = gAimMinRange;
#endif
			}
			ListIterator<CWeapon> wit(&u->mWeapons);
			for (CWeapon *cw = wit.First(); cw; cw = wit.Next())
			{
				if (!cw->mMode || cw == bestW) continue;
				FVector cAim(0.f, 0.f, 0.f);
				bool cHave = false;
				const int cs = FireAimForWeapon(u, cw, ray, *gLaw, &cAim, &cHave);
				if (!bestW || FireStatePriority(cs) > FireStatePriority(bestState))
				{
					bestW = cw;
					bestState = cs;
					bestAim = cAim;
					bestHave = cHave;
#ifdef CE_VERSION
					winMuzzle = gLastMuzzlePos;
					winTooNear = gAimTooNear;
					winMinRange = gAimMinRange;
#endif
				}
			}
			if (bestW)
			{
				promotedWeapon = bestW;
				u->mCurrentWeapon = bestW;
				gFireState = bestState;
				aim = bestAim;
				haveAim = bestHave;
#ifdef CE_VERSION
				gLastMuzzlePos = winMuzzle;
				gAimTooNear = winTooNear;
				gAimMinRange = winMinRange;
#endif
			}
		}
		else
		{
			CWeapon *evalW = (armingOrArmed && u->mCurrentWeapon && u->mCurrentWeapon->mMode)
				? u->mCurrentWeapon : FireWeapon(u, false);
			promotedWeapon = evalW;
			gFireState = FireAimForWeapon(u, evalW, ray, *gLaw, &aim, &haveAim);
		}

		// Child-only armed hulls (e.g. CBoat / FSV Marshall / CCarrier / CSubmarine whose guns live on attached mChildren):
		// scan ALL live active children, skipping utility repair pads whenever offensive turrets exist, and pick the
		// best fire state (READY > ARMING > RECOVERING > BLOCKED > OUT_OF_RANGE) with longest offensive reach.
		if (gFireState == CE_PLAYUNIT_FIRE_NONE && u->mChildren.First())
		{
			bool anyOffensive = false;
			int bestPrio = -1;
			float bestRange = -1.f;
			int bestState = CE_PLAYUNIT_FIRE_NONE;
			FVector bestAim(0.f, 0.f, 0.f);
			bool bestHaveAim = false;
#ifdef CE_VERSION
			FVector bestMuzzle(0.f, 0.f, 0.f);
			bool bestTooNear = false;
			float bestMinRange = 0.f;
#endif
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (!child || child->IsDying() || child->GetLife() <= 0.f || !child->Active()) continue;
				CWeapon *cw = FireWeapon(child, false);
				if (!cw || !cw->mMode) continue;
				const bool utility = IsUtilityRepairWeapon(cw);
				if (utility && anyOffensive) continue;
				FVector cAim(0.f, 0.f, 0.f);
				bool cHaveAim = false;
				const int cs = FireAimForWeapon(child, cw, ray, *gLaw, &cAim, &cHaveAim);
				if (cs == CE_PLAYUNIT_FIRE_NONE) continue;
				const int prio = FireStatePriority(cs);
				const float range = cw->mMode->mMaxRange;
				const bool upgradeFromUtility = (!utility && !anyOffensive);
				if (upgradeFromUtility || prio > bestPrio || (prio == bestPrio && range > bestRange))
				{
					if (!utility) anyOffensive = true;
					bestPrio = prio;
					bestRange = range;
					bestState = cs;
					bestAim = cAim;
					bestHaveAim = cHaveAim;
#ifdef CE_VERSION
					bestMuzzle = gLastMuzzlePos;
					bestTooNear = gAimTooNear;
					bestMinRange = gAimMinRange;
#endif
				}
			}
			if (bestState != CE_PLAYUNIT_FIRE_NONE)
			{
				gFireState = bestState;
				aim = bestAim;
				haveAim = bestHaveAim;
#ifdef CE_VERSION
				gLastMuzzlePos = bestMuzzle;
				gAimTooNear = bestTooNear;
				gAimMinRange = bestMinRange;
#endif
			}
		}

		// For artillery parabolic shots, check actual ballistic arc clearance over ridges using native weapon deflection bounds.
		if (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY && gFireState == CE_PLAYUNIT_FIRE_BLOCKED && haveAim)
		{
			CWeapon *bw = FireWeapon(u, false);
			if (bw && bw->mMode && bw->mMode->mRound)
			{
				CRoundData *rd = bw->mMode->mRound;
				FVector muzzlePos;
				WeaponMuzzle(u, bw, gLaw ? gLaw->muzzleLift : 2.f, false, &muzzlePos, NULL);
				const float mArr[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};
				const float tArr[3] = {aim.X, aim.Y, aim.Z};
				const float speed = rd->mSpeed > 1.f ? rd->mSpeed : 60.f;
				const float grav = rd->mGravity > 0.f ? rd->mGravity : 1.0f;
				const float life = rd->mLifeSpan > 0.5f ? rd->mLifeSpan : 12.f;
				float minPitch = -1.22f, maxPitch = 0.35f;
				if (WeaponBallisticBounds(bw, speed, &minPitch, &maxPitch) &&
				    CePlayUnitBallisticArcClearsRidge(mArr, tArr, speed, grav, life, MAP.GetWaterLevel(), TerrainHeight, NULL, minPitch, maxPitch, false))
				{
					const bool bwReady = (bw->ReadyToFire() != FALSE) && (u->mUnknown168 != 2) && (u->mUnknown168 != 3);
					gFireState = CePlayUnitFireStateOf(true, haveAim, CE_PLAYUNIT_RANGE_OK, true, bwReady, u->Unknown84() != FALSE, u->mUnknown168 == 1);
				}
			}
		}

		if (held && multiMount && haveAim && u->mWeapons.First())
		{
			// Multi-mount turrets, aircraft, naval ships, tanks, and mechs: honor an active arming/armed mount
			// (mUnknown168 == 1 or Unknown84() != 0) without discharge theft; otherwise fire every ready,
			// in-range mount individually via FireAimForWeapon while preserving the winning HUD mount telemetry.
			if ((u->mUnknown168 == 1 || u->Unknown84()) && u->mCurrentWeapon && u->mCurrentWeapon->mMode)
			{
				UpdateHomingTarget(u, u->mCurrentWeapon, ray, aim);
				gDriveFireKeepWeapon = true;
				DriveFire(u, aim, haveAim, gFireState, true);
				gDriveFireKeepWeapon = false;
			}
			else
			{
#ifdef CE_VERSION
				const FVector keepMuzzle = gLastMuzzlePos;
				const bool keepTooNear = gAimTooNear;
				const float keepMinRange = gAimMinRange;
#endif
				bool firedAny = false;
				ListIterator<CWeapon> weapons(&u->mWeapons);
				for (CWeapon *w = weapons.First(); w; w = weapons.Next())
				{
					if (!w->mMode || !w->ReadyToFire()) continue;
					FVector wAim = aim;
					bool wHaveAim = false;
					const int wState = FireAimForWeapon(u, w, ray, *gLaw, &wAim, &wHaveAim);
					if (!wHaveAim || !CePlayUnitFireActs(true, wState)) continue;
					u->mCurrentWeapon = w;
					UpdateHomingTarget(u, w, ray, wAim);
					gDriveFireKeepWeapon = true;
					DriveFire(u, wAim, wHaveAim, wState, true);
					gDriveFireKeepWeapon = false;
					if (FireStatePriority(wState) > FireStatePriority(gFireState))
						gFireState = wState;
					firedAny = true;
					if (u->mUnknown168 == 1 || u->Unknown84()) break;
				}
				if (!firedAny)
				{
					if (promotedWeapon) u->mCurrentWeapon = promotedWeapon;
					// Aim without discharging any out-of-range mount (if promotedWeapon is recovering, keep it locked).
					const int aimOnlyState = (gFireState == CE_PLAYUNIT_FIRE_RECOVERING) ? CE_PLAYUNIT_FIRE_OUT_OF_RANGE : gFireState;
					gDriveFireKeepWeapon = true;
					DriveFire(u, aim, haveAim, aimOnlyState, true);
					gDriveFireKeepWeapon = false;
				}
				else if (!(u->mUnknown168 == 1 || u->Unknown84()))
				{
					if (promotedWeapon) u->mCurrentWeapon = promotedWeapon;
				}
#ifdef CE_VERSION
				if (!(u->mUnknown168 == 1 || u->Unknown84()))
				{
					gLastMuzzlePos = keepMuzzle;
					gAimTooNear = keepTooNear;
					gAimMinRange = keepMinRange;
				}
#endif
			}
		}
		else
		{
			if (held && haveAim)
				UpdateHomingTarget(u, (armingOrArmed && u->mCurrentWeapon) ? u->mCurrentWeapon : FireWeapon(u, false), ray, aim);
			CWeapon *preW = gOnFoot ? u->mCurrentWeapon : NULL;
			const bool preReady = preW && preW->mMode && preW->ReadyToFire() != FALSE;
			const bool preArmed = u->Unknown84() != FALSE;
			DriveFire(u, aim, haveAim, gFireState, held);
			const bool postReady = preW && preW->mMode && preW->ReadyToFire() != FALSE;
			const bool postArmed = u->Unknown84() != FALSE;
			const bool shotDischarged = (preReady && !postReady) || (preArmed && !postArmed);
			if (held && (shotDischarged || (gFireState == CE_PLAYUNIT_FIRE_READY && gWeaponView.recoil < 0.25f)))
				CePlayUnitWeaponViewStep(&gWeaponView, 0.f, 0.f, 0.f, true);
		}

		// Aim and fire live armed child components (CCarrier defense guns, CSubmarine VLS, CThunderHead weapon arms, CWarspite/CGillM).
		if (haveAim && u->mChildren.First())
		{
			const FVector savedAim = gAimPoint;
			const bool savedValid = gAimValid;
#ifdef CE_VERSION
			const FVector savedMuzzle = gLastMuzzlePos;
			const bool savedTooNear = gAimTooNear;
			const float savedMinRange = gAimMinRange;
#endif
			// Retail CMissile (mUnknown70, e.g. Super Sub Polaris VLS) collides with other meshes including sibling
			// missiles; ripple-fire one missile tube every 0.85s so simultaneous salvoes never self-collide mid-air.
			const float nowTime = EVENT_MANAGER.GetTime();
			bool missileTubeBusy = false;
			{
				ListIterator<CActiveReader<CUnit> > mit(&u->mChildren);
				for (CActiveReader<CUnit> *cr = mit.First(); cr; cr = mit.Next())
				{
					CUnit *ch = cr->ToRead();
					if (!ch || ch->IsDying() || ch->GetLife() <= 0.f || !ch->Active()) continue;
					CWeapon *mw = FireWeapon(ch, false);
					if (mw && mw->mMode && mw->mMode->mRound && mw->mMode->mRound->mUnknown70 &&
					    (ch->Unknown84() || ch->mUnknown168 == 1))
					{
						missileTubeBusy = true;
						break;
					}
				}
			}
			bool startedNewMissileTube = false;
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (!child || child->IsDying() || child->GetLife() <= 0.f || !child->Active()) continue;
				CWeapon *cw = FireWeapon(child, false);
				if (!cw || IsUtilityRepairWeapon(cw)) continue;
				const bool isMissileTube = cw->mMode && cw->mMode->mRound && cw->mMode->mRound->mUnknown70 != FALSE;
				const bool childAlreadyArmed = child->Unknown84() != FALSE || child->mUnknown168 == 1;
				bool childHeld = held;
				if (isMissileTube && held && !childAlreadyArmed)
				{
					if (missileTubeBusy || startedNewMissileTube || nowTime < gChildMissileNextFireTime)
						childHeld = false;
				}
				FVector cAim = aim;
				bool cHaveAim = false;
				const int cState = FireAimForWeapon(child, cw, ray, *gLaw, &cAim, &cHaveAim);
				if (cHaveAim)
				{
					if (childHeld)
						UpdateHomingTarget(child, cw, ray, cAim);
					const bool preReady = cw->ReadyToFire() != FALSE;
					const bool preArmed = child->Unknown84() != FALSE;
					DriveFire(child, cAim, cHaveAim, cState, childHeld);
					if (isMissileTube && childHeld)
					{
						const bool postReady = cw->ReadyToFire() != FALSE;
						const bool postArmed = child->Unknown84() != FALSE;
						if (preReady && !postReady)
							gChildMissileNextFireTime = nowTime + 0.85f;
						else if (!preArmed && (postArmed || child->mUnknown168 == 1))
							startedNewMissileTube = true;
					}
				}
			}
			gAimPoint = savedAim;
			gAimValid = savedValid;
#ifdef CE_VERSION
			gLastMuzzlePos = savedMuzzle;
			gAimTooNear = savedTooNear;
			gAimMinRange = savedMinRange;
#endif
		}
		if (held && !gOnFoot && gFireState == CE_PLAYUNIT_FIRE_READY)
			CePlayUnitWeaponViewStep(&gWeaponView, 0.f, 0.f, 0.f, true);
		UpdateBallisticAndSpotter(u);
		TestRecordFreeFire(u, before, held, haveAim, eye, aim);
		return;
	}
	if (held && u->mAI)
	{
		// The stock ground vehicle owns a CUnitAI. Reuse its targeting/aim/arm/fire handler, not its movement driver. AI_OFF and our guide orders still own locomotion.
		// This handler applies the game's enemy, weapon-type, range, line-of-fire, aim, warm-up and burst rules; it can consume the game's RNG while this option is active.
		u->mAI->CUnitAI::FireAtTarget();
		TestRecordStockFire(u, before);
	}
}

// One tick of driving: the actions the last flush delivered become the unit's orders.

}  // namespace ce_playunit

#endif
