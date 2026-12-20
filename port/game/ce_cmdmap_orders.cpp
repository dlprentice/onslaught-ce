// SPDX-License-Identifier: GPL-3.0-only
// Commander mode: squad & unit selection, numbered groups, world ground picking,
// RTS focus-fire/point/patrol/fallback orders, and strategic pointer. Split from ce_cmdmap.cpp.
#ifdef CE_VERSION

#include "ce_cmdmap_internal.h"
#define CE_CMDMAP_STRATEGIC_TU 1

#if defined(CE_COMMANDER_TEST) && defined(__linux__)
// A test build keeps this file's own records in sections of their own, which the live view's footprint audit leaves out (ce_cmdview_audit.cpp).
#pragma clang section bss = "cecmdb" data = "cecmdd"
#endif

namespace ce_cmdmap
{

// ---- the pointer ---------------------------------------------------------------------------------------------------------------------

float WorldX(float px) { return gViewX + (px - L.mapX) / L.k; }
float WorldY(float py) { return gViewY + (py - L.mapY) / L.k; }

// The friendly squad whose box the pointer is on or nearest to (within a few boxes' reach), or -1.
int PickAt(float px, float py)
{
	int best = -1;
	float bestD = 1e30f;
	for (int i = 0; i < gCount; ++i)
	{
		const CeCmdSquad &s = gSquads[i];
		if (!s.friendly) continue;
		const float reach = BoxHalf(s) + 5.f * L.s, dx = Px(s.x) - px, dy = Py(s.y) - py, d = sqrtf(dx * dx + dy * dy);
		if (d <= reach && d < bestD) { bestD = d; best = s.ordinal; }
	}
	return best;
}

// The map's order for every picked squad. A march sends each squad to its own place round the point (ce_cmdgroup.h: a cluster kSpread apart, the farthest
// squad choosing first, the whole cluster kept inside the map), so that they do not stand on each other; Hold and Release go to each squad alone. A Fall back
// goes to each squad's own nearest safe point, which the order layer chooses: the squads that chose the same one are then given places round it the same way.
std::uint64_t gOrderNs;		// when the last accepted order was given (Ns): the view draws its line growing and its goal settling from then (M5)

// Several squads sent to one point: each to its own place round it, and true; false (each to the point itself) when they cannot be placed inside the map.
bool SpreadRound(int n, const float *sx, const float *sy, float wx, float wy, float *tx, float *ty)
{
	const float kSpread = 20.f;		// world units between two squads' places
	float gx[kCeSelMax], gy[kCeSelMax];
	int slotOf[kCeSelMax];
	if (!CeCmdSlotsInBounds(n, wx, wy, kSpread, gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1, gx, gy) || !CeCmdAssign(n, sx, sy, gx, gy, wx, wy, slotOf)) return false;
	for (int k = 0; k < n; ++k) { tx[k] = gx[slotOf[k]]; ty[k] = gy[slotOf[k]]; }
	return true;
}

bool Order(int verb, float wx, float wy, CeCmdVoiceCue voiceOverride)
{
	if (!ByOrdinal(gSelected)) { Note("Pick a squad first."); return false; }
	int ids[kCeSelMax], n = 0;
	float sx[kCeSelMax], sy[kCeSelMax], tx[kCeSelMax], ty[kCeSelMax];
	bool landOnly[kCeSelMax], anyGround = false;
	for (int i = 0; i < gSel.n && n < kCeSelMax; ++i)
		if (const CeCmdSquad *s = ByOrdinal(gSel.ids[i])) { landOnly[n] = !s->crossesWater; anyGround |= landOnly[n]; ids[n] = s->ordinal; sx[n] = s->x; sy[n] = s->y; tx[n] = wx; ty[n] = wy; ++n; }
	if (verb != CE_CMD_FALLBACK && CeCmdSpreads(verb, n)) {
		const bool dryClick = !anyGround || CeCmdMarchLand(wx, wy);
		SpreadRound(n, sx, sy, wx, wy, tx, ty);
		for (int k = 0; k < n; ++k) {
			if (landOnly[k] && (!dryClick || !CeCmdMarchLand(tx[k], ty[k]))) { tx[k] = wx; ty[k] = wy; }
		}
	}
	int given = 0, refused = 0;
	bool ok[kCeSelMax];
	const char *refusal = NULL;
	for (int k = 0; k < n; ++k)
	{
		const char *why = NULL;
		ok[k] = CeCmdIssue(ids[k], verb, tx[k], ty[k], &why);
		if (!ok[k])
		{
			++refused;
			if (!refusal) refusal = why ? why : "Refused.";
			CeCmdNote("map refused %d %d %s", ids[k], verb, why ? why : "-");
			continue;
		}
		++given;
		CeCmdNote("map order %d %d %.1f %.1f", ids[k], verb, tx[k], ty[k]);
	}
	Refresh();
	if (verb == CE_CMD_FALLBACK && CeCmdSpreads(verb, given))
	{
		// The squads that fell back to one safe point: each to its own place round it (the order layer keeps a finite point a Fall back is given).
		bool done[kCeSelMax] = {};
		for (int a = 0; a < n; ++a)
		{
			const CeCmdSquad *lead = ok[a] && !done[a] ? ByOrdinal(ids[a]) : NULL;
			if (!lead) continue;
			int members[kCeSelMax], m = 0;
			float mx[kCeSelMax], my[kCeSelMax], px[kCeSelMax], py[kCeSelMax];
			for (int b = a; b < n; ++b)
			{
				const CeCmdSquad *s = ok[b] && !done[b] ? ByOrdinal(ids[b]) : NULL;
				if (!s || s->verb != CE_CMD_FALLBACK || fabsf(s->gx - lead->gx) > 0.5f || fabsf(s->gy - lead->gy) > 0.5f) continue;
				done[b] = true;
				members[m] = ids[b]; mx[m] = sx[b]; my[m] = sy[b]; ++m;
			}
			if (m < 2 || !SpreadRound(m, mx, my, lead->gx, lead->gy, px, py)) continue;
			for (int k = 0; k < m; ++k)
				if (CeCmdIssue(members[k], CE_CMD_FALLBACK, px[k], py[k], NULL)) CeCmdNote("map order %d %d %.1f %.1f", members[k], verb, px[k], py[k]);
		}
		Refresh();
	}
	const bool already = verb == CE_CMD_RELEASE && refusal && !strcmp(refusal, "Already on its own orders.");	// Delete on squads under no order of the map's
	if (!given)
	{
		Note(already && refused > 1 ? "Already on their own orders." : refusal ? refusal : "Refused.");
		if (StrategicLive() && (verb == CE_CMD_MOVE || verb == CE_CMD_ADVANCE)) { gNoteAtX = float(MOUSE_X); gNoteAtY = float(MOUSE_Y); gNoteAtUntil = gNoteUntil; }
		return false;
	}
	gOrderNs = Ns();
	if (voiceOverride != CE_VOICE_FOLLOW && gHudFollowSquad >= 0)
	{
		for (int k = 0; k < n; ++k)
			if (ok[k] && ids[k] == gHudFollowSquad) { gHudFollowSquad = -1; break; }
	}
	if (StrategicLive())
	{
		const CeCmdVoiceCue cue = voiceOverride != CE_VOICE_NONE ? voiceOverride :
		                          verb == CE_CMD_ADVANCE ? CE_VOICE_ATTACK :
		                          verb == CE_CMD_MOVE ? CE_VOICE_MOVE :
		                          verb == CE_CMD_HOLD ? CE_VOICE_HOLD :
		                          verb == CE_CMD_FALLBACK ? CE_VOICE_FALLBACK : CE_VOICE_CANCEL;
		CeCmdVoicePlay(cue, gOrderNs);
	}
	static const char *const one[] = {"", "Moving.", "Advancing.", "Holding.", "Falling back.", "Released.", "Focusing fire.", "Patrolling.", "Packing and moving."};
	static const char *const several[] = {"", "moving", "advancing", "holding", "falling back", "released", "focusing fire", "patrolling", "packing and moving"};
	const int vi = (verb >= 0 && verb < int(sizeof(one) / sizeof(one[0]))) ? verb : 0;
	char text[112];
	if (given == 1) snprintf(text, sizeof(text), "%s", one[vi]);
	else snprintf(text, sizeof(text), "%d squads %s.", given, several[vi]);
	if (refused && !already) snprintf(text + strlen(text), sizeof(text) - strlen(text), " %s", refusal);
	Note(text);
	return true;
}

// The selection as one squad, or with one squad more or less (a Shift click), or as every squad that takes orders (Ctrl and A).
void SelectOnly(int ordinal)
{
	CeSelOnly(gSel, ordinal);
	memset(gSelHandles, 0, sizeof(gSelHandles));
	if (gSel.n > 0) gSelHandles[0] = SquadHandleOf(gSel.ids[0]);
	gSelected = CeSelLead(gSel);
	gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
	Refresh();
	CeCmdNote("map select %d", gSelected);
}

void SelectToggle(int ordinal)
{
	const int prev = CeSelFind(gSel, ordinal);
	if (prev >= 0)
	{
		CeSelRemove(gSel, ordinal);
		for (int i = prev; i < gSel.n; ++i) gSelHandles[i] = gSelHandles[i + 1];
		gSelHandles[gSel.n] = kCeEntityHandleInvalid;
	}
	else if (CeSelAdd(gSel, ordinal))
	{
		gSelHandles[gSel.n - 1] = SquadHandleOf(ordinal);
	}
	gSelected = CeSelLead(gSel);
	gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
	Refresh();
	CeCmdNote("map select %d toggle %d count %d", gSelected, ordinal, gSel.n);
}

void SelectAll()
{
	CeSelClear(gSel);
	memset(gSelHandles, 0, sizeof(gSelHandles));
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].commandable && CeSelAdd(gSel, gSquads[i].ordinal))
			gSelHandles[gSel.n - 1] = gSquads[i].handle;
	gSelected = CeSelLead(gSel);
	gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
	Refresh();
	CeCmdNote("map select all %d", gSel.n);
	char text[64];
	if (gSel.n) snprintf(text, sizeof(text), "%d squads picked.", gSel.n);
	else snprintf(text, sizeof(text), "There are no squads here to command.");
	Note(text);
}

