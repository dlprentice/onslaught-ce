// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_modes.h: one registry of the CE modes that take the game over for a while (bonus levels).
// A mode begins and ends here; a begin that conflicts with an active mode is refused, and the hook table
// (ce_hooks.cpp) dispatches a handler tagged with a mode only while that mode is active. Main thread only.
// Also owns the single career baseline snapshot slot (CeCareerSnapshotOwner) so at most one career-fenced world-owner
// mode can ever hold or filter a career save snapshot at once.
#ifndef PORT_CE_MODES_H
#define PORT_CE_MODES_H

enum CeMode
{
	CE_MODE_NONE = 0,			// not a mode: a hook handler tagged with it runs whatever is active
	CE_MODE_BONUS_LEVEL = 1,	// World-owner (career-fenced)
	CE_MODE_COUNT				// 2 (< 32, fits unsigned CeModeActiveMask())
};

enum CeModeRefusal { CE_MODE_BEGUN = 0, CE_MODE_ALREADY_ACTIVE, CE_MODE_CONFLICT, CE_MODE_INVALID };

bool			CeModesCompatible(CeMode a, CeMode b);	// may a and b be active together (a pair is symmetric)
CeModeRefusal	CeModeBegin(CeMode mode);				// CE_MODE_BEGUN, or why not (nothing changes when refused)
bool			CeModeEnd(CeMode mode);					// false when it was not active; also releases its career snapshot
bool			CeModeActive(CeMode mode);				// CE_MODE_NONE is always active
unsigned		CeModeActiveMask();						// bit (1 << mode) per active mode
CeMode			CeModeConflictWith(CeMode mode);		// the first active mode a begin of `mode` would conflict with, or CE_MODE_NONE

// Single career-snapshot owner (plain byte storage, no game headers, no allocation).
// Enforces at most one whole-copy snapshot owner at a time, tied to the active career-fenced world-owner CeMode.
enum { CE_CAREER_SNAPSHOT_MAX_BYTES = 16384 };

bool			CeModeIsCareerFenced(CeMode mode);
bool			CeCareerSnapshotAcquire(CeMode owner, const void *src, unsigned size);
bool			CeCareerSnapshotRead(void *dest, unsigned size);
bool			CeCareerSnapshotRelease(CeMode owner);
bool			CeCareerSnapshotHasOwner();
CeMode			CeCareerSnapshotOwner();
unsigned		CeCareerSnapshotSize();

#endif
