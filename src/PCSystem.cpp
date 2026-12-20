// PCSystem.cpp: the PC system singleton (Stuart's release has no copy; file name inferred from Group B's PC* order).
// Retail places SYSTEM (00896ca4, 4 bytes) alone in .bss directly after pcsoundmanager.obj's sNumDevices (00896ca0)
// and directly before Credits.obj's gCredits (00896ca8), with no code or dynamic initializers in that span.

#include "common.h"
#include "System.h"

CSystem		SYSTEM;
