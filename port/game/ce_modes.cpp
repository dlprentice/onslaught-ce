// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_modes.cpp: the CE mode registry and single career-snapshot owner (ce_modes.h). Plain state, no game
// headers and no allocation, so every build compiles it and host tests drive it directly (port/tools/ce_hooks_tests.py).
#include "ce_modes.h"
#include <cstring>

namespace {
unsigned		gActive;	// bit (1 << mode) per active mode
CeMode			gSnapshotOwner = CE_MODE_NONE;
unsigned		gSnapshotSize = 0;
unsigned char	gSnapshotBytes[CE_CAREER_SNAPSHOT_MAX_BYTES];

bool Valid(CeMode mode) { return mode > CE_MODE_NONE && mode < CE_MODE_COUNT; }
}

bool CeModeIsCareerFenced(CeMode mode)
{
	return mode == CE_MODE_BONUS_LEVEL;
}

bool CeModesCompatible(CeMode a, CeMode b)
{
	return a == CE_MODE_NONE || b == CE_MODE_NONE;
}

CeMode CeModeConflictWith(CeMode mode)
{
	for (int other = CE_MODE_NONE + 1; other < CE_MODE_COUNT; other++)
		if (other != mode && (gActive & (1u << other)) && !CeModesCompatible(mode, (CeMode)other))
			return (CeMode)other;
	return CE_MODE_NONE;
}

CeModeRefusal CeModeBegin(CeMode mode)
{
	if (!Valid(mode))
		return CE_MODE_INVALID;
	if (gActive & (1u << mode))
		return CE_MODE_ALREADY_ACTIVE;
	if (CeModeConflictWith(mode) != CE_MODE_NONE)
		return CE_MODE_CONFLICT;
	gActive |= 1u << mode;
	return CE_MODE_BEGUN;
}

bool CeModeEnd(CeMode mode)
{
	if (!Valid(mode) || !(gActive & (1u << mode)))
		return false;
	if (gSnapshotOwner == mode)
	{
		gSnapshotOwner = CE_MODE_NONE;
		gSnapshotSize = 0;
	}
	gActive &= ~(1u << mode);
	return true;
}

bool CeModeActive(CeMode mode)
{
	return mode == CE_MODE_NONE || (Valid(mode) && (gActive & (1u << mode)));
}

unsigned CeModeActiveMask()
{
	return gActive;
}

bool CeCareerSnapshotAcquire(CeMode owner, const void *src, unsigned size)
{
	if (!CeModeIsCareerFenced(owner) || !CeModeActive(owner) || !src || size == 0 || size > CE_CAREER_SNAPSHOT_MAX_BYTES)
		return false;
	if (gSnapshotOwner != CE_MODE_NONE && gSnapshotOwner != owner)
		return false;
	std::memcpy(gSnapshotBytes, src, size);
	gSnapshotOwner = owner;
	gSnapshotSize = size;
	return true;
}

bool CeCareerSnapshotRead(void *dest, unsigned size)
{
	if (gSnapshotOwner == CE_MODE_NONE || !CeModeActive(gSnapshotOwner) || !dest || size == 0 || size != gSnapshotSize)
		return false;
	std::memcpy(dest, gSnapshotBytes, size);
	return true;
}

bool CeCareerSnapshotRelease(CeMode owner)
{
	if (owner == CE_MODE_NONE || gSnapshotOwner != owner)
		return false;
	gSnapshotOwner = CE_MODE_NONE;
	gSnapshotSize = 0;
	return true;
}

bool CeCareerSnapshotHasOwner()
{
	return gSnapshotOwner != CE_MODE_NONE && CeModeActive(gSnapshotOwner) && gSnapshotSize > 0;
}

CeMode CeCareerSnapshotOwner()
{
	return CeCareerSnapshotHasOwner() ? gSnapshotOwner : CE_MODE_NONE;
}

unsigned CeCareerSnapshotSize()
{
	return CeCareerSnapshotHasOwner() ? gSnapshotSize : 0u;
}
