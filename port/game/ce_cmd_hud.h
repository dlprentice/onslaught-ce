// SPDX-License-Identifier: GPL-3.0-only
// Commander Mode RTS HUD: pure geometry, Forseti palette, placard/card models,
// hit-testing, bitmap-font-safe short names, and double-click detection.
//
// Zero game types, zero heap allocations, zero RNG: host unit tests compile
// this header directly alongside ce_cmdmap.cpp and ce_cmd_hud.cpp.
#ifndef PORT_CE_CMD_HUD_H
#define PORT_CE_CMD_HUD_H

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

static constexpr int kCeHudMaxPlacards = 32;
static constexpr int kCeHudMaxVisiblePlacards = 6;
static constexpr int kCeHudCardButtons = 8;
static constexpr int kCeHudQueueSlots = 5;
static constexpr int kCeHudNameLen = 32;
static constexpr int kCeHudShortLen = 20;
static constexpr int kCeHudBadgeLen = 20;
static constexpr int kCeMinimapGrid = 64;
static constexpr int kCeMinimapMaxBlips = 256;
static constexpr int kCeMinimapMaxNodes = 16;

enum CeCmdPlacardKind
{
	CE_PLACARD_SQUAD = 0,
	CE_PLACARD_UNIT,
	CE_PLACARD_STRUCTURE
};

enum CeCmdOrderTone
{
	CE_TONE_NEUTRAL = 0,	// AI / Idle
	CE_TONE_ACTIVE,			// Move / Advance / Follow / Build
	CE_TONE_HOLD,			// Hold / Arrived / Ready
	CE_TONE_ALERT			// Fighting / Stuck / Blocked
};

enum CeCmdCardAction
{
	CE_CARD_NONE = 0,
	CE_CARD_MOVE,
	CE_CARD_ATTACK,
	CE_CARD_HOLD,
	CE_CARD_FOLLOW_BE,
	CE_CARD_TAKE_CONTROL,
	CE_CARD_RETURN_AI,
	CE_CARD_BUILD_0,
	CE_CARD_BUILD_1,
	CE_CARD_BUILD_2,
	CE_CARD_BUILD_3,
	CE_CARD_CANCEL_BUILD,
	CE_CARD_SELECT_DELIVERED,
	CE_CARD_TAKE_DELIVERED,
	CE_CARD_PATROL,
	CE_CARD_FALLBACK,
	CE_CARD_RALLY
};

struct CeCmdHudRect
{
	float x, y, w, h;
};

struct CeCmdPlacard
{
	CeCmdPlacardKind kind;
	int id;							// squad ordinal, native unit index, or structure thingNumber
	char name[kCeHudNameLen];
	char shortName[kCeHudShortLen];
	int count;						// members for squads, 1 for units, 0 for structures
	float armourRatio;				// 0.0..1.0
	char orderBadge[kCeHudBadgeLen];
	CeCmdOrderTone orderTone;
	int groupTag;					// 0..9 when in a control group, else -1
	bool selected;
	bool commandable;
	bool isBuilding;
	int buildPercent;				// 0..100 when isBuilding
	float worldX, worldY;
	bool hasValidId;
};

struct CeCmdCardButton
{
	CeCmdCardAction action;
	char label[20];
	char hotkey[12];
	bool enabled;
	bool active;					// armed or currently highlighted
	int badgeCount;					// > 0 shows queued count badge on production buttons
};

struct CeCmdCardModel
{
	bool hasSelection;
	bool isStructure;
	bool isMulti;
	char title[64];
	char subtitle[64];
	float armourRatio;				// 0..1 when hasArmour
	bool hasArmour;
	bool showProgress;
	int progressPercent;			// 0..100
	char progressLabel[40];
	CeCmdCardButton buttons[kCeHudCardButtons];
	int queueCount;					// 0..kCeHudQueueSlots active + waiting factory builds
	char queueLabels[kCeHudQueueSlots][16];
	bool hasRally;
	char countBadge[16];			// right-aligned unit/squad count badge (e.g. "x3"), never truncated
};

struct CeCmdHudPalette
{
	std::uint32_t barFill;
	std::uint32_t barBorder;
	std::uint32_t barTopBevel;
	std::uint32_t cyanAccent;
	std::uint32_t cyanDim;
	std::uint32_t goldAccent;
	std::uint32_t wellFill;
	std::uint32_t wellBorder;
	std::uint32_t placardFill;
	std::uint32_t placardHover;
	std::uint32_t placardSelected;
	std::uint32_t placardSelectedBorder;
	std::uint32_t placardStructStripe;
	std::uint32_t placardDimStripe;
	std::uint32_t buttonFill;
	std::uint32_t buttonHover;
	std::uint32_t buttonArmed;
	std::uint32_t buttonDisabled;
	std::uint32_t buttonBorder;
	std::uint32_t armourTrack;
	std::uint32_t armourGood;
	std::uint32_t armourWarn;
	std::uint32_t armourCrit;
	std::uint32_t textBright;
	std::uint32_t textMuted;
	std::uint32_t textDisabled;
	std::uint32_t textCyan;
	std::uint32_t textGold;
	std::uint32_t textAlert;
};