// A digit: with Ctrl the selection is kept under it, alone it picks that group again, with Shift it adds the group to the selection.
void ClearUnitGroupSlot(int number);
int ProjectUnitGroupToSquads(int number, CeCmdSel *outSel, CeEntityHandle *outHandles);
void GroupKey(int number, bool keep, bool add)
{
	char text[64];
	if (keep)
	{
		CeGroupStore(gGroups, number, gSel);
		if (number >= 0 && number < kCeSelGroups)
		{
			memset(gGroupHandles[number], 0, sizeof(gGroupHandles[number]));
			for (int i = 0; i < gSel.n; ++i) gGroupHandles[number][i] = gSelHandles[i];
		}
		ClearUnitGroupSlot(number);
		CeCmdNote("map group %d keep %d", number, gSel.n);
		if (gSel.n) snprintf(text, sizeof(text), "Group %d: %d squad%s.", number, gSel.n, gSel.n == 1 ? "" : "s");
		else snprintf(text, sizeof(text), "Group %d cleared.", number);
		Note(text);
		return;
	}
	CeCmdSel group;
	if (!CeGroupRecall(gGroups, number, group))
	{
		CeCmdSel projected = {};
		CeEntityHandle projHandles[kCeSelMax] = {};
		const int unitGroup = ProjectUnitGroupToSquads(number, &projected, projHandles);
		if (unitGroup >= 0)
		{
			if (!add) { CeSelClear(gSel); memset(gSelHandles, 0, sizeof(gSelHandles)); }
			CeFactoryLeaveSelection();
			for (int i = 0; i < projected.n; ++i)
				if (CeSelAdd(gSel, projected.ids[i])) gSelHandles[gSel.n - 1] = projHandles[i];
			gSelected = CeSelLead(gSel);
			gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
			Refresh();
			CeCmdNote("map group %d pick %d", number, gSel.n);
			if (gSel.n) snprintf(text, sizeof(text), "Group %d: %d squad%s.", number, gSel.n, gSel.n == 1 ? "" : "s");
			else snprintf(text, sizeof(text), "Group %d has no squads left.", number);
			Note(text);
			return;
		}
		snprintf(text, sizeof(text), "Group %d is empty. Ctrl and %d keeps the squads you picked.", number, number);
		Note(text);
		return;
	}
	if (!add) { CeSelClear(gSel); memset(gSelHandles, 0, sizeof(gSelHandles)); }
	CeFactoryLeaveSelection();
	for (int i = 0; i < group.n; ++i)
	{
		const CeEntityHandle expected = (number >= 0 && number < kCeSelGroups) ? gGroupHandles[number][i] : kCeEntityHandleInvalid;
		if (CeSelAdd(gSel, group.ids[i])) gSelHandles[gSel.n - 1] = expected;
	}
	gSelected = CeSelLead(gSel);
	gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
	Refresh();
	CeCmdNote("map group %d pick %d", number, gSel.n);
	if (gSel.n) snprintf(text, sizeof(text), "Group %d: %d squad%s.", number, gSel.n, gSel.n == 1 ? "" : "s");
	else snprintf(text, sizeof(text), "Group %d has no squads left.", number);
	Note(text);
}


// CE_STRATEGIC_SLICE_2_BEGIN
UnitControl::SelectionController gUnitUi;
bool UnitHasArmedTarget() { return gUnitUi.HasArmedTarget(); }
bool gUnitGroupSaved[UnitPanel::kMaxSavedSets] = {};
void ClearUnitGroupSlot(int number) {
	const int slot = number == 0 ? 9 : number - 1;
	gUnitUi.ClearSet(slot);
	if (slot >= 0 && slot < UnitPanel::kMaxSavedSets) gUnitGroupSaved[slot] = false;
}
CeCmdUnitSnapshot gUnitNative[UnitControl::kMaxUnits];
UnitControl::UnitSnapshot gUnitRows[UnitControl::kMaxUnits];
int gUnitNativeCount = 0;
int gUnitHiddenCount = 0;
bool gUnitSnapshotComplete = false;
uint32_t gUnitSnapshotGeneration = 0, gUnitContextGeneration = 1;
CeCommandLifetimeKey gUnitFocusKeys[UnitControl::kMaxRequestKeys];
unsigned gUnitFocusCount = 0;
CeCmdPointerFence gUnitPointerFence;
bool gUnitPointerAvailable = false;
int ProjectUnitGroupToSquads(int number, CeCmdSel *outSel, CeEntityHandle *outHandles) {
	const int slot = number == 0 ? 9 : number - 1;
	if (slot < 0 || slot >= UnitPanel::kMaxSavedSets || (!gUnitUi.SetCount(slot) && !gUnitGroupSaved[slot]))
		return -1;
	Refresh();
	RefreshUnitFrame();
	if (outSel) CeSelClear(*outSel);
	if (outHandles) memset(outHandles, 0, sizeof(CeEntityHandle) * kCeSelMax);
	int count = 0;
	for (int i = 0; i < gUnitNativeCount; ++i) {
		UnitPanel::EntityKey pkey = {};
		if (!UnitControl::ToPanelKey(gUnitNative[i].key, &pkey)) continue;
		if (!gUnitUi.Panel().SelectionSetContains(slot, pkey)) continue;
		const CeCmdSquad *sq = ByOrdinal(gUnitNative[i].ordinal);
		if (sq && sq->commandable && outSel && CeSelAdd(*outSel, sq->ordinal)) {
			if (outHandles) outHandles[outSel->n - 1] = sq->handle;
			++count;
		}
	}
	return count;
}

// CE_STRATEGIC_SLICE_2_END

// CE_STRATEGIC_SLICE_4_BEGIN
bool StrategicWorldArea(float x, float y) {
    return x >= 0 && y >= 0 && x < L.w && y < L.h && !StrategicPanelAt(x,y) && !StrategicDialogueAt(x,y);
}

bool StrategicHeight(float x, float y, float* height) {
    if (!height || !std::isfinite(x) || !std::isfinite(y) || x < gBoundsX0 || y < gBoundsY0 ||
        x >= gBoundsX1 || y >= gBoundsY1 || x < 0 || y < 0 ||
        x >= float(MAP.mGridWidth - 1) || y >= float(MAP.mGridHeight - 1)) return false;
    const float h = MAP.Collide(FVector(x, y, 0));
    if (!std::isfinite(h)) return false;
    *height = h; return true;
}

bool IsDryGroundPoint(float x, float y) {
    float h = 0.f;
    return StrategicHeight(x, y, &h) && h < MAP.GetWaterLevel();
}

// Compute initial battle-facing yaw from (fx, fy) toward the visible enemy centroid (or dry-land
// centroid when no enemy is visible yet). In FMatrix::MakeRotationYawF, forward (0, 1, 0) maps to
// (-sinf(yaw), cosf(yaw), 0), so yaw = atan2f(-dx, dy) aims directly along (dx, dy).
bool ComputeStrategicInitialYaw(float fx, float fy, float* outYaw) {
    if (!outYaw) return false;
    double exSum = 0.0, eySum = 0.0;
    int enemyCount = 0;
    for (int i = 0; i < gCount; ++i) {
        if (gSquads[i].friendly || !gSquads[i].visible || gSquads[i].members <= 0) continue;
        exSum += double(gSquads[i].x);
        eySum += double(gSquads[i].y);
        ++enemyCount;
    }
    if (enemyCount > 0) {
        const float dx = float(exSum / double(enemyCount)) - fx;
        const float dy = float(eySum / double(enemyCount)) - fy;
        if (dx * dx + dy * dy > 1.f) { *outYaw = atan2f(-dx, dy); return true; }
    }
    if (gBoundsX1 > gBoundsX0 && gBoundsY1 > gBoundsY0) {
        const int kSamples = 24;
        const float cellX = (gBoundsX1 - gBoundsX0) / float(kSamples);
        const float cellY = (gBoundsY1 - gBoundsY0) / float(kSamples);
        double lxSum = 0.0, lySum = 0.0;
        int dryCount = 0;
        for (int j = 0; j < kSamples; ++j) {
            const float wy = gBoundsY0 + (float(j) + 0.5f) * cellY;
            for (int i = 0; i < kSamples; ++i) {
                const float wx = gBoundsX0 + (float(i) + 0.5f) * cellX;
                if (IsDryGroundPoint(wx, wy)) { lxSum += double(wx); lySum += double(wy); ++dryCount; }
            }
        }
        if (dryCount > 0) {
            const float dx = float(lxSum / double(dryCount)) - fx;
            const float dy = float(lySum / double(dryCount)) - fy;
            if (dx * dx + dy * dy > 1.f) { *outYaw = atan2f(-dx, dy); return true; }
        }
    }
    return false;
}

void StartStrategicFocus(const CeCmdSquad &squad) {
    gFocusTrip.squad = squad.ordinal;
    gFocusTrip.squadHandle = squad.handle;
    gFocusTrip.fromX = gViewX + gViewSpan * 0.5f;
    gFocusTrip.fromY = gViewY + gViewSpan * 0.5f;
    gFocusTrip.fromZ = gStrategicFocusZ;
    gFocusTrip.start = Ns();
}

void StepStrategicFocus(const CeCommanderCameraInput &input, float &centreX, float &centreY) {
    if (gFocusTrip.squad < 0) return;
    const CeCmdSquad *squad = ByOrdinal(gFocusTrip.squad);
    CeFactoryView factory;
    const bool focusFactory = gFocusTrip.squad == kFactoryFocus && CeFactoryRead(factory) && factory.selected;
    CeCmdStructureView focusStructData = {};
    bool focusStruct = false;
    if (gFocusTrip.squad == kStructureFocus && gStructFocusHandle != kCeEntityHandleInvalid) {
        CeCmdStructureView allStructs[kCeMaxStructures];
        const int nStructs = CeCmdStructureList(allStructs, kCeMaxStructures);
        for (int i = 0; i < nStructs; ++i)
            if (static_cast<CeEntityHandle>(allStructs[i].thingNumber) == gStructFocusHandle) { focusStructData = allStructs[i]; focusStruct = true; break; }
    }
    float unitX = 0, unitY = 0;
    const bool focusUnit = gFocusTrip.squad == kUnitFocus && UnitFocusPosition(&unitX, &unitY);
    if (input.pan_horizontal || input.pan_vertical || input.orbit_horizontal || input.orbit_vertical || input.zoom ||
        (!focusFactory && !focusUnit && !focusStruct && (gSelected != gFocusTrip.squad || !squad || !SquadHandleMatches(squad, gFocusTrip.squadHandle) || !squad->friendly || !squad->members))) {
        gFocusTrip.squad = -1;
        gFocusTrip.squadHandle = kCeEntityHandleInvalid;
        return;
    }
    const float targetX = focusUnit ? unitX : focusStruct ? focusStructData.x : focusFactory ? factory.x : squad->x;
    const float targetY = focusUnit ? unitY : focusStruct ? focusStructData.y : focusFactory ? factory.y : squad->y;
    const float phase = static_cast<float>((std::min)(1.0, SecondsBetween(gFocusTrip.start, Ns()) / 0.32));
    const float ease = phase * phase * (3.f - 2.f * phase);
    float height;
    if (!StrategicHeight(targetX, targetY, &height)) height = gFocusTrip.fromZ;
    centreX = gFocusTrip.fromX + (targetX - gFocusTrip.fromX) * ease;
    centreY = gFocusTrip.fromY + (targetY - gFocusTrip.fromY) * ease;
    gStrategicFocusZ = gFocusTrip.fromZ + (height - gFocusTrip.fromZ) * ease;
    if (phase >= 1.f) { gFocusTrip.squad = -1; gFocusTrip.squadHandle = kCeEntityHandleInvalid; }
}

