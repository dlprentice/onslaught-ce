// SPDX-License-Identifier: GPL-3.0-only
// Commander mode: strategic UI frame, RTS HUD model/placards/cards, card actions,
// panels, and strategic hints overlay. Split from ce_cmdmap.cpp.
#ifdef CE_VERSION

#include "ce_cmdmap_internal.h"

#if defined(CE_COMMANDER_TEST) && defined(__linux__)
// A test build keeps this file's own records in sections of their own, which the live view's footprint audit leaves out (ce_cmdview_audit.cpp).
#pragma clang section bss = "cecmdb" data = "cecmdd"
#endif

namespace ce_cmdmap
{

// CE_STRATEGIC_SLICE_3_BEGIN
void StrategicUiPrepare() {
    gStrategicUi = StrategicUiFrame{};
    gStrategicUi.present = PortPresentCount();
    gStrategicUi.session = gStrategicViewSession;
    gStrategicUi.width = L.w; gStrategicUi.height = L.h;
    gStrategicUi.bottom = float(L.h);
    gStrategicUi.hasDialogue = CeHudReservationRead(gStrategicViewSession,
        gStrategicUi.present, L.w, L.h, &gStrategicUi.dialogue);
    if (gStrategicUi.hasDialogue) {
        // Retail CMessageBox::RenderBattleLinePulse shifts its circular officer portrait quad up by -16
        // virtual pixels of masked transparent padding above the visible portrait rim (~L.h - 112*L.s).
        // When actual retail dialogue quads are present (inset from the left edge), trim that invisible
        // portrait overhang and avoid double-subtracting CeCmdHudComputeLayout's dlgGap so the Commander
        // dock hugs ~9-12 px cleanly above the visible portrait / subtitle capsule.
        float visibleTop = gStrategicUi.dialogue.top;
        if (gStrategicUi.dialogue.left > float(L.w) * 0.10f) {
            const float portraitRimTop = float(L.h) - 112.0f * L.s;
            if (visibleTop < portraitRimTop)
                visibleTop = (std::min)(portraitRimTop, visibleTop + 20.0f * L.s);
        }
        gStrategicUi.bottom = (std::max)(0.0f, visibleTop - 2.0f * L.s);
    }
    gStrategicUi.valid = true;
}

bool StrategicUiReady() {
    return gStrategicUi.valid && gStrategicUi.session == gStrategicViewSession &&
        gStrategicUi.width == L.w && gStrategicUi.height == L.h &&
        gStrategicUi.width == PLATFORM.GetWindowWidth() &&
        gStrategicUi.height == PLATFORM.GetWindowHeight() &&
        unsigned(PortPresentCount() - gStrategicUi.present) <= 1;
}

bool StrategicDialogueAt(float x, float y) {
    return gStrategicUi.hasDialogue &&
        x >= gStrategicUi.dialogue.left && x <= gStrategicUi.dialogue.right &&
        y >= gStrategicUi.dialogue.top && y <= gStrategicUi.dialogue.bottom;
}

float StrategicUiBottom() { return gStrategicUi.bottom; }

void StrategicViewInvalidate() {
    gStrategicUi.valid = false; gStrategicSampleValid = false; }
void StrategicViewSet(const CeWorldViewSample& view) {
    gStrategicSample = view; gStrategicSample.present = PortPresentCount();
    gStrategicSampleSession = gStrategicViewSession; gStrategicSampleWidth = L.w; gStrategicSampleHeight = L.h;
    gStrategicSampleValid = true;
    StrategicUiPrepare();
}
bool StrategicViewRead(CeWorldViewSample* out) {
    if (!out || !gStrategicSampleValid || !gStrategicSampleSession || gStrategicSampleSession != gStrategicViewSession ||
        PortPresentCount() - gStrategicSample.present > 1 || gStrategicSampleWidth != L.w || gStrategicSampleHeight != L.h) return false;
    *out = gStrategicSample; return true;
}


// The view's furniture, in the layer's units (L.s, one unit a pixel at 640 x 480): compact top title capsule,
// cohesive bottom Forseti RTS Command Bar (Unit/Squad/Structure placards + right-docked C&C Command Card),
// and compact top-right help hint. Drawing and the pointer share gHudLayout.
CeCmdPlacard gHudPlacards[kCeHudMaxPlacards];
int gHudPlacardCount = 0;
int gHudPage = 0;
CeCmdHudLayout gHudLayout = {};
CeCmdCardModel gHudCard = {};
CeCmdClickTracker gHudClick = {};
std::uint64_t gHudBtnFlashNs[kCeHudCardButtons] = {};
CeEntityHandle gStructFocusHandle = kCeEntityHandleInvalid;
StrategicHudRect gActiveNoticeRect = {};
bool gActiveNoticeRectValid = false;
StrategicHudRect gActiveHelpRect = {};
bool gActiveHelpRectValid = false;

bool CmdAsciiContainsNoCase(const char* haystack, const char* needle) {
    if (!haystack || !needle || !needle[0]) return false;
    for (const char* h = haystack; *h; ++h) {
        const char* a = h;
        const char* b = needle;
        while (*a && *b) {
            char ca = *a;
            char cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca = char(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = char(cb - 'A' + 'a');
            if (ca != cb) break;
            ++a; ++b;
        }
        if (*b == '\0') return true;
    }
    return false;
}

// Preserves descriptive Muspell & Forseti unit archetypes on squad cards so distinct tank/walker
// classes never collapse into identical "Tanks / Tanks / Tank" labels.
void FormatSquadCardShortName(const char* rawName, bool plural, int allegiance, char* out, int room) {
    if (!out || room <= 0) return;
    out[0] = 0;
    const char* src = (rawName && rawName[0]) ? rawName : "Squad";
    const char* picked = NULL;
    if (CmdAsciiContainsNoCase(src, "broadsword"))
        picked = plural ? "Broadswords" : "Broadsword";
    else if (CmdAsciiContainsNoCase(src, "crab") && CmdAsciiContainsNoCase(src, "mech"))
        picked = plural ? "Crab Walkers" : "Crab Walker";
    else if (CmdAsciiContainsNoCase(src, "arachn"))
        picked = plural ? "Arachnodrones" : "Arachnodrone";
    else if (CmdAsciiContainsNoCase(src, "gun walker") || CmdAsciiContainsNoCase(src, "walker"))
        picked = plural ? "Gun Walkers" : "Gun Walker";
    else if (CmdAsciiContainsNoCase(src, "beam") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Beam Tanks" : "Beam Tank";
    else if (CmdAsciiContainsNoCase(src, "mortar") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Mortar Tanks" : "Mortar Tank";
    else if (CmdAsciiContainsNoCase(src, "heavy") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Heavy Tanks" : "Heavy Tank";
    else if (CmdAsciiContainsNoCase(src, "light") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Light Tanks" : "Light Tank";
    else if (CmdAsciiContainsNoCase(src, "gun") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Gun Tanks" : "Gun Tank";
    else if (CmdAsciiContainsNoCase(src, "assault") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Assault Tanks" : "Assault Tank";
    else if ((CmdAsciiContainsNoCase(src, "flak") || CmdAsciiContainsNoCase(src, "anti-air")) && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Flak Tanks" : "Flak Tank";
    else if (CmdAsciiContainsNoCase(src, "flame") && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Flame Tanks" : "Flame Tank";
    else if ((CmdAsciiContainsNoCase(src, "missile") || CmdAsciiContainsNoCase(src, "rocket")) && CmdAsciiContainsNoCase(src, "tank"))
        picked = plural ? "Rocket Tanks" : "Rocket Tank";
    else if (CmdAsciiContainsNoCase(src, "hover"))
        picked = plural ? "Hover Tanks" : "Hover Tank";
    else if (CmdAsciiContainsNoCase(src, "sabre") || CmdAsciiContainsNoCase(src, "pulse tank"))
        picked = plural ? "Sabre Tanks" : "Sabre Tank";
    else if (CmdAsciiContainsNoCase(src, "spider"))
        picked = plural ? "Spiders" : "Spider";
    else if (CmdAsciiContainsNoCase(src, "tank") && allegiance == 1)
        picked = plural ? "Muspell Tanks" : "Muspell Tank";

    if (picked) {
        CeCmdHudSanitizeText(picked, out, room);
        return;
    }
    CeCmdHudShortName(src, plural, false, out, room);
}

void RtsHudBox(float x, float y, float w, float h, uint32_t c) { Box(x, y, w, h, c); }
void RtsHudOutline(float x, float y, float w, float h, float t, uint32_t c) { Outline(x, y, w, h, t, c); }
void RtsHudText(float x, float y, uint32_t c, const char* s, float maxW, bool centred, float sc) {
    Text(x, y, c, s, maxW, centred, sc);
}
float RtsHudTextWidth(const char* s, float sc) { return TextWidth(s, sc); }
float RtsHudLineHeight(float sc) { return L.s > 0.f ? (LineHeight() / L.s) * sc : CeCmdViewTextHeight() * sc; }
void RtsHudCurvedPanel(float x, float y, float w, float h, float capMax, uint32_t fill, uint32_t capTint, bool nativeCyan, float alpha, bool withOuterCaps) {
    DrawBeaCurvedPanel(x, y, w, h, capMax, fill, capTint, nativeCyan, alpha, withOuterCaps);
}

int SquadGroupTag(int ordinal) {
    const CeCmdSquad *s = ByOrdinal(ordinal);
    const CeEntityHandle h = s ? s->handle : kCeEntityHandleInvalid;
    auto inGroup = [&](int k) {
        const int idx = CeSelFind(gGroups.group[k], ordinal);
        if (idx < 0) return false;
        const CeEntityHandle stored = gGroupHandles[k][idx];
        return stored == kCeEntityHandleInvalid || h == kCeEntityHandleInvalid || stored == h;
    };
    for (int k = 1; k <= 9; ++k) if (inGroup(k)) return k;
    if (inGroup(0)) return 0;
    return -1;
}

int UnitGroupTag(const CeCommandLifetimeKey& nativeKey) {
    UnitPanel::EntityKey key = {};
    if (!UnitControl::ToPanelKey(nativeKey, &key)) return -1;
    for (int s = 0; s < 9; ++s)
        if (gUnitUi.Panel().SelectionSetContains(s, key)) return s + 1;
    if (gUnitUi.Panel().SelectionSetContains(9, key)) return 0;
    return -1;
}

bool CanTakeSelectedSquadUnit(CeCommandLifetimeKey* outKey) {
    if (gSel.n != 1 || gSelected < 0) return false;
    for (int i = 0; i < gUnitNativeCount; ++i) {
        if (gUnitNative[i].ordinal != gSelected || !gUnitNative[i].friendly) continue;
        struct TakeCheck { const char* reason; } chk = {};
        if (CeCmdUnitVisit(gUnitNative[i].key, [](CUnit* unit, int number, void* user) -> bool {
            TakeCheck* c = static_cast<TakeCheck*>(user);
            return CePlayUnitCanTakeSelection(CePlayUnitSelectionWorld(), unit, number, &c->reason);
        }, &chk)) {
            if (outKey) *outKey = gUnitNative[i].key;
            return true;
        }
    }
    return false;
}

void BuildRtsHudModel(char* summaryOut, unsigned summaryRoom) {
    gHudPlacardCount = 0;
    CeCmdStructureView structs[kCeMaxStructures];
    const int structCount = CeCmdStructureList(structs, kCeMaxStructures);

    // 1. Currently selected individual units (when picked directly in 3D).
    const int selUnits = gUnitUi.SelectionCount();
    int addedUnits = 0;
    for (int i = 0; i < gUnitNativeCount && addedUnits < 4 && gHudPlacardCount < kCeHudMaxPlacards; ++i) {
        if (!gUnitUi.IsSelected(gUnitNative[i].key)) continue;
        CeCmdPlacard& pl = gHudPlacards[gHudPlacardCount++];
        pl = CeCmdPlacard{};
        pl.kind = CE_PLACARD_UNIT;
        pl.id = int(gUnitNative[i].key.id);
        pl.hasValidId = true;
        snprintf(pl.name, sizeof(pl.name), "%s", gUnitNative[i].name);
        CeCmdHudShortName(gUnitNative[i].name, false, false, pl.shortName, sizeof(pl.shortName));
        pl.count = 1;
        pl.armourRatio = CeCmdHudArmourRatio(gUnitNative[i].life, gUnitNative[i].maxLife, 1, 1);
        CeCmdUnitOrderView ov = {};
        if (CeCmdUnitOrderRead(gUnitNative[i].key, &ov) && ov.owned) {
            if (ov.followBe) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FOLLOW"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_ATTACK) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FOCUS"); pl.orderTone = CE_TONE_ALERT; }
            else if (ov.order == CE_UNIT_ORDER_PATROL) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "PATROL"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_ADVANCE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "ATTACK"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_FALLBACK) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FALLBACK"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_MOVE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "MOVE"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_HOLD) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "HOLD"); pl.orderTone = CE_TONE_HOLD; }
            else { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "AI"); pl.orderTone = CE_TONE_NEUTRAL; }
        } else {
            snprintf(pl.orderBadge, sizeof(pl.orderBadge), "AI");
            pl.orderTone = CE_TONE_NEUTRAL;
        }
        pl.groupTag = UnitGroupTag(gUnitNative[i].key);
        pl.selected = true;
        pl.commandable = gUnitNative[i].commandable;
        pl.worldX = gUnitNative[i].position[0];
        pl.worldY = gUnitNative[i].position[1];
        ++addedUnits;
    }

    // 2. Friendly production structures/factories (always immediately visible on page 1).
    for (int i = 0; i < structCount && gHudPlacardCount < kCeHudMaxPlacards; ++i) {
        const CeCmdStructureView& s = structs[i];
        CeCmdPlacard& pl = gHudPlacards[gHudPlacardCount++];
        pl = CeCmdPlacard{};
        pl.kind = CE_PLACARD_STRUCTURE;
        pl.id = s.thingNumber;
        snprintf(pl.name, sizeof(pl.name), "%s", s.name);
        CeCmdHudShortName(s.name, false, true, pl.shortName, sizeof(pl.shortName));
        pl.count = 0;
        pl.armourRatio = CeCmdHudArmourRatio(s.life, s.maxLife, 1, 1);
        pl.groupTag = -1;
        pl.selected = s.selected;
        pl.commandable = true;
        pl.worldX = s.x;
        pl.worldY = s.y;
        if (s.stage == CE_FACTORY_QUEUED) {
            if (s.queueCount > 1)
                snprintf(pl.orderBadge, sizeof(pl.orderBadge), "Q%d %d%%", s.queueCount, s.percent);
            else
                snprintf(pl.orderBadge, sizeof(pl.orderBadge), "BUILD %d%%", s.percent);
            pl.orderTone = CE_TONE_ACTIVE;
            pl.isBuilding = true;
            pl.buildPercent = s.percent;
        } else if (s.stage == CE_FACTORY_LAUNCHING) {
            snprintf(pl.orderBadge, sizeof(pl.orderBadge), "LAUNCH");
            pl.orderTone = CE_TONE_ACTIVE;
            pl.isBuilding = true;
            pl.buildPercent = 100;
        } else if (s.stage == CE_FACTORY_READY) {
            snprintf(pl.orderBadge, sizeof(pl.orderBadge), "READY");
            pl.orderTone = CE_TONE_HOLD;
        } else if (s.stage == CE_FACTORY_BLOCKED) {
            snprintf(pl.orderBadge, sizeof(pl.orderBadge), "BLOCKED");
            pl.orderTone = CE_TONE_ALERT;
        } else {
            bool anyReady = false, anySpawning = false, anyEnabled = false;
            for (int k = 0; k < s.optionCount; ++k) {
                if (s.options[k].ready) anyReady = true;
                if (s.options[k].spawning) anySpawning = true;
                if (s.options[k].enabled) anyEnabled = true;
            }
            if (anyReady) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "READY"); pl.orderTone = CE_TONE_HOLD; }
            else if (anySpawning) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "ACTIVE"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (anyEnabled) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "EMPTY"); pl.orderTone = CE_TONE_NEUTRAL; }
            else { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "OFFLINE"); pl.orderTone = CE_TONE_NEUTRAL; }
        }
    }

    // 3. Friendly squads (commandable first, then other friendly squads).
    const void* squadPilot = NULL;
    const int squadAllegiance = PilotAllegiance(&squadPilot);
    const int squadStart = gHudPlacardCount;
    int friendlySquads = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < gCount && gHudPlacardCount < kCeHudMaxPlacards; ++i) {
            const CeCmdSquad& sq = gSquads[i];
            if (!sq.friendly || sq.members <= 0) continue;
            if (pass == 0) ++friendlySquads;
            if ((pass == 0) != sq.commandable) continue;
            CeCmdPlacard& pl = gHudPlacards[gHudPlacardCount++];
            pl = CeCmdPlacard{};
            pl.kind = CE_PLACARD_SQUAD;
            pl.id = sq.ordinal;
            snprintf(pl.name, sizeof(pl.name), "%s", sq.unit[0] ? sq.unit : (sq.vehicles ? "Vehicles" : "Infantry"));
            FormatSquadCardShortName(pl.name, sq.members != 1, squadAllegiance, pl.shortName, sizeof(pl.shortName));
            pl.count = sq.members;
            pl.armourRatio = CeCmdHudArmourRatio(sq.life, sq.maxLife, sq.members, sq.peak);
            pl.groupTag = SquadGroupTag(sq.ordinal);
            pl.selected = sq.selected;
            pl.commandable = sq.commandable;
            pl.worldX = sq.x;
            pl.worldY = sq.y;
            if (sq.outcome == CE_OUT_FIGHTING) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FIGHT"); pl.orderTone = CE_TONE_ALERT; }
            else if (sq.outcome == CE_OUT_STUCK) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "STUCK"); pl.orderTone = CE_TONE_ALERT; }
            else if (sq.followBe || (sq.verb == CE_CMD_ADVANCE && gHudFollowSquad == sq.ordinal && !sq.arrived)) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FOLLOW"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (sq.verb == CE_CMD_ATTACK_TARGET) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FOCUS"); pl.orderTone = CE_TONE_ALERT; }
            else if (sq.verb == CE_CMD_PATROL) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "PATROL"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (sq.verb == CE_CMD_PACK_MOVE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "PACK MV"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (sq.outcome == CE_OUT_ARRIVED) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "ARRIVED"); pl.orderTone = CE_TONE_HOLD; }
            else if (sq.verb == CE_CMD_ADVANCE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "ATTACK"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (sq.verb == CE_CMD_MOVE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "MOVE"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (sq.verb == CE_CMD_HOLD) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "HOLD"); pl.orderTone = CE_TONE_HOLD; }
            else if (sq.verb == CE_CMD_FALLBACK) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FALLBACK"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (!sq.commandable) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "SCRIPT"); pl.orderTone = CE_TONE_NEUTRAL; }
            else { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "AI"); pl.orderTone = CE_TONE_NEUTRAL; }
        }
    }
    // 4. Standalone squadless friendly units (not already listed as selected above) so solo units appear in FORCES too.
    int soloUnits = 0;
    for (int i = 0; i < gUnitNativeCount && gHudPlacardCount < kCeHudMaxPlacards; ++i) {
        const CeCmdUnitSnapshot& u = gUnitNative[i];
        if (!u.friendly || u.ordinal >= 0 || gUnitUi.IsSelected(u.key)) continue;
        ++soloUnits;
        CeCmdPlacard& pl = gHudPlacards[gHudPlacardCount++];
        pl = CeCmdPlacard{};
        pl.kind = CE_PLACARD_UNIT;
        pl.id = int(u.key.id);
        pl.hasValidId = true;
        snprintf(pl.name, sizeof(pl.name), "%s", u.name);
        CeCmdHudShortName(u.name, false, false, pl.shortName, sizeof(pl.shortName));
        pl.count = 1;
        pl.armourRatio = CeCmdHudArmourRatio(u.life, u.maxLife, 1, 1);
        CeCmdUnitOrderView ov = {};
        if (CeCmdUnitOrderRead(u.key, &ov) && ov.owned) {
            if (ov.followBe) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FOLLOW"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_ATTACK) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "FOCUS"); pl.orderTone = CE_TONE_ALERT; }
            else if (ov.order == CE_UNIT_ORDER_PATROL) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "PATROL"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_ADVANCE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "ATTACK"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_MOVE) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "MOVE"); pl.orderTone = CE_TONE_ACTIVE; }
            else if (ov.order == CE_UNIT_ORDER_HOLD) { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "HOLD"); pl.orderTone = CE_TONE_HOLD; }
            else { snprintf(pl.orderBadge, sizeof(pl.orderBadge), "AI"); pl.orderTone = CE_TONE_NEUTRAL; }
        } else {
            snprintf(pl.orderBadge, sizeof(pl.orderBadge), "AI");
            pl.orderTone = CE_TONE_NEUTRAL;
        }
        pl.groupTag = UnitGroupTag(u.key);
        pl.selected = false;
        pl.commandable = u.commandable;
        pl.worldX = u.position[0];
        pl.worldY = u.position[1];
    }
    // Number duplicate squad labels ("Muspell Tanks 1", "Muspell Tanks 2", "Gun Walkers 1", ...)
    // so every squad card in the bottom bar is immediately distinguishable.
    {
        char baseNames[kCeHudMaxPlacards][sizeof(gHudPlacards[0].shortName)] = {};
        for (int i = squadStart; i < gHudPlacardCount; ++i)
            snprintf(baseNames[i], sizeof(baseNames[i]), "%s", gHudPlacards[i].shortName);
        for (int i = squadStart; i < gHudPlacardCount; ++i) {
            int total = 0, rank = 0;
            for (int j = squadStart; j < gHudPlacardCount; ++j) {
                if (strcmp(baseNames[i], baseNames[j]) == 0) {
                    ++total;
                    if (j <= i) ++rank;
                }
            }
            if (total > 1) {
                char numbered[sizeof(gHudPlacards[0].shortName)];
                char suffix[12];
                snprintf(suffix, sizeof(suffix), " %d", rank);
                const size_t sufLen = strlen(suffix);
                const size_t maxBase = sizeof(numbered) > sufLen + 1 ? (sizeof(numbered) - sufLen - 1) : 0;
                snprintf(numbered, sizeof(numbered), "%.*s%s", int(maxBase), baseNames[i], suffix);
                CeCmdHudSanitizeText(numbered, gHudPlacards[i].shortName, sizeof(gHudPlacards[i].shortName));
            }
        }
    }

    if (summaryOut && summaryRoom > 0) {
        if (selUnits > 0)
            snprintf(summaryOut, summaryRoom, "%d unit%s selected", selUnits, selUnits == 1 ? "" : "s");
        else if (structCount > 0 && soloUnits > 0)
            snprintf(summaryOut, summaryRoom, "%d squad%s  %d factor%s  %d solo",
                     friendlySquads, friendlySquads == 1 ? "" : "s",
                     structCount, structCount == 1 ? "y" : "ies", soloUnits);
        else if (structCount > 0)
            snprintf(summaryOut, summaryRoom, "%d squad%s  %d factor%s", friendlySquads, friendlySquads == 1 ? "" : "s",
                     structCount, structCount == 1 ? "y" : "ies");
        else if (soloUnits > 0)
            snprintf(summaryOut, summaryRoom, "%d squad%s  %d solo",
                     friendlySquads, friendlySquads == 1 ? "" : "s", soloUnits);
        else
            snprintf(summaryOut, summaryRoom, "%d squad%s", friendlySquads, friendlySquads == 1 ? "" : "s");
        if (gUnitHiddenCount > 0) {
            const size_t used = strlen(summaryOut);
            if (used + 16 < summaryRoom)
                snprintf(summaryOut + used, summaryRoom - used, "  +%d hidden", gUnitHiddenCount);
        }
    }

    gHudLayout = CeCmdHudComputeLayout(L.w, L.h, L.s, StrategicUiBottom(), gHudPlacardCount, gHudPage);
    gHudPage = gHudLayout.pageIndex;

    // ---- Right Dock Command Card Model ----
    gHudCard = CeCmdCardModel{};
    CeCmdStructureView selStruct = {};
    if (CeCmdStructureSelected(&selStruct)) {
        gHudCard.hasSelection = true;
        gHudCard.isStructure = true;
        gHudCard.hasArmour = true;
        gHudCard.armourRatio = CeCmdHudArmourRatio(selStruct.life, selStruct.maxLife, 1, 1);
        CeCmdHudShortName(selStruct.name, false, true, gHudCard.title, sizeof(gHudCard.title));
        char prodShort[20] = "Unit";
        if (selStruct.queuedOption >= 0 && selStruct.queuedOption < selStruct.optionCount)
            CeCmdHudShortName(selStruct.options[selStruct.queuedOption].unitName, false, false, prodShort, sizeof(prodShort));
        else if (selStruct.lastProductName[0])
            CeCmdHudShortName(selStruct.lastProductName, false, false, prodShort, sizeof(prodShort));
        if (selStruct.stage == CE_FACTORY_QUEUED) {
            gHudCard.showProgress = true;
            gHudCard.progressPercent = selStruct.percent;
            snprintf(gHudCard.progressLabel, sizeof(gHudCard.progressLabel), "Building %s %d%%", prodShort, selStruct.percent);
        } else if (selStruct.stage == CE_FACTORY_LAUNCHING) {
            gHudCard.showProgress = true;
            gHudCard.progressPercent = 100;
            snprintf(gHudCard.progressLabel, sizeof(gHudCard.progressLabel), "Launching %s", prodShort);
        } else if (selStruct.stage == CE_FACTORY_READY) {
            snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Ready - %s deployed", prodShort);
        } else if (selStruct.stage == CE_FACTORY_CANCELLED) {
            snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Build order cancelled");
        } else if (selStruct.stage == CE_FACTORY_BLOCKED) {
            snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Blocked or offline");
        } else {
            bool anyReady = false, anySpawning = false, anyEnabled = false;
            int firstRem = -1;
            for (int k = 0; k < selStruct.optionCount; ++k) {
                if (selStruct.options[k].ready) {
                    if (!anyReady) firstRem = selStruct.options[k].remaining;
                    anyReady = true;
                }
                if (selStruct.options[k].spawning) anySpawning = true;
                if (selStruct.options[k].enabled) anyEnabled = true;
            }
            if (anyReady && firstRem > 0)
                snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Ready - %d batch%s available", firstRem, firstRem == 1 ? "" : "es");
            else if (anyReady)
                snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Idle - Select build order");
            else if (anySpawning)
                snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Deploying active wave");
            else if (anyEnabled)
                snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Reserve depleted");
            else
                snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Factory offline");
        }
        const bool exerciseBusy = selStruct.isExercise &&
            (selStruct.stage == CE_FACTORY_QUEUED || selStruct.stage == CE_FACTORY_LAUNCHING || selStruct.stage == CE_FACTORY_READY);
        const bool queueFull = selStruct.queueCount >= kCeMaxStructureQueue;
        gHudCard.hasRally = selStruct.hasRally;
        gHudCard.queueCount = selStruct.queueCount < kCeHudQueueSlots ? selStruct.queueCount : kCeHudQueueSlots;
        for (int q = 0; q < gHudCard.queueCount; ++q) {
            const int opt = selStruct.queueOptions[q];
            const char* rawName = (opt >= 0 && opt < selStruct.optionCount) ? selStruct.options[opt].unitName : "Unit";
            CeCmdHudShortName(rawName, false, false, gHudCard.queueLabels[q], sizeof(gHudCard.queueLabels[q]));
        }
        if (selStruct.hasRally && !gHudCard.showProgress && gHudCard.subtitle[0]) {
            const size_t used = strlen(gHudCard.subtitle);
            if (used + 16 < sizeof(gHudCard.subtitle))
                snprintf(gHudCard.subtitle + used, sizeof(gHudCard.subtitle) - used, "  Rally set");
        }
        static const char* const kBuildHotkeys[4] = {"U", "I", "O", "K"};
        for (int k = 0; k < selStruct.optionCount && k < 4; ++k) {
            CeCmdCardButton& b = gHudCard.buttons[k];
            b.action = CeCmdCardAction(CE_CARD_BUILD_0 + k);
            char unitShort[20];
            CeCmdHudShortName(selStruct.options[k].unitName, false, false, unitShort, sizeof(unitShort));
            // Trim trailing " Tank" / " Jeep" on compact 4-column factory buttons so "Sabre Tank" renders as "Sabre" without clipping.
            const size_t ulen = strlen(unitShort);
            if (ulen > 8 && strcmp(unitShort + ulen - 5, " Tank") == 0) unitShort[ulen - 5] = 0;
            else if (ulen > 8 && strcmp(unitShort + ulen - 5, " Jeep") == 0) unitShort[ulen - 5] = 0;
            snprintf(b.label, sizeof(b.label), "%s", unitShort);
            snprintf(b.hotkey, sizeof(b.hotkey), "%s", kBuildHotkeys[k]);
            const bool stockOk = selStruct.options[k].remaining < 0 || selStruct.options[k].queuedCount < selStruct.options[k].remaining;
            b.enabled = selStruct.isExercise ? (!exerciseBusy && selStruct.options[k].ready)
                                             : (!queueFull && selStruct.options[k].enabled && stockOk);
            b.active = (selStruct.stage == CE_FACTORY_QUEUED || selStruct.stage == CE_FACTORY_LAUNCHING) && selStruct.queuedOption == k;
            b.badgeCount = selStruct.options[k].queuedCount;
        }
        if (selStruct.isExercise && selStruct.stage == CE_FACTORY_READY) {
            const int delOrd = CeCmdDeliveredSquad();
            gHudCard.buttons[4].action = CE_CARD_SELECT_DELIVERED;
            snprintf(gHudCard.buttons[4].label, sizeof(gHudCard.buttons[4].label), "Select");
            gHudCard.buttons[4].enabled = delOrd >= 0;
            gHudCard.buttons[5].action = CE_CARD_TAKE_DELIVERED;
            snprintf(gHudCard.buttons[5].label, sizeof(gHudCard.buttons[5].label), "Pilot");
            snprintf(gHudCard.buttons[5].hotkey, sizeof(gHudCard.buttons[5].hotkey), "Ent");
            gHudCard.buttons[5].enabled = delOrd >= 0 && CePlayUnitCanTakeDelivery();
            gHudCard.buttons[6].action = CE_CARD_RALLY;
            snprintf(gHudCard.buttons[6].label, sizeof(gHudCard.buttons[6].label), "Rally");
            snprintf(gHudCard.buttons[6].hotkey, sizeof(gHudCard.buttons[6].hotkey), "RMB");
            gHudCard.buttons[6].enabled = true;
            gHudCard.buttons[6].active = gRallyArmed || selStruct.hasRally;
        } else {
            gHudCard.buttons[4].action = CE_CARD_RALLY;
            snprintf(gHudCard.buttons[4].label, sizeof(gHudCard.buttons[4].label), "Rally");
            snprintf(gHudCard.buttons[4].hotkey, sizeof(gHudCard.buttons[4].hotkey), "RMB");
            gHudCard.buttons[4].enabled = true;
            gHudCard.buttons[4].active = gRallyArmed || selStruct.hasRally;
            gHudCard.buttons[5].action = CE_CARD_CANCEL_BUILD;
            snprintf(gHudCard.buttons[5].label, sizeof(gHudCard.buttons[5].label), "Cancel");
            gHudCard.buttons[5].hotkey[0] = 0;
            gHudCard.buttons[5].enabled = selStruct.stage == CE_FACTORY_QUEUED || selStruct.queueCount > 0;
        }
        return;
    }

    // Unit or Squad Command Card
    const CeCmdSquad* sq = ByOrdinal(gSelected);
    bool canMove = false, canAttack = false, canPatrol = false, canHold = false;
    bool canFollow = false, canTake = false, canReturn = false, canFallback = false;
    bool armedMove = false, armedAttack = false, followActive = false;
    if (selUnits > 0) {
        gHudCard.hasSelection = true;
        gHudCard.isMulti = selUnits > 1;
        float lifeSum = 0.f, maxSum = 0.f;
        const CeCmdUnitSnapshot* firstUnit = NULL;
        int ownedCount = 0;
        for (int i = 0; i < gUnitNativeCount; ++i) {
            if (!gUnitUi.IsSelected(gUnitNative[i].key)) continue;
            if (!firstUnit) firstUnit = &gUnitNative[i];
            if (gUnitNative[i].life > 0.f) lifeSum += gUnitNative[i].life;
            if (gUnitNative[i].maxLife > 0.f) maxSum += gUnitNative[i].maxLife;
            const CeCmdSquad* usq = ByOrdinal(gUnitNative[i].ordinal);
            const bool deploys = gUnitNative[i].deploys || (usq && usq->deploys) || strstr(gUnitNative[i].name, "Artillery") != NULL;
            const bool mobile = gUnitNative[i].groundPoint || gUnitNative[i].airUnit || gUnitNative[i].navalUnit;
            if (gUnitNative[i].commandable) {
                if (mobile) {
                    canHold = true;
                    canMove = true;
                    canAttack = true;
                    canFallback = true;
                    if (!deploys) { canFollow = true; canPatrol = true; }
                } else if (gUnitNative[i].turretUnit) {
                    canHold = true;
                    canAttack = true;
                }
            }
            if (gUnitNative[i].orderOwned) {
                ++ownedCount;
                canReturn = true;
                CeCmdUnitOrderView ov = {};
                if (CeCmdUnitOrderRead(gUnitNative[i].key, &ov) && ov.followBe) followActive = true;
            }
            if (usq && UnitWholeSquad(gUnitNative[i].ordinal)) {
                canHold = true;
                canMove = true;
                canAttack = true;
                canFallback = true;
                if (!usq->deploys) { canFollow = true; canPatrol = true; }
                if (usq->verb != CE_CMD_NONE) canReturn = true;
                if (usq->followBe) followActive = true;
            }
        }
        gHudCard.hasArmour = true;
        gHudCard.armourRatio = CeCmdHudArmourRatio(lifeSum, maxSum, selUnits, selUnits);
        if (selUnits == 1 && firstUnit) {
            CeCmdHudShortName(firstUnit->name, false, false, gHudCard.title, sizeof(gHudCard.title));
            CeCmdUnitOrderView ov = {};
            const char* ordStr = "AI";
            if (CeCmdUnitOrderRead(firstUnit->key, &ov) && ov.owned) {
                ordStr = ov.followBe ? "Following BE" :
                         ov.order == CE_UNIT_ORDER_ATTACK ? "Focus Fire" :
                         ov.order == CE_UNIT_ORDER_PATROL ? "Patrolling" :
                         ov.order == CE_UNIT_ORDER_ADVANCE ? "Attack-Move" :
                         ov.order == CE_UNIT_ORDER_FALLBACK ? "Falling Back" :
                         ov.order == CE_UNIT_ORDER_MOVE ? "Moving" :
                         ov.order == CE_UNIT_ORDER_HOLD ? "Holding" : "AI";
            }
            snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Order: %s", ordStr);
            struct TakeCheck { const char* reason; } chk = {};
            canTake = CeCmdUnitVisit(firstUnit->key, [](CUnit* unit, int number, void* user) -> bool {
                TakeCheck* c = static_cast<TakeCheck*>(user);
                return CePlayUnitCanTakeSelection(CePlayUnitSelectionWorld(), unit, number, &c->reason);
            }, &chk);
        } else {
            snprintf(gHudCard.title, sizeof(gHudCard.title), "Units Selected");
            snprintf(gHudCard.countBadge, sizeof(gHudCard.countBadge), "x%d", selUnits);
            snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), followActive ? "Order: Following BE" : (ownedCount ? "Order: Active" : "Order: Squad AI"));
        }
        UnitPanel::Action armedAct = UnitPanel::Action::Move;
        if (gUnitUi.ArmedAction(&armedAct)) {
            armedMove = armedAct == UnitPanel::Action::Move;
            armedAttack = armedAct == UnitPanel::Action::Advance;
        }
        if (gArmed && gStrategicClickOrder == CE_CMD_ADVANCE) armedAttack = true;
        if (gArmed && gStrategicClickOrder == CE_CMD_MOVE) armedMove = true;
    } else if (sq) {
        gHudCard.hasSelection = true;
        gHudCard.isMulti = gSel.n > 1;
        gHudCard.hasArmour = true;
        gHudCard.armourRatio = CeCmdHudArmourRatio(sq->life, sq->maxLife, sq->members, sq->peak);
        snprintf(gHudCard.title, sizeof(gHudCard.title), "%s",
                 sq->unit[0] ? sq->unit : (sq->vehicles ? "Vehicles" : "Infantry"));
        if (gSel.n > 1)
            snprintf(gHudCard.countBadge, sizeof(gHudCard.countBadge), "x%d +%d", sq->members, gSel.n - 1);
        else
            snprintf(gHudCard.countBadge, sizeof(gHudCard.countBadge), "x%d", sq->members);
        const char* sqOrd = sq->followBe ? "Following BE" :
                            sq->verb == CE_CMD_ATTACK_TARGET ? "Focus Fire" :
                            sq->verb == CE_CMD_PATROL ? "Patrolling" :
                            sq->verb == CE_CMD_PACK_MOVE ? "Pack-Moving" : OrderName(*sq);
        snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Order: %s%s", sqOrd, sq->deploys ? "   Pack-move / Hold" : "");
        canMove = true;
        canAttack = true;
        canPatrol = !sq->deploys;
        canHold = true;
        canFollow = !sq->deploys;
        canFallback = true;
        canTake = CanTakeSelectedSquadUnit(NULL);
        canReturn = sq->verb != CE_CMD_NONE;
        followActive = sq->followBe;
        if (!canReturn || !followActive || !canPatrol) {
            for (int i = 0; i < gSel.n; ++i)
                if (const CeCmdSquad* ms = ByOrdinal(gSel.ids[i])) {
                    if (ms->verb != CE_CMD_NONE) canReturn = true;
                    if (ms->followBe) followActive = true;
                    if (!ms->deploys) canPatrol = true;
                }
        }
        armedMove = gArmed && gStrategicClickOrder == CE_CMD_MOVE;
        armedAttack = gArmed && gStrategicClickOrder == CE_CMD_ADVANCE;
    } else {
        snprintf(gHudCard.title, sizeof(gHudCard.title), "No Unit or Squad Picked");
        snprintf(gHudCard.subtitle, sizeof(gHudCard.subtitle), "Click a unit, squad or placard");
    }

    static const char* const labels[] = {"Move", "Advance", "Hold", "Fall Back"};
    (void)labels;
    gHudCard.buttons[0] = {CE_CARD_MOVE,         "Move",      "RMB", canMove,     armedMove,    0};
    gHudCard.buttons[1] = {CE_CARD_ATTACK,       "Attack",    "G",   canAttack,   armedAttack,  0};
    gHudCard.buttons[2] = {CE_CARD_PATROL,       "Patrol",    "P",   canPatrol,   gPatrolArmed, 0};
    gHudCard.buttons[3] = {CE_CARD_HOLD,         "Hold",      "H",   canHold,     false,        0};
    gHudCard.buttons[4] = {CE_CARD_FOLLOW_BE,    "Follow",    "Spc", canFollow,   followActive, 0};
    gHudCard.buttons[5] = {CE_CARD_TAKE_CONTROL, "Pilot",     "Ent", canTake,     false,        0};
    gHudCard.buttons[6] = {CE_CARD_RETURN_AI,    "Return",    "Del", canReturn,   false,        0};
    gHudCard.buttons[7] = {CE_CARD_FALLBACK,     "Fall Back", "B",   canFallback, false,        0};
}