inline CeCmdHudPalette CeCmdHudDefaultPalette()
{
	CeCmdHudPalette p = {};
	p.barFill = 0xdc06101c;
	p.barBorder = 0xff2b5e7a;
	p.barTopBevel = 0xb058d8f8;
	p.cyanAccent = 0xff38c8e8;
	p.cyanDim = 0xff23647c;
	p.goldAccent = 0xfff2c94c;
	p.wellFill = 0xcc091524;
	p.wellBorder = 0xff1f445c;
	p.placardFill = 0xd60e1e30;
	p.placardHover = 0xe216324d;
	p.placardSelected = 0xf21e4a70;
	p.placardSelectedBorder = 0xfff4fcff;
	p.placardStructStripe = 0xffe8cc62;
	p.placardDimStripe = 0xff5a6f80;
	p.buttonFill = 0xe4102438;
	p.buttonHover = 0xef1a3c5c;
	p.buttonArmed = 0xf22a4e6e;
	p.buttonDisabled = 0xc00a1420;
	p.buttonBorder = 0xff4694b8;
	p.armourTrack = 0xd0040910;
	p.armourGood = 0xff46d96a;
	p.armourWarn = 0xfff0b429;
	p.armourCrit = 0xffe84848;
	p.textBright = 0xfff2f6fa;
	p.textMuted = 0xffb2cde0;
	p.textDisabled = 0xff88a2b6;
	p.textCyan = 0xff76e6ff;
	p.textGold = 0xfff6dc78;
	p.textAlert = 0xffff7066;
	return p;
}

inline CeCmdHudPalette CeCmdHudMuspellPalette()
{
	CeCmdHudPalette p = {};
	p.barFill = 0xe4180d0b;
	p.barBorder = 0xff943c24;
	p.barTopBevel = 0xd8ff923c;
	p.cyanAccent = 0xfff05824;
	p.cyanDim = 0xff8c361e;
	p.goldAccent = 0xffffd860;
	p.wellFill = 0xd6201310;
	p.wellBorder = 0xff783422;
	p.placardFill = 0xde2c1813;
	p.placardHover = 0xea44231a;
	p.placardSelected = 0xf46c2f1e;
	p.placardSelectedBorder = 0xfffff8f0;
	p.placardStructStripe = 0xffe8742a;
	p.placardDimStripe = 0xff8a6b62;
	p.buttonFill = 0xe8321913;
	p.buttonHover = 0xf252281c;
	p.buttonArmed = 0xf5703420;
	p.buttonDisabled = 0xc41d110e;
	p.buttonBorder = 0xffd46a3c;
	p.armourTrack = 0xd40c0605;
	p.armourGood = 0xff5ce070;
	p.armourWarn = 0xfff6bc34;
	p.armourCrit = 0xffff4238;
	p.textBright = 0xfffff6ee;
	p.textMuted = 0xfff2dfc4;
	p.textDisabled = 0xffcbb4a4;
	p.textCyan = 0xffffe8b8;
	p.textGold = 0xffffe484;
	p.textAlert = 0xffff7460;
	return p;
}

inline CeCmdHudPalette CeCmdHudPaletteForAllegiance(int allegiance)
{
	return allegiance == 1 ? CeCmdHudMuspellPalette() : CeCmdHudDefaultPalette();
}

// Bitmap-font safety: the game's small font lacks these glyphs and renders them as '-'.
inline bool CeCmdHudCharForbidden(unsigned char c)
{
	switch (c)
	{
	case '$': case '@': case '[': case '\\': case ']': case '^':
	case '_': case '{': case '|': case '}': case '~': case '`':
		return true;
	default:
		return c < 0x20 || c >= 0x7f;
	}
}

// Copies src into out while replacing any forbidden glyph with a space or hyphen,
// collapsing repeated spaces, and clamping to room (always null-terminated).
inline void CeCmdHudSanitizeText(const char *src, char *out, unsigned room)
{
	if (!out || room == 0) return;
	out[0] = 0;
	if (!src) return;
	unsigned n = 0;
	bool prevSpace = true;
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(src); *p && n + 1 < room; ++p)
	{
		char ch = static_cast<char>(*p);
		if (CeCmdHudCharForbidden(*p)) ch = (*p == '_') ? ' ' : '-';
		if (ch == ' ')
		{
			if (prevSpace) continue;
			prevSpace = true;
		}
		else prevSpace = false;
		out[n++] = ch;
	}
	while (n > 0 && out[n - 1] == ' ') --n;
	out[n] = 0;
}

inline bool CeCmdHudStartsWithCI(const char *s, const char *prefix)
{
	if (!s || !prefix) return false;
	while (*prefix)
	{
		unsigned char a = static_cast<unsigned char>(*s++);
		unsigned char b = static_cast<unsigned char>(*prefix++);
		if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
		if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
		if (a != b) return false;
	}
	return true;
}

inline bool CeCmdHudContainsCI(const char *haystack, const char *needle)
{
	if (!haystack || !needle || !*needle) return false;
	for (const char *p = haystack; *p; ++p)
		if (CeCmdHudStartsWithCI(p, needle)) return true;
	return false;
}