bool StrategicPixel(const CeWorldViewSample& view, float x, float y, CeViewPoint* pixel) {
    float height;
    if (!StrategicHeight(x, y, &height)) return false;
    const CeViewPoint world = {x, y, height};
    return CeViewProject(view.view, view.projection, view.viewport, world, pixel);
}

// Keep a live order readable when its destination leaves the picture. Only the
// visible squad's forward segment can supply a bearing; never mirror a point
// behind the camera onto the opposite side of the screen.
bool StrategicRouteBearing(const CeWorldViewSample &view, const CeCmdSquad &squad,
                          const CeViewPoint &from, float t, CeViewPoint &tip) {
    if (!StrategicWorldArea(from.x, from.y)) return false;
    const float arm = 8.0f * t;
    const float inset = 3.0f + arm;
    const float left = inset, right = L.w - inset;
    const float top = 32.0f * L.s + inset, bottom = L.h - 42.0f * L.s - inset;
    if (from.x < left || from.x > right || from.y < top || from.y > bottom) return false;
    float firstZ, lastZ;
    if (!StrategicHeight(squad.x, squad.y, &firstZ) ||
        !StrategicHeight(squad.gx, squad.gy, &lastZ)) return false;
    float low = 0, high = 1;
    tip = from;
    for (int step = 0; step < 14; ++step) {
        const float f = (low + high) * 0.5f;
        const CeViewPoint p = {squad.x + (squad.gx - squad.x) * f,
                               squad.y + (squad.gy - squad.y) * f,
                               firstZ + (lastZ - firstZ) * f};
        CeViewPoint out;
        if (CeViewProject(view.view, view.projection, view.viewport, p, &out) &&
            out.x >= left && out.x <= right && out.y >= top && out.y <= bottom) {
            low = f;
            tip = out;
        } else high = f;
    }
    // A depth boundary with no nearby screen edge is not an off-screen bearing.
    const float edgeTolerance = 2.0f * t;
    if (tip.x > left + edgeTolerance && tip.x < right - edgeTolerance &&
        tip.y > top + edgeTolerance && tip.y < bottom - edgeTolerance) return false;
    const float dx = tip.x - from.x, dy = tip.y - from.y;
    return dx*dx + dy*dy >= (4.0f * arm) * (4.0f * arm);
}

void DrawRouteArrow(const CeViewPoint &from, const CeViewPoint &tip, float t) {
    const float dx = tip.x - from.x, dy = tip.y - from.y;
    const float len = sqrtf(dx*dx + dy*dy);
    if (!(len > 0)) return;
    const float ux = dx / len, uy = dy / len, wing = 4.5f * t, back = 7.0f * t;
    Dots(from.x, from.y, tip.x - ux * back, tip.y - uy * back, t, kOrderLine);
    // Short solid strokes read as an open arrowhead, unlike the square goal pin.
    const int steps = int(ceilf(back));
    for (int side = -1; side <= 1; side += 2) {
        for (int j = 0; j <= steps; ++j) {
            if (side == 1 && j == 0) continue;
            const float f = float(j) / float(steps);
            const float x = tip.x + (-ux * back - side * uy * wing) * f;
            const float y = tip.y + (-uy * back + side * ux * wing) * f;
            Box(floorf(x + 0.5f), floorf(y + 0.5f), t, t, kOrderLine);
        }
    }
}


bool StrategicClipAxis(double start, double delta, double lo, double hi, double* first, double* last) {
    if (std::fabs(delta) < 1e-12) return start >= lo && start <= hi;
    double a = (lo - start) / delta, b = (hi - start) / delta;
    if (a > b) { const double swap = a; a = b; b = swap; }
    *first = (std::max)(*first, a); *last = (std::min)(*last, b);
    return *first <= *last;
}

// Intersect the rendered forward ray with the real heightfield. Limit sampling
// to the map rectangle; reject sky, missing/stale views and below-ground starts.
// The first sampled crossing is refined, never guessed from a flat pilot plane.
// This is ground picking, not arbitrary structure/mesh collision.
bool StrategicGround(const CeWorldViewSample& view, float px, float py, CeViewPoint* hit) {
    CeViewPoint nearPoint, farPoint;
    if (!hit || !CeViewRay(view.view, view.projection, view.viewport, px, py, &nearPoint, &farPoint)) return false;
    const double dx = double(farPoint.x) - nearPoint.x, dy = double(farPoint.y) - nearPoint.y,
                 dz = double(farPoint.z) - nearPoint.z;
    double first = 0, last = 1;
    const double hiX = (std::min)(double(gBoundsX1) - .001, double(MAP.mGridWidth - 1) - .001);
    const double hiY = (std::min)(double(gBoundsY1) - .001, double(MAP.mGridHeight - 1) - .001);
    if (!StrategicClipAxis(nearPoint.x, dx, (std::max)(0.0, double(gBoundsX0)), hiX, &first, &last) ||
        !StrategicClipAxis(nearPoint.y, dy, (std::max)(0.0, double(gBoundsY0)), hiY, &first, &last)) return false;
    auto gap = [&](double t, double* difference) {
        const float x = float(nearPoint.x + dx * t), y = float(nearPoint.y + dy * t);
        float height;
        if (!StrategicHeight(x, y, &height)) return false;
        *difference = nearPoint.z + dz * t - height;
        return std::isfinite(*difference);
    };
    double previousGap;
    if (!gap(first, &previousGap) || previousGap >= 0) return false;
    const double span = (std::max)(std::fabs(dx), std::fabs(dy)) * (last - first);
    const int steps = (std::min)(1024, (std::max)(2, int(std::ceil(span))));
    double previous = first;
    for (int i = 1; i <= steps; ++i) {
        const double t = first + (last - first) * double(i) / steps;
        double difference;
        if (!gap(t, &difference)) return false;
        if (difference >= 0) {
            double lo = previous, hi = t;
            for (int n = 0; n < 18; ++n) {
                const double mid = (lo + hi) * .5;
                if (!gap(mid, &difference)) return false;
                if (difference >= 0) hi = mid; else lo = mid;
            }
            CeViewPoint point = {float(nearPoint.x + dx * hi), float(nearPoint.y + dy * hi), 0};
            if (!StrategicHeight(point.x, point.y, &point.z)) return false;
            *hit = point; return true;
        }
        previous = t;
    }
    return false;
}

// The panel owns intent and exact keys; only these native callbacks issue orders.

bool UnitRequestHas(const UnitControl::Request* request, const CeCommandLifetimeKey& key) {
    if (!request) return gUnitUi.IsSelected(key);
    for (unsigned i = 0; i < request->key_count; ++i)
        if (UnitControl::SameKey(request->keys[i], key)) return true;
    return false;
}

bool UnitWholeSquad(int ordinal, const UnitControl::Request* request) {
    const CeCmdSquad* squad = ByOrdinal(ordinal);
    if (!gUnitSnapshotComplete || !squad || !squad->commandable || squad->members <= 0) return false;
    int members = 0;
    for (int i = 0; i < gUnitNativeCount; ++i) {
        const CeCmdUnitSnapshot& unit = gUnitNative[i];
        if (unit.ordinal != ordinal) continue;
        if (!unit.commandable || !UnitRequestHas(request, unit.key)) return false;
        ++members;
    }
    // A filtered, missing, transferred or new native member cannot be ordered
    // merely because all of an older UI selection is still present.
    return members == squad->members;
}

bool UnitCanTake(CUnit* unit, int number, void* user) {
    UnitTakeContext* context = static_cast<UnitTakeContext*>(user);
    return CePlayUnitCanTakeSelection(CePlayUnitSelectionWorld(), unit, number, &context->reason);
}
bool UnitTake(CUnit* unit, int number, void* user) {
    UnitTakeContext* context = static_cast<UnitTakeContext*>(user);
    return CePlayUnitTakeSelection(CePlayUnitSelectionWorld(), unit, number, &context->reason);
}

UnitPanel::TextSize UnitMeasure(void*, const char* text, float scale) {
    return {TextWidth(text, scale), (L.s > 0.f ? LineHeight() / L.s : CeCmdViewTextHeight()) * scale};
}