void StrategicTitle(char* out, unsigned room) {
    if (gMatch.nodes > 0)
        snprintf(out, room, "Commander   Battle Line %d of %d   Bases %d to %d", gMatch.held, gMatch.nodes, gMatch.buildings[0], gMatch.buildings[1]);
    else if (gMatch.buildings[0] > 0 || gMatch.buildings[1] > 0)
        snprintf(out, room, "Commander   Bases %d to %d", gMatch.buildings[0], gMatch.buildings[1]);
    else snprintf(out, room, "Commander");
}
void StrategicTitleDisplay(char* out, unsigned room) {
    if (gMatch.nodes > 0)
        snprintf(out, room, "Commander   Battle Line %d of %d   Bases %d - %d", gMatch.held, gMatch.nodes, gMatch.buildings[0], gMatch.buildings[1]);
    else if (gMatch.buildings[0] > 0 || gMatch.buildings[1] > 0)
        snprintf(out, room, "Commander   Bases %d - %d", gMatch.buildings[0], gMatch.buildings[1]);
    else snprintf(out, room, "Commander");
}
// Compact top-right utility prompt (keeps full bottom bar clear for RTS placards and command card).
void StrategicPrompt(char* out, unsigned room) {
    const char* const action[5] = {"Right Click Move", "H Hold", "C Focus", "F1 Help", "Esc Cockpit"};
    (void)action;
    snprintf(out, room, "F1 Help   Esc Cockpit");
}
// Legacy two-line squad summary kept for callers and tests.
void StrategicCardLines(char* first, char* second, unsigned room) {
    const CeCmdSquad* squad = ByOrdinal(gSelected);
    if (!squad) {
        snprintf(first, room, "No Unit or Squad Picked");
        snprintf(second, room, "Click a unit, squad or placard");
        return;
    }
    snprintf(first, room, "%s   %d unit%s", squad->unit[0] ? squad->unit : (squad->vehicles ? "Vehicles" : "Infantry"), squad->members, squad->members == 1 ? "" : "s");
    if (gSel.n > 1) snprintf(first + strlen(first), room - strlen(first), "   +%d squad%s", gSel.n - 1, gSel.n == 2 ? "" : "s");
    snprintf(second, room, "Order: %s%s", OrderName(*squad), squad->deploys ? "   Hold only" : "");
}
float StrategicCardWidth() {
    return gHudLayout.valid ? gHudLayout.barRect.w : kCardW * L.s;
}
int FactoryCardAt(float x, float y) {
    if (gDown[DIK_F1]) return -1;
    CeFactoryView f;
    if (!CeFactoryRead(f)) return -1;
    const float u=L.s, left=8*u, top=56*u, width=196*u;
    const int height = !f.selected ? 24 : (f.stage == CE_FACTORY_READY ? 122 : 99);
    if (x<left || x>=left+width || y<top || y>=top+height*u) return -1;
    if (!f.selected) return 1;
    const float row=(y-top)/u;
    if (row >= 52 && row < 73) return f.stage == CE_FACTORY_READY ? 5 : 2;
    if (row >= 74 && row < 96) return f.stage == CE_FACTORY_READY ? 6 : f.stage == CE_FACTORY_QUEUED ? 3 : 4;
    if (f.stage == CE_FACTORY_READY && row >= 97 && row < 119) return 4;
    return 0;
}
bool StrategicPanelAt(float x, float y) {
    if (gDown[DIK_F1] && gActiveHelpRectValid &&
        x >= gActiveHelpRect.x0 && x < gActiveHelpRect.x1 &&
        y >= gActiveHelpRect.y0 && y < gActiveHelpRect.y1) return true;
    if (FactoryCardAt(x,y) >= 0 || UnitPanelAt(x,y)) return true;
    const float u = L.s;
    char text[160];
    StrategicTitleDisplay(text, sizeof text);
    if (y < 30.f * u && x < 48.f * u + TextWidth(text, u)) return true;
    StrategicPrompt(text, sizeof text);
    if (y < 30.f * u && x >= L.w - (44.f * u + TextWidth(text, u))) return text[0] != 0;
    const CeCmdHudLayout lay = CeCmdHudComputeLayout(L.w, L.h, L.s, StrategicUiBottom(), gHudPlacardCount, gHudPage);
    if (CeCmdHudHitTest(lay, x, y).kind != CE_HUD_HIT_NONE) return true;
    if (gHudCard.isStructure && gHudCard.queueCount > 0) {
        const CeCmdHudQueueLayout ql = CeCmdHudComputeQueueLayout(lay, gHudCard.queueCount);
        if (ql.valid && CeCmdHudRectContains(ql.stripRect, x, y)) return true;
    }
    if (gMinimapVisible && !gDown[DIK_F1]) {
        const CeCmdMinimapLayout mm = CeCmdMinimapComputeLayout(lay, gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1);
        if (CeCmdMinimapHitTest(mm, x, y)) return true;
    }
    return false;
}
bool StrategicRectsOverlap(float ax0, float ay0, float ax1, float ay1,
                           float bx0, float by0, float bx1, float by1) {
    return ax0 < bx1 && ax1 > bx0 && ay0 < by1 && ay1 > by0;
}