// Formats a crisp, bitmap-font-safe short unit/squad/structure name for placards and buttons.
inline void CeCmdHudShortName(const char *rawName, bool plural, bool isStructure, char *out, unsigned room)
{
	if (!out || room == 0) return;
	char clean[64];
	CeCmdHudSanitizeText(rawName ? rawName : "", clean, sizeof(clean));
	if (!clean[0])
	{
		std::snprintf(out, room, "%s", isStructure ? "Factory" : (plural ? "Squad" : "Unit"));
		return;
	}
	const char *mapped = NULL;
	if (isStructure)
	{
		if (CeCmdHudContainsCI(clean, "Pulse Tank Factory")) mapped = "Pulse Factory";
		else if (CeCmdHudContainsCI(clean, "Heavy Tank Factory")) mapped = "Heavy Factory";
		else if (CeCmdHudContainsCI(clean, "Tank Factory")) mapped = "Tank Factory";
		else if (CeCmdHudContainsCI(clean, "Barracks")) mapped = "Barracks";
		else if (CeCmdHudContainsCI(clean, "Airfield")) mapped = "Airfield";
		else if (CeCmdHudContainsCI(clean, "Hangar")) mapped = "Hangar";
		else if (CeCmdHudContainsCI(clean, "Helipad")) mapped = "Helipad";
		else if (CeCmdHudContainsCI(clean, "Shipyard")) mapped = "Shipyard";
		else if (CeCmdHudContainsCI(clean, "Venturer")) mapped = "Venturer";
		else if (CeCmdHudContainsCI(clean, "Fenrir")) mapped = "Fenrir";
		else if (CeCmdHudContainsCI(clean, "Carrier")) mapped = "Carrier";
		else if (CeCmdHudContainsCI(clean, "Factory")) mapped = "Factory";
	}
	else
	{
		if (CeCmdHudContainsCI(clean, "Sabre")) mapped = plural ? "Sabre Tanks" : "Sabre Tank";
		else if (CeCmdHudContainsCI(clean, "Marauder")) mapped = plural ? "Marauders" : "Marauder";
		else if (CeCmdHudContainsCI(clean, "Cerberus")) mapped = plural ? "Cerberus" : "Cerberus";
		else if (CeCmdHudContainsCI(clean, "Infantry")) mapped = "Infantry";
		else if (CeCmdHudContainsCI(clean, "Artillery")) mapped = "Artillery";
		else if (CeCmdHudContainsCI(clean, "Howitzer")) mapped = plural ? "Howitzers" : "Howitzer";
		else if (CeCmdHudContainsCI(clean, "Hover")) mapped = plural ? "Hover Tanks" : "Hover Tank";
		else if (CeCmdHudContainsCI(clean, "Jeep")) mapped = plural ? "Recon Jeeps" : "Recon Jeep";
		else if (CeCmdHudContainsCI(clean, "Mech")) mapped = plural ? "Mechs" : "Mech";
		else if (CeCmdHudContainsCI(clean, "Bomber")) mapped = plural ? "Bombers" : "Bomber";
		else if (CeCmdHudContainsCI(clean, "Fighter")) mapped = plural ? "Fighters" : "Fighter";
		else if (CeCmdHudContainsCI(clean, "Dropship")) mapped = plural ? "Dropships" : "Dropship";
		else if (CeCmdHudContainsCI(clean, "Gunship")) mapped = plural ? "Gunships" : "Gunship";
		else if (CeCmdHudContainsCI(clean, "Submarine")) mapped = plural ? "Submarines" : "Submarine";
		else if (CeCmdHudContainsCI(clean, "Boat")) mapped = plural ? "Boats" : "Boat";
		else if (CeCmdHudContainsCI(clean, "Turret")) mapped = plural ? "Turrets" : "Turret";
		else if (CeCmdHudContainsCI(clean, "Tank")) mapped = plural ? "Tanks" : "Tank";
	}
	if (mapped)
	{
		CeCmdHudSanitizeText(mapped, out, room);
		return;
	}
	const char *trimmed = clean;
	if (CeCmdHudStartsWithCI(trimmed, "Forseti ")) trimmed += 8;
	else if (CeCmdHudStartsWithCI(trimmed, "Muspell ")) trimmed += 8;
	// Strip leading tactical designations like "AV-14B " or "W-11 " when the remainder is readable.
	const char *space = std::strchr(trimmed, ' ');
	if (space && space - trimmed <= 8 && std::strchr(trimmed, '-') && std::strchr(trimmed, '-') < space && space[1])
		trimmed = space + 1;
	CeCmdHudSanitizeText(trimmed, out, room);
}

inline float CeCmdHudArmourRatio(float life, float maxLife, int members, int peak)
{
	if (std::isfinite(life) && std::isfinite(maxLife) && maxLife > 0.f)
	{
		float r = life / maxLife;
		if (r < 0.f) r = 0.f;
		if (r > 1.f) r = 1.f;
		return r;
	}
	if (peak > 0 && members >= 0)
	{
		float r = float(members) / float(peak);
		if (r < 0.f) r = 0.f;
		if (r > 1.f) r = 1.f;
		return r;
	}
	return 1.f;
}