void RefreshUnitFrame() {
    bool collectedAll = false;
    const int rawCount = CeCmdUnitCollect(gUnitNative, UnitControl::kMaxUnits, &collectedAll);
    // Count live friendly/total units via the order layer (wrap-safe via live pointers)
    // so overflow beyond collector or panel limits reports accurate "+N hidden" without
    // freezing Commander picking or orders.
    int liveFriendly = 0, liveTotal = 0;
    const void* framePilot = NULL;
    const int pilotAlleg = PilotAllegiance(&framePilot);
    CeCmdCountLiveUnits(pilotAlleg, &liveFriendly, &liveTotal);
    // Prioritize units (selected -> player faction -> nearest to camera focus) into bounded slice.
    gUnitHiddenCount = 0;
    if (rawCount > 0) {
        static UnitControl::PrioritizeCandidate candidates[UnitControl::kMaxUnits];
        static int ordered[UnitControl::kMaxUnits];
        static CeCmdUnitSnapshot reordered[UnitControl::kMaxUnits];
        const float focusX = gViewX + gViewSpan * 0.5f;
        const float focusY = gViewY + gViewSpan * 0.5f;
        for (int i = 0; i < rawCount; ++i) {
            const CeCmdUnitSnapshot& u = gUnitNative[i];
            const CeCmdSquad* sq = ByOrdinal(u.ordinal);
            const float dx = u.position[0] - focusX;
            const float dy = u.position[1] - focusY;
            candidates[i].source_index = i;
            candidates[i].selected = gUnitUi.IsSelected(u.key) || (sq && sq->selected);
            candidates[i].player_faction = u.friendly;
            candidates[i].dist_sq = dx * dx + dy * dy;
        }
        int droppedHere = 0;
        const int kept = UnitControl::PrioritizeUnits(candidates, rawCount, UnitControl::kMaxUnits, ordered, &droppedHere);
        for (int i = 0; i < kept; ++i) reordered[i] = gUnitNative[ordered[i]];
        for (int i = 0; i < kept; ++i) gUnitNative[i] = reordered[i];
        gUnitNativeCount = kept;
        gUnitHiddenCount = droppedHere;
    } else {
        gUnitNativeCount = 0;
    }
    if (!collectedAll && gUnitNativeCount > 0) {
        const int extraHidden = liveFriendly > gUnitNativeCount ? (liveFriendly - gUnitNativeCount)
                              : (liveTotal > gUnitNativeCount ? (liveTotal - gUnitNativeCount) : 1);
        if (extraHidden > gUnitHiddenCount) gUnitHiddenCount = extraHidden;
    }
    // Capacity truncation no longer locks out picking/orders: keep the prioritized live slice usable.
    gUnitSnapshotComplete = collectedAll || (gUnitNativeCount > 0 && CeCmdUnitOrdersEligible());
    unsigned markCount = 0;
    const CeCmdViewUnitMark* marks = CeCmdViewUnitMarks(markCount);
    for (int i = 0; i < gUnitNativeCount; ++i) {
        const CeCmdUnitSnapshot& native = gUnitNative[i];
        UnitControl::UnitSnapshot& row = gUnitRows[i];
        row = UnitControl::UnitSnapshot{};
        row.key = native.key;
        UnitControl::UnitFacts& facts = row.facts;
        facts.kind = UnitPanel::EntityKind::Unit;
        facts.relation = native.friendly ? UnitPanel::TeamRelation::Friendly : UnitPanel::TeamRelation::Unknown;
        facts.control = native.commandable ? UnitPanel::ControlOwner::CommandAI :
            native.scripted ? UnitPanel::ControlOwner::Scripted : UnitPanel::ControlOwner::IndependentAI;
        facts.availability = UnitPanel::Availability::Available;
        facts.selectable = native.friendly;
        facts.capabilities = UnitPanel::ActionBit(UnitPanel::Action::Focus);
        const CeCmdSquad* squad = ByOrdinal(native.ordinal);
        const bool deploys = native.deploys || (squad && squad->deploys) || strstr(native.name, "Artillery") != NULL;
        const bool mobile = native.groundPoint || native.airUnit || native.navalUnit;
        if (native.commandable && mobile) {
            facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::Hold) |
                UnitPanel::ActionBit(UnitPanel::Action::Move);
            if (!deploys)
                facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::Advance) |
                    UnitPanel::ActionBit(UnitPanel::Action::FallBack);
        } else if (native.commandable && native.turretUnit) {
            facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::Hold);
        }
        if (native.orderOwned) facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::ReturnToAI);
        if (squad && UnitWholeSquad(native.ordinal)) {
            facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::Hold) |
                UnitPanel::ActionBit(UnitPanel::Action::Move);
            if (!squad->deploys)
                facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::Advance) |
                    UnitPanel::ActionBit(UnitPanel::Action::FallBack);
            if (squad->verb != CE_CMD_NONE)
                facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::ReturnToAI);
        }
        if (gUnitUi.SelectionCount() == 1 && gUnitUi.IsSelected(native.key)) {
            UnitTakeContext take = {};
            if (CeCmdUnitVisit(native.key, UnitCanTake, &take))
                facts.capabilities |= UnitPanel::ActionBit(UnitPanel::Action::TakeControl);
        }
        UnitPanel::EntityKey squadKey = {};
        if (native.squadKey.generation == 0 && native.ordinal < 0) {
            facts.squad.present = false;
        } else if (!UnitControl::ToPanelKey(native.squadKey, &squadKey)) {
            gUnitSnapshotComplete = false;
        } else {
            facts.squad.present = true;
            facts.squad.squad_id = squadKey.id;
            facts.squad.squad_generation = squadKey.generation;
            facts.squad.has_member_count = native.members >= 0 && native.members <= 65535;
            facts.squad.member_count = facts.squad.has_member_count ? uint16_t(native.members) : 0;
            snprintf(facts.squad.name, sizeof(facts.squad.name), "Squad %d", native.ordinal + 1);
        }
        snprintf(facts.name, sizeof(facts.name), "%s", native.name);
        bool projectedMark = false;
        for (unsigned m = 0; m < markCount; ++m) {
            if (!UnitControl::SameKey(marks[m].key, native.key)) continue;
            row.screen = {marks[m].x, marks[m].y, marks[m].radius + 4.f * L.s,
                marks[m].x >= 0 && marks[m].x < L.w && marks[m].y >= 30.f * L.s &&
                marks[m].y < StrategicUiBottom() && !StrategicDialogueAt(marks[m].x, marks[m].y) &&
                !StrategicPanelAt(marks[m].x, marks[m].y)};
            projectedMark = true;
            break;
        }
        if (!projectedMark) {
            CeWorldViewSample uView;
            CeViewPoint pt = {};
            const CeViewPoint worldPt = {native.position[0], native.position[1], native.position[2]};
            if (StrategicViewRead(&uView) &&
                CeViewProject(uView.view, uView.projection, uView.viewport, worldPt, &pt) &&
                pt.x >= 0 && pt.x < L.w && pt.y >= 30.f * L.s &&
                pt.y < StrategicUiBottom() && !StrategicDialogueAt(pt.x, pt.y) &&
                !StrategicPanelAt(pt.x, pt.y)) {
                row.screen = {pt.x, pt.y, 14.f * L.s, true};
            }
        }
    }
    UnitControl::Frame frame = {};
    frame.world = CeCmdUnitWorld();
    frame.snapshot_generation = ++gUnitSnapshotGeneration;
    frame.context_generation = gUnitContextGeneration;
    frame.targeted_actions = UnitPanel::ActionBit(UnitPanel::Action::Move) | UnitPanel::ActionBit(UnitPanel::Action::Advance);
    frame.complete = gUnitSnapshotComplete && StrategicUiReady() && gUnitPointerAvailable && !gDown[DIK_F1];
    frame.units = gUnitRows;
    frame.unit_count = gUnitNativeCount;
    gUnitUi.BeginFrame(frame);
    gUnitUi.SetDragThreshold(kBoxSlack * L.s);
    // The unified bottom Forseti RTS bar owns all panel/card hit-testing; keep the legacy
    // UnitPanel layout empty so invisible legacy buttons never intercept battlefield drag releases.
    UnitPanel::LayoutInput layout = {};
    layout.scale = L.s;
    layout.safe = {0.f, 0.f, 0.f, 0.f};
    layout.measure = UnitMeasure;
    gUnitUi.UpdateLayout(layout);
}

bool UnitPanelAt(float x, float y) {
    const UnitPanel::PanelLayout& layout = gUnitUi.Panel().Layout();
    return layout.visible && x >= layout.panel.x && x < layout.panel.x + layout.panel.w &&
        y >= layout.panel.y && y < layout.panel.y + layout.panel.h;
}

bool UnitFocusPosition(float* x, float* y) {
    static CeCmdUnitSnapshot current[UnitControl::kMaxUnits];
    bool complete = false;
    const int count = CeCmdUnitCollect(current, UnitControl::kMaxUnits, &complete);
    if ((!complete && count == 0) || !gUnitFocusCount) return false;
    double totalX = 0, totalY = 0;
    for (unsigned k = 0; k < gUnitFocusCount; ++k) {
        bool found = false;
        if (!gUnitUi.IsSelected(gUnitFocusKeys[k])) return false;
        for (int i = 0; i < count; ++i) {
            if (!UnitControl::SameKey(current[i].key, gUnitFocusKeys[k])) continue;
            totalX += current[i].position[0]; totalY += current[i].position[1]; found = true; break;
        }
        if (!found) return false;
    }
    *x = float(totalX / gUnitFocusCount); *y = float(totalY / gUnitFocusCount);
    return std::isfinite(*x) && std::isfinite(*y);
}

// A refusal of a click on the battlefield, shown beside the pointer where the click was.
void NoteHere(const char* text, float x, float y) {
    Note(text);
    gNoteAtX = x; gNoteAtY = y; gNoteAtUntil = gNoteUntil;
}

bool DispatchUnitRequest(const UnitControl::Request& request) {
    if (!StrategicCanAct() || !CeCmdUnitOrdersEligible() || request.world != CeCmdUnitWorld() ||
        request.context_generation != gUnitContextGeneration ||
        request.selection_revision != gUnitUi.Panel().SelectionRevision() || !request.key_count ||
        request.key_count > UnitControl::kMaxRequestKeys) { Note("Unit command is no longer available."); return false; }
    if (request.has_point && (!std::isfinite(request.point.x) || !std::isfinite(request.point.y) || !std::isfinite(request.point.z))) {
        Note("Point at the ground."); return false;
    }
    // Refresh both native cohort membership and each unit's lifetime before any
    // command. Every low-level dispatch below resolves its key again as well.
    Refresh();
    RefreshUnitFrame();
    if (!gUnitSnapshotComplete || !gUnitUi.FrameUsable() || request.world != CeCmdUnitWorld() ||
        request.selection_revision != gUnitUi.Panel().SelectionRevision()) {
        Note("Unit selection is unavailable. No order issued."); return false;
    }
    if (request.action == UnitPanel::Action::TakeControl) {
        if (request.key_count != 1 || request.selected_count != 1) return false;
        UnitTakeContext take = {};
        if (!CeCmdUnitVisit(request.keys[0], UnitCanTake, &take)) {
            Note(take.reason ? take.reason : "Unit is no longer available."); return false;
        }
        Close();
        if (!PortCeCmdMapOpen() && CeCmdUnitVisit(request.keys[0], UnitTake, &take)) return true;
        Note(take.reason ? take.reason : "Unit control is no longer available.");
        return false;
    }
    if (request.action == UnitPanel::Action::Focus) {
        gUnitFocusCount = request.key_count;
        for (unsigned i = 0; i < request.key_count; ++i) gUnitFocusKeys[i] = request.keys[i];
        float x, y;
        if (!UnitFocusPosition(&x, &y)) { gUnitFocusCount = 0; return false; }
        gFocusTrip.squad = kUnitFocus;
        gFocusTrip.fromX = gViewX + gViewSpan * .5f;
        gFocusTrip.fromY = gViewY + gViewSpan * .5f;
        gFocusTrip.fromZ = gStrategicFocusZ;
        gFocusTrip.start = Ns();
        return true;
    }
    int applied = 0, refused = 0, units = 0;      // units: the selected units whose order (their own or their squad's) was taken
    const char* refusalWhy = NULL;
    int issued[UnitControl::kMaxRequestKeys], issuedCount = 0;
    bool issuedOk[UnitControl::kMaxRequestKeys] = {};
    for (unsigned i = 0; i < request.key_count; ++i) {
        if (!StrategicCanAct() || !CeCmdUnitOrdersEligible() || request.world != CeCmdUnitWorld() ||
            request.context_generation != gUnitContextGeneration ||
            request.selection_revision != gUnitUi.Panel().SelectionRevision()) { ++refused; break; }
        const CeCommandLifetimeKey& key = request.keys[i];
        const CeCmdUnitSnapshot* native = NULL;
        for (int n = 0; n < gUnitNativeCount; ++n)
            if (UnitControl::SameKey(gUnitNative[n].key, key)) { native = &gUnitNative[n]; break; }
        if (!native || !native->commandable) { ++refused; continue; }
        const CeCmdSquad* squad = ByOrdinal(native->ordinal);
        const bool deploys = (squad && squad->deploys) || strstr(native->name, "Artillery") != NULL;
        const bool whole = UnitWholeSquad(native->ordinal, &request);
        const bool squadAction = request.action == UnitPanel::Action::Advance ||
            request.action == UnitPanel::Action::FallBack ||
            (whole && (request.action == UnitPanel::Action::Move || request.action == UnitPanel::Action::Hold)) ||
            (request.action == UnitPanel::Action::ReturnToAI && whole && squad && squad->verb != CE_CMD_NONE);
        if (squadAction) {
            bool already = false;
            for (int n = 0; n < issuedCount; ++n) if (issued[n] == native->ordinal) { already = true; if (issuedOk[n]) ++units; }
            if (already) continue;
            issuedOk[issuedCount] = false;
            issued[issuedCount++] = native->ordinal;
            if (!whole || !squad || ((request.action == UnitPanel::Action::Advance || request.action == UnitPanel::Action::Move) && !request.has_point)) { ++refused; continue; }
            const int ordinal = native->ordinal;
            const int verb = request.action == UnitPanel::Action::Move ? CE_CMD_MOVE :
                request.action == UnitPanel::Action::Hold ? CE_CMD_HOLD :
                request.action == UnitPanel::Action::Advance ? CE_CMD_ADVANCE :
                request.action == UnitPanel::Action::FallBack ? CE_CMD_FALLBACK : CE_CMD_RELEASE;
            // An earlier native callback may change another cohort or the world.
            Refresh(); RefreshUnitFrame();
            if (!StrategicCanAct() || request.world != CeCmdUnitWorld() || !CeCmdUnitOrdersEligible() ||
                !gUnitUi.FrameUsable() || request.context_generation != gUnitContextGeneration ||
                request.selection_revision != gUnitUi.Panel().SelectionRevision() ||
                !UnitWholeSquad(ordinal, &request)) { ++refused; continue; }
            const char* why = NULL;
            if (CeCmdIssue(ordinal, verb, request.point.x, request.point.y, &why)) {
                ++applied; ++units; issuedOk[issuedCount - 1] = true;
            } else {
                ++refused;
                if (!refusalWhy && why) refusalWhy = why;
            }
            continue;
        }
        bool accepted = false;
        if (request.action == UnitPanel::Action::Move && request.has_point) {
            if (deploys) { if (!refusalWhy) refusalWhy = "Artillery can only hold."; }
            else accepted = CeCmdUnitMove(key, request.point.x, request.point.y);
        }
        else if (request.action == UnitPanel::Action::Hold) accepted = CeCmdUnitHold(key);
        else if (request.action == UnitPanel::Action::ReturnToAI) accepted = CeCmdUnitReturnAI(key);
        if (accepted) {
            ++applied; ++units;
        } else ++refused;
    }
    // A failed callback may have superseded an earlier order; display the
    // observed current owner, never an optimistic request result.
    Refresh(); RefreshUnitFrame();
    // What happened, in the player's words: "9 units moving.", not how many commands were accepted.
    const char* doing = request.action == UnitPanel::Action::Move ? "moving" : request.action == UnitPanel::Action::Hold ? "holding" :
        request.action == UnitPanel::Action::Advance ? "advancing" : request.action == UnitPanel::Action::FallBack ? "falling back" :
        request.action == UnitPanel::Action::ReturnToAI ? "back on their own orders" : "ordered";
    char message[96];
    if (!applied) { Note(refusalWhy ? refusalWhy : "No selected unit can take that order."); return false; }
    if (units == 1) snprintf(message, sizeof(message), "1 unit %s.", doing);
    else snprintf(message, sizeof(message), "%d units %s.", units, doing);
    if (refused) snprintf(message + strlen(message), sizeof(message) - strlen(message), " %d could not.", refused);
    Note(message);
    return true;
}