// True only when a world-space overlay rect lies inside the viewport and clears every
// active HUD panel (top title/help capsules, bottom RTS bar, notice toast, F1 help,
// factory card, and dialogue reservation) so world markers never bleed over HUD text.
bool StrategicRectClearsHud(float x0, float y0, float x1, float y1) {
    if (x0 < 0.f || y0 < 0.f || x1 > L.w || y1 > L.h) return false;
    const float u = L.s;
    const float pad = 2.f * u;
    char text[160];
    StrategicTitleDisplay(text, sizeof text);
    if (StrategicRectsOverlap(x0, y0, x1, y1, 16.f * u - pad, 4.f * u, 48.f * u + TextWidth(text, u) + pad, 30.f * u + pad))
        return false;
    StrategicPrompt(text, sizeof text);
    if (text[0] && StrategicRectsOverlap(x0, y0, x1, y1, L.w - (44.f * u + TextWidth(text, u)) - pad, 4.f * u, L.w, 30.f * u + pad))
        return false;
    const CeCmdHudLayout lay = gHudLayout.valid
        ? gHudLayout
        : CeCmdHudComputeLayout(L.w, L.h, L.s, StrategicUiBottom(), gHudPlacardCount, gHudPage);
    if (lay.valid && StrategicRectsOverlap(x0, y0, x1, y1,
            0.f, lay.barRect.y - pad,
            float(L.w), float(L.h)))
        return false;
    if (lay.valid && gHudCard.isStructure && gHudCard.queueCount > 0) {
        const CeCmdHudQueueLayout ql = CeCmdHudComputeQueueLayout(lay, gHudCard.queueCount);
        if (ql.valid && StrategicRectsOverlap(x0, y0, x1, y1,
                ql.stripRect.x - pad, ql.stripRect.y - pad,
                ql.stripRect.x + ql.stripRect.w + pad, ql.stripRect.y + ql.stripRect.h + pad))
            return false;
    }
    if (lay.valid && gMinimapVisible && !gDown[DIK_F1]) {
        const CeCmdMinimapLayout mm = CeCmdMinimapComputeLayout(lay, gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1);
        if (mm.valid && StrategicRectsOverlap(x0, y0, x1, y1,
                mm.frameRect.x - pad, mm.frameRect.y - pad,
                mm.frameRect.x + mm.frameRect.w + pad, mm.frameRect.y + mm.frameRect.h + pad))
            return false;
    }
    if (gActiveNoticeRectValid && StrategicRectsOverlap(x0, y0, x1, y1,
            gActiveNoticeRect.x0 - pad, gActiveNoticeRect.y0 - pad,
            gActiveNoticeRect.x1 + pad, gActiveNoticeRect.y1 + pad))
        return false;
    if (gActiveHelpRectValid && StrategicRectsOverlap(x0, y0, x1, y1,
            gActiveHelpRect.x0 - pad, gActiveHelpRect.y0 - pad,
            gActiveHelpRect.x1 + pad, gActiveHelpRect.y1 + pad))
        return false;
    CeFactoryView f;
    if (!gDown[DIK_F1] && CeFactoryRead(f)) {
        const float fx = 8.f * u, fy = 56.f * u, fw = 196.f * u;
        const float fh = (f.selected ? (f.stage == CE_FACTORY_READY ? 122.f : 99.f) : 24.f) * u;
        if (StrategicRectsOverlap(x0, y0, x1, y1, fx - pad, fy - pad, fx + fw + pad, fy + fh + pad))
            return false;
    }
    const UnitPanel::PanelLayout& up = gUnitUi.Panel().Layout();
    if (up.visible && StrategicRectsOverlap(x0, y0, x1, y1, up.panel.x, up.panel.y, up.panel.x + up.panel.w, up.panel.y + up.panel.h))
        return false;
    if (StrategicDialogueAt(x0, y0) || StrategicDialogueAt(x1, y0) ||
        StrategicDialogueAt(x0, y1) || StrategicDialogueAt(x1, y1))
        return false;
    return true;
}

