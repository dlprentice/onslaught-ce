// Start.cpp: reconstructed from the retail start-position object (004eabd0..004eb1cb); CSpawnPoint (SpawnPoint.cpp)
// is its twin.

#include "common.h"
class CStart;class CBattleEngineInitThing;	// STAND-IN (rtti-order): retail's ??_R4 order implies these type records were created in this order (an unidentified header mention); found by an RTTI-order search
#include "Start.h"
#include "BattleEngine.h"
#include "game.h"
#ifndef BEA_SEALED /* ce: 0371 */
#ifdef CE_VERSION
extern "C" void PortCeMultiBeApplyStartSlot(int *playerNumber, int retailInvert) __attribute__((weak));
extern "C" int PortCeMultiBeResolveStartAllegiance(int playerNumber, int defaultAllegiance) __attribute__((weak));
extern "C" int PortCeMultiBeSelectStartConfig(int playerNumber, int p1Config, int p2Config) __attribute__((weak));
extern "C" void PortCeMultiBeAdjustRespawnPos(int playerNumber, float *x, float *y, float *z, float *yaw, int *planeMode) __attribute__((weak));
#endif
#endif /* ce */
#include "world.h"
#include "map.h"
#include "mapwho.h"
#include "ParticleManager.h"
#ifndef BEA_SEALED /* ce: 0276 */
#include "ce_project.h"
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0359 */
#ifdef CE_VERSION
extern "C" int PortCePlayUnitInvertSides(void) __attribute__((weak));
#endif
#endif /* ce */
CStart::CStart()	// FUNCTION: 0x004eacc0
{
	mPlayerObject = NULL;
}

CStart::~CStart()	// FUNCTION: 0x004ead90
{
	WORLD.GetStartNB().Remove(this);
}

void CStart::Init(CInitThing *init)	// FUNCTION: 0x004eae10
{
	init->mInitCST.mNotSeekCollisionWithBF = THING_TYPE_EVERYTHING;
	mFlags &= ~TF_IN_MAP_WHO;
	if (MAP.Collide(init->mPos) < init->mPos.Z)
		init->mPos.Z = MAP.Collide(init->mPos);
#ifndef BEA_SEALED /* ce: 0276 */
	CStartInitThing* authoredStart = static_cast<CStartInitThing*>(init);
    if (PortCeProjectApplyPlayerStart(authoredStart->mPlayerNumber,
                                     GAME.GetFrontEndSettings()->mInvertSides != FALSE,
                                     init->mPos.X, init->mPos.Y, init->mPos.Z, authoredStart->mPlaneMode != FALSE)) {
        if (MAP.Collide(init->mPos) < init->mPos.Z)
		init->mPos.Z = MAP.Collide(init->mPos);
        authoredStart->mPlaneMode = FALSE;
    }
    SUPERTYPE::Init(init);
#else
	SUPERTYPE::Init(init);
#endif /* ce */
	WORLD.GetStartNB().Add(this);
	mPlayerNumber = ((CStartInitThing *)init)->mPlayerNumber;
	if (GAME.GetFrontEndSettings()->mInvertSides)
	{
		if (mPlayerNumber == 1)
			mPlayerNumber = 2;
		else if (mPlayerNumber == 2)
			mPlayerNumber = 1;
	}
#ifndef BEA_SEALED /* ce: 0359 */
#ifdef CE_VERSION
	if (!GAME.GetFrontEndSettings()->mInvertSides && PortCePlayUnitInvertSides && PortCePlayUnitInvertSides())
	{
		if (mPlayerNumber == 1)
			mPlayerNumber = 2;
		else if (mPlayerNumber == 2)
			mPlayerNumber = 1;
	}
#endif
#endif /* ce */
	mInit.mPos = init->mPos;
	mInit.mYaw = init->mYaw;
	mInit.mPitch = init->mPitch;
	mInit.mRoll = init->mRoll;
	mInit.mAllegiance = init->mAllegiance;
#ifndef BEA_SEALED /* ce: 0371 */
#ifdef CE_VERSION
	if (PortCeMultiBeApplyStartSlot)
	{
		int ceSlot = (int)mPlayerNumber;
		PortCeMultiBeApplyStartSlot(&ceSlot, GAME.GetFrontEndSettings()->mInvertSides ? 1 : 0);
		mPlayerNumber = ceSlot;
	}
	if (PortCeMultiBeResolveStartAllegiance)
		mInit.mAllegiance = (EAllegiance)PortCeMultiBeResolveStartAllegiance((int)mPlayerNumber, (int)mInit.mAllegiance);
#endif
#endif /* ce */
	if (mPlayerNumber == 1)
		mInit.mConfigurationId = GAME.GetFrontEndSettings()->mPlayer1Configuration;
	else
		mInit.mConfigurationId = GAME.GetFrontEndSettings()->mPlayer2Configuration;
#ifndef BEA_SEALED /* ce: 0371 */
#ifdef CE_VERSION
	if (PortCeMultiBeSelectStartConfig)
		mInit.mConfigurationId = PortCeMultiBeSelectStartConfig((int)mPlayerNumber,
			GAME.GetFrontEndSettings()->mPlayer1Configuration, GAME.GetFrontEndSettings()->mPlayer2Configuration);
#endif
#endif /* ce */
	mInit.mPlaneMode = ((CStartInitThing *)init)->mPlaneMode;
	SpawnBattleEngine(FALSE);
}

