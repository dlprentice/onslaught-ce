// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_policy.cpp: Pure O(1) capability and rule facade (ce_policy.h).
// Keeps all #ifndef CE_NETWORK_OFF checks inside this TU so game patches stay network-neutral.
#include "common.h"
#include "game.h"
#include "DXEngine.h"
#include "world.h"
#include "ce_policy.h"
#include "ce_modes.h"
extern "C" int PortCeRecordFeaturesAllowed(void) __attribute__((weak));

extern bool PortCeLayer();
extern bool PortRecording();
extern bool PortCeMenus();


namespace {

struct CeGamePolicyAccess : CGame
{
	static bool FullscreenMultiplayer()
	{
		return static_cast<const CGame &>(GAME).*(&CeGamePolicyAccess::mFullscreenMultiplayer) != FALSE;
	}
};

bool IsCustomWorldOwnerActive()
{
	return CeModeActive(CE_MODE_BONUS_LEVEL);
}

} // namespace

bool CePolicyIsPureSinglePlayerCampaign()
{
	if (!PortCeLayer())
		return !GAME.IsMultiplayer() && GAME.GetNPlayers() <= 1;
	if (GAME.IsMultiplayer() || GAME.GetNPlayers() != 1)
		return false;
	if (IsCustomWorldOwnerActive())
		return false;
	return true;
}

uint32_t CePolicyActiveToggles()
{
#ifndef CE_VERSION
	return CE_TOGGLE_NONE;
#else
	if (!PortCeLayer())
		return CE_TOGGLE_NONE;
	return CE_TOGGLE_FLIGHT;
#endif
}

bool CePolicyIsSplitViewport()
{
#ifndef CE_VERSION
	return GAME.IsMultiplayer() != FALSE;
#else
	if (!PortCeLayer())
		return GAME.IsMultiplayer() != FALSE;
	if (!GAME.IsMultiplayer())
		return false;
	if (CeGamePolicyAccess::FullscreenMultiplayer())
		return false;
	return true;
#endif
}

int CePolicyCameraSplitAspect()
{
#ifndef CE_VERSION
	return GAME.IsMultiplayer() ? 1 : 0;
#else
	return PortCeCameraSplitAspect();
#endif
}

bool CePolicyUseHalfHeightAspect()
{
	return CePolicyCameraSplitAspect() != 0;
}

bool CePolicyHudScaleEligible()
{
#ifndef CE_VERSION
	return !GAME.IsMultiplayer() && ENGINE.GetNumViewpoints() == 1;
#else
	const bool singleView = !CePolicyIsSplitViewport() && ENGINE.GetNumViewpoints() == 1;
	return singleView;
#endif
}

bool CePolicyFullDetailShading()
{
#ifndef CE_VERSION
	return !GAME.IsMultiplayer();
#else
	if (!PortCeLayer())
		return !GAME.IsMultiplayer();
	return !CePolicyIsSplitViewport();
#endif
}

int CePolicyLandscapeViewCount()
{
#ifndef CE_VERSION
	return GAME.IsMultiplayer() ? 2 : 1;
#else
	if (!PortCeLayer())
		return GAME.IsMultiplayer() ? 2 : 1;
	if (!CePolicyIsSplitViewport())
		return 1;
	int views = GAME.GetNPlayers();
	if (views < 2)
		views = 2;
	if (views > 4)
		views = 4;
	return views;
#endif
}

CeAudioListenerMode CePolicyAudioListenerMode()
{
	return CePolicyIsSplitViewport() ? CE_AUDIO_LISTENER_MULTI_VIEW : CE_AUDIO_LISTENER_SINGLE_LOCAL;
}

bool CePolicyBeIsLocalHuman(const void *be)
{
	(void)be;
	return true;
}

uint8_t CePolicyHumanControllerMask()
{
#ifndef CE_VERSION
	return GAME.IsMultiplayer() ? 0x3u : 0x1u;
#else
	if (!PortCeLayer())
		return GAME.IsMultiplayer() ? 0x3u : 0x1u;
	if (!CePolicyIsSplitViewport())
		return 0x1u;
	int views = ENGINE.GetNumViewpoints();
	if (views < 2)
		views = GAME.GetNPlayers();
	if (views <= 1)
		return 0x1u;
	if (views >= 4)
		return 0xFu;
	return static_cast<uint8_t>((1u << views) - 1u);
#endif
}

bool CePolicyAllowDualBindOnP0()
{
#ifndef CE_VERSION
	return !GAME.IsMultiplayer();
#else
	if (!PortCeLayer())
		return !GAME.IsMultiplayer();
	if (!GAME.IsMultiplayer())
		return true;
	return !CePolicyIsSplitViewport();
#endif
}

bool CePolicyRequireP2Bindings()
{
	return GAME.IsMultiplayer() != FALSE;
}

bool CePolicyAllowPause()
{
	return true;
}

bool CePolicyAllowRetry()
{
	return true;
}

int CePolicyParticleSystemCap()
{
	return GAME.IsMultiplayer() ? 12 : 8;
}

bool CePolicyUseEnhancedMorphAnims()
{
#ifndef CE_VERSION
	return false;
#else
	// Deterministic in CE_MODE_ONLINE_MATCH: never reads local ce.ini preferences.
	return PortCeLayer() && (!PortRecording() || (PortCeRecordFeaturesAllowed && PortCeRecordFeaturesAllowed()));
#endif
}

float CePolicyMorphAnimMultiplier(bool intoWalker, bool airborneTakeoff)
{
	if (!CePolicyUseEnhancedMorphAnims())
		return 1.0f;
	if (intoWalker)
		return 2.0f;
	return airborneTakeoff ? 5.0f : 2.2f;
}

CeDeathAction CePolicyDeathAction(const void *be)
{
	(void)be;
	return CE_DEATH_RETAIL;
}