// CE_STRATEGIC_SLICE_3_END

// CE_STRATEGIC_SLICE_5B_BEGIN
void RtsHudResetState() {
    gHudLayout = CeCmdHudLayout{};
    gHudClick.Reset();
    gHudFollowSquad = -1;
    gPatrolArmed = false;
    gRallyArmed = false;
    gMinimapDragging = false;
    gHoverHostile = kCeEntityHandleInvalid;
    gStructFocusHandle = kCeEntityHandleInvalid;
    gActiveNoticeRectValid = false;
    gActiveHelpRectValid = false;
    for (int i = 0; i < kCeHudCardButtons; ++i) gHudBtnFlashNs[i] = 0;
}

bool RtsHudFindBattleEngineRally(float* outX, float* outY) {
    CBattleEngine* engine = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL;
    if (!engine) return false;
    const float ex = engine->GetPos().X, ey = engine->GetPos().Y;
    if (CeCmdMarchLand(ex, ey)) { *outX = ex; *outY = ey; return true; }
    static const float kDirs[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{0.707f,0.707f},{-0.707f,0.707f},{0.707f,-0.707f},{-0.707f,-0.707f}};
    for (float rad = 12.f; rad <= 36.f; rad += 12.f) {
        for (int d = 0; d < 8; ++d) {
            const float cx = ex + kDirs[d][0] * rad, cy = ey + kDirs[d][1] * rad;
            if (CeCmdMarchLand(cx, cy)) { *outX = cx; *outY = cy; return true; }
        }
    }
    // Even if pilot is over open water, return BE coords so air/naval forces can still escort!
    *outX = ex; *outY = ey;
    return true;
}