bool DrainUnitRequest() {
    UnitControl::Request request = {};
    if (!gUnitUi.TakeRequest(&request) || !DispatchUnitRequest(request)) return false;
    if (request.action != UnitPanel::Action::Focus && request.action != UnitPanel::Action::TakeControl) {
        gOrderNs = Ns();
        gHudFollowSquad = -1;
    }
    return true;
}

bool UnitTargetAt(float x, float y, uint64_t targetToken) {
    CeWorldViewSample view;
    CeViewPoint target;
    if (!StrategicWorldArea(x, y) || !StrategicViewRead(&view) || !StrategicGround(view, x, y, &target)) {
        NoteHere("Point at the ground.", x, y); return false;
    }
    UnitControl::Request request = {};
    if (gUnitUi.SubmitTarget(targetToken, {target.x, target.y, target.z}, &request) == UnitControl::TargetStatus::Submitted &&
        DispatchUnitRequest(request)) {
        gOrderNs = Ns();
        gHudFollowSquad = -1;
        return true;
    }
    return false;
}

bool UnitAction(UnitPanel::Action action) {
    const UnitControl::ArmStatus status = gUnitUi.ArmAction(action);
    if (status == UnitControl::ArmStatus::Queued) return DrainUnitRequest();
    else if (status == UnitControl::ArmStatus::Armed) Note("Choose a point on the ground.");
    else Note("That action is unavailable for this selection.");
    return false;
}

// A ring on the ground round a world point (x, y at height z), r world units across its radius: what is selected and where an order goes stand on the
// battlefield, not in the window. Drawn in pieces; a piece with an end off the picture or under a panel is left out.
void GroundRing(const CeWorldViewSample& view, float x, float y, float z, float r, float t, DWORD colour) {
    const int n = 28; CeViewPoint prev = {}; bool have = false;
    for (int i = 0; i <= n; ++i) {
        const float a = 6.2831853f * float(i) / float(n);
        CeViewPoint p = {};
        const CeViewPoint world = {x + r * cosf(a), y + r * sinf(a), z};
        const bool ok = CeViewProject(view.view, view.projection, view.viewport, world, &p) &&
                        StrategicRectClearsHud(p.x - t, p.y - t, p.x + t, p.y + t);
        if (ok && have && StrategicRectClearsHud((std::min)(prev.x, p.x) - t, (std::min)(prev.y, p.y) - t,
                                                 (std::max)(prev.x, p.x) + t, (std::max)(prev.y, p.y) + t))
            Seg(prev.x, prev.y, p.x, p.y, t, colour);
        prev = p; have = ok;
    }
}
// The height an order's goal stands at: the ground, or the water over the sea.
float GoalHeight(float x, float y, float fallback) {
    float z;
    if (!StrategicHeight(x, y, &z)) return fallback;
    return (std::min)(z, MAP.GetWaterLevel());     // the game's Z grows downward: the higher of ground and water is the smaller
}

void DrawUnitSelection() {
    gUnitUi.PointerMove(float(MOUSE_X), float(MOUSE_Y));
    unsigned count = 0;
    const CeCmdViewUnitMark* marks = CeCmdViewUnitMarks(count);
    CeWorldViewSample ringView;
    const bool haveRingView = StrategicViewRead(&ringView);
    const float rt = (std::max)(1.5f, 1.5f * L.s);
    // Unit orders on the ground: a dotted line from each unit to where it was sent and one ring at each goal, until the unit is there.
    // Includes focus-fire red lock lines, patrol bidirectional legs, Shift-queued waypoint chains, and squadless friendly units.
    float goals[64][2]; int nGoals = 0;
    auto drawUnitOrderVisual = [&](const CeCommandLifetimeKey& key, float ux, float uy, float uz, float scrX, float scrY, bool haveScr) {
        CeCmdUnitOrderView order = {};
        if (!CeCmdUnitOrderRead(key, &order) || !order.owned || order.order == CE_UNIT_ORDER_NONE || order.order == CE_UNIT_ORDER_HOLD) return;
        const bool picked = gUnitUi.IsSelected(key);
        const float gx = order.destination[0], gy = order.destination[1];
        const float dx = gx - ux, dy = gy - uy;
        if (order.order != CE_UNIT_ORDER_ATTACK && order.order != CE_UNIT_ORDER_PATROL && dx * dx + dy * dy < 16.f) return;
        const float gz = order.order == CE_UNIT_ORDER_ATTACK ? order.destination[2] : GoalHeight(gx, gy, order.destination[2]);
        const DWORD colour = order.order == CE_UNIT_ORDER_ATTACK ? (picked ? 0xffff4840u : 0x90ff4840u) :
                             order.order == CE_UNIT_ORDER_PATROL ? (picked ? 0xff48f0ffu : 0x8048f0ffu) :
                             (picked ? kOrderLine : kGoalDim);
        CeViewPoint goal = {};
        const CeViewPoint world = {gx, gy, gz};
        if (CeViewProject(ringView.view, ringView.projection, ringView.viewport, world, &goal) && haveScr &&
            StrategicWorldArea(scrX, scrY) && StrategicWorldArea(goal.x, goal.y))
            Dots(scrX, scrY, goal.x, goal.y, rt, colour);
        if (order.order == CE_UNIT_ORDER_PATROL) {
            CeViewPoint orig = {};
            const float oz = GoalHeight(order.patrolOrigin[0], order.patrolOrigin[1], uz);
            if (CeViewProject(ringView.view, ringView.projection, ringView.viewport, {order.patrolOrigin[0], order.patrolOrigin[1], oz}, &orig) &&
                StrategicWorldArea(orig.x, orig.y) && StrategicWorldArea(goal.x, goal.y)) {
                Dots(orig.x, orig.y, goal.x, goal.y, rt, colour);
                GroundRing(ringView, order.patrolOrigin[0], order.patrolOrigin[1], oz, 1.8f, rt, colour);
            }
        }
        if (CeCmdUnitWaypoints && order.waypointCount > 0) {
            float wps[kCeCmdMaxWaypoints][2] = {};
            const int wn = CeCmdUnitWaypoints(key, wps, kCeCmdMaxWaypoints);
            CeViewPoint prevPt = goal;
            bool prevOk = StrategicWorldArea(prevPt.x, prevPt.y);
            for (int w = 0; w < wn; ++w) {
                const float wz = GoalHeight(wps[w][0], wps[w][1], gz);
                CeViewPoint wpScr = {};
                const bool wpOk = CeViewProject(ringView.view, ringView.projection, ringView.viewport, {wps[w][0], wps[w][1], wz}, &wpScr) &&
                                  StrategicWorldArea(wpScr.x, wpScr.y);
                if (prevOk && wpOk) Dots(prevPt.x, prevPt.y, wpScr.x, wpScr.y, rt, picked ? 0xfff2c94cu : 0x80f2c94cu);
                if (wpOk) GroundRing(ringView, wps[w][0], wps[w][1], wz, 1.4f, rt, picked ? 0xfff2c94cu : 0x80f2c94cu);
                prevPt = wpScr; prevOk = wpOk;
            }
        }
        bool known = false;
        for (int k = 0; k < nGoals && !known; ++k) known = fabsf(goals[k][0] - gx) < 1.5f && fabsf(goals[k][1] - gy) < 1.5f;
        if (known || nGoals >= 64) return;
        goals[nGoals][0] = gx; goals[nGoals][1] = gy; ++nGoals;
        GroundRing(ringView, gx, gy, gz, order.order == CE_UNIT_ORDER_ATTACK ? 2.6f : 1.8f, rt, colour);
    };
    for (unsigned i = 0; i < count && haveRingView; ++i)
        drawUnitOrderVisual(marks[i].key, marks[i].wx, marks[i].wy, marks[i].wz, marks[i].x, marks[i].y, true);
    // Also render order lines & selection rings for squadless friendly units (not in CeCmdViewUnitMarks).
    for (int i = 0; i < gUnitNativeCount && haveRingView; ++i) {
        const CeCmdUnitSnapshot& u = gUnitNative[i];
        if (u.ordinal >= 0) continue;
        CeViewPoint pt = {};
        const bool ok = CeViewProject(ringView.view, ringView.projection, ringView.viewport,
                                      {u.position[0], u.position[1], u.position[2]}, &pt);
        drawUnitOrderVisual(u.key, u.position[0], u.position[1], u.position[2], pt.x, pt.y, ok);
        if (gUnitUi.IsSelected(u.key)) {
            const float ringZ = u.airUnit ? u.position[2] : GoalHeight(u.position[0], u.position[1], u.position[2]);
            GroundRing(ringView, u.position[0], u.position[1], ringZ, 2.8f, rt, kRingPicked);
        }
    }
    // What is selected: a ring on the ground under each unit, sized to its kind; the members of a picked squad wear a fainter one.
    for (unsigned i = 0; i < count; ++i) {
        const CeCmdViewUnitMark& m = marks[i];
        const CeCmdSquad* squad = ByOrdinal(m.squad);
        const bool unitPicked = gUnitUi.IsSelected(m.key), squadPicked = squad && squad->selected;
        if (!unitPicked && !squadPicked) continue;
        if (haveRingView && m.worldRadius > 0.f) GroundRing(ringView, m.wx, m.wy, m.wz, m.worldRadius, rt, unitPicked ? kRingPicked : kRingSquad);
        else if (unitPicked) {
            const float r = m.radius + 5.f*L.s;
            if (StrategicRectClearsHud(m.x - r, m.y - r, m.x + r, m.y + r))
                Outline(m.x-r, m.y-r, 2*r, 2*r, (std::max)(1.f,L.s), kPick);
        }
    }
    UnitPanel::Rect drag = {};
    if (gUnitUi.DragRect(&drag)) Outline(drag.x, drag.y, drag.w, drag.h, (std::max)(1.f,L.s), kPick);
}