inline std::uint32_t CeCmdHudArmourColor(float ratio, const CeCmdHudPalette &p)
{
	if (!std::isfinite(ratio) || ratio < 0.30f) return p.armourCrit;
	if (ratio < 0.60f) return p.armourWarn;
	return p.armourGood;
}

inline bool CeCmdHudRectContains(const CeCmdHudRect &r, float px, float py)
{
	return r.w > 0.f && r.h > 0.f && px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h;
}

#define CE_CMD_HUD_HAS_SUBTITLE_SAFE_RECT 1

// Pure 9-slice mirrored capsule bracket metrics: fixed circular corner radius (never vertically stretched),
// straight vertical rails connecting top & bottom corners on tall panels, exact left/right symmetry around
// center X, and zero pixel overshoot outside [x, x + w] x [y, y + h].
struct CeCmdHudNineSlice
{
	bool valid;
	float x, y, w, h;
	float radius;			// fixed circular corner radius (identical horizontally and vertically)
	float railHeight;		// straight vertical rail span = max(0, h - 2 * radius)
	float bodySpanW;		// straight horizontal span = max(0, w - 2 * radius)
	float glowPad;			// outer glow inset so halo stays strictly inside [x, x + w] x [y, y + h]
	float strokeWidth;		// solid bracket core stroke thickness
	float leftCenterX;		// x + radius
	float rightCenterX;		// x + w - radius (exact mirror of leftCenterX across cx)
	float topCenterY;		// y + radius
	float botCenterY;		// y + h - radius (exact mirror of topCenterY across cy)
};

inline CeCmdHudNineSlice CeCmdHudComputeNineSlice(float x, float y, float w, float h,
                                                  float desiredRadius, float uiScale)
{
	CeCmdHudNineSlice out = {};
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h) ||
	    !(w > 2.f) || !(h > 2.f))
		return out;
	const float u = (std::isfinite(uiScale) && uiScale > 0.25f) ? uiScale : 1.f;
	float r = (std::isfinite(desiredRadius) && desiredRadius > 0.f) ? desiredRadius : (16.f * u);
	const float maxRH = h * 0.48f;
	const float maxRW = w * 0.32f;
	if (r > maxRH) r = maxRH;
	if (r > maxRW) r = maxRW;
	if (r < 2.f) r = 2.f;

	float glowPad = std::floor(1.5f * u + 0.5f);
	if (glowPad < 1.f) glowPad = 1.f;
	if (glowPad > r * 0.30f) glowPad = r * 0.30f;

	float stroke = std::floor(2.2f * u + 0.5f);
	if (stroke < 1.5f) stroke = 1.5f;
	if (stroke > r * 0.35f) stroke = r * 0.35f;

	out.valid = true;
	out.x = x;
	out.y = y;
	out.w = w;
	out.h = h;
	out.radius = r;
	out.railHeight = (h > 2.f * r) ? (h - 2.f * r) : 0.f;
	out.bodySpanW = (w > 2.f * r) ? (w - 2.f * r) : 0.f;
	out.glowPad = glowPad;
	out.strokeWidth = stroke;
	out.leftCenterX = x + r;
	out.rightCenterX = x + w - r;
	out.topCenterY = y + r;
	out.botCenterY = y + h - r;
	return out;
}

// Sizes a subtitle/toast capsule tightly to its text width instead of drawing a huge empty box around tiny fragments.
inline float CeCmdHudFitCapsuleWidth(float contentW, float minW, float maxW)
{
	if (!std::isfinite(contentW) || contentW <= 0.f) return 0.f;
	float w = contentW;
	if (std::isfinite(minW) && w < minW) w = minW;
	if (std::isfinite(maxW) && maxW > 0.f && w > maxW) w = maxW;
	return w;
}

struct CeCmdHudLayout
{
	bool valid;
	float viewportW, viewportH, scale;
	CeCmdHudRect barRect;
	CeCmdHudRect subtitleSafeRect;	// clean radio-subtitle / toast lane sitting ABOVE bottom-docked barRect
	CeCmdHudRect trayRect;
	CeCmdHudRect trayHeaderRect;
	CeCmdHudRect prevPageRect;
	CeCmdHudRect nextPageRect;
	bool showPaging;
	int totalPlacards;
	int visibleCount;
	int visibleStart;
	int slotsPerPage;
	int pageIndex;
	int totalPages;
	CeCmdHudRect placardRects[kCeHudMaxVisiblePlacards];
	CeCmdHudRect dividerRect;
	CeCmdHudRect cardRect;
	CeCmdHudRect cardHeaderRect;
	CeCmdHudRect cardProgressRect;
	CeCmdHudRect buttonRects[kCeHudCardButtons];
	float battlefieldFraction;		// unobstructed vertical share (bar + top strip + bottom safe margin excluded)
};