void RtsHudOrderFollowBe() {
    float rx = 0.f, ry = 0.f;
    if (!RtsHudFindBattleEngineRally(&rx, &ry)) { Note("Battle Engine is unavailable."); return; }
    int given = 0;
    const char* refusal = NULL;
    if (gUnitUi.SelectionCount()) {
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
                if (CeCmdIssueFollowBe && CeCmdIssueFollowBe(u.ordinal, rx, ry, &why)) ++given;
                else if (!refusal && why) refusal = why;
            } else {
                if (CeCmdUnitFollowBe && CeCmdUnitFollowBe(u.key, rx, ry)) ++given;
            }
        }
        if (given > 0) {
            gOrderNs = Ns();
            CeCmdVoicePlay(CE_VOICE_FOLLOW, gOrderNs);
            Note("Following Battle Engine.");
            return;
        }
        Note(refusal ? refusal : "Follow is unavailable for this selection.");
        return;
    }
    if (!ByOrdinal(gSelected)) { Note("Pick a unit or squad first."); return; }
    for (int i = 0; i < gSel.n; ++i) {
        const char* why = NULL;
        if (CeCmdIssueFollowBe ? CeCmdIssueFollowBe(gSel.ids[i], rx, ry, &why)
                               : CeCmdIssue(gSel.ids[i], CE_CMD_ADVANCE, rx, ry, &why))
            ++given;
        else if (!refusal && why) refusal = why;
    }
    if (!given) { Note(refusal ? refusal : "Fly near land so ground units can follow."); return; }
    gHudFollowSquad = gSelected;
    gOrderNs = Ns();
    CeCmdVoicePlay(CE_VOICE_FOLLOW, gOrderNs);
    Note(given == 1 ? "Following Battle Engine." : "Squads following Battle Engine.");
}

void RtsHudTakeControl() {
    CeCmdStructureView selStruct = {};
    if (CeCmdStructureSelected(&selStruct) && selStruct.isExercise && selStruct.stage == CE_FACTORY_READY) {
        const int ordinal = CeCmdDeliveredSquad();
        if (ordinal < 0) Note("Tank unavailable.");
        else if (!CePlayUnitCanTakeDelivery()) Note("Unit control is unavailable.");
        else { CeCmdStructureClearSelection(); SelectOnly(ordinal); Close(); CePlayUnitTakeDelivery(); }
        return;
    }
    if (gUnitUi.SelectionCount() == 1) {
        UnitAction(UnitPanel::Action::TakeControl);
        return;
    }
    CeCommandLifetimeKey key = {};
    if (CanTakeSelectedSquadUnit(&key)) {
        UnitTakeContext take = {};
        if (!CeCmdUnitVisit(key, UnitCanTake, &take)) {
            Note(take.reason ? take.reason : "Unit control is unavailable.");
            return;
        }
        Close();
        if (!PortCeCmdMapOpen() && CeCmdUnitVisit(key, UnitTake, &take)) return;
        Note(take.reason ? take.reason : "Unit control is unavailable.");
        return;
    }
    Note("Select an eligible friendly unit to take control.");
}

void RtsHudReturnAi() {
    gHudFollowSquad = -1;
    if (gUnitUi.SelectionCount()) {
        if (UnitAction(UnitPanel::Action::ReturnToAI))
            CeCmdVoicePlay(CE_VOICE_CANCEL, Ns());
        return;
    }
    if (!ByOrdinal(gSelected)) { Note("Pick a squad first."); return; }
    Order(CE_CMD_RELEASE, 0.f, 0.f);
}

void RtsHudExecuteCardAction(int btnIdx) {
    if (btnIdx < 0 || btnIdx >= kCeHudCardButtons) return;
    const CeCmdCardButton& btn = gHudCard.buttons[btnIdx];
    if (btn.action == CE_CARD_NONE) return;
    if (!btn.enabled) {
        if (gHudCard.isStructure) Note("Build order is currently unavailable.");
        else Note("Select a commandable unit or squad first.");
        return;
    }
    gHudBtnFlashNs[btnIdx] = Ns();
    CeCmdStructureView selStruct = {};
    if (btn.action >= CE_CARD_BUILD_0 && btn.action <= CE_CARD_BUILD_3) {
        const int opt = int(btn.action - CE_CARD_BUILD_0);
        if (CeCmdStructureSelected(&selStruct) && CeCmdStructureQueue(selStruct.thingNumber, opt)) {
            CeCmdStructureView updated = {};
            CeCmdStructureSelected(&updated);
            char unitShort[20];
            CeCmdHudShortName(selStruct.options[opt].unitName, false, false, unitShort, sizeof(unitShort));
            char msg[64];
            if (updated.queueCount > 1)
                snprintf(msg, sizeof(msg), "Queued %s (%d/%d).", unitShort, updated.queueCount, kCeMaxStructureQueue);
            else
                snprintf(msg, sizeof(msg), "Building %s.", unitShort);
            Note(msg);
            CeCmdVoicePlay(CE_VOICE_BUILD_QUEUE, Ns());
        } else {
            Note("Factory queue full or unavailable.");
        }
        return;
    }
    if (btn.action == CE_CARD_CANCEL_BUILD) {
        if (CeCmdStructureSelected(&selStruct) && CeCmdStructureCancel(selStruct.thingNumber)) {
            Note("Build order cancelled.");
            CeCmdVoicePlay(CE_VOICE_CANCEL, Ns());
        }
        return;
    }
    if (btn.action == CE_CARD_SELECT_DELIVERED) {
        const int ordinal = CeCmdDeliveredSquad();
        const CeCmdSquad* tank = ordinal >= 0 ? ByOrdinal(ordinal) : NULL;
        if (tank) {
            CeCmdStructureClearSelection();
            SelectOnly(ordinal);
            StartStrategicFocus(*tank);
            Note("Your tank selected.");
            CeCmdVoicePlay(CE_VOICE_SELECT_UNIT, Ns());
        } else Note("Tank unavailable. No order issued.");
        return;
    }
    if (btn.action == CE_CARD_TAKE_DELIVERED) {
        const int ordinal = CeCmdDeliveredSquad();
        if (ordinal < 0) Note("Tank unavailable.");
        else if (!CePlayUnitCanTakeDelivery()) Note("Unit control is unavailable.");
        else { CeCmdStructureClearSelection(); SelectOnly(ordinal); Close(); CePlayUnitTakeDelivery(); }
        return;
    }
    if (btn.action == CE_CARD_RALLY) {
        if (gRallyArmed) {
            gRallyArmed = false;
            Note("Rally cancelled.");
        } else {
            gArmed = false;
            gPatrolArmed = false;
            gUnitUi.CancelArmedTarget();
            gRallyArmed = true;
            Note("Rally: click ground or minimap.");
        }
        return;
    }
    if (btn.action == CE_CARD_MOVE) {
        StrategicArm(CE_CMD_MOVE);
        return;
    }
    if (btn.action == CE_CARD_ATTACK) {
        StrategicArm(CE_CMD_ADVANCE);
        return;
    }
    if (btn.action == CE_CARD_PATROL) {
        StrategicArmPatrol();
        return;
    }
    if (btn.action == CE_CARD_HOLD) {
        gArmed = false;
        gPatrolArmed = false;
        gRallyArmed = false;
        gHudFollowSquad = -1;
        if (gUnitUi.SelectionCount()) {
            if (UnitAction(UnitPanel::Action::Hold))
                CeCmdVoicePlay(CE_VOICE_HOLD, Ns());
        } else Order(CE_CMD_HOLD, 0.f, 0.f);
        return;
    }
    if (btn.action == CE_CARD_FOLLOW_BE) {
        gArmed = false;
        gPatrolArmed = false;
        gRallyArmed = false;
        RtsHudOrderFollowBe();
        return;
    }
    if (btn.action == CE_CARD_TAKE_CONTROL) {
        gArmed = false;
        gPatrolArmed = false;
        gRallyArmed = false;
        RtsHudTakeControl();
        return;
    }
    if (btn.action == CE_CARD_RETURN_AI) {
        gArmed = false;
        gPatrolArmed = false;
        gRallyArmed = false;
        RtsHudReturnAi();
        return;
    }
    if (btn.action == CE_CARD_FALLBACK) {
        gArmed = false;
        gPatrolArmed = false;
        gRallyArmed = false;
        gHudFollowSquad = -1;
        if (gUnitUi.SelectionCount()) {
            RtsIssueUnitFallback();
        } else Order(CE_CMD_FALLBACK, 0.f, 0.f);
        return;
    }
}

void RtsHudFocusStructure(int thingNumber) {
    gStructFocusHandle = thingNumber > 0 ? static_cast<CeEntityHandle>(thingNumber) : kCeEntityHandleInvalid;
    CeCmdSquad focus = {};
    focus.ordinal = kStructureFocus;
    StartStrategicFocus(focus);
}

bool RtsHudPointerDown(float px, float py, bool shift) {
    BuildRtsHudModel(NULL, 0);
    if (gHudCard.isStructure && gHudCard.queueCount > 0) {
        const CeCmdHudQueueLayout ql = CeCmdHudComputeQueueLayout(gHudLayout, gHudCard.queueCount);
        const int qSlot = CeCmdHudQueueHitTest(ql, px, py, gHudCard.queueCount);
        if (qSlot >= 0) {
            CeCmdStructureView selStruct = {};
            if (CeCmdStructureSelected(&selStruct) && CeCmdStructureCancelAt(selStruct.thingNumber, qSlot)) {
                Note(qSlot == 0 ? "Active build cancelled." : "Queued build removed.");
                CeCmdVoicePlay(CE_VOICE_CANCEL, Ns());
            }
            return true;
        }
        if (ql.valid && CeCmdHudRectContains(ql.stripRect, px, py)) return true;
    }
    const CeCmdHudHit hit = CeCmdHudHitTest(gHudLayout, px, py);
    if (hit.kind == CE_HUD_HIT_NONE) return false;
    if (hit.kind == CE_HUD_HIT_PREV_PAGE) {
        if (gHudPage > 0) --gHudPage;
        return true;
    }
    if (hit.kind == CE_HUD_HIT_NEXT_PAGE) {
        if (gHudPage + 1 < gHudLayout.totalPages) ++gHudPage;
        return true;
    }
    if (hit.kind == CE_HUD_HIT_CARD_BUTTON) {
        RtsHudExecuteCardAction(hit.index);
        return true;
    }
    if (hit.kind == CE_HUD_HIT_PLACARD && hit.index >= 0 && hit.index < gHudPlacardCount) {
        const CeCmdPlacard& pl = gHudPlacards[hit.index];
        const std::uint64_t now = Ns();
        const bool dbl = gHudClick.RegisterClick(pl.kind, pl.id, now);
        gArmed = false;
        gPatrolArmed = false;
        gRallyArmed = false;
        if (pl.kind == CE_PLACARD_STRUCTURE) {
            gUnitUi.ClearSelection(); gUnitUi.Cancel();
            SelectOnly(-1);
            if (CeCmdStructureSelect(pl.id)) {
                CeCmdVoicePlay(CE_VOICE_SELECT_STRUCTURE, now);
                if (dbl) RtsHudFocusStructure(pl.id);
            }
            return true;
        }
        if (pl.kind == CE_PLACARD_SQUAD) {
            const CeCmdSquad* sq = ByOrdinal(pl.id);
            if (!sq) return true;
            if (!sq->commandable) {
                Note(WhyText(sq->why));
                if (dbl) StartStrategicFocus(*sq);
                return true;
            }
            gUnitUi.ClearSelection(); gUnitUi.Cancel();
            CeFactoryLeaveSelection();
            if (shift) SelectToggle(pl.id);
            else SelectOnly(pl.id);
            CeCmdVoicePlay(CE_VOICE_SELECT_UNIT, now);
            if (dbl) StartStrategicFocus(*sq);
            return true;
        }
        if (pl.kind == CE_PLACARD_UNIT && (pl.hasValidId || uint32_t(pl.id) != 0u)) {
            int foundIdx = -1;
            for (int i = 0; i < gUnitNativeCount; ++i) {
                if (uint32_t(gUnitNative[i].key.id) == uint32_t(pl.id)) { foundIdx = i; break; }
            }
            if (foundIdx >= 0) {
                if (!gUnitUi.IsSelected(gUnitNative[foundIdx].key)) {
                    // Clicking an unselected standalone unit placard focuses it and selects it cleanly.
                    SelectOnly(-1); CeFactoryLeaveSelection();
                    const UnitControl::ScreenCircle& sc = gUnitRows[foundIdx].screen;
                    if (sc.projected) {
                        gUnitUi.PointerDown(sc.x, sc.y);
                        gUnitUi.PointerUp(sc.x, sc.y, {shift, false});
                    }
                }
                if (dbl) {
                    gUnitFocusCount = 1;
                    gUnitFocusKeys[0] = gUnitNative[foundIdx].key;
                    CeCmdSquad focus = {};
                    focus.ordinal = kUnitFocus;
                    StartStrategicFocus(focus);
                } else {
                    CeCmdVoicePlay(CE_VOICE_SELECT_UNIT, now);
                }
            }
            return true;
        }
    }
    return true;
}