int StrategicPick(const CeWorldViewSample& view, float px, float py) {
    int best = -1; float distance = 1e30f;
    for (int i = 0; i < gCount; ++i) {
        const CeCmdSquad& squad = gSquads[i];
        if (!squad.friendly) continue;
        CeViewPoint pixel;
        if (!StrategicPixel(view, squad.x, squad.y, &pixel) || !StrategicWorldArea(pixel.x, pixel.y)) continue;
        const float dx = pixel.x - px, dy = pixel.y - py, d = dx * dx + dy * dy;
        const float radius = 18.f * L.s;
        if (d <= radius * radius && d < distance) { best = squad.ordinal; distance = d; }
    }
    // Retain the generous target around a squad centre. A closer drawn member
    // wins where the player is pointing; selecting either always picks the squad.
    unsigned count;
    const CeCmdViewUnitMark *marks = CeCmdViewUnitMarks(count);
    for (unsigned i = 0; i < count; ++i) {
        const CeCmdViewUnitMark &mark = marks[i];
        const float dx = mark.x - px, dy = mark.y - py, d = dx * dx + dy * dy;
        const float radius = mark.radius + 3.f * L.s;
        if (d > radius * radius || (best >= 0 && d >= distance) || !StrategicWorldArea(mark.x, mark.y)) continue;
        const CeCmdSquad *squad = ByOrdinal(mark.squad);
        if (squad && squad->friendly) { best = mark.squad; distance = d; }
    }
    return best;
}

// The squads that take orders whose marks lie inside the dragged rectangle: the selection, or added to it with Shift.
void StrategicBoxMembers(const CeWorldViewSample& view, float x0, float y0, float x1, float y1, CeCmdSel& result, StrategicBoxPoint* hits) {
    for (int i = 0; i < gCount; ++i) {
        const CeCmdSquad& squad = gSquads[i];
        CeViewPoint pixel;
        if (!squad.commandable || !StrategicPixel(view, squad.x, squad.y, &pixel) || !StrategicWorldArea(pixel.x, pixel.y)) continue;
        if (CeBoxHas(x0, y0, x1, y1, pixel.x, pixel.y) && CeSelAdd(result, squad.ordinal) && hits)
            hits[result.n-1] = {pixel.x, pixel.y};
    }
    unsigned count;
    const CeCmdViewUnitMark *marks = CeCmdViewUnitMarks(count);
    for (unsigned i = 0; i < count; ++i) {
        const CeCmdViewUnitMark &mark = marks[i];
        if (!CeBoxHas(x0, y0, x1, y1, mark.x, mark.y) || !StrategicWorldArea(mark.x, mark.y)) continue;
        const CeCmdSquad *squad = ByOrdinal(mark.squad);
        if (squad && squad->commandable && CeSelAdd(result, mark.squad) && hits)
            hits[result.n-1] = {mark.x, mark.y};
    }
}

void StrategicBox(const CeWorldViewSample& view, float x0, float y0, float x1, float y1, bool add) {
    if (!add) { CeSelClear(gSel); memset(gSelHandles, 0, sizeof(gSelHandles)); }
    const int before = gSel.n;
    StrategicBoxMembers(view, x0, y0, x1, y1, gSel);
    for (int i = before; i < gSel.n; ++i) gSelHandles[i] = SquadHandleOf(gSel.ids[i]);
    gSelected = CeSelLead(gSel);
    gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
    Refresh();
    CeCmdNote("map drag %d %d %d %d count %d", int(x0), int(y0), int(x1), int(y1), gSel.n);
    char text[64];
    if (gSel.n > 1) snprintf(text, sizeof(text), "%d squads picked.", gSel.n);
    else if (gSel.n == 0) snprintf(text, sizeof(text), "No squad of yours there.");
    else return;		// one squad: its card says so
    Note(text);
}

std::uint64_t gButtonPressedNs[4];		// when each order button was last clicked: it shows pressed for a moment (DrawStrategicHints)

void StrategicArm(int verb) {
    if (!gUnitUi.SelectionCount() && !ByOrdinal(gSelected)) { Note("Pick a unit or squad first."); return; }
    gPatrolArmed = false;
    gRallyArmed = false;
    gArmed = true; gStrategicClickOrder = verb;
    Note(verb == CE_CMD_ADVANCE ? "Attack: click an enemy or ground point." : "Move: click a destination.");
}

void StrategicArmPatrol() {
    if (gPatrolArmed) {
        gPatrolArmed = false;
        Note("Patrol cancelled.");
        return;
    }
    if (!gUnitUi.SelectionCount() && !ByOrdinal(gSelected)) { Note("Pick a unit or squad first."); return; }
    gArmed = false;
    gRallyArmed = false;
    gUnitUi.CancelArmedTarget();
    gPatrolArmed = true;
    Note("Patrol: click a destination point.");
}

void RefreshHostiles() {
    gHostileCount = CeCmdListHostiles ? CeCmdListHostiles(gHostiles, kMaxHostiles) : 0;
}

bool StrategicPickHostile(const CeWorldViewSample& view, float px, float py, CeCmdHostile* out) {
    int best = -1;
    float bestDist = 1e30f;
    for (int i = 0; i < gHostileCount; ++i) {
        const CeCmdHostile& h = gHostiles[i];
        if (!h.visible) continue;
        CeViewPoint pt = {};
        if (!CeViewProject(view.view, view.projection, view.viewport, {h.x, h.y, h.z}, &pt)) continue;
        if (!StrategicWorldArea(pt.x, pt.y)) continue;
        const float reach = (std::max)(h.building ? 20.f * L.s : 14.f * L.s, h.radius * 2.2f * L.s);
        const float dx = pt.x - px, dy = pt.y - py, d = dx * dx + dy * dy;
        if (d <= reach * reach && d < bestDist) { bestDist = d; best = i; }
    }
    if (best < 0) return false;
    if (out) *out = gHostiles[best];
    return true;
}

DWORD StrategicCursorOverride() {
    if (gHoverHostile != kCeEntityHandleInvalid && (gUnitUi.SelectionCount() > 0 || ByOrdinal(gSelected) != NULL))
        return 0xffff4840u;
    if (gPatrolArmed || gRallyArmed) return 0xff48f0ffu;
    return 0u;
}

bool RtsIssueFocusFire(const CeCmdHostile& target) {
    int given = 0;
    const char* refusal = NULL;
    if (gUnitUi.SelectionCount() > 0) {
        int issuedSquads[kCeSelMax]; int nIssued = 0;
        for (int i = 0; i < gUnitNativeCount; ++i) {
            const CeCmdUnitSnapshot& u = gUnitNative[i];
            if (!gUnitUi.IsSelected(u.key)) continue;
            if (u.ordinal >= 0 && UnitWholeSquad(u.ordinal)) {
                bool done = false;
                for (int k = 0; k < nIssued; ++k) if (issuedSquads[k] == u.ordinal) { done = true; break; }
                if (done) continue;
                if (nIssued < kCeSelMax) issuedSquads[nIssued++] = u.ordinal;
                const char* why = NULL;
                if (CeCmdIssueAttackTarget && CeCmdIssueAttackTarget(u.ordinal, target.handle, &why)) ++given;
                else if (!refusal && why) refusal = why;
            } else {
                if (CeCmdUnitAttackTarget && CeCmdUnitAttackTarget(u.key, target.handle)) ++given;
            }
        }
    } else if (ByOrdinal(gSelected)) {
        for (int i = 0; i < gSel.n; ++i) {
            const char* why = NULL;
            if (CeCmdIssueAttackTarget && CeCmdIssueAttackTarget(gSel.ids[i], target.handle, &why)) ++given;
            else if (!refusal && why) refusal = why;
        }
    } else {
        Note("Pick a unit or squad first.");
        return false;
    }
    gArmed = false; gPatrolArmed = false; gUnitUi.CancelArmedTarget();
    if (!given) { Note(refusal ? refusal : "Cannot focus fire on that target."); return false; }
    gOrderNs = Ns();
    gHudFollowSquad = -1;
    CeCmdVoicePlay(CE_VOICE_ATTACK, gOrderNs);
    char shortName[20];
    CeCmdHudShortName(target.name, false, target.building, shortName, sizeof(shortName));
    char msg[96];
    snprintf(msg, sizeof(msg), "Focusing fire on %s.", shortName[0] ? shortName : "target");
    Note(msg);
    return true;
}