// Pure responsive bottom-docked RTS Command Bar layout for 640x480, 1280x720, 1920x1080 and beyond.
// Enforces strict 3%-4% screen safe-area margins so 9-sliced brackets NEVER clip the left/right/bottom
// edges, shifts cleanly above active native radio dialogue when uiBottom reserves bottom screen space,
// and exposes subtitleSafeRect cleanly above FORCES for subtitles and toasts.
inline CeCmdHudLayout CeCmdHudComputeLayout(float viewportW, float viewportH, float uiScale,
                                            float uiBottom, int totalPlacards, int requestedPage)
{
	CeCmdHudLayout out = {};
	if (!(viewportW >= 320.f && viewportH >= 240.f && uiScale > 0.f)) return out;
	const float u = uiScale;
	const float safeSide = std::floor(viewportW * 0.032f);
	const float minSide = std::floor(20.f * u);
	const float margin = safeSide > minSide ? safeSide : minSide;
	const float topReserved = std::floor(24.f * u);
	const float safeBottom = std::floor(viewportH * 0.035f);
	const float minBottom = std::floor(16.f * u);
	const float bottomGap = safeBottom > minBottom ? safeBottom : minBottom;
	// Bar height is capped to <= 16.5% of viewport height so top + bar + safe bottom margin <= 24.5% (>= 75.5% open).
	float barH = std::floor(76.f * u);
	const float maxBarH = std::floor(viewportH * 0.165f);
	if (barH > maxBarH) barH = maxBarH;
	if (barH < 64.f) barH = 64.f;
	// Bottom-dock FORCES by default, shifting cleanly above active native radio dialogue when uiBottom reserves bottom space.
	const float defaultBarY = std::floor(viewportH - barH - bottomGap);
	const float dlgGap = std::floor(4.f * u);
	float barY = defaultBarY;
	if (uiBottom > 0.f && uiBottom < viewportH)
	{
		float dlgBarY = std::floor(uiBottom - barH - dlgGap);
		if (dlgBarY < topReserved) dlgBarY = topReserved;
		if (dlgBarY < barY) barY = dlgBarY;
	}
	const float barW = std::floor(viewportW - 2.f * margin);
	if (barW < 240.f || barY < topReserved) return out;

	out.valid = true;
	out.viewportW = viewportW;
	out.viewportH = viewportH;
	out.scale = u;
	out.barRect = {margin, barY, barW, barH};

	// Clean subtitle / toast lane directly above the bottom-docked FORCES bar.
	const float subGap = std::floor(10.f * u);
	const float subH = std::floor(50.f * u);
	const float subMaxW = std::floor(560.f * u);
	const float subW = barW < subMaxW ? barW : subMaxW;
	const float subX = std::floor((viewportW - subW) * 0.5f);
	float subY = std::floor(barY - subGap - subH);
	if (subY < topReserved + std::floor(4.f * u)) subY = topReserved + std::floor(4.f * u);
	out.subtitleSafeRect = {subX, subY, subW, subH};

	const float innerPad = std::floor(4.f * u);
	const float sidePad = std::floor(16.f * u);
	const float dividerGap = std::floor(8.f * u);
	const float innerW = barW - 2.f * sidePad;
	const float innerH = barH - 2.f * innerPad;
	const float innerY = barY + innerPad;

	// Right dock: RTS Command Card. Target ~252*u on 4:3, ~316*u on 16:9 for a crisp 2x4 button grid, clamped cleanly.
	const float desiredCardW = (viewportW / viewportH >= 1.55f) ? std::floor(316.f * u) : std::floor(252.f * u);
	float cardW = desiredCardW;
	const float maxCardW = std::floor(innerW * 0.45f);
	if (cardW > maxCardW) cardW = maxCardW;
	if (cardW < 180.f) cardW = 180.f;

	const float trayW = innerW - cardW - dividerGap;
	out.trayRect = {margin + sidePad, innerY, trayW, innerH};
	out.dividerRect = {out.trayRect.x + trayW + std::floor(dividerGap * 0.5f) - 1.f,
	                   innerY + std::floor(2.f * u), std::floor(u) > 1.f ? std::floor(u) : 1.f,
	                   innerH - std::floor(4.f * u)};
	out.cardRect = {out.trayRect.x + trayW + dividerGap, innerY, cardW, innerH};

	// Placard tray header + card row
	const float hdrH = std::floor(13.f * u);
	out.trayHeaderRect = {out.trayRect.x, out.trayRect.y, trayW, hdrH};
	const float rowY = out.trayRect.y + hdrH + std::floor(3.f * u);
	const float rowH = out.trayRect.h - hdrH - std::floor(3.f * u);
	const float cardGap = std::floor(5.f * u);
	const float minPlacardW = std::floor(86.f * u);
	int slots = int(std::floor((trayW + cardGap) / (minPlacardW + cardGap)));
	if (slots < 1) slots = 1;
	if (slots > kCeHudMaxVisiblePlacards) slots = kCeHudMaxVisiblePlacards;
	out.slotsPerPage = slots;

	const int clampedTotal = totalPlacards < 0 ? 0 : (totalPlacards > kCeHudMaxPlacards ? kCeHudMaxPlacards : totalPlacards);
	out.totalPlacards = clampedTotal;
	out.totalPages = clampedTotal > 0 ? ((clampedTotal + slots - 1) / slots) : 1;
	int page = requestedPage;
	if (page < 0) page = 0;
	if (page >= out.totalPages) page = out.totalPages - 1;
	out.pageIndex = page;
	out.visibleStart = page * slots;
	int rem = clampedTotal - out.visibleStart;
	if (rem < 0) rem = 0;
	out.visibleCount = rem < slots ? rem : slots;

	out.showPaging = out.totalPages > 1;
	if (out.showPaging)
	{
		const float navW = std::floor(18.f * u);
		const float navH = hdrH;
		const float pageLabelW = std::floor(30.f * u);
		out.nextPageRect = {out.trayHeaderRect.x + trayW - navW, out.trayHeaderRect.y, navW, navH};
		out.prevPageRect = {out.nextPageRect.x - pageLabelW - navW, out.trayHeaderRect.y, navW, navH};
	}

	const float slotW = std::floor((trayW - float(slots - 1) * cardGap) / float(slots));
	for (int i = 0; i < slots; ++i)
		out.placardRects[i] = {out.trayRect.x + float(i) * (slotW + cardGap), rowY, slotW, rowH};

	// Right dock: Command Card header (sized generously for 2 non-overlapping lines) + 2x4 metallic button grid
	const float cardHdrH = std::floor(26.f * u);
	out.cardHeaderRect = {out.cardRect.x, out.cardRect.y, cardW, cardHdrH};
	const float gridTop = out.cardRect.y + cardHdrH + std::floor(3.f * u);
	const float gridH = out.cardRect.h - cardHdrH - std::floor(3.f * u);
	const float btnGapX = std::floor(4.f * u);
	const float btnGapY = std::floor(3.f * u);
	const float btnW = std::floor((cardW - 3.f * btnGapX) / 4.f);
	const float btnH = std::floor((gridH - btnGapY) * 0.5f);
	// Structure progress bar sits cleanly inside the bottom strip of cardHeaderRect.
	out.cardProgressRect = {out.cardRect.x, out.cardRect.y + cardHdrH - std::floor(3.f * u), cardW, std::floor(2.f * u)};

	for (int row = 0; row < 2; ++row)
	{
		for (int col = 0; col < 4; ++col)
		{
			const int idx = row * 4 + col;
			out.buttonRects[idx] = {out.cardRect.x + float(col) * (btnW + btnGapX),
			                        gridTop + float(row) * (btnH + btnGapY), btnW, btnH};
		}
	}

	const float usedVertical = topReserved + barH + bottomGap;
	out.battlefieldFraction = 1.f - (usedVertical / viewportH);
	return out;
}