bool RtsHudPickStructureWorld(float px, float py) {
    CeWorldViewSample view;
    if (!StrategicViewRead(&view)) return false;
    CeCmdStructureView structs[kCeMaxStructures];
    const int count = CeCmdStructureList(structs, kCeMaxStructures);
    bool foundBest = false;
    int bestThing = 0;
    float bestDist = 1e30f;
    const float reach = 18.f * L.s;
    for (int i = 0; i < count; ++i) {
        CeViewPoint pt;
        if (!StrategicPixel(view, structs[i].x, structs[i].y, &pt) || !StrategicWorldArea(pt.x, pt.y)) continue;
        const float dx = pt.x - px, dy = pt.y - py, d = dx * dx + dy * dy;
        if (d <= reach * reach && d < bestDist) { bestDist = d; bestThing = structs[i].thingNumber; foundBest = true; }
    }
    if (foundBest && CeCmdStructureSelect(bestThing)) {
        gUnitUi.ClearSelection();
        SelectOnly(-1);
        CeCmdVoicePlay(CE_VOICE_SELECT_STRUCTURE, Ns());
        return true;
    }
    return false;
}

// The bottom RTS command card owns its clicks; no click on a button also reaches
// the battlefield. Button geometry is shared by drawing and hit testing.
int StrategicButtonAt(float x, float y) {
    const CeCmdHudLayout lay = CeCmdHudComputeLayout(L.w, L.h, L.s, StrategicUiBottom(), gHudPlacardCount, gHudPage);
    const CeCmdHudHit hit = CeCmdHudHitTest(lay, x, y);
    if (hit.kind == CE_HUD_HIT_CARD_BUTTON && hit.index >= 0 && hit.index < 4) return hit.index;
    return -1;
}

// CE_STRATEGIC_SLICE_5B_END

// CE_STRATEGIC_SLICE_8_BEGIN
void StrategicPanel(float x, float y, float w, float h, float t, float alpha) {
    if (HasHudCapsuleArt()) {
        DrawBeaCurvedPanel(x, y, w, h, (std::min)(h, 22.f * L.s), 0xb406101c, kCapsuleCap, true, alpha);
        return;
    }
    Box(x, y, w, h, Faded(kPanel, alpha));
    Outline(x, y, w, h, (std::max)(1.f, floorf(t * L.s)), Faded(kEdge, alpha));
    const float cap = (std::max)(2.f, 2.f * L.s), inset = h > 12.f * L.s ? 4.f * L.s : h * 0.2f;
    Box(x + cap, y + inset, cap, h - 2.f * inset, Faded(kCapsuleCap, alpha));
    Box(x + w - 2.f * cap, y + inset, cap, h - 2.f * inset, Faded(kCapsuleCap, alpha));
}

// How far a note is into its time on screen, as the alpha it is drawn with: it fades in and out over 12 Presents (0.2 s at 60 a second).
float NoteAlpha() {
    const unsigned now = PortPresentCount();
    if (!gNote[0] || now >= gNoteUntil) return 0.f;
    const unsigned shown = now + kNoteLength - gNoteUntil, left = gNoteUntil - now;
    const float in = float(shown) / 12.f, out = float(left) / 12.f;
    return (std::min)(1.f, (std::min)(in, out));
}

#ifdef CE_COMMANDER_TEST
// Optional readout of the same projection the selected mark uses, once per drawn view.
void TraceStrategicFocus(const CeWorldViewSample &view) {
    static int enabled = -1;
    if (enabled < 0) enabled = getenv("BEA_PORT_COMMANDER_CAMERA_TRACE") ? 1 : 0;
    if (!enabled) return;
    const CeCmdSquad *squad = ByOrdinal(gSelected);
    CeViewPoint pixel;
    if (squad && StrategicPixel(view, squad->x, squad->y, &pixel)) {
        CeCmdNote("map camera-pick %d %.2f %.2f %.3f %.3f %.3f %.3f %.3f %.3f", squad->ordinal,
                  pixel.x, pixel.y, gViewX + gViewSpan * .5f, gViewY + gViewSpan * .5f,
                  gStrategicFocusZ, gViewSpan, gStrategicYaw, gStrategicPitch);
    }
}
#endif