bool RtsIssuePointOrder(int verb, float wx, float wy, bool shiftQueue) {
    int given = 0;
    const char* refusal = NULL;
    if (gUnitUi.SelectionCount() > 0) {
        int issuedSquads[kCeSelMax]; int nIssued = 0;
        for (int i = 0; i < gUnitNativeCount; ++i) {
            const CeCmdUnitSnapshot& u = gUnitNative[i];
            if (!gUnitUi.IsSelected(u.key)) continue;
            const CeCmdSquad* sq = ByOrdinal(u.ordinal);
            const bool deploys = u.deploys || (sq && sq->deploys) || strstr(u.name, "Artillery") != NULL;
            if (u.ordinal >= 0 && UnitWholeSquad(u.ordinal)) {
                bool done = false;
                for (int k = 0; k < nIssued; ++k) if (issuedSquads[k] == u.ordinal) { done = true; break; }
                if (done) continue;
                if (nIssued < kCeSelMax) issuedSquads[nIssued++] = u.ordinal;
                const char* why = NULL;
                bool ok = false;
                if (shiftQueue && CeCmdAppendWaypoint)
                    ok = CeCmdAppendWaypoint(u.ordinal, verb, wx, wy, &why);
                else if (deploys && CeCmdIssuePackMove)
                    ok = CeCmdIssuePackMove(u.ordinal, wx, wy, &why);
                else
                    ok = CeCmdIssue(u.ordinal, verb, wx, wy, &why);
                if (ok) ++given;
                else if (!refusal && why) refusal = why;
            } else {
                bool ok = false;
                if (shiftQueue && CeCmdUnitAppendWaypoint)
                    ok = CeCmdUnitAppendWaypoint(u.key, verb == CE_CMD_ADVANCE, wx, wy);
                else if (deploys && CeCmdUnitPackMove)
                    ok = CeCmdUnitPackMove(u.key, wx, wy);
                else if (verb == CE_CMD_ADVANCE && CeCmdUnitAdvance)
                    ok = CeCmdUnitAdvance(u.key, wx, wy);
                else
                    ok = CeCmdUnitMove(u.key, wx, wy);
                if (ok) ++given;
            }
        }
        gArmed = false; gPatrolArmed = false; gUnitUi.CancelArmedTarget();
        if (!given) { Note(refusal ? refusal : "Cannot move to that point."); return false; }
        gOrderNs = Ns();
        gHudFollowSquad = -1;
        CeCmdVoicePlay(verb == CE_CMD_ADVANCE ? CE_VOICE_ATTACK : CE_VOICE_MOVE, gOrderNs);
        if (shiftQueue) Note("Waypoint queued.");
        else Note(verb == CE_CMD_ADVANCE ? "Attack-moving." : "Moving.");
        return true;
    }
    if (!ByOrdinal(gSelected)) {
        gArmed = false; gPatrolArmed = false; gUnitUi.CancelArmedTarget();
        Note("Pick a squad first.");
        return false;
    }
    if (shiftQueue && CeCmdAppendWaypoint) {
        for (int i = 0; i < gSel.n; ++i) {
            const char* why = NULL;
            if (CeCmdAppendWaypoint(gSel.ids[i], verb, wx, wy, &why)) ++given;
            else if (!refusal && why) refusal = why;
        }
        gArmed = false; gPatrolArmed = false;
        if (!given) { Note(refusal ? refusal : "Waypoint limit reached."); return false; }
        gOrderNs = Ns();
        CeCmdVoicePlay(CE_VOICE_MOVE, gOrderNs);
        Note("Waypoint queued.");
        return true;
    }
    // Route Artillery squads to pack-and-move on both explicit Move and ground Attack-Move clicks.
    bool anyArtillery = false;
    for (int i = 0; i < gSel.n; ++i)
        if (const CeCmdSquad* s = ByOrdinal(gSel.ids[i])) if (s->deploys) anyArtillery = true;
    if (anyArtillery && (verb == CE_CMD_MOVE || verb == CE_CMD_ADVANCE) && CeCmdIssuePackMove) {
        for (int i = 0; i < gSel.n; ++i) {
            const CeCmdSquad* s = ByOrdinal(gSel.ids[i]);
            if (!s) continue;
            const char* why = NULL;
            const bool ok = s->deploys ? CeCmdIssuePackMove(s->ordinal, wx, wy, &why) : CeCmdIssue(s->ordinal, verb, wx, wy, &why);
            if (ok) ++given;
            else if (!refusal && why) refusal = why;
        }
        gArmed = false; gPatrolArmed = false;
        if (!given) { Note(refusal ? refusal : "Refused."); return false; }
        gOrderNs = Ns();
        CeCmdVoicePlay(CE_VOICE_MOVE, gOrderNs);
        Note(given == 1 ? "Packing and moving." : "Squads moving.");
        return true;
    }
    gArmed = false; gPatrolArmed = false;
    return Order(verb, wx, wy);
}

bool RtsIssuePatrol(float wx, float wy) {
    int given = 0;
    const char* refusal = NULL;
    if (gUnitUi.SelectionCount() > 0) {
        int issuedSquads[kCeSelMax]; int nIssued = 0;
        for (int i = 0; i < gUnitNativeCount; ++i) {
            const CeCmdUnitSnapshot& u = gUnitNative[i];
            if (!gUnitUi.IsSelected(u.key)) continue;
            if (u.ordinal >= 0 && UnitWholeSquad(u.ordinal)) {
                bool done = false;
                for (int k = 0; k < nIssued; ++k) if (issuedSquads[k] == u.ordinal) { done = true; break; }
                if (done) continue;
                if (nIssued < kCeSelMax) issuedSquads[nIssued++] = u.ordinal;
                const char* why = NULL;
                if (CeCmdIssuePatrol && CeCmdIssuePatrol(u.ordinal, wx, wy, &why)) ++given;
                else if (!refusal && why) refusal = why;
            } else {
                if (CeCmdUnitPatrol && CeCmdUnitPatrol(u.key, wx, wy)) ++given;
            }
        }
    } else if (ByOrdinal(gSelected)) {
        for (int i = 0; i < gSel.n; ++i) {
            const char* why = NULL;
            if (CeCmdIssuePatrol && CeCmdIssuePatrol(gSel.ids[i], wx, wy, &why)) ++given;
            else if (!refusal && why) refusal = why;
        }
    } else {
        gPatrolArmed = false; gArmed = false; gUnitUi.CancelArmedTarget();
        Note("Pick a unit or squad first.");
        return false;
    }
    gPatrolArmed = false; gArmed = false; gUnitUi.CancelArmedTarget();
    if (!given) { Note(refusal ? refusal : "Cannot patrol to that point."); return false; }
    gOrderNs = Ns();
    gHudFollowSquad = -1;
    CeCmdVoicePlay(CE_VOICE_MOVE, gOrderNs);
    Note("Patrol route set.");
    return true;
}

bool RtsIssueUnitFallback() {
    if (!gUnitUi.SelectionCount()) return false;
    int given = 0;
    int issuedSquads[kCeSelMax]; int nIssued = 0;
    for (int i = 0; i < gUnitNativeCount; ++i) {
        const CeCmdUnitSnapshot& u = gUnitNative[i];
        if (!gUnitUi.IsSelected(u.key)) continue;
        if (u.ordinal >= 0 && UnitWholeSquad(u.ordinal)) {
            bool done = false;
            for (int k = 0; k < nIssued; ++k) if (issuedSquads[k] == u.ordinal) { done = true; break; }
            if (done) continue;
            if (nIssued < kCeSelMax) issuedSquads[nIssued++] = u.ordinal;
            if (CeCmdIssue(u.ordinal, CE_CMD_FALLBACK, 0.f, 0.f, NULL)) ++given;
        } else {
            if (CeCmdUnitFallback && CeCmdUnitFallback(u.key)) ++given;
        }
    }
    if (!given) { Note("Fall back unavailable for this selection."); return false; }
    gOrderNs = Ns();
    gHudFollowSquad = -1;
    CeCmdVoicePlay(CE_VOICE_FALLBACK, gOrderNs);
    Note(given == 1 ? "1 unit falling back." : "Units falling back.");
    return true;
}