enum CeCmdHudHitKind
{
	CE_HUD_HIT_NONE = 0,
	CE_HUD_HIT_BAR_PADDING,
	CE_HUD_HIT_PLACARD,
	CE_HUD_HIT_PREV_PAGE,
	CE_HUD_HIT_NEXT_PAGE,
	CE_HUD_HIT_CARD_BUTTON
};

struct CeCmdHudHit
{
	CeCmdHudHitKind kind;
	int index;						// placard global index (visibleStart + slot) or button slot 0..5
};

inline CeCmdHudHit CeCmdHudHitTest(const CeCmdHudLayout &layout, float px, float py, int placardCount = -1)
{
	CeCmdHudHit hit = {CE_HUD_HIT_NONE, -1};
	if (!layout.valid || !CeCmdHudRectContains(layout.barRect, px, py)) return hit;
	if (layout.showPaging)
	{
		if (CeCmdHudRectContains(layout.prevPageRect, px, py)) return {CE_HUD_HIT_PREV_PAGE, 0};
		if (CeCmdHudRectContains(layout.nextPageRect, px, py)) return {CE_HUD_HIT_NEXT_PAGE, 0};
	}
	const int maxSlots = layout.visibleCount < kCeHudMaxVisiblePlacards ? layout.visibleCount : kCeHudMaxVisiblePlacards;
	for (int i = 0; i < maxSlots; ++i)
	{
		const int idx = layout.visibleStart + i;
		if (idx < 0 || (placardCount >= 0 && idx >= placardCount)) break;
		if (CeCmdHudRectContains(layout.placardRects[i], px, py))
			return {CE_HUD_HIT_PLACARD, layout.visibleStart + i};
	}
	for (int i = 0; i < kCeHudCardButtons; ++i)
	{
		if (CeCmdHudRectContains(layout.buttonRects[i], px, py))
			return {CE_HUD_HIT_CARD_BUTTON, i};
	}
	return {CE_HUD_HIT_BAR_PADDING, -1};
}

// Pure deterministic double-click tracker for placard camera focus.
struct CeCmdClickTracker
{
	CeCmdPlacardKind lastKind;
	int lastId;
	std::uint64_t lastNs;
	bool primed;

	void Reset()
	{
		lastKind = CE_PLACARD_SQUAD;
		lastId = -1;
		lastNs = 0;
		primed = false;
	}

	bool RegisterClick(CeCmdPlacardKind kind, int id, std::uint64_t nowNs,
	                   std::uint64_t windowNs = 400000000ull)
	{
		if (primed && lastKind == kind && lastId == id && nowNs >= lastNs && (nowNs - lastNs) <= windowNs)
		{
			Reset();
			return true;
		}
		lastKind = kind;
		lastId = id;
		lastNs = nowNs;
		primed = true;
		return false;
	}
};

