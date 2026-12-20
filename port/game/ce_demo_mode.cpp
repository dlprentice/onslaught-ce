// SPDX-License-Identifier: GPL-3.0-only
// Strong production definition of PortCeDemoModeActive() consumed by PortCeSimulationAllowed() in ce.cpp.
#ifdef CE_VERSION

#ifdef BEA_CE_DEMO_MODE_HOST_TEST
#include "ce_demo_mode_host_stubs.h"
#else
#include "common.h"
#include "CLIParams.h"
#endif

extern "C" int PortCeDemoModeActive(void)
{
	return (PLAYABLE_DEMO || CLIPARAMS.mAutoConfigTest || CLIPARAMS.mRecordDemo ||
	        CLIPARAMS.mPlaybackDemo || CLIPARAMS.mStressTest || CLIPARAMS.mAttractMode) ? 1 : 0;
}

#else

extern "C" int PortCeDemoModeActive(void) { return 0; }

#endif