std::uint64_t MinimapTerrainSampleHash() {
    std::uint64_t h = 14695981039346656037ull;
    auto mix = [&](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(static_cast<std::uint64_t>(MAP.mGridWidth));
    mix(static_cast<std::uint64_t>(MAP.mGridHeight));
    const float water = MAP.GetWaterLevel();
    mix(static_cast<std::uint64_t>(std::isfinite(water) ? int(water * 16.f) : 0));
    const float spanX = gBoundsX1 - gBoundsX0, spanY = gBoundsY1 - gBoundsY0;
    if (spanX > 0.f && spanY > 0.f && MAP.mGridWidth > 1 && MAP.mGridHeight > 1) {
        const float maxX = float(MAP.mGridWidth - 1) - 1e-3f;
        const float maxY = float(MAP.mGridHeight - 1) - 1e-3f;
        for (int j = 0; j < 9; ++j) {
            float wy = gBoundsY0 + (float(j) + 0.5f) * (spanY / 9.f);
            if (wy < 0.f) wy = 0.f;
            if (wy > maxY) wy = maxY;
            for (int i = 0; i < 9; ++i) {
                float wx = gBoundsX0 + (float(i) + 0.5f) * (spanX / 9.f);
                if (wx < 0.f) wx = 0.f;
                if (wx > maxX) wx = maxX;
                const float sh = MAP.Collide(FVector(wx, wy, 0.f));
                mix(static_cast<std::uint64_t>(std::isfinite(sh) ? int(sh * 16.f) : -999999));
            }
        }
    }
    return h;
}

// CE_STRATEGIC_SLICE_4_END

// CE_STRATEGIC_SLICE_6_BEGIN
void UnitPointerSeed() {
    const int held[3] = {PortMouseHeldNow(0), PortMouseHeldNow(1), PortMouseHeldNow(2)};
    gUnitPointerFence.Begin(held);
    gUnitPointerAvailable = held[0] >= 0 && held[1] >= 0 && held[2] >= 0;
    if (gUnitPointerFence.Blocked(0)) gUnitUi.SuppressUntilRelease();
}
void UnitPointerObserve() {
    const int held[3] = {PortMouseHeldNow(0), PortMouseHeldNow(1), PortMouseHeldNow(2)};
    const CeCmdPointerObservation result = gUnitPointerFence.Observe(held);
    gUnitPointerAvailable = result.available;
    if (!result.available) {
        gUnitUi.Cancel(); gUnitUi.SuppressUntilRelease();
        gBoxing = false; gStrategicDragging = false; gStrategicWheel = 0;
    } else if (result.released & 1u) {
        // A positively observed release ends suppression even when focus loss
        // prevented the native trap from delivering its release message.
        gUnitUi.PointerUp(float(MOUSE_X), float(MOUSE_Y), UnitControl::ClickModifiers{});
    }
}

void StrategicPointer(WORD key, int event) {
    const float px = float(MOUSE_X), py = float(MOUSE_Y);
    if (key <= 2 && event == kMouseDown && !gUnitPointerFence.Press(key)) return;
    if (key <= 2 && event == kMouseUp && !gUnitPointerFence.Release(key)) {
        if (key == 0) { gUnitUi.Cancel(); gUnitUi.PointerUp(px, py, UnitControl::ClickModifiers{}); }
        if (key == 1) gStrategicDragging = false;
        return;
    }
    if (!StrategicUiReady() || !gUnitPointerAvailable) {
        gUnitUi.Cancel(); gBoxing = false; gStrategicDragging = false;
        gStrategicDragX = gStrategicDragY = gStrategicWheel = 0;
        return;
    }
    if (!StrategicCanAct()) { gUnitUi.Cancel(); return; }
    if (event == kMouseUp && key == 1) { gStrategicDragging = false; return; }
    if (event == kMouseUp && (key == 3 || key == 4)) {
        if (StrategicWorldArea(px, py)) gStrategicWheel += key == 3 ? 1 : -1;
        return;
    }
    const bool shift = gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT];
    const bool ctrl = gDown[DIK_LCONTROL] || gDown[DIK_RCONTROL];
    const bool leftUp = event == kMouseUp && key == 0;
    if (!leftUp && (event != kMouseDown || key > 2)) return;
    Refresh(); RefreshUnitFrame();
    const int factoryButton = gDown[DIK_F1] ? -1 : FactoryCardAt(px, py);
    if (key == 0 && factoryButton >= 0 && event == kMouseDown) {
        if (event == kMouseDown) {
            gUnitUi.ClearSelection(); gUnitUi.Cancel();
            if (factoryButton == 1 && CeFactorySelect()) {
                SelectOnly(-1);
                CeCmdSquad focus = {}; focus.ordinal=kFactoryFocus; StartStrategicFocus(focus);
            } else if (factoryButton == 2) CeFactoryQueue();
            else if (factoryButton == 3) CeFactoryCancel();
            else if (factoryButton == 4) CeFactoryLeaveSelection();
            else if (factoryButton == 5) {
                Refresh();
                const int ordinal = CeCmdDeliveredSquad();
                const CeCmdSquad *tank = ordinal >= 0 ? ByOrdinal(ordinal) : nullptr;
                if (tank) {
                    SelectOnly(ordinal);
                    StartStrategicFocus(*tank);
                    Note("Your tank selected.");
                } else Note("Tank unavailable. No order issued.");
            } else if (factoryButton == 6) {
                const int ordinal = CeCmdDeliveredSquad();
                if (ordinal < 0) Note("Tank unavailable.");
                else if (gSel.n != 1 || gSelected != ordinal) Note("Select the tank first.");
                else if (!CePlayUnitCanTakeDelivery()) Note("Unit control is unavailable.");
                else { Close(); CePlayUnitTakeDelivery(); }
            }
        }
        return;
    }
    if (leftUp) {
#ifdef CE_CMDMAP_STRATEGIC_TU
        if (gMinimapDragging) { gMinimapDragging = false; return; }
#endif
        if (!StrategicWorldArea(px, py) && !UnitPanelAt(px, py)) {
            const float invalid = (std::numeric_limits<float>::quiet_NaN)();
            gUnitUi.PointerUp(invalid, invalid, {shift, ctrl});
            return;
        }
        UnitPanel::Action armedAct = UnitPanel::Action::Move;
        const bool hadArmedAct = gUnitUi.ArmedAction(&armedAct);
        const UnitControl::GestureResult gesture = gUnitUi.PointerUp(px, py, {shift, ctrl});
        if (gesture.outcome == UnitControl::GestureOutcome::TargetPoint) {
            if (UnitTargetAt(gesture.x, gesture.y, gesture.target_token))
                CeCmdVoicePlay((hadArmedAct && armedAct == UnitPanel::Action::Advance) ? CE_VOICE_ATTACK : CE_VOICE_MOVE, Ns());
        }
        else if (gesture.outcome == UnitControl::GestureOutcome::Click || gesture.outcome == UnitControl::GestureOutcome::Box) {
            SelectOnly(-1); gArmed = false; CeFactoryLeaveSelection();
            if (gesture.selection.picked || gUnitUi.SelectionCount() > 0)
                CeCmdVoicePlay(CE_VOICE_SELECT_UNIT, Ns());
            if (gesture.outcome == UnitControl::GestureOutcome::Click && !gesture.selection.picked && !shift) {
                CeWorldViewSample view; CeFactoryView factory; CeViewPoint point;
                if (StrategicViewRead(&view) && CeFactoryRead(factory) && StrategicPixel(view, factory.x, factory.y, &point) &&
                    std::fabs(point.x-px) <= 14*L.s && std::fabs(point.y-py) <= 14*L.s) {
                    gUnitUi.ClearSelection(); CeFactorySelect();
                    CeCmdVoicePlay(CE_VOICE_SELECT_STRUCTURE, Ns());
                } else {
                    RtsHudPickStructureWorld(px, py);
                }
            }
            RefreshUnitFrame();
        }
        DrainUnitRequest();
        return;
    }
#ifdef CE_CMDMAP_STRATEGIC_TU
    if ((key == 0 || key == 2) && StrategicMinimapPointerDown(key, px, py, shift, ctrl)) return;
#endif
    if (key == 0 && RtsHudPointerDown(px, py, shift)) return;
    if (key == 0 && UnitPanelAt(px, py)) { gUnitUi.PointerDown(px, py); return; }
    const int button = key == 0 && !gUnitUi.SelectionCount() ? StrategicButtonAt(px, py) : -1;
    if (button >= 0) {
        gButtonPressedNs[button] = Ns();
        if (button < 2) StrategicArm(button == 0 ? CE_CMD_MOVE : CE_CMD_ADVANCE);
        else { gArmed = false; Order(button == 2 ? CE_CMD_HOLD : CE_CMD_FALLBACK, 0, 0); }
        return;
    }
    if (!StrategicWorldArea(px, py)) return;
    if (key == 1) { gStrategicDragging = true; gStrategicDragX = px; gStrategicDragY = py; return; }
#ifdef CE_CMDMAP_STRATEGIC_TU
    if ((key == 0 || key == 2) && gRallyArmed) {
        gRallyArmed = false;
        CeCmdStructureView selStruct = {};
        if (!CeCmdStructureSelected(&selStruct)) { Note("Select a factory first."); return; }
        CeWorldViewSample view; CeViewPoint target;
        if (!StrategicViewRead(&view) || !StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
        if (CeCmdStructureSetRally(selStruct.thingNumber, target.x, target.y)) {
            CeCmdVoicePlay(CE_VOICE_MOVE, Ns());
            Note("Factory rally point set.");
        }
        return;
    }
    if ((key == 0 || key == 2) && gPatrolArmed) {
        CeWorldViewSample view; CeViewPoint target;
        if (!StrategicViewRead(&view) || !StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
        RtsIssuePatrol(target.x, target.y);
        return;
    }
    if ((key == 0 || key == 2) && gArmed) {
        CeWorldViewSample view;
        if (StrategicViewRead(&view)) {
            if (gStrategicClickOrder == CE_CMD_ADVANCE) {
                RefreshHostiles();
                CeCmdHostile hostile = {};
                if (StrategicPickHostile(view, px, py, &hostile)) {
                    RtsIssueFocusFire(hostile);
                    return;
                }
            }
            CeViewPoint target;
            if (!StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
            RtsIssuePointOrder(gStrategicClickOrder, target.x, target.y, shift);
            return;
        }
        NoteHere("Point at the ground.", px, py);
        return;
    }
#endif
    if (key == 0 && !gArmed) { gUnitUi.PointerDown(px, py); return; }
#ifdef CE_CMDMAP_STRATEGIC_TU
    if (key == 2) {
        CeCmdStructureView selStruct = {};
        if (CeCmdStructureSelected(&selStruct)) {
            CeWorldViewSample view; CeViewPoint target;
            if (!StrategicViewRead(&view) || !StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
            if (CeCmdStructureSetRally(selStruct.thingNumber, target.x, target.y)) {
                CeCmdVoicePlay(CE_VOICE_MOVE, Ns());
                Note("Factory rally point set.");
            }
            return;
        }
        if (gUnitUi.SelectionCount() || ByOrdinal(gSelected)) {
            CeWorldViewSample view;
            if (StrategicViewRead(&view)) {
                if (!shift) {
                    RefreshHostiles();
                    CeCmdHostile hostile = {};
                    if (StrategicPickHostile(view, px, py, &hostile)) {
                        RtsIssueFocusFire(hostile);
                        return;
                    }
                }
                if (shift) {
                    CeViewPoint target;
                    if (!StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
                    RtsIssuePointOrder(ctrl ? CE_CMD_MOVE : CE_CMD_ADVANCE, target.x, target.y, true);
                    return;
                }
            }
        }
    }
#endif
    if (key == 2 && gUnitUi.SelectionCount()) {
#ifdef CE_CMDMAP_STRATEGIC_TU
        // Route artillery pack-move, air/naval, and combat attack-move cleanly; plain ground single-unit Move uses UnitTargetAt.
        bool needsExtended = false;
        for (int i = 0; i < gUnitNativeCount; ++i) {
            if (!gUnitUi.IsSelected(gUnitNative[i].key)) continue;
            if (gUnitNative[i].deploys || gUnitNative[i].airUnit || gUnitNative[i].navalUnit || !ctrl) {
                needsExtended = true;
                break;
            }
        }
        if (needsExtended) {
            CeWorldViewSample view; CeViewPoint target;
            if (!StrategicViewRead(&view) || !StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
            RtsIssuePointOrder(ctrl ? CE_CMD_MOVE : CE_CMD_ADVANCE, target.x, target.y, false);
            return;
        }
#endif
        if (gUnitUi.ArmAction(UnitPanel::Action::Move) == UnitControl::ArmStatus::Armed) {
            if (UnitTargetAt(px, py, gUnitUi.TargetToken()))
                CeCmdVoicePlay(CE_VOICE_MOVE, Ns());
            else
                gUnitUi.CancelArmedTarget();
        } else {
            bool anyArtillery = false, anyNonArtillery = false;
            for (int i = 0; i < gUnitNativeCount; ++i) {
                if (!gUnitUi.IsSelected(gUnitNative[i].key)) continue;
                const CeCmdSquad* usq = ByOrdinal(gUnitNative[i].ordinal);
                const bool deploys = (usq && usq->deploys) || strstr(gUnitNative[i].name, "Artillery") != NULL;
                if (deploys) anyArtillery = true;
                else anyNonArtillery = true;
            }
            Note(anyArtillery && !anyNonArtillery ? "Artillery can only hold." : "Move is unavailable for this selection.");
        }
        return;
    }
    CeWorldViewSample view; CeViewPoint target;
    if (!StrategicViewRead(&view) || !StrategicGround(view, px, py, &target)) { NoteHere("Point at the ground.", px, py); return; }
    const int verb = key == 0 && gArmed ? gStrategicClickOrder : (ctrl ? CE_CMD_MOVE : CE_CMD_ADVANCE);
#ifdef CE_CMDMAP_STRATEGIC_TU
    RtsIssuePointOrder(verb, target.x, target.y, false);
#else
    gArmed = false; Order(verb, target.x, target.y);
#endif
}


// CE_STRATEGIC_SLICE_6_END

}  // namespace ce_cmdmap

#endif