// Drawing callback surface implemented by ce_cmdmap.cpp (used by ce_cmd_hud.cpp).
struct CeCmdHudDrawOps
{
	void (*box)(float x, float y, float w, float h, std::uint32_t colour);
	void (*outline)(float x, float y, float w, float h, float t, std::uint32_t colour);
	void (*text)(float x, float y, std::uint32_t colour, const char *text, float maxWidth, bool centred, float scale);
	float (*textWidth)(const char *text, float scale);
	float (*lineHeight)(float scale);
	// Optional BEA-native curved capsule drawer (uses HUD.mObjectiveInner* glass tiles, and when
	// withOuterCaps is true, adds the glowing curved mObjectiveLeft/Right crescent end-caps).
	// When null (e.g. host unit tests without HUD textures), ce_cmd_hud.cpp falls back cleanly to box/outline.
	void (*curvedPanel)(float x, float y, float w, float h, float capMax, std::uint32_t fill,
	                    std::uint32_t capTint, bool nativeCyan, float alpha, bool withOuterCaps);
};

void CeCmdHudDrawBar(const CeCmdHudDrawOps &draw, const CeCmdHudLayout &layout,
                     const CeCmdPlacard *placards, int placardCount,
                     const CeCmdCardModel &card, const char *forcesSummary,
                     float mouseX, float mouseY, const std::uint64_t *buttonFlashNs,
                     std::uint64_t nowNs, int allegiance = 0);

// Compact 5-slot factory build queue strip docked cleanly above cardRect when a structure has queued builds.
struct CeCmdHudQueueLayout
{
	bool valid;
	CeCmdHudRect stripRect;
	CeCmdHudRect slotRects[kCeHudQueueSlots];
};

inline CeCmdHudQueueLayout CeCmdHudComputeQueueLayout(const CeCmdHudLayout &layout, int queueCount)
{
	CeCmdHudQueueLayout out = {};
	if (!layout.valid || queueCount <= 0) return out;
	const float u = layout.scale;
	const float stripH = std::floor(22.f * u);
	const float gap = std::floor(5.f * u);
	const float stripX = layout.cardRect.x;
	const float stripW = layout.cardRect.w;
	const float stripY = layout.barRect.y - stripH - gap;
	if (stripW < 100.f || stripY < std::floor(30.f * u)) return out;
	out.valid = true;
	out.stripRect = {stripX, stripY, stripW, stripH};
	const float labelW = std::floor(36.f * u);
	const float pad = std::floor(3.f * u);
	const float slotGap = std::floor(3.f * u);
	const float availW = stripW - labelW - 2.f * pad;
	const float slotW = std::floor((availW - float(kCeHudQueueSlots - 1) * slotGap) / float(kCeHudQueueSlots));
	const float slotH = stripH - 2.f * pad;
	for (int i = 0; i < kCeHudQueueSlots; ++i)
		out.slotRects[i] = {stripX + labelW + pad + float(i) * (slotW + slotGap), stripY + pad, slotW, slotH};
	return out;
}

inline int CeCmdHudQueueHitTest(const CeCmdHudQueueLayout &ql, float px, float py, int queueCount)
{
	if (!ql.valid || queueCount <= 0) return -1;
	const int n = queueCount < kCeHudQueueSlots ? queueCount : kCeHudQueueSlots;
	for (int i = 0; i < n; ++i)
		if (CeCmdHudRectContains(ql.slotRects[i], px, py)) return i;
	return -1;
}

// Live 3D Tactical Minimap inset (bottom-left above FORCES bar, toggleable with N).
enum CeCmdMinimapBlipKind
{
	CE_MM_FRIEND_UNIT = 0,
	CE_MM_FRIEND_SELECTED,
	CE_MM_FRIEND_STRUCT,
	CE_MM_ENEMY_UNIT,
	CE_MM_ENEMY_STRUCT,
	CE_MM_RALLY,
	CE_MM_PILOT
};

struct CeCmdMinimapBlip
{
	float wx, wy;
	CeCmdMinimapBlipKind kind;
};

struct CeCmdMinimapNode
{
	float wx, wy;
	float control; // 0..1 capture progress
	int owner;     // 0=Forseti, 1=Muspell, else Neutral
	char name[24];
};

struct CeCmdMinimapLayout
{
	bool valid;
	CeCmdHudRect frameRect;
	CeCmdHudRect headerRect;
	CeCmdHudRect mapRect;
	float worldX0, worldY0, worldX1, worldY1;
};

struct CeCmdMinimapData
{
	const std::uint32_t *terrainPixels;
	int terrainGrid;
	const CeCmdMinimapBlip *blips;
	int blipCount;
	const CeCmdMinimapNode *nodes;
	int nodeCount;
	bool hasFrustum;
	float frustumX[4];
	float frustumY[4];
	float camFocusX, camFocusY;
};