CBattleEngine *CStart::SpawnBattleEngine(BOOL effects)	// FUNCTION: 0x004eaf20
{
	mPlayerObject = (CBattleEngine *)SpawnThing(OID_CBattleEngine);
#ifndef BEA_SEALED /* ce: 0371 */
#ifdef CE_VERSION
	FVector savedPos = mInit.mPos;
	float savedYaw = mInit.mYaw;
	BOOL savedPlane = mInit.mPlaneMode;
	FVector fxPos = mPos;
	if (effects && PortCeMultiBeAdjustRespawnPos)
	{
		int planeMode = mInit.mPlaneMode ? 1 : 0;
		PortCeMultiBeAdjustRespawnPos((int)mPlayerNumber, &mInit.mPos.X, &mInit.mPos.Y, &mInit.mPos.Z, &mInit.mYaw, &planeMode);
		mInit.mPlaneMode = planeMode ? TRUE : FALSE;
		fxPos = mInit.mPos;
	}
#endif
#endif /* ce */
	if (mPlayerObject.ToRead())
	{
		mPlayerObject->Init(&mInit);
		mInit.mInitCST.Initialise();
	}
	if (effects)
	{
		CParticleEffectLink effect;
		CParticleDescriptor *descriptor;
		if (mInit.mPlaneMode)
			descriptor = PARTICLE_SET.GetPD("BE Respawn Air Effect");
		else
			descriptor = PARTICLE_SET.GetPD("BE Respawn Ground Effect");
		PARTICLE_MANAGER.AddParticle(descriptor, &effect);
#ifndef BEA_SEALED /* ce: 0371 */
#ifdef CE_VERSION
		effect.SetPos(fxPos);
#else
		effect.SetPos(mPos);
#endif
#else
		effect.SetPos(mPos);
#endif /* ce */
	}
#ifndef BEA_SEALED /* ce: 0371 */
#ifdef CE_VERSION
	mInit.mPos = savedPos;
	mInit.mYaw = savedYaw;
	mInit.mPlaneMode = savedPlane;
#endif
#endif /* ce */
	return mPlayerObject.ToRead();
}

BOOL CStart::Available()	// FUNCTION: 0x004eb130
{
	CMapWhoEntry *entry = MAP_WHO.GetFirstEntryWithinRadius(mPos, 1.0f);
	while (entry)
	{
		CThing *thing = entry->GetThing();
		if (thing && thing->IsA(THING_TYPE_UNIT) && !thing->IsA(THING_TYPE_INFANTRY | THING_TYPE_COMPONENT))
		{
#ifndef BEA_SEALED /* ce: 0096 */
			if ((thing->GetPos() - mPos).MagnitudeSqXZY() < 16.0f)
#else
			if ((thing->GetPos() - mPos).MagnitudeSq() < 16.0f)
#endif /* ce */
				return FALSE;
		}
		entry = MAP_WHO.GetNextEntryWithinRadius();
	}
	return TRUE;
}

// SpawnBattleEngine reads ZERO_FVECTOR at 0083d238, which identifies this object's initializers.
// FUNCTION: 0x004eabd0 init:ZERO_FVECTOR
// FUNCTION: 0x004eabf0 init:ID_FMATRIX
// FUNCTION: 0x004ead50 ?_GetClassName@CStart@@UAEPADXZ
// FUNCTION: 0x004ead60 ?_GetClassID@CStart@@UAEHXZ
// FUNCTION: 0x004ead70 ??_GCStart@@UAEPAXI@Z