void DrawStrategicHints() {
    Refresh(); RefreshUnitFrame(); RefreshHostiles();
    CeWorldViewSample view;
    const bool haveView = StrategicViewRead(&view);
#ifdef CE_COMMANDER_TEST
    if (haveView) TraceStrategicFocus(view);
#endif
    const float u = L.s, t = (std::max)(1.f, floorf(u));
    // Build current frame HUD model and active toast/help rects BEFORE drawing any
    // world-space markers so selection boxes, rings, and structure bars never bleed over HUD panels.
    char forcesSummary[96] = "";
    BuildRtsHudModel(forcesSummary, sizeof forcesSummary);
    const float cardY = gHudLayout.valid ? gHudLayout.barRect.y : (StrategicUiBottom() - (40.f + kCardH) * u);

    gActiveHelpRectValid = false;
    gActiveNoticeRectValid = false;
    const float noticeAlpha = gDown[DIK_F1] ? 0.f : NoteAlpha();
    float noticeX = 0.f, noticeY = 0.f, noticeW = 0.f;
    if (noticeAlpha > 0.f) {
        noticeW = (std::min)(TextWidth(gNote, u), L.w - 32.f * u);
        if (gNoteAtUntil == gNoteUntil && gNoteAtX >= 0.f) {
            noticeX = floorf((std::min)((std::max)(16.f * u, gNoteAtX + 18.f * u), L.w - noticeW - 16.f * u));
            noticeY = floorf((std::min)((std::max)(36.f * u, gNoteAtY - LineHeight() - 18.f * u), cardY - LineHeight() - 16.f * u));
        } else {
            // Anchor global order confirmation notices cleanly near top-center below the Commander strip
            // so radio subtitles pushing the bottom dock upward never push notices over mid-screen units.
            noticeX = floorf((L.w - noticeW) * 0.5f);
            noticeY = floorf(38.f * u);
        }
        gActiveNoticeRect = {noticeX - 16.f * u, noticeY - 6.f * u,
                             noticeX + noticeW + 16.f * u, noticeY + LineHeight() + 6.f * u};
        gActiveNoticeRectValid = true;
    }
    if (gDown[DIK_F1]) {
        gActiveHelpRect = {8.f * u, 34.f * u, L.w - 8.f * u, (std::max)(34.f * u, cardY - 6.f * u)};
        gActiveHelpRectValid = true;
    }

    const float dragX = float(MOUSE_X), dragY = float(MOUSE_Y);
    const bool showBox = gBoxing && CeBoxIsDrag(gBoxX, gBoxY, dragX, dragY, kBoxSlack * u);
    CeCmdSel inBox = {};
    StrategicBoxPoint boxHits[kCeSelMax];
    if (showBox && haveView) StrategicBoxMembers(view, gBoxX, gBoxY, dragX, dragY, inBox, boxHits);
    gHover = haveView && StrategicWorldArea(float(MOUSE_X), float(MOUSE_Y))
        ? StrategicPick(view, float(MOUSE_X), float(MOUSE_Y)) : -1;
    // The squads: one mark each, the same size for all; a picked squad wears a white ring outside its mark, the one under the pointer a yellow one. The
    // orders of the picked squads are drawn first, under the marks: a line that grows from the squad to its goal and a goal that settles as it arrives.
    const float sinceOrder = float(SecondsBetween(gOrderNs, Ns()));
    const float grow = (std::min)(1.f, sinceOrder / 0.2f), settle = (std::min)(1.f, sinceOrder / 0.3f);
    if (haveView) for (int i = 0; i < gCount; ++i) {
        const CeCmdSquad& squad = gSquads[i];
        if (!squad.friendly) continue;
        // Focus-fire red target lock line
        if (squad.verb == CE_CMD_ATTACK_TARGET && squad.targetHandle != kCeEntityHandleInvalid) {
            const DWORD atkCol = squad.selected ? 0xffff4840u : 0x80ff4840u;
            CeViewPoint pixel, target;
            if (StrategicPixel(view, squad.x, squad.y, &pixel) && StrategicWorldArea(pixel.x, pixel.y) &&
                StrategicPixel(view, squad.targetX, squad.targetY, &target) && StrategicWorldArea(target.x, target.y)) {
                Dots(pixel.x, pixel.y, target.x, target.y, t, atkCol);
                GroundRing(view, squad.targetX, squad.targetY, GoalHeight(squad.targetX, squad.targetY, gStrategicFocusZ), 3.4f, (std::max)(1.5f, t), atkCol);
            }
            continue;
        }
        if (!CeCmdMarchesExtended(squad.verb) || (squad.arrived && squad.verb != CE_CMD_PATROL && squad.waypointCount == 0)) continue;
        const DWORD lineColour = squad.verb == CE_CMD_PATROL ? (squad.selected ? 0xff48f0ffu : 0x7048f0ffu) :
                                 (squad.selected ? kOrderLine : kGoalDim);
        CeViewPoint pixel, target;
        if (!StrategicPixel(view, squad.x, squad.y, &pixel) || !StrategicWorldArea(pixel.x, pixel.y)) {
            if (!StrategicPixel(view, squad.gx, squad.gy, &target) || !StrategicWorldArea(target.x, target.y)) continue;
            CeViewPoint last = target;
            for (int k = 1; k <= 40; ++k) {
                const float f = float(k) / 40.f;
                CeViewPoint p;
                if (!StrategicPixel(view, squad.gx + (squad.x - squad.gx) * f, squad.gy + (squad.y - squad.gy) * f, &p) || !StrategicWorldArea(p.x, p.y)) break;
                last = p;
            }
            Dots(target.x, target.y, last.x, last.y, t, lineColour);
            GroundRing(view, squad.gx, squad.gy, GoalHeight(squad.gx, squad.gy, gStrategicFocusZ), 3.f, (std::max)(1.5f, t), lineColour);
            continue;
        }
        if (!StrategicPixel(view, squad.gx, squad.gy, &target) || !StrategicWorldArea(target.x, target.y)) {
            if (StrategicRouteBearing(view, squad, pixel, t, target)) DrawRouteArrow(pixel, target, t);
            continue;
        }
        const float tx = pixel.x + (target.x - pixel.x) * grow, ty = pixel.y + (target.y - pixel.y) * grow, g = (12.f + 6.f * (1.f - settle)) * u;
        Dots(pixel.x, pixel.y, tx, ty, t, lineColour);
        (void)g;
        GroundRing(view, squad.gx, squad.gy, GoalHeight(squad.gx, squad.gy, gStrategicFocusZ), 3.f + 2.f * (1.f - settle), (std::max)(1.5f, t), lineColour);
        Box(target.x - u, target.y - u, 2.f * u, 2.f * u, lineColour);
        if (squad.verb == CE_CMD_PATROL) {
            CeViewPoint orig = {};
            if (StrategicPixel(view, squad.patrolOriginX, squad.patrolOriginY, &orig) && StrategicWorldArea(orig.x, orig.y)) {
                Dots(orig.x, orig.y, target.x, target.y, t, lineColour);
                GroundRing(view, squad.patrolOriginX, squad.patrolOriginY, GoalHeight(squad.patrolOriginX, squad.patrolOriginY, gStrategicFocusZ), 2.6f, (std::max)(1.5f, t), lineColour);
            }
        }
        if (squad.waypointCount > 0 && CeCmdSquadWaypoints) {
            CeCmdWaypointPoint wps[kCeCmdMaxWaypoints] = {};
            const int wn = CeCmdSquadWaypoints(squad.ordinal, wps, kCeCmdMaxWaypoints);
            CeViewPoint prev = target;
            bool prevOk = StrategicWorldArea(prev.x, prev.y);
            const DWORD wpCol = squad.selected ? 0xfff2c94cu : 0x78f2c94cu;
            for (int w = 0; w < wn; ++w) {
                CeViewPoint wpScr = {};
                const bool wpOk = StrategicPixel(view, wps[w].x, wps[w].y, &wpScr) && StrategicWorldArea(wpScr.x, wpScr.y);
                if (prevOk && wpOk) Dots(prev.x, prev.y, wpScr.x, wpScr.y, t, wpCol);
                if (wpOk) {
                    GroundRing(view, wps[w].x, wps[w].y, GoalHeight(wps[w].x, wps[w].y, gStrategicFocusZ), 2.2f, (std::max)(1.5f, t), wpCol);
                    Box(wpScr.x - 1.5f * u, wpScr.y - 1.5f * u, 3.f * u, 3.f * u, wpCol);
                }
                prev = wpScr; prevOk = wpOk;
            }
        }
    }
    // Crisp red target reticle + enemy name when hovering a hostile unit or building with forces selected.
    gHoverHostile = kCeEntityHandleInvalid;
    if (haveView && !gDown[DIK_F1] && (gUnitUi.SelectionCount() > 0 || ByOrdinal(gSelected) != NULL) &&
        StrategicWorldArea(float(MOUSE_X), float(MOUSE_Y))) {
        CeCmdHostile hov = {};
        if (StrategicPickHostile(view, float(MOUSE_X), float(MOUSE_Y), &hov)) {
            gHoverHostile = hov.handle;
            CeViewPoint hp = {};
            if (CeViewProject(view.view, view.projection, view.viewport, {hov.x, hov.y, hov.z}, &hp) &&
                StrategicRectClearsHud(hp.x - 24.f * u, hp.y - 28.f * u, hp.x + 24.f * u, hp.y + 24.f * u)) {
                const DWORD retCol = 0xffff4840u;
                const float r = (hov.building ? 16.f : 12.f) * u;
                const float arm = 5.f * u;
                const float st = (std::max)(1.5f, 1.5f * u);
                // 4 corner target brackets
                Box(hp.x - r, hp.y - r, arm, st, retCol); Box(hp.x - r, hp.y - r, st, arm, retCol);
                Box(hp.x + r - arm, hp.y - r, arm, st, retCol); Box(hp.x + r - st, hp.y - r, st, arm, retCol);
                Box(hp.x - r, hp.y + r - st, arm, st, retCol); Box(hp.x - r, hp.y + r - arm, st, arm, retCol);
                Box(hp.x + r - arm, hp.y + r - st, arm, st, retCol); Box(hp.x + r - st, hp.y + r - arm, st, arm, retCol);
                GroundRing(view, hov.x, hov.y, hov.air ? hov.z : GoalHeight(hov.x, hov.y, hov.z),
                           hov.building ? 5.5f : 3.0f, st, retCol);
                char ename[24];
                CeCmdHudShortName(hov.name, false, hov.building, ename, sizeof(ename));
                const float tagScale = u * 0.72f;
                const float tagW = TextWidth(ename, tagScale);
                const float tagH = LineHeight() * 0.72f;
                const float tx = floorf(hp.x - tagW * 0.5f);
                const float ty = floorf(hp.y - r - tagH - 6.f * u);
                if (StrategicRectClearsHud(tx - 4.f * u, ty - 2.f * u, tx + tagW + 4.f * u, ty + tagH + 4.f * u)) {
                    Box(tx - 4.f * u, ty - 2.f * u, tagW + 8.f * u, tagH + 4.f * u, 0xd41a0808u);
                    Outline(tx - 4.f * u, ty - 2.f * u, tagW + 8.f * u, tagH + 4.f * u, t, retCol);
                    Text(tx, ty, 0xffffe6e0u, ename, 0.f, false, tagScale);
                }
            }
        }
    }
    // The marks first (the picked and the hovered last, on top), then the counts: a count is printed right of its mark only where it touches no other mark
    // and stands at least a space clear of every count already printed (the picked and the hovered print theirs first), so that two never read as one
    // number.
    struct Rect { float x0, y0, x1, y1; } marks[kMaxSquads], taken[kMaxSquads];
    int who[kMaxSquads], nMarks = 0, nTaken = 0;
    const float half = 8.f * u, gap = 4.f * u;
    for (int pass = 0; pass < 2 && haveView; ++pass) for (int i = 0; i < gCount && nMarks < kMaxSquads; ++i) {
        const CeCmdSquad& squad = gSquads[i];
        if (!squad.visible && !squad.friendly) continue;
        const bool first = squad.selected || squad.ordinal == gHover;
        if (!first) continue; // Native models carry the scene; marks explain selection and hover.
        if (first != (pass == 1)) continue;
        CeViewPoint pixel;
        const float outer = half + 5.f * u;
        if (!StrategicPixel(view, squad.x, squad.y, &pixel) ||
            !StrategicRectClearsHud(pixel.x - outer, pixel.y - outer, pixel.x + outer, pixel.y + outer)) continue;
        const DWORD colour = squad.friendly ? (squad.commandable ? kFriend : kFriendDim) : kEnemy;
        Box(pixel.x - half, pixel.y - half, half * 2, half * 2, Faded(colour, 0.35f));
        Outline(pixel.x - half, pixel.y - half, half * 2, half * 2, t, colour);
        if (squad.selected) Outline(pixel.x - half - 3.f * u, pixel.y - half - 3.f * u, (half + 3.f * u) * 2, (half + 3.f * u) * 2, t, kPick);
        if (squad.ordinal == gHover) Outline(pixel.x - half - 5.f * u, pixel.y - half - 5.f * u, (half + 5.f * u) * 2, (half + 5.f * u) * 2, t, kFocus);
        marks[nMarks] = {pixel.x - half, pixel.y - half, pixel.x + half, pixel.y + half};
        who[nMarks++] = i;
    }
    for (int pass = 0; pass < 2; ++pass) for (int m = nMarks - 1; m >= 0; --m) {
        const CeCmdSquad& squad = gSquads[who[m]];
        const bool first = squad.selected || squad.ordinal == gHover;
        if (first != (pass == 0)) continue;
        char count[24]; snprintf(count, sizeof(count), "%d", squad.members);
        const float cx = marks[m].x1 + 6.f * u, cy = (marks[m].y0 + marks[m].y1) * 0.5f - LineHeight() * 0.5f, cw = TextWidth(count, u), ch = LineHeight();
        bool clear = nTaken < kMaxSquads && StrategicRectClearsHud(cx, cy, cx + cw, cy + ch);
        for (int k = 0; k < nMarks && clear; ++k)
            if (k != m && cx < marks[k].x1 && cx + cw > marks[k].x0 && cy < marks[k].y1 && cy + ch > marks[k].y0) clear = false;
        for (int k = 0; k < nTaken && clear; ++k)
            if (cx - gap < taken[k].x1 && cx + cw + gap > taken[k].x0 && cy < taken[k].y1 && cy + ch > taken[k].y0) clear = false;
        if (!clear) continue;		// a neighbour's mark or count is there: this count is left out rather than printed against it
        taken[nTaken++] = {cx, cy, cx + cw, cy + ch};
        Text(cx, cy, kText, count);
    }
    // Mark one enclosed point per squad. A visible member may be inside while its centre is not.
    for (int i = 0; i < inBox.n; ++i) {
        const StrategicBoxPoint& hit = boxHits[i];
        const float r = half + 6.0f * u, leg = (std::max)(3.0f, 4.0f * u);
        const float stroke = (std::max)(2.0f, 1.5f*u);
        Box(hit.x-r, hit.y-r, leg, stroke, kPick);
        Box(hit.x-r, hit.y-r, stroke, leg, kPick);
        Box(hit.x+r-leg, hit.y+r-stroke, leg, stroke, kPick);
        Box(hit.x+r-stroke, hit.y+r-leg, stroke, leg, kPick);
    }
    if (showBox)
        Outline((std::min)(gBoxX, float(MOUSE_X)), (std::min)(gBoxY, float(MOUSE_Y)), std::fabs(float(MOUSE_X) - gBoxX), std::fabs(float(MOUSE_Y) - gBoxY), t, kPick);

    const void* hudPilotPtr = NULL;
    const int hudAllegiance = PilotAllegiance(&hudPilotPtr);

    // the title panel, top left
    char text[160];
    StrategicTitleDisplay(text, sizeof text);
    // the title in the HUD's capsule, top left: "Commander" in white, Battle Line in grey, and "Bases X - Y" in faction colours
    CapsuleBar(16.f * u, 6.f * u, TextWidth(text, u) + 32.f * u, 22.f * u, 1.f, false, hudAllegiance);
    {
        float px = 32.f * u;
        const float ty = 10.f * u;
        Text(px, ty, kText, "Commander");
        px += TextWidth("Commander", u);
        if (gMatch.nodes > 0) {
            char lineSeg[64];
            snprintf(lineSeg, sizeof lineSeg, "   Battle Line %d of %d", gMatch.held, gMatch.nodes);
            Text(px, ty, kQuiet, lineSeg);
            px += TextWidth(lineSeg, u);
        }
        if (gMatch.nodes > 0 || gMatch.buildings[0] > 0 || gMatch.buildings[1] > 0) {
            char b0[16], b1[16];
            snprintf(b0, sizeof b0, "%d", gMatch.buildings[0]);
            snprintf(b1, sizeof b1, "%d", gMatch.buildings[1]);
            Text(px, ty, kQuiet, "   Bases ");
            px += TextWidth("   Bases ", u);
            Text(px, ty, 0xff76e6ffu, b0);
            px += TextWidth(b0, u);
            Text(px, ty, kQuiet, " - ");
            px += TextWidth(" - ", u);
            Text(px, ty, 0xffff8c66u, b1);
        }
    }

    // compact top-right utility hint (F1 Help / Esc Cockpit)
    StrategicPrompt(text, sizeof text);
    if (text[0]) {
        const float w = TextWidth(text, u);
        CapsuleBar(L.w - w - 42.f * u, 6.f * u, w + 26.f * u, 22.f * u, 1.f, false, hudAllegiance);
        float px = L.w - w - 29.f * u;
        for (char* item = text; *item; ) {
            char* end = strstr(item, "   ");
            char one[64];
            const size_t n = end ? size_t(end - item) : strlen(item);
            snprintf(one, sizeof one, "%.*s", int(n < sizeof one ? n : sizeof one - 1), item);
            char* space = strrchr(one, ' ');
            if (space) {
                *space = 0;
                Text(px, 10.f * u, kText, one); px += TextWidth(one, u);
                Text(px, 10.f * u, kQuiet, " "); px += TextWidth(" ", u);
                Text(px, 10.f * u, kQuiet, space + 1); px += TextWidth(space + 1, u);
            } else { Text(px, 10.f * u, kText, one); px += TextWidth(one, u); }
            if (!end) break;
            Text(px, 10.f * u, kQuiet, "   "); px += TextWidth("   ", u);
            item = end + 3;
        }
    }

    DrawUnitSelection();

    // Friendly production structures: tactical 3D battlefield markers with armour and build progress bars
    if (CeCmdStructureConsumeReady()) {
        CeCmdVoicePlay(CE_VOICE_BUILD_READY, Ns());
        Note("Unit production complete.");
    }
    {
        CeCmdStructureView structs[kCeMaxStructures];
        const int structCount = CeCmdStructureList(structs, kCeMaxStructures);
        const CeCmdHudPalette hudPal = CeCmdHudPaletteForAllegiance(hudAllegiance);
        for (int i = 0; i < structCount && haveView; ++i) {
            const CeCmdStructureView& s = structs[i];
            CeViewPoint pos;
            const float r = 11.f * u;
            const float barW = 24.f * u, barH = (3.f * u) > 2.f ? floorf(3.f * u) : 2.f;
            const float halfW = (std::max)(r + 2.f * t, barW * 0.5f);
            const float topPad = r + barH + 2.f * u;
            const float botPad = (s.stage == CE_FACTORY_QUEUED || s.stage == CE_FACTORY_LAUNCHING) ? (r + barH + 2.f * u) : (r + 2.f * t);
            if (!StrategicPixel(view, s.x, s.y, &pos) ||
                !StrategicRectClearsHud(pos.x - halfW, pos.y - topPad, pos.x + halfW, pos.y + botPad)) continue;
            const DWORD edge = s.selected ? hudPal.goldAccent : hudPal.cyanAccent;
            Outline(pos.x - r, pos.y - r, 2.f * r, 2.f * r, s.selected ? 2.f * t : t, edge);
            const float ratio = CeCmdHudArmourRatio(s.life, s.maxLife, 1, 1);
            Box(pos.x - barW * 0.5f, pos.y - r - barH - 2.f * u, barW, barH, hudPal.armourTrack);
            if (barW * ratio > 0.5f)
                Box(pos.x - barW * 0.5f, pos.y - r - barH - 2.f * u, barW * ratio, barH, CeCmdHudArmourColor(ratio, hudPal));
            if (s.stage == CE_FACTORY_QUEUED || s.stage == CE_FACTORY_LAUNCHING) {
                Box(pos.x - barW * 0.5f, pos.y + r + 2.f * u, barW, barH, hudPal.armourTrack);
                const float pctW = barW * (float(s.percent) / 100.f);
                if (pctW > 0.5f) Box(pos.x - barW * 0.5f, pos.y + r + 2.f * u, pctW, barH, hudPal.cyanAccent);
            }
            // Factory Rally Point: crisp cyan/gold dotted line + ground flag pennant
            if (s.hasRally) {
                CeViewPoint rp = {};
                if (StrategicPixel(view, s.rallyX, s.rallyY, &rp) && StrategicWorldArea(rp.x, rp.y)) {
                    const DWORD rCol = s.selected ? 0xff48f0ffu : 0x7048f0ffu;
                    const DWORD flagCol = s.selected ? 0xfff2c94cu : 0x80f2c94cu;
                    Dots(pos.x, pos.y, rp.x, rp.y, (std::max)(1.5f, t), rCol);
                    GroundRing(view, s.rallyX, s.rallyY, GoalHeight(s.rallyX, s.rallyY, gStrategicFocusZ), 2.5f, (std::max)(1.5f, t), rCol);
                    const float poleH = 12.f * u;
                    Box(rp.x - t * 0.5f, rp.y - poleH, t, poleH, rCol);
                    Box(rp.x + t * 0.5f, rp.y - poleH, 7.f * u, 4.f * u, flagCol);
                    Box(rp.x + t * 0.5f + 7.f * u, rp.y - poleH + 1.f * u, 2.f * u, 2.f * u, flagCol);
                }
            }
        }
    }

    // Live 3D Tactical Minimap Inset (bottom-left corner above FORCES bar, toggleable via N)
    DrawStrategicMinimap(view, haveView, hudAllegiance);

    // Unified Faction-Symmetric Bottom RTS Command Bar (Unit/Squad/Structure Placards + Right-Docked Command Card)
    {
        const CeCmdHudDrawOps ops = {RtsHudBox, RtsHudOutline, RtsHudText, RtsHudTextWidth, RtsHudLineHeight, RtsHudCurvedPanel};
        CeCmdHudDrawBar(ops, gHudLayout, gHudPlacards, gHudPlacardCount, gHudCard, forcesSummary,
                        float(MOUSE_X), float(MOUSE_Y), gHudBtnFlashNs, Ns(), hudAllegiance);
    }

    // the full list of keys, while F1 is held (compact two-column Forseti reference panel above the RTS bar)
    if (gDown[DIK_F1]) {
        static const char* const leftKeys[][2] = {
            {"Click, Shift Click", "Select unit, squad or placard"},
            {"Double Click Card", "Center camera on unit or factory"},
            {"Drag Box / Ctrl A", "Select box or all forces"},
            {"Ctrl 1 to 0 / 1 to 0", "Save or recall control group"},
            {"Right Click / Ctrl RMB", "Attack-move, Focus-fire, Rally / Move"},
            {"Shift Right Click", "Queue up to 6 waypoints"},
            {"G / Shift A", "Attack-move or Focus-fire enemy"},
            {"P / H / B", "Patrol / Hold / Fall back"},
            {"Space / Shift F", "Continuous Follow Battle Engine"}};
        static const char* const rightKeys[][2] = {
            {"Enter / Shift E", "Take control of selected unit"},
            {"Delete", "Back to their own orders"},
            {"U (Factory)", "Queue unit (up to 5 deep)"},
            {"N", "Toggle tactical minimap"},
            {"Tab / C / Z", "Cycle squad / Focus / Wide zoom"},
            {"WASD, Arrows, MMB", "Pan battlefield camera"},
            {"Q, E / PgUp, PgDn", "Orbit / Tilt camera"},
            {"Wheel, R, F", "Zoom camera"},
            {"M, Esc", "Close Commander view"}};
        const int rows = int(sizeof leftKeys / sizeof leftKeys[0]);
        float lKeyW = 0.f, lWhatW = 0.f, rKeyW = 0.f, rWhatW = 0.f;
        for (int i = 0; i < rows; ++i) {
            lKeyW = (std::max)(lKeyW, TextWidth(leftKeys[i][0], u));
            lWhatW = (std::max)(lWhatW, TextWidth(leftKeys[i][1], u));
            rKeyW = (std::max)(rKeyW, TextWidth(rightKeys[i][0], u));
            rWhatW = (std::max)(rWhatW, TextWidth(rightKeys[i][1], u));
        }
        const float colGap = 24.f * u, keyGap = 12.f * u, padX = 12.f * u;
        const float helpLine = LineHeight() + 1.5f * u;
        const float naturalW = lKeyW + keyGap + lWhatW + colGap + rKeyW + keyGap + rWhatW + 2.f * padX;
        const float maxW = (std::max)(160.f * u, L.w - 16.f * u);
        const float fit = naturalW > maxW ? maxW / naturalW : 1.f;
        const float w = floorf(naturalW * fit), h = floorf(rows * helpLine + 14.f * u);
        const float safeTop = 34.f * u;
        const float lowerClear = cardY - 6.f * u;
        const float safeBot = lowerClear - safeTop >= h ? lowerClear : (std::max)(safeTop + h, StrategicUiBottom() - 38.f * u);
        const float x0 = floorf((L.w - w) * 0.5f);
        const float y0 = floorf((std::max)(safeTop, safeTop + ((safeBot - safeTop) - h) * 0.5f));
        const CeCmdHudPalette helpPal = CeCmdHudPaletteForAllegiance(hudAllegiance);
        const float bt = floorf(u) > 1.f ? floorf(u) : 1.f;
        const float helpCap = floorf(26.f * u);
        DrawBeaCurvedPanel(x0, y0, w, h, helpCap, (helpPal.barFill & 0x00ffffffu) | 0xcc000000u,
                           hudAllegiance == 1 ? 0xffe64416u : helpPal.cyanAccent, hudAllegiance != 1, 1.f, true);
        if (w > helpCap + 4.f)
            Box(x0 + helpCap * 0.55f, y0 + bt, w - helpCap * 1.1f, bt, (helpPal.barTopBevel & 0x00ffffffu) | 0x68000000u);
        const DWORD helpDesc = helpPal.textBright;
        const float rx0 = x0 + (padX + lKeyW + keyGap + lWhatW + colGap) * fit;
        for (int i = 0; i < rows; ++i) {
            const float ry = y0 + 7.f * u + i * helpLine;
            Text(x0 + padX * fit, ry, helpPal.textCyan, leftKeys[i][0], lKeyW * fit);
            Text(x0 + (padX + lKeyW + keyGap) * fit, ry, helpDesc, leftKeys[i][1], lWhatW * fit);
            Text(rx0, ry, helpPal.textCyan, rightKeys[i][0], rKeyW * fit);
            Text(rx0 + (rKeyW + keyGap) * fit, ry, helpDesc, rightKeys[i][1], rWhatW * fit);
        }
    }

    // the last note, in a panel of its own (docked clear of center combat and bottom RTS bar), fading in and out
    if (noticeAlpha > 0.f) {
        // the HUD's capsule opens and closes with the note; its words show only once it is nearly open (they would spill past a narrow one)
        CapsuleBar(noticeX - 16.f * u, noticeY - 6.f * u, noticeW + 32.f * u, LineHeight() + 12.f * u, noticeAlpha, false, hudAllegiance);
        const float words = (std::max)(0.f, (noticeAlpha - 0.8f) / 0.2f);
        if (words > 0.f) Text(noticeX, noticeY, Faded(kText, words), gNote, noticeW);
    }
    CeFactoryView factory;
    if (!gDown[DIK_F1] && CeFactoryRead(factory)) {
        // The generalized structure loop above already draws the 3D marker, armour bar,
        // and build progress strip for this building; keep the Level 231 exercise card only.
        const float x=8*u, y=56*u, width=196*u;
        const bool delivered = factory.stage == CE_FACTORY_READY;
        const int deliveredSquad = factory.selected && delivered ? CeCmdDeliveredSquad() : -1;
        const bool selectedTank = deliveredSquad >= 0 && gSel.n == 1 && gSelected == deliveredSquad;
        StrategicPanel(x,y,width,(factory.selected?(delivered?122:99):24)*u,2*u,1);
        Text(x+8*u,y+5*u,kFriend,"Friendly vehicle factory",width-16*u);
        if (factory.selected) {
            const char* status="Ready to build";
            char progress[64];
            if (factory.stage == CE_FACTORY_QUEUED) {
                snprintf(progress,sizeof(progress),"Building tank: %d%%",factory.percent); status=progress;
            } else if (factory.stage == CE_FACTORY_LAUNCHING) status="Waiting for a clear exit";
            else if (factory.stage==CE_FACTORY_READY) status=deliveredSquad<0 ? "Tank unavailable" : selectedTank ? "Your tank selected" : "Friendly tank produced";
            else if (factory.stage == CE_FACTORY_CANCELLED) status="Request cancelled";
            else if (factory.stage == CE_FACTORY_BLOCKED || !factory.available) status="Factory unavailable";
            Text(x+8*u,y+24*u,kText,status,width-16*u);
            if (factory.stage == CE_FACTORY_QUEUED) {
                Box(x+8*u,y+44*u,width-16*u,3*u,kQuiet);
                Box(x+8*u,y+44*u,(width-16*u)*factory.percent/100.0f,3*u,kFriend);
            }
            const bool canRequest=factory.available && (factory.stage==CE_FACTORY_IDLE || factory.stage==CE_FACTORY_CANCELLED || factory.stage==CE_FACTORY_BLOCKED);
            const bool firstEnabled = delivered ? deliveredSquad >= 0 : canRequest;
            StrategicPanel(x+6*u,y+52*u,width-12*u,21*u,u,firstEnabled?1:.5f);
            Text(x+12*u,y+55*u,firstEnabled?kText:kQuiet,delivered?"Select tank":"Request vehicle",width-24*u);
            if (delivered) {
                const bool cockpit = selectedTank && CePlayUnitCanTakeDelivery();
                StrategicPanel(x+6*u,y+74*u,width-12*u,21*u,u,cockpit?1:.5f);
                Text(x+12*u,y+77*u,cockpit?kText:kQuiet,"Take cockpit",width-24*u);
                Text(x+12*u,y+100*u,kText,"Close card",width-24*u);
            } else Text(x+12*u,y+77*u,kText,factory.stage==CE_FACTORY_QUEUED?"Cancel request":"Close card",width-24*u);
        }
    }
    DrawCursor();
}

// CE_STRATEGIC_SLICE_8_END

}  // namespace ce_cmdmap

#endif
