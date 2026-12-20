// SpawnPoint.cpp: reconstructed from the retail respawn-point object (004e46c0..004e4a99).

#include "common.h"
#include "SpawnPoint.h"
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
#ifndef BEA_SEALED /* ce: 0359 */
#ifdef CE_VERSION
extern "C" int PortCePlayUnitInvertSides(void) __attribute__((weak));
#endif
#endif /* ce */

void CSpawnPoint::Init(CInitThing *init)	// FUNCTION: 0x004e46c0
{
	init->mInitCST.mNotSeekCollisionWithBF = THING_TYPE_EVERYTHING;
	mFlags &= ~TF_IN_MAP_WHO;
	if (MAP.Collide(init->mPos) < init->mPos.Z)
		init->mPos.Z = MAP.Collide(init->mPos);
	SUPERTYPE::Init(init);
	WORLD.GetSpawnPointNB().Add(this);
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
	mActive = TRUE;
}

void CSpawnPoint::Shutdown()	// FUNCTION: 0x004e47c0
{
	WORLD.GetSpawnPointNB().Remove(this);
	SUPERTYPE::Shutdown();
}

CBattleEngine *CSpawnPoint::SpawnBattleEngine(BOOL effects)	// FUNCTION: 0x004e47e0
{
	CBattleEngine *engine = (CBattleEngine *)SpawnThing(OID_CBattleEngine);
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
	if (engine)
	{
		engine->Init(&mInit);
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
	return engine;
}

BOOL CSpawnPoint::Available()	// FUNCTION: 0x004e49f0
{
	if (!mActive)
		return FALSE;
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

// SpawnBattleEngine reads ZERO_FVECTOR at 0083d0a0, which identifies this object's initializers.
// FUNCTION: 0x004e45d0 init:ZERO_FVECTOR
// FUNCTION: 0x004e45f0 init:ID_FMATRIX