inline CeCmdMinimapLayout CeCmdMinimapComputeLayout(const CeCmdHudLayout &hudLayout,
                                                    float boundsX0, float boundsY0,
                                                    float boundsX1, float boundsY1)
{
	CeCmdMinimapLayout out = {};
	if (!hudLayout.valid || !(boundsX1 > boundsX0) || !(boundsY1 > boundsY0)) return out;
	const float u = hudLayout.scale;
	const float pad = std::floor(4.f * u);
	const float hdrH = std::floor(13.f * u);
	const float gap = std::floor(8.f * u);
	const float topMinY = std::floor(34.f * u);
	float side = std::floor(108.f * u);
	if (side < 96.f) side = 96.f;
	if (side > 224.f) side = 224.f;
	const float maxAvailH = hudLayout.barRect.y - gap - topMinY - hdrH - 2.f * pad;
	if (maxAvailH < 72.f) return out;
	if (side > maxAvailH) side = std::floor(maxAvailH);
	const float frameW = side + 2.f * pad;
	const float frameH = hdrH + side + 2.f * pad;
	const float frameX = hudLayout.barRect.x;
	const float frameY = hudLayout.barRect.y - frameH - gap;
	out.valid = true;
	out.frameRect = {frameX, frameY, frameW, frameH};
	out.headerRect = {frameX + pad, frameY + pad * 0.5f, side, hdrH};
	out.mapRect = {frameX + pad, frameY + hdrH + pad, side, side};
	out.worldX0 = boundsX0;
	out.worldY0 = boundsY0;
	out.worldX1 = boundsX1;
	out.worldY1 = boundsY1;
	return out;
}

inline bool CeCmdMinimapWorldToScreen(const CeCmdMinimapLayout &ml, float wx, float wy, float *outX, float *outY)
{
	if (!ml.valid || !outX || !outY || !std::isfinite(wx) || !std::isfinite(wy)) return false;
	const float spanX = ml.worldX1 - ml.worldX0;
	const float spanY = ml.worldY1 - ml.worldY0;
	if (!(spanX > 0.f) || !(spanY > 0.f)) return false;
	float fx = (wx - ml.worldX0) / spanX;
	float fy = (wy - ml.worldY0) / spanY;
	if (fx < 0.f) fx = 0.f;
	if (fx > 1.f) fx = 1.f;
	if (fy < 0.f) fy = 0.f;
	if (fy > 1.f) fy = 1.f;
	*outX = ml.mapRect.x + fx * ml.mapRect.w;
	*outY = ml.mapRect.y + fy * ml.mapRect.h;
	return true;
}

inline bool CeCmdMinimapWorldToScreenUnclamped(const CeCmdMinimapLayout &ml, float wx, float wy, float *outX, float *outY)
{
	if (!ml.valid || !outX || !outY || !std::isfinite(wx) || !std::isfinite(wy)) return false;
	const float spanX = ml.worldX1 - ml.worldX0;
	const float spanY = ml.worldY1 - ml.worldY0;
	if (!(spanX > 0.f) || !(spanY > 0.f)) return false;
	const float fx = (wx - ml.worldX0) / spanX;
	const float fy = (wy - ml.worldY0) / spanY;
	*outX = ml.mapRect.x + fx * ml.mapRect.w;
	*outY = ml.mapRect.y + fy * ml.mapRect.h;
	return std::isfinite(*outX) && std::isfinite(*outY);
}

// Liang-Barsky segment clip against `rect`: preserves true edge slopes instead
// of bending off-map frustum edges onto the minimap border.
inline bool CeCmdMinimapClipSegment(const CeCmdHudRect &rect, float &x0, float &y0, float &x1, float &y1)
{
	if (!(rect.w > 0.f) || !(rect.h > 0.f) ||
	    !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1))
		return false;
	const float dx = x1 - x0;
	const float dy = y1 - y0;
	const float p[4] = {-dx, dx, -dy, dy};
	const float q[4] = {x0 - rect.x, (rect.x + rect.w) - x0, y0 - rect.y, (rect.y + rect.h) - y0};
	float t0 = 0.f, t1 = 1.f;
	for (int i = 0; i < 4; ++i)
	{
		if (std::fabs(p[i]) < 1e-6f)
		{
			if (q[i] < 0.f) return false;
		}
		else
		{
			const float r = q[i] / p[i];
			if (p[i] < 0.f)
			{
				if (r > t1) return false;
				if (r > t0) t0 = r;
			}
			else
			{
				if (r < t0) return false;
				if (r < t1) t1 = r;
			}
		}
	}
	const float nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
	const float nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
	x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
	return true;
}

inline bool CeCmdMinimapScreenToWorld(const CeCmdMinimapLayout &ml, float px, float py, float *outWX, float *outWY)
{
	if (!ml.valid || !outWX || !outWY || !CeCmdHudRectContains(ml.mapRect, px, py)) return false;
	const float fx = (px - ml.mapRect.x) / ml.mapRect.w;
	const float fy = (py - ml.mapRect.y) / ml.mapRect.h;
	*outWX = ml.worldX0 + fx * (ml.worldX1 - ml.worldX0);
	*outWY = ml.worldY0 + fy * (ml.worldY1 - ml.worldY0);
	return std::isfinite(*outWX) && std::isfinite(*outWY);
}

inline bool CeCmdMinimapHitTest(const CeCmdMinimapLayout &ml, float px, float py)
{
	return ml.valid && CeCmdHudRectContains(ml.frameRect, px, py);
}

void CeCmdHudDrawMinimap(const CeCmdHudDrawOps &draw, const CeCmdMinimapLayout &ml,
                         const CeCmdMinimapData &data, float uiScale, int allegiance = 0);

#endif
