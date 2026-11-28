// SPDX-License-Identifier: GPL-3.0-only
// Clean-room C++14 Persistent 512m Combined-Arms Battle Director for Living
// Sandbox: 2 Hz host-driven tug-of-war state machine, suppressible/regenerating
// HQ cores, population cap with 15% hysteresis & pressure downshift, stuck-unit
// reaper (>90 s), periodic regroup lull for heap coalescing, Citadel respawn +
// Play-Any-Unit stasis law, timed Naval/Carrier Escalation, and FONT_SMALL-safe
// 9-slice HUD layout.
// Pure C++14 header shared by game builds and standalone ASan/UBSan host soaks.
#ifndef CE_SANDBOX_DIRECTOR_H
#define CE_SANDBOX_DIRECTOR_H

#include "ce_sandbox_world.h"
#include "ce_entity_handles.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum CeSandboxPhase {
	CE_SB_INACTIVE = 0,
	CE_SB_ARMED,
	CE_SB_ACTIVE,
};

enum CeSandboxOwner {
	CE_SB_OWNER_NEUTRAL = 0,
	CE_SB_OWNER_FORSETI = 1,
	CE_SB_OWNER_MUSPELL = 2,
};

enum CeSandboxUnitRole {
	CE_SB_ROLE_LINE = 0,
	CE_SB_ROLE_AIR,
	CE_SB_ROLE_NAVAL,
	CE_SB_ROLE_HQ,
	CE_SB_ROLE_TURRET,
};

enum CeSandboxMatchOutcome {
	CE_SB_MATCH_PLAYING = 0,
	CE_SB_MATCH_FORSETI_VICTORY,
	CE_SB_MATCH_MUSPELL_VICTORY,
};

enum CeSandboxVictoryReason {
	CE_SB_REASON_NONE = 0,
	CE_SB_REASON_HQ_DESTROYED,
	CE_SB_REASON_TICKETS_DEPLETED,
};

enum CeSandboxToyboxAction {
	CE_SB_TOY_FORSETI_TANKS = 0,
	CE_SB_TOY_MUSPELL_TANKS,
	CE_SB_TOY_FORSETI_AIR,
	CE_SB_TOY_MUSPELL_AIR,
	CE_SB_TOY_NAVAL_CLASH,
	CE_SB_TOY_TOGGLE_WAVES,
	CE_SB_TOY_CYCLE_LIGHTING,
	CE_SB_TOY_REPAIR_PLAYER,
	CE_SB_TOY_COUNT,
};

struct CeSandboxDirectorConfig {
	int targetUnitCap;           // 180-220 under 16 MiB sandbox heap, 96 under retail heap
	int minUnitCap;              // floor under severe frame/heap pressure
	float hysteresisFraction;    // 0.15f -> resume waves at <= 85% of effective cap
	float directorStepSec;       // 0.5f -> 2 Hz host-driven cadence (zero event timers)
	float captureRadius;         // 28.0f m around each capture node
	float captureRatePerUnit;    // control points per second per net unit
	float hqRebuildSec;          // 60.0f s suppressed HQ regeneration (in endless mode)
	float stuckReapSec;          // 90.0f s without >= 2 m travel or combat
	float stuckMoveEps;          // 2.0f m
	float regroupIntervalSec;    // 900.0f s (15 minutes)
	float regroupDurationSec;    // 25.0f s diegetic regroup lull
	float navalIntervalSec;      // 300.0f s (5 minutes; halved while Coastal Harbor is held)
	float waveIntervalSec;       // 8.0f s reinforcement cadence
	float frameDownshiftMs;      // 25.0f ms frame-time pressure threshold
	float frameRecoverMs;        // 18.0f ms frame-time recovery threshold
	uint32_t minThingHeapFreeBytes; // 768 KiB live mThingHeap safety floor
	float maxEventLoadRatio;     // 0.50f -> 50% CEventManager capacity alarm
	float initialTickets;        // 1000.0f frontline domination tickets per side
	float ticketBleedBase;       // 4.0f tickets/s bleed for 3-node majority (8 for 4, 15 for 5)
	bool endlessDefault;         // false = winnable match with [K] Keep Playing Endless option
};

inline CeSandboxDirectorConfig CeSandboxDefaultConfig(bool expandedSandboxHeap) {
	CeSandboxDirectorConfig c = {};
	c.targetUnitCap = expandedSandboxHeap ? 192 : 96;
	c.minUnitCap = 48;
	c.hysteresisFraction = 0.15f;
	c.directorStepSec = 0.5f;
	c.captureRadius = 28.0f;
	c.captureRatePerUnit = 3.2f;
	c.hqRebuildSec = 60.0f;
	c.stuckReapSec = 90.0f;
	c.stuckMoveEps = 2.0f;
	c.regroupIntervalSec = 900.0f;
	c.regroupDurationSec = 25.0f;
	c.navalIntervalSec = 300.0f;
	c.waveIntervalSec = 8.0f;
	c.frameDownshiftMs = 25.0f;
	c.frameRecoverMs = 18.0f;
	c.minThingHeapFreeBytes = 768u * 1024u;
	c.maxEventLoadRatio = 0.50f;
	c.initialTickets = 1000.0f;
	c.ticketBleedBase = 4.0f;
	c.endlessDefault = false;
	return c;
}

struct CeSandboxPressure {
	float frameTimeMs;
	int liveWorldUnits;
	int eventPending;
	int eventCapacity;
	uint32_t thingHeapFreeBytes;
	bool venturerAvailable;
};

struct CeSandboxNodePresence {
	int forsetiWeight[CeSandboxWorld::kCaptureNodeCount];
	int muspellWeight[CeSandboxWorld::kCaptureNodeCount];
};

struct CeSandboxSpawnOrder {
	const char *unitName;
	int allegiance;
	CeSandboxUnitRole role;
	float x, y, z;
	float yaw;
	float targetX, targetY, targetZ;
	bool isHqRebuild;
	bool isEscalation;
	int platoonSize;   // ground line units arrive as one 2-3 unit platoon sharing a squad; 0 or 1 = a single unit
};

struct CeSandboxMoveOrder {
	CeEntityHandle handle;
	float x, y, z;
};

struct CeSandboxReapOrder {
	CeEntityHandle handle;
};

struct CeSandboxStepOutput {
	static constexpr int kMaxSpawns = 12;
	static constexpr int kMaxMoves = 24;
	static constexpr int kMaxReaps = 16;

	CeSandboxSpawnOrder spawns[kMaxSpawns];
	int spawnCount;
	CeSandboxMoveOrder moves[kMaxMoves];
	int moveCount;
	CeSandboxReapOrder reaps[kMaxReaps];
	int reapCount;
	bool requestHeapCoalesce;
};

struct CeSandboxTrackedSample {
	CeEntityHandle handle;
	float x, y, z;
	float life;
	bool inCombat;
	bool alive;
	bool playerHeld;        // its squad has a player order, or the player pilots one of its members
	CeEntityHandle squad;   // the platoon squad it belongs to (invalid: none); members share one waypoint
	bool nearPlayer;        // within player sight range (~110 m): nudge instead of popping out of sight
};

// Capture node presence weight law:
// - The player's currently piloted unit carries weight = 4 so the player genuinely tips fights.
// - When piloting another unit (Play Any Unit), the parked invulnerable stasis Battle Engine
//   carries weight = 0 so it can NEVER camp capture progress while shielded.
inline int CeSandboxCaptureWeightForUnit(bool isBattleEngine, bool isDrivenUnit, bool playerDrivingOther) {
	if (playerDrivingOther) {
		if (isDrivenUnit) return 4;
		if (isBattleEngine) return 0;
		return 1;
	}
	return isBattleEngine ? 4 : 1;
}

// Faction a banner speaks for (the strip colours it: Forseti cyan, Muspell crimson, amber for the strait).
enum CeSandboxBannerTone {
	CE_SB_TONE_NEUTRAL = 0,
	CE_SB_TONE_FORSETI,
	CE_SB_TONE_MUSPELL,
	CE_SB_TONE_NAVAL,
};

// Where the tug-of-war stands, in the words the strip shows.
enum CeSandboxFrontState {
	CE_SB_FRONT_CONTESTED = 0,   // "FRONT: <node>"
	CE_SB_FRONT_FORSETI_ADVANCING,
	CE_SB_FRONT_MUSPELL_ADVANCING,
	CE_SB_FRONT_LINE_HELD,
};

constexpr float kCeSandboxPipPulseSec = 0.4f;
constexpr float kCeSandboxFrontTrendEnter = 1.6f;   // summed control points per second
constexpr float kCeSandboxFrontTrendExit = 0.5f;
constexpr double kCeSandboxPlayerOrderTimeoutSec = 180.0;

// Ground line units fight as small platoons that share one squad: infantry in
// threes, vehicles and walkers in pairs. Aircraft, ships, turrets and HQ cores
// stay single.
inline int CeSandboxPlatoonSizeFor(const char *unitName, CeSandboxUnitRole role) {
	if (role != CE_SB_ROLE_LINE || !unitName) return 1;
	using namespace CeSandboxWorld;
	if (StrEqualsIgnoreCase(unitName, kUnitForsetiTrooper) ||
	    StrEqualsIgnoreCase(unitName, kUnitMuspellGrunt) ||
	    StrEqualsIgnoreCase(unitName, kUnitMuspellWarrior))
		return 3;
	return 2;
}

// The director's own ground platoons, by squad handle. A fixed table: no heap,
// cleared with the level. The Commander asks it which squads the player may
// order (friendly Forseti platoons), and the director asks it which squads the
// player has taken over, so it stops steering them.
class CeSandboxPlatoonRegistry {
public:
	static constexpr unsigned kMaxPlatoons = 128u;

private:
	struct Slot {
		CeEntityHandle squad;
		int allegiance;
		double playerOrderUntilSec;   // 0: none
	};
	Slot slots_[kMaxPlatoons];
	unsigned count_;

	int Find(CeEntityHandle squad) const {
		if (!CeEntityHandleIsValid(squad)) return -1;
		for (unsigned i = 0; i < count_; ++i) {
			if (slots_[i].squad == squad) return static_cast<int>(i);
		}
		return -1;
	}

public:
	CeSandboxPlatoonRegistry() { Clear(); }

	void Clear() { count_ = 0u; }
	unsigned Count() const { return count_; }
	CeEntityHandle At(unsigned index) const {
		return index < count_ ? slots_[index].squad : kCeEntityHandleInvalid;
	}

	bool Register(CeEntityHandle squad, int allegiance) {
		if (!CeEntityHandleIsValid(squad)) return false;
		const int at = Find(squad);
		if (at >= 0) {
			slots_[at].allegiance = allegiance;
			return true;
		}
		if (count_ >= kMaxPlatoons) return false;
		slots_[count_++] = {squad, allegiance, 0.0};
		return true;
	}

	bool Unregister(CeEntityHandle squad) {
		const int at = Find(squad);
		if (at < 0) return false;
		slots_[at] = slots_[--count_];
		return true;
	}

	bool Contains(CeEntityHandle squad) const { return Find(squad) >= 0; }

	// Only the player's own (Forseti) ground platoons may be ordered.
	bool IsCommandable(CeEntityHandle squad) const {
		const int at = Find(squad);
		return at >= 0 && slots_[at].allegiance == CeSandboxWorld::kAllegianceForseti;
	}

	// The Commander reports an order given to (active) or lifted from a platoon.
	// A given order lapses on its own after three minutes, so a platoon the
	// player forgot rejoins the front instead of standing idle for good.
	bool SetPlayerOrder(CeEntityHandle squad, bool active, double nowSec) {
		const int at = Find(squad);
		if (at < 0 || slots_[at].allegiance != CeSandboxWorld::kAllegianceForseti) return false;
		slots_[at].playerOrderUntilSec = active ? (nowSec + kCeSandboxPlayerOrderTimeoutSec) : 0.0;
		return true;
	}

	bool HasPlayerOrder(CeEntityHandle squad, double nowSec) const {
		const int at = Find(squad);
		return at >= 0 && slots_[at].playerOrderUntilSec > 0.0 && nowSec < slots_[at].playerOrderUntilSec;
	}
};

struct CeSandboxHudState {
	bool active;
	int forsetiNodes;
	int muspellNodes;
	int contestedNodes;
	int liveUnits;
	int effectiveCap;
	bool regroupActive;
	bool navalEscalationActive;
	bool forsetiHqSuppressed;
	bool muspellHqSuppressed;
	bool p0StasisActive;
	bool pressureThrottled;
	bool endlessMode;
	bool wavesPaused;
	CeSandboxMatchOutcome matchOutcome;
	CeSandboxVictoryReason victoryReason;
	float forsetiTickets;
	float muspellTickets;
	float maxTickets;
	float nodeControl[CeSandboxWorld::kCaptureNodeCount]; // [-100..+100]
	CeSandboxOwner nodeOwner[CeSandboxWorld::kCaptureNodeCount];
	bool nodeContested[CeSandboxWorld::kCaptureNodeCount];
	int activeFrontNode;
	CeSandboxFrontState frontState;
	CeSandboxBannerTone bannerTone;
	uint32_t nodeFlipSerial[CeSandboxWorld::kCaptureNodeCount]; // +1 each time the node changes hands
	uint64_t forsetiKills;
	uint64_t muspellKills;
	uint64_t totalNodeCaptures;
	uint64_t totalPlayerRecalls;
	double elapsedSec;
	char headerLeft[32];
	char headerMid[40];
	char headerRight[32];
	char bannerText[64];
	bool showBanner;
};

inline const char *CeSandboxToyboxLabel(int action, bool wavesPaused, int lightingMode) {
	switch (action) {
	case CE_SB_TOY_FORSETI_TANKS:  return "1. FORSETI TANK PLATOON";
	case CE_SB_TOY_MUSPELL_TANKS:  return "2. MUSPELL TANK PLATOON";
	case CE_SB_TOY_FORSETI_AIR:    return "3. FORSETI AIR WING";
	case CE_SB_TOY_MUSPELL_AIR:    return "4. MUSPELL AIR WING";
	case CE_SB_TOY_NAVAL_CLASH:    return "5. TRIGGER NAVAL CLASH";
	case CE_SB_TOY_TOGGLE_WAVES:   return wavesPaused ? "6. RESUME WAVES" : "6. PAUSE WAVES";
	case CE_SB_TOY_CYCLE_LIGHTING: {
		const int m = CeSandboxWorld::NormalizeLightingMode(lightingMode);
		if (m == CeSandboxWorld::kLightSunset) return "7. LIGHT: SUNSET";
		if (m == CeSandboxWorld::kLightNight)  return "7. LIGHT: NIGHT";
		return "7. LIGHT: DAYLIGHT";
	}
	case CE_SB_TOY_REPAIR_PLAYER:  return "8. REPAIR AND REARM";
	default:                       return "";
	}
}

// FONT_SMALL lacks ~ \ _ $ @ [ ] ^ { | } — filter strictly so HUD text never
// emits missing-glyph boxes or silent gaps.
inline bool CeSandboxIsFontSmallSafeChar(char c) {
	const unsigned char u = static_cast<unsigned char>(c);
	if (u < 32u || u >= 127u) return false;
	switch (c) {
	case '[': case ']': case '|': case '_': case '~':
	case '\\': case '$': case '@': case '^': case '{': case '}':
		return false;
	default:
		return true;
	}
}

inline bool CeSandboxIsFontSmallSafeText(const char *text) {
	if (!text) return false;
	for (const char *p = text; *p; ++p) {
		if (!CeSandboxIsFontSmallSafeChar(*p)) return false;
	}
	return true;
}

inline void CeSandboxSanitizeHudText(const char *src, char *dst, size_t dstSize) {
	if (!dst || dstSize == 0u) return;
	if (!src) { dst[0] = '\0'; return; }
	size_t out = 0u;
	for (size_t i = 0u; src[i] && out + 1u < dstSize; ++i) {
		dst[out++] = CeSandboxIsFontSmallSafeChar(src[i]) ? src[i] : ' ';
	}
	dst[out] = '\0';
}

// Formats a compact, FONT_SMALL-safe distance & relative direction readout toward the
// active objective (e.g. "OBJ: CENTRAL CROSSROADS - 114M AHEAD").
inline void CeSandboxFormatObjectiveBearing(float playerX, float playerY,
                                            float fwdX, float fwdY,
                                            float targetX, float targetY,
                                            const char *targetName,
                                            char *outBuf, size_t outCap) {
	if (!outBuf || outCap == 0u) return;
	const float dx = targetX - playerX;
	const float dy = targetY - playerY;
	const float dist = sqrtf(dx * dx + dy * dy);
	const int distM = static_cast<int>(dist + 0.5f);
	const char *dirStr = "HERE";
	if (dist >= 12.0f) {
		const float flen = sqrtf(fwdX * fwdX + fwdY * fwdY);
		if (flen > 1e-4f) {
			const float fx = fwdX / flen;
			const float fy = fwdY / flen;
			const float tx = dx / dist;
			const float ty = dy / dist;
			const float dot = fx * tx + fy * ty;
			// Engine world XY is right-handed with +Y forward, +X right:
			// right vector for (fx, fy) is (fy, -fx).
			const float rightDot = fy * tx - fx * ty;
			if (dot >= 0.80f) dirStr = "AHEAD";
			else if (dot <= -0.60f) dirStr = "BEHIND";
			else if (dot >= 0.25f) dirStr = (rightDot >= 0.0f) ? "AHEAD-RIGHT" : "AHEAD-LEFT";
			else dirStr = (rightDot >= 0.0f) ? "RIGHT" : "LEFT";
		} else {
			dirStr = "AHEAD";
		}
	}
	char raw[80] = {};
	snprintf(raw, sizeof(raw), "OBJ: %s - %dM %s",
	         (targetName && targetName[0]) ? targetName : "FRONT", distM, dirStr);
	CeSandboxSanitizeHudText(raw, outBuf, outCap);
}

// Finds which capture node (0..4) the player currently stands inside, or -1 if outside all rings,
// and formats a FONT_SMALL-safe capture bar title (e.g. "CAPTURING CENTRAL CROSSROADS: 64%").
inline int CeSandboxFindPlayerCaptureNode(float playerX, float playerY, float captureRadius,
                                          const float *nodeControl, const CeSandboxOwner *nodeOwner,
                                          const bool *nodeContested,
                                          char *outLabel, size_t outCap, float *outProgress01) {
	if (outLabel && outCap > 0u) outLabel[0] = '\0';
	if (outProgress01) *outProgress01 = 0.0f;
	const float r2 = captureRadius * captureRadius;
	int found = -1;
	float bestD2 = r2 + 1.0f;
	for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
		const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(i);
		const float dx = playerX - ns.x;
		const float dy = playerY - ns.y;
		const float d2 = dx * dx + dy * dy;
		if (d2 <= r2 && d2 < bestD2) {
			bestD2 = d2;
			found = static_cast<int>(i);
		}
	}
	if (found < 0 || !nodeControl || !nodeOwner) return -1;
	const float ctrl = nodeControl[found]; // [-100..+100]
	const CeSandboxOwner owner = nodeOwner[found];
	const bool contested = nodeContested ? nodeContested[found] : false;
	const float absPct = fabsf(ctrl);
	const int pct = static_cast<int>(absPct + 0.5f);
	if (outProgress01) *outProgress01 = CeSandboxWorld::Clamp01(absPct * 0.01f);
	if (outLabel && outCap > 0u) {
		const char *name = CeSandboxWorld::CaptureNode(static_cast<unsigned>(found)).name;
		char raw[80] = {};
		if (contested) {
			snprintf(raw, sizeof(raw), "CONTESTED %s: %d%%", name, pct);
		} else if (owner == CE_SB_OWNER_FORSETI && ctrl >= 99.0f) {
			snprintf(raw, sizeof(raw), "FORSETI SECURED: %s", name);
		} else if (owner == CE_SB_OWNER_MUSPELL) {
			snprintf(raw, sizeof(raw), "NEUTRALIZING %s: %d%%", name, pct);
		} else if (owner == CE_SB_OWNER_NEUTRAL && ctrl < -0.5f) {
			snprintf(raw, sizeof(raw), "MUSPELL CAPTURING %s: %d%%", name, pct);
		} else {
			snprintf(raw, sizeof(raw), "CAPTURING %s: %d%%", name, pct);
		}
		CeSandboxSanitizeHudText(raw, outLabel, outCap);
	}
	return found;
}

struct CeSandboxHudRect {
	float x, y, w, h;
};

struct CeSandboxHudLayout {
	bool valid;
	float scale;
	float cornerRadius;
	float strokeWidth;
	float glowPad;
	CeSandboxHudRect panel;
	CeSandboxHudRect nodePips[CeSandboxWorld::kCaptureNodeCount];
	CeSandboxHudRect nodeTags[CeSandboxWorld::kCaptureNodeCount]; // one short tag centred under each pip
	CeSandboxHudRect bannerBox;
	CeSandboxHudRect captureBarBox;
	CeSandboxHudRect cueBox;
	CeSandboxHudRect onboardBox;
	CeSandboxHudRect toyboxBox;
	CeSandboxHudRect overlayBox;
	bool showBanner;
	bool showCue;
};

inline CeSandboxHudLayout CeSandboxComputeHudLayout(float viewportW, float viewportH,
                                                    float uiScale, bool showBanner, bool showCue) {
	CeSandboxHudLayout out = {};
	if (!(viewportW >= 320.0f && viewportH >= 240.0f && uiScale > 0.25f)) return out;
	const float s = uiScale;
	const float safeX = floorf(viewportW * 0.035f);
	const float safeTop = floorf(viewportH * 0.032f);
	const float safeBot = floorf(viewportH * 0.045f);
	const float maxPanelW = viewportW - 2.0f * safeX;

	float panelW = floorf(480.0f * s);
	if (panelW > maxPanelW) panelW = maxPanelW;
	if (panelW < 280.0f) panelW = 280.0f;
	const float tagH = floorf(10.0f * s);
	const float tagGap = floorf(2.0f * s);
	const float panelH = floorf(34.0f * s) + tagH + tagGap;
	const float panelX = floorf((viewportW - panelW) * 0.5f);
	const float panelY = safeTop > floorf(12.0f * s) ? safeTop : floorf(12.0f * s);

	float r = floorf(11.0f * s);
	if (r > panelH * 0.45f) r = floorf(panelH * 0.45f);
	if (r < 4.0f) r = 4.0f;
	float glow = floorf(1.5f * s + 0.5f);
	if (glow < 1.0f) glow = 1.0f;
	float stroke = floorf(2.0f * s + 0.5f);
	if (stroke < 1.5f) stroke = 1.5f;

	const float padX = floorf(18.0f * s);
	const float pipGap = floorf(8.0f * s);
	const float pipAreaW = panelW - 2.0f * padX;
	const float pipW = floorf((pipAreaW - pipGap * float(CeSandboxWorld::kCaptureNodeCount - 1)) /
	                          float(CeSandboxWorld::kCaptureNodeCount));
	const float pipH = floorf(8.0f * s);
	const float pipY = panelY + panelH - pipH - floorf(5.0f * s) - tagH - tagGap;
	const float totalPipsW = pipW * float(CeSandboxWorld::kCaptureNodeCount) +
	                         pipGap * float(CeSandboxWorld::kCaptureNodeCount - 1);
	const float pipStartX = floorf(panelX + (panelW - totalPipsW) * 0.5f);

	out.valid = true;
	out.scale = s;
	out.cornerRadius = r;
	out.strokeWidth = stroke;
	out.glowPad = glow;
	out.panel = {panelX, panelY, panelW, panelH};
	for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
		out.nodePips[i] = {pipStartX + float(i) * (pipW + pipGap), pipY, pipW, pipH};
		out.nodeTags[i] = {out.nodePips[i].x, pipY + pipH + tagGap, pipW, tagH};
	}

	out.showBanner = showBanner;
	if (showBanner) {
		float bw = floorf(400.0f * s);
		if (bw > maxPanelW) bw = maxPanelW;
		const float bh = floorf(22.0f * s);
		out.bannerBox = {floorf((viewportW - bw) * 0.5f), panelY + panelH + floorf(4.0f * s), bw, bh};
	}

	// Capture progress bar sits cleanly below the top strip / banner when player stands inside a 28m ring.
	{
		float capW = floorf(330.0f * s);
		if (capW > maxPanelW) capW = maxPanelW;
		const float capH = floorf(26.0f * s);
		const float topBase = showBanner ? (out.bannerBox.y + out.bannerBox.h + floorf(4.0f * s))
		                                 : (panelY + panelH + floorf(4.0f * s));
		out.captureBarBox = {floorf((viewportW - capW) * 0.5f), topBase, capW, capH};
	}

	// Retail CMessageBox draws its bottom-center cyan objective bracket across virtual Y [409..469]
	// (60 px tall centred at y = 439 in 480-height space). Clear that entire band cleanly (>= 20 virtual px)
	// while remaining well below the center aiming reticle (Y = 240).
	const float retailBracketClear = floorf(92.0f * s);

	out.showCue = showCue;
	if (showCue) {
		float cw = floorf(420.0f * s);
		if (cw > maxPanelW) cw = maxPanelW;
		const float ch = floorf(56.0f * s);
		out.cueBox = {floorf((viewportW - cw) * 0.5f), viewportH - retailBracketClear - ch, cw, ch};
	}

	// Dismissible 15-second onboarding strip at lower-center, clear of retail's bottom bracket (never drawn with cueBox).
	{
		float ow = floorf(510.0f * s);
		if (ow > maxPanelW) ow = maxPanelW;
		const float oh = floorf(42.0f * s);
		out.onboardBox = {floorf((viewportW - ow) * 0.5f), viewportH - retailBracketClear - oh, ow, oh};
	}

	// Compact non-pausing corner Sandbox Toybox palette on right edge, anchored cleanly
	// below bannerBox and captureBarBox so it never overlaps center HUD elements.
	{
		float tw = floorf(236.0f * s);
		if (tw > maxPanelW * 0.42f) tw = floorf(maxPanelW * 0.42f);
		if (tw < 176.0f) tw = 176.0f;
		const float th = floorf(198.0f * s);
		const float tx = viewportW - safeX - tw;
		const float capFloor = out.captureBarBox.y + out.captureBarBox.h + floorf(12.0f * s);
		float ty = capFloor;
		const float maxTy = viewportH - safeBot - th - floorf(52.0f * s);
		if (ty > maxTy) ty = maxTy > safeTop ? maxTy : safeTop;
		out.toyboxBox = {tx, ty, tw, th};
	}

	// Centered Round Victory / Defeat summary overlay.
	{
		float vw = floorf(440.0f * s);
		if (vw > maxPanelW) vw = maxPanelW;
		const float vh = floorf(152.0f * s);
		out.overlayBox = {floorf((viewportW - vw) * 0.5f), floorf((viewportH - vh) * 0.5f), vw, vh};
	}
	return out;
}

// Pure P0 survival & Play-Any-Unit Battle Engine stasis decision rule.
// Lets the player fight all the way down to fatal destruction (< 1.5% HP / dead) or
// genuine deep-water immersion instead of jarring 8% mid-fight teleports.
struct CeSandboxPlayerStatus {
	bool alive;
	bool inWater;
	float life;
	float maxLife;
	bool drivingOtherUnit; // PortCePlayUnitShowsBattleline(0) != 0
};

struct CeSandboxPlayerAction {
	bool engageStasisShield;
	bool recallToCitadel;
};

inline CeSandboxPlayerAction CeSandboxEvaluatePlayerProtection(const CeSandboxPlayerStatus &st) {
	CeSandboxPlayerAction act = {};
	if (st.drivingOtherUnit) {
		act.engageStasisShield = true;
		return act;
	}
	const float fatalThreshold = (st.maxLife > 0.0f) ? (st.maxLife * 0.015f) : 0.0f;
	if (!st.alive || st.inWater || st.life <= fatalThreshold) {
		act.recallToCitadel = true;
	}
	return act;
}

// Pure post-keepout clamp for Sandbox Toybox spawns: pushes outside the Sanctuary
// Citadel keep-out ring and re-clamps back inside safe map bounds [44, 468] so
// spawns near the map edge are never pushed out of bounds.
inline void CeSandboxClampToyboxSpawnXY(float &sx, float &sy) {
	constexpr float kMin = 44.0f;
	constexpr float kMax = 468.0f;
	if (sx < kMin) sx = kMin;
	if (sx > kMax) sx = kMax;
	if (sy < kMin) sy = kMin;
	if (sy > kMax) sy = kMax;
	CeSandboxWorld::ClampOutsideCitadelKeepOut(sx, sy, CeSandboxWorld::kDirectorSteerClearRadius + 4.0f);
	if (sx < kMin) sx = kMin;
	if (sx > kMax) sx = kMax;
	if (sy < kMin) sy = kMin;
	if (sy > kMax) sy = kMax;
}

class CeSandboxDirector {
public:
	static constexpr unsigned kMaxTrackedUnits = 512u;

	struct TrackedUnit {
		CeEntityHandle handle;
		int allegiance;
		CeSandboxUnitRole role;
		float anchorX, anchorY;
		float lastLife;
		float stuckSec;
		float ageSec;
		float orderCooldownSec;
	};

	struct HqCoreState {
		CeEntityHandle handle;
		bool seen;
		bool alive;
		bool suppressed;
		float rebuildTimerSec;
		uint32_t suppressCount;
		uint32_t rebuildCount;
	};

	struct Stats {
		uint64_t directorSteps;
		uint64_t totalSpawns;
		uint64_t totalDeaths;
		uint64_t forsetiKills;
		uint64_t muspellKills;
		uint64_t totalStuckReaps;
		uint64_t totalRegroupLulls;
		uint64_t totalHeapCoalesces;
		uint64_t totalNavalEscalations;
		uint64_t totalNodeCaptures;
		uint64_t totalNodeRewards;
		uint64_t totalHqSuppressions;
		uint64_t totalHqRebuilds;
		uint64_t totalPlayerRecalls;
		uint64_t pressureThrottleSteps;
		uint64_t totalPlatoons;
		uint64_t playerHeldSamples;
		int peakLiveUnits;
		int peakTrackedUnits;
	};

private:
	CeSandboxPhase phase_;
	CeSandboxDirectorConfig cfg_;
	double elapsedSec_;
	float stepAccumSec_;
	float waveTimerSec_;
	float regroupTimerSec_;
	float regroupRemainSec_;
	bool regroupCoalesced_;
	float navalTimerSec_;
	float harborBonusTimerSec_;
	float bannerRemainSec_;
	char bannerText_[64];
	CeSandboxBannerTone bannerTone_;
	uint32_t nodeFlipSerial_[CeSandboxWorld::kCaptureNodeCount];
	float frontTrend_;              // smoothed change of summed node control, points per second
	CeSandboxFrontState frontState_;

	float nodeControl_[CeSandboxWorld::kCaptureNodeCount];
	CeSandboxOwner nodeOwner_[CeSandboxWorld::kCaptureNodeCount];
	bool nodeContested_[CeSandboxWorld::kCaptureNodeCount];

	float forsetiTickets_;
	float muspellTickets_;
	bool endlessMode_;
	bool wavesPaused_;
	CeSandboxMatchOutcome matchOutcome_;
	CeSandboxVictoryReason victoryReason_;

	HqCoreState forsetiHq_;
	HqCoreState muspellHq_;
	CeEntityHandle navalForsetiFlagship_;
	CeEntityHandle navalMuspellFlagship_;

	TrackedUnit tracked_[kMaxTrackedUnits];
	unsigned trackedCount_;

	int effectiveCap_;
	int lastLiveUnits_;
	float emaFrameMs_;
	bool hysteresisPaused_;
	bool pressureThrottled_;
	bool p0StasisActive_;
	uint32_t waveSeq_;
	Stats stats_;

	void SetBanner(const char *raw, float durationSec = 5.5f,
	               CeSandboxBannerTone tone = CE_SB_TONE_NEUTRAL) {
		CeSandboxSanitizeHudText(raw, bannerText_, sizeof(bannerText_));
		bannerRemainSec_ = durationSec;
		bannerTone_ = tone;
	}

	// The node the fight is over: hold Central Crossroads while the opening
	// objective banner is up and it remains neutral so FRONT: and the banner
	// never disagree; otherwise prefer actively contested / moving neutral nodes
	// over untouched 0.0 nodes, falling back to the node nearest to changing hands.
	int ActiveFrontNode() const {
		if (bannerRemainSec_ > 0.0f && elapsedSec_ < 8.0 &&
		    nodeOwner_[2] == CE_SB_OWNER_NEUTRAL) {
			return 2;
		}
		int bestNeutral = -1;
		bool bestContested = false;
		float bestProgress = -1.0f;
		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			if (nodeOwner_[i] != CE_SB_OWNER_NEUTRAL) continue;
			const float prog = nodeControl_[i] < 0.0f ? -nodeControl_[i] : nodeControl_[i];
			const bool contested = nodeContested_[i];
			if (bestNeutral < 0 ||
			    (contested && !bestContested) ||
			    (contested == bestContested &&
			     (prog > bestProgress + 1e-3f ||
			      (prog >= bestProgress - 1e-3f && i == 2u)))) {
				bestNeutral = static_cast<int>(i);
				bestContested = contested;
				bestProgress = prog;
			}
		}
		if (bestNeutral >= 0) return bestNeutral;
		int best = 2;
		float bestAbs = 1e30f;
		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			const float a = nodeControl_[i] < 0.0f ? -nodeControl_[i] : nodeControl_[i];
			// The centre wins a tie, so a quiet opening names the Crossroads.
			if (a < bestAbs - 1e-3f || (a < bestAbs + 1e-3f && i == 2u)) {
				bestAbs = a;
				best = static_cast<int>(i);
			}
		}
		return best;
	}

	void UpdateFrontState(float sumBefore, float sumAfter, float stepDt) {
		const float rate = stepDt > 0.0f ? (sumAfter - sumBefore) / stepDt : 0.0f;
		frontTrend_ = frontTrend_ * 0.82f + rate * 0.18f;
		int neutral = 0;
		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			if (nodeOwner_[i] == CE_SB_OWNER_NEUTRAL) ++neutral;
		}
		// Enter "advancing" on a clear trend, leave it only once the trend has
		// nearly stopped: the words on the strip never flicker.
		if (frontTrend_ >= kCeSandboxFrontTrendEnter) {
			frontState_ = CE_SB_FRONT_FORSETI_ADVANCING;
		} else if (frontTrend_ <= -kCeSandboxFrontTrendEnter) {
			frontState_ = CE_SB_FRONT_MUSPELL_ADVANCING;
		} else if ((frontState_ == CE_SB_FRONT_FORSETI_ADVANCING && frontTrend_ < kCeSandboxFrontTrendExit) ||
		           (frontState_ == CE_SB_FRONT_MUSPELL_ADVANCING && frontTrend_ > -kCeSandboxFrontTrendExit) ||
		           frontState_ == CE_SB_FRONT_CONTESTED || frontState_ == CE_SB_FRONT_LINE_HELD) {
			frontState_ = neutral > 0 ? CE_SB_FRONT_CONTESTED : CE_SB_FRONT_LINE_HELD;
		}
	}

	int FindTrackedIndex(CeEntityHandle h) const {
		if (!CeEntityHandleIsValid(h)) return -1;
		for (unsigned i = 0; i < trackedCount_; ++i) {
			if (tracked_[i].handle == h) return static_cast<int>(i);
		}
		return -1;
	}

	void RemoveTrackedAt(unsigned idx) {
		if (idx >= trackedCount_) return;
		tracked_[idx] = tracked_[--trackedCount_];
	}

	static float ComputeYaw(float fromX, float fromY, float toX, float toY) {
		const float dx = toX - fromX;
		const float dy = toY - fromY;
		if (dx * dx + dy * dy < 1e-4f) return 0.0f;
		// Engine forward (+Y) rotates to (-sin(yaw), cos(yaw)).
		return atan2f(-dx, dy);
	}

	static bool IsAirDef(const char *name) {
		using namespace CeSandboxWorld;
		return StrEqualsIgnoreCase(name, kUnitVenom) ||
		       StrEqualsIgnoreCase(name, kUnitWildcatJason) ||
		       StrEqualsIgnoreCase(name, kUnitWildcatBilly) ||
		       StrEqualsIgnoreCase(name, kUnitWildcatTara) ||
		       StrEqualsIgnoreCase(name, kUnitMonitorBomber) ||
		       StrEqualsIgnoreCase(name, kUnitMuspellFighter) ||
		       StrEqualsIgnoreCase(name, kUnitMuspellAdvFighter) ||
		       StrEqualsIgnoreCase(name, kUnitEnforcer) ||
		       StrEqualsIgnoreCase(name, kUnitSkyTyrant);
	}

	static bool IsNavalDef(const char *name) {
		using namespace CeSandboxWorld;
		return StrEqualsIgnoreCase(name, kUnitMarshall) ||
		       StrEqualsIgnoreCase(name, kUnitVenturer) ||
		       StrEqualsIgnoreCase(name, kUnitManticore);
	}

	static bool IsTurretDef(const char *name) {
		using namespace CeSandboxWorld;
		return StrEqualsIgnoreCase(name, kUnitFlakTurret) ||
		       StrEqualsIgnoreCase(name, kUnitCannonTurret) ||
		       StrEqualsIgnoreCase(name, kUnitSamSite);
	}

	static bool IsHqDef(const char *name) {
		using namespace CeSandboxWorld;
		return StrEqualsIgnoreCase(name, kUnitForsetiHq) ||
		       StrEqualsIgnoreCase(name, kUnitMuspellHq);
	}

	// Unified objective router shared by AI squads, opening banner, and HUD objective indicator.
	// Splits each side's squads across BOTH Central Crossroads (priority clash point, 2/3 of
	// squads including laneKey 0) AND the flanks (West Ridge / Coastal Harbor, 1/3 of squads)
	// so real combined-arms battles collide in the center from the first 15 seconds.
	// Returns capture node index [0..4], or -1 when all 5 nodes are held (assault enemy HQ!).
	int ChooseObjectiveNodeFor(int allegiance, unsigned laneKey = 0u) const {
		using namespace CeSandboxWorld;
		const CeSandboxOwner mine = (allegiance == kAllegianceForseti) ? CE_SB_OWNER_FORSETI : CE_SB_OWNER_MUSPELL;
		const unsigned homeFwd = (allegiance == kAllegianceForseti) ? 0u : 4u;
		const unsigned enemyFwd = (allegiance == kAllegianceForseti) ? 4u : 0u;
		const bool flankLane = ((laneKey % 3u) == 2u);

		if (flankLane) {
			const unsigned primaryFlank = (((laneKey / 3u) & 1u) == 0u) ? 1u : 3u;
			const unsigned secondaryFlank = (primaryFlank == 1u) ? 3u : 1u;
			if (nodeOwner_[primaryFlank] != mine) return static_cast<int>(primaryFlank);
			if (nodeOwner_[secondaryFlank] != mine) return static_cast<int>(secondaryFlank);
		}

		// Main effort (and flank fallback): clash at CENTRAL CROSSROADS first!
		if (nodeOwner_[2] != mine) return 2;
		// Defend home forward outpost if lost.
		if (nodeOwner_[homeFwd] != mine) return static_cast<int>(homeFwd);
		// Secure remaining flanks before pushing enemy forward outpost.
		const unsigned firstFlank = (allegiance == kAllegianceForseti) ? 1u : 3u;
		const unsigned secondFlank = (firstFlank == 1u) ? 3u : 1u;
		if (nodeOwner_[firstFlank] != mine) return static_cast<int>(firstFlank);
		if (nodeOwner_[secondFlank] != mine) return static_cast<int>(secondFlank);
		if (nodeOwner_[enemyFwd] != mine) return static_cast<int>(enemyFwd);
		// All 5 nodes held: assault enemy HQ!
		return -1;
	}

	void ChooseObjectiveFor(int allegiance, float &outX, float &outY, float &outZ, unsigned laneKey = 0u) const {
		using namespace CeSandboxWorld;
		const int bestNode = ChooseObjectiveNodeFor(allegiance, laneKey);
		if (bestNode >= 0 && bestNode < static_cast<int>(kCaptureNodeCount)) {
			const CaptureNodeSpec &ns = CaptureNode(static_cast<unsigned>(bestNode));
			outX = ns.x;
			outY = ns.y;
		} else {
			// All 5 nodes held: push against enemy HQ core!
			outX = (allegiance == kAllegianceForseti) ? kMuspellHqX : kForsetiHqX;
			outY = (allegiance == kAllegianceForseti) ? kMuspellHqY : kForsetiHqY;
		}
		ClampOutsideCitadelKeepOut(outX, outY, kDirectorSteerClearRadius);
		outZ = HeightAt(outX, outY);
	}

	// Stage all reinforcements cleanly at HQ staging pads so units march/fly in organically
	// from their factories instead of popping out of thin air on active capture nodes.
	void ChooseStagingPoint(int allegiance, unsigned slot, bool air, float &outX, float &outY, float &outZ) const {
		using namespace CeSandboxWorld;
		const float baseX = (allegiance == kAllegianceForseti) ? (kForsetiHqX + 22.0f) : (kMuspellHqX - 22.0f);
		const float baseY = (allegiance == kAllegianceForseti) ? (kForsetiHqY + 18.0f) : (kMuspellHqY - 18.0f);
		const float jitterX = float(static_cast<int>(slot % 5u) - 2) * 6.5f;
		const float jitterY = float(static_cast<int>((slot / 5u) % 3u) - 1) * 6.5f;
		outX = baseX + jitterX;
		outY = baseY + jitterY;
		if (outX < 48.0f) outX = 48.0f;
		if (outX > 464.0f) outX = 464.0f;
		if (outY < 48.0f) outY = 48.0f;
		if (outY > 464.0f) outY = 464.0f;
		ClampOutsideCitadelKeepOut(outX, outY, kDirectorSteerClearRadius);
		outZ = air ? -48.0f : HeightAt(outX, outY);
	}

	bool EmitSpawn(CeSandboxStepOutput &out, const CeSandboxSpawnOrder &order) {
		if (out.spawnCount >= CeSandboxStepOutput::kMaxSpawns) return false;
		CeSandboxSpawnOrder safe = order;
		CeSandboxWorld::ClampOutsideCitadelKeepOut(safe.x, safe.y, CeSandboxWorld::kDirectorSteerClearRadius);
		CeSandboxWorld::ClampOutsideCitadelKeepOut(safe.targetX, safe.targetY, CeSandboxWorld::kDirectorSteerClearRadius);
		if (safe.role == CE_SB_ROLE_LINE || safe.role == CE_SB_ROLE_HQ || safe.role == CE_SB_ROLE_TURRET) {
			safe.z = CeSandboxWorld::HeightAt(safe.x, safe.y);
		}
		const int fullSize = CeSandboxPlatoonSizeFor(safe.unitName, safe.role);
		if (safe.platoonSize < 1) safe.platoonSize = 1;
		if (safe.platoonSize > fullSize) safe.platoonSize = fullSize;
		out.spawns[out.spawnCount++] = safe;
		stats_.totalSpawns += static_cast<uint64_t>(safe.platoonSize);
		if (safe.platoonSize > 1) ++stats_.totalPlatoons;
		return true;
	}

	void SuppressHq(int allegiance) {
		HqCoreState &hq = (allegiance == CeSandboxWorld::kAllegianceForseti) ? forsetiHq_ : muspellHq_;
		if (hq.suppressed) return;
		hq.alive = false;
		hq.suppressed = true;
		hq.rebuildTimerSec = cfg_.hqRebuildSec;
		++hq.suppressCount;
		++stats_.totalHqSuppressions;

		// Momentum surge along the 5-node tug-of-war front.
		const float delta = (allegiance == CeSandboxWorld::kAllegianceMuspell) ? 18.0f : -18.0f;
		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			nodeControl_[i] += delta;
			if (nodeControl_[i] > 100.0f) nodeControl_[i] = 100.0f;
			if (nodeControl_[i] < -100.0f) nodeControl_[i] = -100.0f;
		}

		if (!endlessMode_ && matchOutcome_ == CE_SB_MATCH_PLAYING) {
			if (allegiance == CeSandboxWorld::kAllegianceMuspell) {
				matchOutcome_ = CE_SB_MATCH_FORSETI_VICTORY;
				victoryReason_ = CE_SB_REASON_HQ_DESTROYED;
				muspellTickets_ = 0.0f;
				SetBanner("VICTORY - MUSPELL HQ DESTROYED", 8.0f, CE_SB_TONE_FORSETI);
			} else {
				matchOutcome_ = CE_SB_MATCH_MUSPELL_VICTORY;
				victoryReason_ = CE_SB_REASON_HQ_DESTROYED;
				forsetiTickets_ = 0.0f;
				SetBanner("DEFEAT - FORSETI HQ DESTROYED", 8.0f, CE_SB_TONE_MUSPELL);
			}
			return;
		}
		if (!endlessMode_ && matchOutcome_ != CE_SB_MATCH_PLAYING) {
			return;
		}

		SetBanner(allegiance == CeSandboxWorld::kAllegianceMuspell
		              ? "MUSPELL HQ SUPPRESSED - REBUILDING 60S"
		              : "FORSETI HQ SUPPRESSED - REBUILDING 60S",
		          6.0f,
		          allegiance == CeSandboxWorld::kAllegianceMuspell ? CE_SB_TONE_MUSPELL : CE_SB_TONE_FORSETI);
	}

	// Coastal Harbor capture reward: deploys real naval / carrier support in the SE strait
	// for the side that captured or holds COASTAL HARBOR. Returns units spawned.
	int EmitFactionNavalSupport(CeSandboxStepOutput &out, int allegiance, bool venturerAvailable) {
		using namespace CeSandboxWorld;
		int spawned = 0;
		if (allegiance == kAllegianceForseti) {
			const char *ship = venturerAvailable ? kUnitVenturer : kUnitMarshall;
			const float z = venturerAvailable ? -30.0f : kWaterLevel;
			if (FindTrackedIndex(navalForsetiFlagship_) < 0) {
				if (EmitSpawn(out, {
					ship, kAllegianceForseti, CE_SB_ROLE_NAVAL,
					352.0f, 118.0f, z, -1.35f,
					418.0f, 136.0f, z, false, true, 1
				})) ++spawned;
			}
			if (EmitSpawn(out, {
				kUnitMonitorBomber, kAllegianceForseti, CE_SB_ROLE_AIR,
				346.0f, 134.0f, -50.0f, -1.10f,
				336.0f, 328.0f, -50.0f, false, true, 1
			})) ++spawned;
		} else {
			if (FindTrackedIndex(navalMuspellFlagship_) < 0) {
				if (EmitSpawn(out, {
					kUnitManticore, kAllegianceMuspell, CE_SB_ROLE_NAVAL,
					444.0f, 154.0f, kWaterLevel, 1.85f,
					372.0f, 132.0f, kWaterLevel, false, true, 1
				})) ++spawned;
			}
			if (EmitSpawn(out, {
				kUnitSkyTyrant, kAllegianceMuspell, CE_SB_ROLE_AIR,
				448.0f, 166.0f, -52.0f, 1.95f,
				176.0f, 184.0f, -52.0f, false, true, 1
			})) ++spawned;
		}
		if (spawned > 0) {
			++stats_.totalNodeRewards;
		}
		return spawned;
	}

	int EmitNavalEscalation(CeSandboxStepOutput &out, bool venturerAvailable) {
		using namespace CeSandboxWorld;
		const char *forsetiShip = venturerAvailable ? kUnitVenturer : kUnitMarshall;
		const float forsetiZ = venturerAvailable ? -30.0f : kWaterLevel;
		int spawned = 0;

		if (FindTrackedIndex(navalForsetiFlagship_) < 0) {
			if (EmitSpawn(out, {
				forsetiShip, kAllegianceForseti, CE_SB_ROLE_NAVAL,
				352.0f, 118.0f, forsetiZ, -1.35f,
				418.0f, 136.0f, forsetiZ, false, true, 1
			})) ++spawned;
			if (EmitSpawn(out, {
				kUnitWildcatJason, kAllegianceForseti, CE_SB_ROLE_AIR,
				346.0f, 134.0f, -48.0f, -1.20f,
				432.0f, 148.0f, -48.0f, false, true, 1
			})) ++spawned;
		}
		if (FindTrackedIndex(navalMuspellFlagship_) < 0) {
			if (EmitSpawn(out, {
				kUnitManticore, kAllegianceMuspell, CE_SB_ROLE_NAVAL,
				444.0f, 154.0f, kWaterLevel, 1.85f,
				372.0f, 132.0f, kWaterLevel, false, true, 1
			})) ++spawned;
			if (EmitSpawn(out, {
				kUnitMuspellAdvFighter, kAllegianceMuspell, CE_SB_ROLE_AIR,
				448.0f, 166.0f, -50.0f, 1.90f,
				360.0f, 124.0f, -50.0f, false, true, 1
			})) ++spawned;
		}
		if (spawned > 0) {
			++stats_.totalNavalEscalations;
			SetBanner("NAVAL ESCALATION - COASTAL STRAIT ENGAGED", 6.5f, CE_SB_TONE_NAVAL);
		}
		return spawned;
	}

	void StepDirector2Hz(float stepDt, const CeSandboxPressure &pressure,
	                     const CeSandboxNodePresence &presence,
	                     const CeSandboxTrackedSample *samples, unsigned sampleCount,
	                     CeSandboxStepOutput &out) {
		using namespace CeSandboxWorld;
		++stats_.directorSteps;
		elapsedSec_ += static_cast<double>(stepDt);
		lastLiveUnits_ = pressure.liveWorldUnits;
		if (pressure.liveWorldUnits > stats_.peakLiveUnits)
			stats_.peakLiveUnits = pressure.liveWorldUnits;

		if (bannerRemainSec_ > 0.0f) {
			bannerRemainSec_ -= stepDt;
			if (bannerRemainSec_ <= 0.0f) {
				bannerRemainSec_ = 0.0f;
				bannerText_[0] = '\0';
			}
		}

		// 1. Frame-time EMA & adaptive effective unit cap downshift/recovery.
		if (pressure.frameTimeMs > 0.0f && pressure.frameTimeMs < 500.0f) {
			emaFrameMs_ = emaFrameMs_ * 0.80f + pressure.frameTimeMs * 0.20f;
		}
		if (emaFrameMs_ > cfg_.frameDownshiftMs) {
			const int reduced = (cfg_.targetUnitCap * 3) / 4;
			effectiveCap_ = reduced < cfg_.minUnitCap ? cfg_.minUnitCap : reduced;
		} else if (emaFrameMs_ < cfg_.frameRecoverMs && effectiveCap_ < cfg_.targetUnitCap) {
			effectiveCap_ += 4;
			if (effectiveCap_ > cfg_.targetUnitCap) effectiveCap_ = cfg_.targetUnitCap;
		}

		const bool eventAlarm = (pressure.eventCapacity > 0) &&
		                        (static_cast<float>(pressure.eventPending) >=
		                         static_cast<float>(pressure.eventCapacity) * cfg_.maxEventLoadRatio);
		const bool heapAlarm = (pressure.thingHeapFreeBytes < cfg_.minThingHeapFreeBytes);
		pressureThrottled_ = eventAlarm || heapAlarm;
		if (pressureThrottled_) ++stats_.pressureThrottleSteps;

		// 2. Hysteresis gate: pause waves at >= effectiveCap, resume at <= 85%.
		const int resumeCap = static_cast<int>(static_cast<float>(effectiveCap_) * (1.0f - cfg_.hysteresisFraction));
		if (pressure.liveWorldUnits >= effectiveCap_) {
			hysteresisPaused_ = true;
		} else if (pressure.liveWorldUnits <= resumeCap) {
			hysteresisPaused_ = false;
		}

		// 3. Update 5-node tug-of-war capture state machine & node capture rewards.
		float controlSumBefore = 0.0f;
		for (unsigned i = 0; i < kCaptureNodeCount; ++i) controlSumBefore += nodeControl_[i];
		for (unsigned i = 0; i < kCaptureNodeCount; ++i) {
			const bool bothPresent = (presence.forsetiWeight[i] > 0 && presence.muspellWeight[i] > 0);
			int diff = presence.forsetiWeight[i] - presence.muspellWeight[i];
			if (diff > 6) diff = 6;
			if (diff < -6) diff = -6;
			if (diff != 0) {
				nodeControl_[i] += static_cast<float>(diff) * cfg_.captureRatePerUnit * stepDt;
				if (nodeControl_[i] > 100.0f) nodeControl_[i] = 100.0f;
				if (nodeControl_[i] < -100.0f) nodeControl_[i] = -100.0f;
			}
			const CeSandboxOwner prev = nodeOwner_[i];
			CeSandboxOwner next = prev;
			if (nodeControl_[i] >= 50.0f) next = CE_SB_OWNER_FORSETI;
			else if (nodeControl_[i] <= -50.0f) next = CE_SB_OWNER_MUSPELL;
			else if (prev == CE_SB_OWNER_FORSETI && nodeControl_[i] < 15.0f) next = CE_SB_OWNER_NEUTRAL;
			else if (prev == CE_SB_OWNER_MUSPELL && nodeControl_[i] > -15.0f) next = CE_SB_OWNER_NEUTRAL;

			nodeContested_[i] = bothPresent ||
			                    (next == CE_SB_OWNER_NEUTRAL && diff != 0) ||
			                    (next == CE_SB_OWNER_FORSETI && diff < 0) ||
			                    (next == CE_SB_OWNER_MUSPELL && diff > 0);

			if (next != prev) {
				nodeOwner_[i] = next;
				++nodeFlipSerial_[i];
				if (next != CE_SB_OWNER_NEUTRAL) {
					++stats_.totalNodeCaptures;
					const int capAlleg = (next == CE_SB_OWNER_FORSETI) ? kAllegianceForseti : kAllegianceMuspell;
					const char *fac = (next == CE_SB_OWNER_FORSETI) ? "FORSETI" : "MUSPELL";
					char msg[64] = {};
					if (i == 1u) {
						snprintf(msg, sizeof(msg), "%s CAPTURED WEST RIDGE - HEAVY SUPPORT", fac);
					} else if (i == 3u) {
						int harborSpawned = 0;
						if (!pressureThrottled_ && (pressure.liveWorldUnits + out.spawnCount + 2 <= effectiveCap_)) {
							harborSpawned = EmitFactionNavalSupport(out, capAlleg, pressure.venturerAvailable);
						}
						if (harborSpawned > 0) {
							snprintf(msg, sizeof(msg), "%s CAPTURED COASTAL HARBOR - FLEET ACTIVE", fac);
						} else {
							snprintf(msg, sizeof(msg), "%s CAPTURED COASTAL HARBOR", fac);
						}
					} else {
						snprintf(msg, sizeof(msg), "%s CAPTURED %s", fac, CaptureNode(i).name);
					}
					SetBanner(msg, 5.0f,
					          next == CE_SB_OWNER_FORSETI ? CE_SB_TONE_FORSETI : CE_SB_TONE_MUSPELL);
				}
			}
		}
		float controlSumAfter = 0.0f;
		int forsetiOwnedCount = 0;
		int muspellOwnedCount = 0;
		for (unsigned i = 0; i < kCaptureNodeCount; ++i) {
			controlSumAfter += nodeControl_[i];
			if (nodeOwner_[i] == CE_SB_OWNER_FORSETI) ++forsetiOwnedCount;
			else if (nodeOwner_[i] == CE_SB_OWNER_MUSPELL) ++muspellOwnedCount;
		}
		UpdateFrontState(controlSumBefore, controlSumAfter, stepDt);

		// 3b. Frontline domination ticket bleed (holding 3+ nodes drains enemy tickets).
		if (!endlessMode_ && matchOutcome_ == CE_SB_MATCH_PLAYING) {
			if (forsetiOwnedCount >= 3 && forsetiOwnedCount > muspellOwnedCount) {
				const float rate = (forsetiOwnedCount >= 5) ? 15.0f
				                 : (forsetiOwnedCount == 4) ? 8.0f
				                                            : cfg_.ticketBleedBase;
				muspellTickets_ -= rate * stepDt;
				if (muspellTickets_ <= 0.0f) {
					muspellTickets_ = 0.0f;
					matchOutcome_ = CE_SB_MATCH_FORSETI_VICTORY;
					victoryReason_ = CE_SB_REASON_TICKETS_DEPLETED;
					SetBanner("VICTORY - FRONTLINE DOMINATION", 8.0f, CE_SB_TONE_FORSETI);
				}
			} else if (muspellOwnedCount >= 3 && muspellOwnedCount > forsetiOwnedCount) {
				const float rate = (muspellOwnedCount >= 5) ? 15.0f
				                 : (muspellOwnedCount == 4) ? 8.0f
				                                            : cfg_.ticketBleedBase;
				forsetiTickets_ -= rate * stepDt;
				if (forsetiTickets_ <= 0.0f) {
					forsetiTickets_ = 0.0f;
					matchOutcome_ = CE_SB_MATCH_MUSPELL_VICTORY;
					victoryReason_ = CE_SB_REASON_TICKETS_DEPLETED;
					SetBanner("DEFEAT - FORSETI TICKETS DEPLETED", 8.0f, CE_SB_TONE_MUSPELL);
				}
			}
		}

		// 4. HQ suppression & 60 s regeneration timers (active in endless mode or after [K]).
		auto tickHq = [&](HqCoreState &hq, int allegiance, float hx, float hy, float hyaw) {
			if (!hq.suppressed) return;
			if (!endlessMode_ && matchOutcome_ != CE_SB_MATCH_PLAYING) return;
			hq.rebuildTimerSec -= stepDt;
			if (hq.rebuildTimerSec <= 0.0f && !heapAlarm) {
				if (!EmitSpawn(out, {
					allegiance == kAllegianceForseti ? kUnitForsetiHq : kUnitMuspellHq,
					allegiance, CE_SB_ROLE_HQ,
					hx, hy, HeightAt(hx, hy), hyaw,
					hx, hy, HeightAt(hx, hy), true, false, 1
				})) {
					hq.rebuildTimerSec = 2.0f;
					return;
				}
				hq.suppressed = false;
				hq.rebuildTimerSec = 0.0f;
				++hq.rebuildCount;
				++stats_.totalHqRebuilds;
				SetBanner(allegiance == kAllegianceForseti ? "FORSETI HQ ONLINE" : "MUSPELL HQ ONLINE", 5.0f,
				          allegiance == kAllegianceForseti ? CE_SB_TONE_FORSETI : CE_SB_TONE_MUSPELL);
			}
		};
		tickHq(forsetiHq_, kAllegianceForseti, kForsetiHqX, kForsetiHqY, -0.7854f);
		tickHq(muspellHq_, kAllegianceMuspell, kMuspellHqX, kMuspellHqY,  2.3562f);

		// 5. Update tracked unit mobility / out-of-sight stuck-unit reaper (>90 s) & split-lane orders.
		for (unsigned s = 0; s < sampleCount && samples; ++s) {
			const CeSandboxTrackedSample &sm = samples[s];
			const int idx = FindTrackedIndex(sm.handle);
			if (idx < 0) continue;
			TrackedUnit &tu = tracked_[idx];
			if (!sm.alive) {
				RemoveTrackedAt(static_cast<unsigned>(idx));
				continue;
			}
			tu.ageSec += stepDt;
			if (tu.orderCooldownSec > 0.0f) tu.orderCooldownSec -= stepDt;

			// A platoon the player has ordered, or is piloting in, is the player's:
			// the director neither reaps it for holding still nor steers it away.
			if (sm.playerHeld) {
				tu.anchorX = sm.x;
				tu.anchorY = sm.y;
				tu.lastLife = sm.life;
				tu.stuckSec = 0.0f;
				++stats_.playerHeldSamples;
				continue;
			}

			const bool exemptFromReap = (tu.role == CE_SB_ROLE_HQ || tu.role == CE_SB_ROLE_TURRET);
			const float dx = sm.x - tu.anchorX;
			const float dy = sm.y - tu.anchorY;
			const bool movedEnough = (dx * dx + dy * dy) >= (cfg_.stuckMoveEps * cfg_.stuckMoveEps);
			const bool tookDamage = (sm.life < tu.lastLife - 0.5f);
			tu.lastLife = sm.life;

			if (movedEnough || sm.inCombat || tookDamage || exemptFromReap) {
				tu.anchorX = sm.x;
				tu.anchorY = sm.y;
				tu.stuckSec = 0.0f;
			} else {
				tu.stuckSec += stepDt;
				// Reap stuck units (>90 s) only when far from the player (or under heap pressure)
				// so units never abruptly pop out of existence right in front of the player!
				const float reapLimit = (heapAlarm || regroupRemainSec_ > 0.0f)
				                            ? (cfg_.stuckReapSec * 0.5f)
				                            : cfg_.stuckReapSec;
				if (tu.stuckSec >= reapLimit) {
					if (sm.nearPlayer && !heapAlarm) {
						tu.stuckSec = reapLimit * 0.5f;
						tu.orderCooldownSec = 0.0f;
					} else if (out.reapCount < CeSandboxStepOutput::kMaxReaps) {
						out.reaps[out.reapCount++] = {tu.handle};
						++stats_.totalStuckReaps;
						RemoveTrackedAt(static_cast<unsigned>(idx));
						continue;
					}
				}
			}

			// Steer units caught near the Sanctuary keep-out zone or needing a frontline waypoint.
			if (!exemptFromReap && tu.orderCooldownSec <= 0.0f && out.moveCount < CeSandboxStepOutput::kMaxMoves) {
				if (IsInsideCitadelKeepOut(sm.x, sm.y, kDirectorKeepOutRadius)) {
					float safeX = sm.x, safeY = sm.y;
					ClampOutsideCitadelKeepOut(safeX, safeY, kDirectorSteerClearRadius + 8.0f);
					out.moves[out.moveCount++] = {
						tu.handle, safeX, safeY,
						tu.role == CE_SB_ROLE_AIR ? -48.0f : HeightAt(safeX, safeY)
					};
					tu.orderCooldownSec = 6.0f;
				} else if (tu.role == CE_SB_ROLE_NAVAL) {
					// Patrol SE coastal naval strait between (355..445, 95..170)
					const float tx = (tu.allegiance == kAllegianceForseti) ? 426.0f : 362.0f;
					const float ty = 132.0f + (((waveSeq_ + s) & 1u) ? 20.0f : -18.0f);
					out.moves[out.moveCount++] = {tu.handle, tx, ty, sm.z};
					tu.orderCooldownSec = 18.0f;
				} else if (!sm.inCombat) {
					// Platoon members share one lane & waypoint (their squad keeps the formation);
					// lone units use their own handle slot so lanes stay stable as other units die.
					const unsigned spreadKey = CeEntityHandleIsValid(sm.squad)
						? CeEntityHandleSlot(sm.squad) : CeEntityHandleSlot(sm.handle);
					float tx = 256.0f, ty = 256.0f, tz = kValleyFloorZ;
					ChooseObjectiveFor(tu.allegiance, tx, ty, tz, spreadKey);
					const float spreadX = float(static_cast<int>((spreadKey + waveSeq_) % 5u) - 2) * 8.0f;
					const float spreadY = float(static_cast<int>(((spreadKey + waveSeq_) / 5u) % 5u) - 2) * 8.0f;
					tx += spreadX;
					ty += spreadY;
					ClampOutsideCitadelKeepOut(tx, ty, kDirectorSteerClearRadius);
					out.moves[out.moveCount++] = {
						tu.handle, tx, ty,
						tu.role == CE_SB_ROLE_AIR ? -46.0f : HeightAt(tx, ty)
					};
					tu.orderCooldownSec = 14.0f;
				}
			}
		}

		// 6. Periodic diegetic regroup lull (25 s every 15 minutes) for mThingHeap coalescing.
		if (regroupRemainSec_ > 0.0f) {
			regroupRemainSec_ -= stepDt;
			if (!regroupCoalesced_ && regroupRemainSec_ <= cfg_.regroupDurationSec * 0.5f) {
				regroupCoalesced_ = true;
				out.requestHeapCoalesce = true;
				++stats_.totalHeapCoalesces;
			}
			if (regroupRemainSec_ < 0.0f) regroupRemainSec_ = 0.0f;
		} else {
			regroupTimerSec_ += stepDt;
			if (regroupTimerSec_ >= cfg_.regroupIntervalSec) {
				regroupTimerSec_ = 0.0f;
				regroupRemainSec_ = cfg_.regroupDurationSec;
				regroupCoalesced_ = false;
				++stats_.totalRegroupLulls;
				SetBanner("FRONT REGROUP - REARMING FORCES", 6.0f);
			}
		}

		// 7. Timed Naval / Carrier Escalation in the SE coastal strait (5m dual escalation +
		//    90s faction-specific air strike exclusively for the side holding Coastal Harbor).
		//    Gated by strict unit cap headroom (+4), regroup lull, and event/heap pressure
		//    (independent of land-wave hysteresis so busy marches from HQ never starve naval clashes).
		navalTimerSec_ += stepDt;
		if (!wavesPaused_ &&
		    navalTimerSec_ >= cfg_.navalIntervalSec &&
		    regroupRemainSec_ <= 0.0f &&
		    !pressureThrottled_ &&
		    (pressure.liveWorldUnits + 4 <= effectiveCap_)) {
			if (EmitNavalEscalation(out, pressure.venturerAvailable) > 0) {
				navalTimerSec_ -= cfg_.navalIntervalSec;
				if (navalTimerSec_ > cfg_.navalIntervalSec * 0.5f) {
					navalTimerSec_ = cfg_.navalIntervalSec * 0.5f;
				}
			} else {
				// Both flagships already active: retry shortly once one sinks instead of losing 5 min.
				navalTimerSec_ = cfg_.navalIntervalSec - 10.0f;
			}
		}
		if (nodeOwner_[3] != CE_SB_OWNER_NEUTRAL) {
			harborBonusTimerSec_ += stepDt;
			if (!wavesPaused_ &&
			    harborBonusTimerSec_ >= 90.0f &&
			    regroupRemainSec_ <= 0.0f &&
			    !pressureThrottled_ &&
			    !hysteresisPaused_ &&
			    (pressure.liveWorldUnits + out.spawnCount + 1 <= effectiveCap_)) {
				harborBonusTimerSec_ = 0.0f;
				const bool forsetiHolds = (nodeOwner_[3] == CE_SB_OWNER_FORSETI);
				if (EmitSpawn(out, forsetiHolds
				    ? CeSandboxSpawnOrder{kUnitMonitorBomber, kAllegianceForseti, CE_SB_ROLE_AIR,
				                          346.0f, 134.0f, -50.0f, -1.10f,
				                          336.0f, 328.0f, -50.0f, false, true, 1}
				    : CeSandboxSpawnOrder{kUnitSkyTyrant, kAllegianceMuspell, CE_SB_ROLE_AIR,
				                          448.0f, 166.0f, -52.0f, 1.95f,
				                          176.0f, 184.0f, -52.0f, false, true, 1})) {
					++stats_.totalNodeRewards;
				}
			}
		} else {
			harborBonusTimerSec_ = 0.0f;
		}

		// 8. Combined-arms reinforcement waves (split across Crossroads + flanks; West Ridge
		//    grants bonus heavy armor / artillery support; pausable via Sandbox Toybox).
		waveTimerSec_ += stepDt;
		if (!wavesPaused_ &&
		    waveTimerSec_ >= cfg_.waveIntervalSec &&
		    regroupRemainSec_ <= 0.0f &&
		    !pressureThrottled_ &&
		    !hysteresisPaused_) {
			waveTimerSec_ = 0.0f;
			const int navalReserve = (!wavesPaused_ && navalTimerSec_ >= cfg_.navalIntervalSec - 15.0f) ? 4 : 0;
			int headroom = (effectiveCap_ - navalReserve) - (pressure.liveWorldUnits + out.spawnCount);
			if (headroom >= 2) {
				static const char *const kForsetiRoster[8] = {
					kUnitBroadsword, kUnitSabre, kUnitBeamTank, kUnitForsetiTrooper,
					kUnitVenom, kUnitPlasmaArtillery, kUnitWildcatBilly, kUnitMonitorBomber
				};
				static const char *const kMuspellRoster[8] = {
					kUnitHeavyGunTank, kUnitHeavyMech, kUnitGunTank, kUnitMuspellGrunt,
					kUnitMuspellFighter, kUnitCrabMech, kUnitMortarTank, kUnitMuspellAdvFighter
				};

				const unsigned baseIdx = waveSeq_++;
				const int pairs = (headroom >= 6) ? 2 : 1;
				for (int p = 0; p < pairs; ++p) {
					const unsigned rIdx = (baseIdx * 2u + static_cast<unsigned>(p)) & 7u;
					const unsigned laneKey = baseIdx + static_cast<unsigned>(p);
					if (!forsetiHq_.suppressed && headroom > 0) {
						const char *def = kForsetiRoster[rIdx];
						const bool air = IsAirDef(def);
						const CeSandboxUnitRole role = air ? CE_SB_ROLE_AIR : CE_SB_ROLE_LINE;
						int size = CeSandboxPlatoonSizeFor(def, role);
						if (size > headroom) size = headroom;
						float sx = 0.0f, sy = 0.0f, sz = 0.0f;
						ChooseStagingPoint(kAllegianceForseti, laneKey, air, sx, sy, sz);
						float ox = 256.0f, oy = 256.0f, oz = kValleyFloorZ;
						ChooseObjectiveFor(kAllegianceForseti, ox, oy, oz, laneKey);
						const float tz = air ? -46.0f : oz;
						if (EmitSpawn(out, {
							def, kAllegianceForseti, role,
							sx, sy, sz, ComputeYaw(sx, sy, ox, oy),
							ox, oy, tz, false, false, size
						})) headroom -= size;
					}
					if (!muspellHq_.suppressed && headroom > 0) {
						const char *def = kMuspellRoster[rIdx];
						const bool air = IsAirDef(def);
						const CeSandboxUnitRole role = air ? CE_SB_ROLE_AIR : CE_SB_ROLE_LINE;
						int size = CeSandboxPlatoonSizeFor(def, role);
						if (size > headroom) size = headroom;
						float sx = 0.0f, sy = 0.0f, sz = 0.0f;
						ChooseStagingPoint(kAllegianceMuspell, laneKey, air, sx, sy, sz);
						float ox = 256.0f, oy = 256.0f, oz = kValleyFloorZ;
						ChooseObjectiveFor(kAllegianceMuspell, ox, oy, oz, laneKey);
						const float tz = air ? -48.0f : oz;
						if (EmitSpawn(out, {
							def, kAllegianceMuspell, role,
							sx, sy, sz, ComputeYaw(sx, sy, ox, oy),
							ox, oy, tz, false, false, size
						})) headroom -= size;
					}
				}

				// West Ridge tactical reward: owning WEST RIDGE (node 1) dispatches bonus heavy
				// armor / artillery support on alternating waves (within cap headroom).
				if ((baseIdx & 1u) == 0u && headroom >= 2 && nodeOwner_[1] != CE_SB_OWNER_NEUTRAL) {
					const bool forsetiBonus = (nodeOwner_[1] == CE_SB_OWNER_FORSETI);
					if ((forsetiBonus && !forsetiHq_.suppressed) || (!forsetiBonus && !muspellHq_.suppressed)) {
						const int alleg = forsetiBonus ? kAllegianceForseti : kAllegianceMuspell;
						const char *def = forsetiBonus
						    ? (((baseIdx & 2u) == 0u) ? kUnitPlasmaArtillery : kUnitBroadsword)
						    : (((baseIdx & 2u) == 0u) ? kUnitMortarTank : kUnitHeavyGunTank);
						int size = CeSandboxPlatoonSizeFor(def, CE_SB_ROLE_LINE);
						if (size > headroom) size = headroom;
						float sx = 0.0f, sy = 0.0f, sz = 0.0f;
						ChooseStagingPoint(alleg, baseIdx + 7u, false, sx, sy, sz);
						float ox = 256.0f, oy = 256.0f, oz = kValleyFloorZ;
						ChooseObjectiveFor(alleg, ox, oy, oz, 0u);
						if (EmitSpawn(out, {
							def, alleg, CE_SB_ROLE_LINE,
							sx, sy, sz, ComputeYaw(sx, sy, ox, oy),
							ox, oy, oz, false, false, size
						})) {
							headroom -= size;
							++stats_.totalNodeRewards;
						}
					}
				}
			}
		}
	}

public:
	CeSandboxDirector() { Reset(); }

	// The role the director gives a unit definition (what OnUnitSpawn records).
	static CeSandboxUnitRole RoleForUnit(const char *unitName) {
		if (!unitName) return CE_SB_ROLE_LINE;
		if (IsHqDef(unitName)) return CE_SB_ROLE_HQ;
		if (IsTurretDef(unitName)) return CE_SB_ROLE_TURRET;
		if (IsNavalDef(unitName)) return CE_SB_ROLE_NAVAL;
		if (IsAirDef(unitName)) return CE_SB_ROLE_AIR;
		return CE_SB_ROLE_LINE;
	}

	void Reset(const CeSandboxDirectorConfig &cfg = CeSandboxDefaultConfig(false)) {
		phase_ = CE_SB_INACTIVE;
		cfg_ = cfg;
		elapsedSec_ = 0.0;
		stepAccumSec_ = 0.0f;
		waveTimerSec_ = 0.0f;
		regroupTimerSec_ = 0.0f;
		regroupRemainSec_ = 0.0f;
		regroupCoalesced_ = false;
		navalTimerSec_ = 0.0f;
		harborBonusTimerSec_ = 0.0f;
		bannerRemainSec_ = 0.0f;
		bannerText_[0] = '\0';
		bannerTone_ = CE_SB_TONE_NEUTRAL;
		frontTrend_ = 0.0f;
		frontState_ = CE_SB_FRONT_CONTESTED;

		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(i);
			nodeFlipSerial_[i] = 0u;
			nodeControl_[i] = ns.initialControl;
			nodeOwner_[i] = ns.initialControl >= 50.0f ? CE_SB_OWNER_FORSETI
			              : ns.initialControl <= -50.0f ? CE_SB_OWNER_MUSPELL
			                                            : CE_SB_OWNER_NEUTRAL;
			nodeContested_[i] = false;
		}

		forsetiTickets_ = cfg_.initialTickets > 0.0f ? cfg_.initialTickets : 1000.0f;
		muspellTickets_ = cfg_.initialTickets > 0.0f ? cfg_.initialTickets : 1000.0f;
		endlessMode_ = cfg_.endlessDefault;
		wavesPaused_ = false;
		matchOutcome_ = CE_SB_MATCH_PLAYING;
		victoryReason_ = CE_SB_REASON_NONE;

		forsetiHq_ = {};
		muspellHq_ = {};
		navalForsetiFlagship_ = kCeEntityHandleInvalid;
		navalMuspellFlagship_ = kCeEntityHandleInvalid;
		trackedCount_ = 0u;
		effectiveCap_ = cfg_.targetUnitCap;
		lastLiveUnits_ = 0;
		emaFrameMs_ = 16.67f;
		hysteresisPaused_ = false;
		pressureThrottled_ = false;
		p0StasisActive_ = false;
		waveSeq_ = 0u;
		stats_ = {};
	}

	void Arm(const CeSandboxDirectorConfig &cfg) {
		Reset(cfg);
		phase_ = CE_SB_ARMED;
	}

	void BeginLevel(const CeSandboxDirectorConfig &cfg) {
		Reset(cfg);
		phase_ = CE_SB_ACTIVE;
		// Derive the opening banner directly from the same router that steers Forseti's army.
		const int primaryNode = ChooseObjectiveNodeFor(CeSandboxWorld::kAllegianceForseti, 0u);
		char openMsg[64] = {};
		if (primaryNode >= 0 && primaryNode < static_cast<int>(CeSandboxWorld::kCaptureNodeCount)) {
			snprintf(openMsg, sizeof(openMsg), "THE FRONT IS OPEN - CAPTURE %s",
			         CeSandboxWorld::CaptureNode(static_cast<unsigned>(primaryNode)).name);
		} else {
			snprintf(openMsg, sizeof(openMsg), "THE FRONT IS OPEN - ASSAULT MUSPELL HQ");
		}
		SetBanner(openMsg, 5.5f, CE_SB_TONE_NEUTRAL);
	}

	void EndLevel(bool keepArmed) {
		const CeSandboxDirectorConfig kept = cfg_;
		Reset(kept);
		phase_ = keepArmed ? CE_SB_ARMED : CE_SB_INACTIVE;
	}

	CeSandboxPhase Phase() const { return phase_; }
	bool IsActiveOrArmed() const { return phase_ != CE_SB_INACTIVE; }
	bool IsRunning() const { return phase_ == CE_SB_ACTIVE; }
	const CeSandboxDirectorConfig &Config() const { return cfg_; }
	const Stats &GetStats() const { return stats_; }
	unsigned TrackedCount() const { return trackedCount_; }
	int EffectiveCap() const { return effectiveCap_; }
	bool IsHysteresisPaused() const { return hysteresisPaused_; }
	bool IsPressureThrottled() const { return pressureThrottled_; }
	bool IsRegroupActive() const { return regroupRemainSec_ > 0.0f; }
	bool IsForsetiHqSuppressed() const { return forsetiHq_.suppressed; }
	bool IsMuspellHqSuppressed() const { return muspellHq_.suppressed; }
	bool IsEndlessMode() const { return endlessMode_; }
	bool AreWavesPaused() const { return wavesPaused_; }
	CeSandboxMatchOutcome MatchOutcome() const { return matchOutcome_; }
	CeSandboxVictoryReason VictoryReason() const { return victoryReason_; }
	float ForsetiTickets() const { return forsetiTickets_; }
	float MuspellTickets() const { return muspellTickets_; }
	float NodeControl(unsigned idx) const {
		return idx < CeSandboxWorld::kCaptureNodeCount ? nodeControl_[idx] : 0.0f;
	}
	CeSandboxOwner NodeOwner(unsigned idx) const {
		return idx < CeSandboxWorld::kCaptureNodeCount ? nodeOwner_[idx] : CE_SB_OWNER_NEUTRAL;
	}
	bool NodeContested(unsigned idx) const {
		return idx < CeSandboxWorld::kCaptureNodeCount ? nodeContested_[idx] : false;
	}
	double ElapsedSec() const { return elapsedSec_; }

	int QueryObjectiveNode(int allegiance, unsigned laneKey = 0u) const {
		return ChooseObjectiveNodeFor(allegiance, laneKey);
	}

	void QueryObjectivePosition(int allegiance, float &outX, float &outY, float &outZ, unsigned laneKey = 0u) const {
		ChooseObjectiveFor(allegiance, outX, outY, outZ, laneKey);
	}

	// Read-only node query exported for Commander Map and external overlays.
	bool QueryNodeInfo(int idx, float *x, float *y, float *control, int *owner, const char **name) const {
		if (!IsRunning() || idx < 0 || idx >= static_cast<int>(CeSandboxWorld::kCaptureNodeCount))
			return false;
		const CeSandboxWorld::CaptureNodeSpec &ns = CeSandboxWorld::CaptureNode(static_cast<unsigned>(idx));
		if (x) *x = ns.x;
		if (y) *y = ns.y;
		if (control) *control = nodeControl_[idx];
		if (owner) *owner = static_cast<int>(nodeOwner_[idx]);
		if (name) *name = ns.name;
		return true;
	}

	// Selects the nearest Forseti-owned capture node for player respawn (falling back to
	// the Forseti HQ staging pad if Forseti holds 0 nodes), facing the active front.
	void ChoosePlayerRespawnPoint(float fromX, float fromY,
	                              float &outX, float &outY, float &outZ, float &outYaw,
	                              const char **outNodeName = nullptr) const {
		using namespace CeSandboxWorld;
		int best = -1;
		float bestD2 = 1e30f;
		for (unsigned i = 0; i < kCaptureNodeCount; ++i) {
			if (nodeOwner_[i] != CE_SB_OWNER_FORSETI) continue;
			const CaptureNodeSpec &ns = CaptureNode(i);
			const float dx = ns.x - fromX;
			const float dy = ns.y - fromY;
			const float d2 = dx * dx + dy * dy;
			if (d2 < bestD2) {
				bestD2 = d2;
				best = static_cast<int>(i);
			}
		}
		if (best >= 0) {
			const CaptureNodeSpec &ns = CaptureNode(static_cast<unsigned>(best));
			// Offset 6 m back from center beacon emitter pedestal so BE spawns on clear ground.
			outX = ns.x - 4.5f;
			outY = ns.y - 4.5f;
			if (outNodeName) *outNodeName = ns.name;
		} else {
			outX = kForsetiHqX + 20.0f;
			outY = kForsetiHqY + 20.0f;
			if (outNodeName) *outNodeName = "FORSETI HQ";
		}
		ClampOutsideCitadelKeepOut(outX, outY, kDirectorSteerClearRadius);
		outZ = HeightAt(outX, outY);
		float fx = 256.0f, fy = 256.0f, fz = kValleyFloorZ;
		ChooseObjectiveFor(kAllegianceForseti, fx, fy, fz, 0u);
		outYaw = ComputeYaw(outX, outY, fx, fy);
	}

	void SetP0StasisActive(bool active) { p0StasisActive_ = active; }

	bool ToggleWavesPaused() {
		wavesPaused_ = !wavesPaused_;
		SetBanner(wavesPaused_ ? "SANDBOX WAVES PAUSED" : "SANDBOX WAVES RESUMED",
		          4.0f, CE_SB_TONE_NEUTRAL);
		return wavesPaused_;
	}

	void ContinueEndless() {
		if (!IsRunning()) return;
		endlessMode_ = true;
		matchOutcome_ = CE_SB_MATCH_PLAYING;
		victoryReason_ = CE_SB_REASON_NONE;
		forsetiTickets_ = cfg_.initialTickets > 0.0f ? cfg_.initialTickets : 1000.0f;
		muspellTickets_ = cfg_.initialTickets > 0.0f ? cfg_.initialTickets : 1000.0f;
		SetBanner("ENDLESS MODE ACTIVE - BATTLE CONTINUES", 5.5f, CE_SB_TONE_FORSETI);
	}

	void ShowCustomBanner(const char *raw, float durationSec = 4.0f,
	                      CeSandboxBannerTone tone = CE_SB_TONE_NEUTRAL) {
		SetBanner(raw, durationSec, tone);
	}

	void RecordPlayerRecall(const char *respawnNodeName = nullptr) {
		++stats_.totalPlayerRecalls;
		char msg[64] = {};
		if (respawnNodeName && respawnNodeName[0]) {
			snprintf(msg, sizeof(msg), "REDEPLOYED AT %s - SHIELDED 3S", respawnNodeName);
		} else {
			snprintf(msg, sizeof(msg), "REDEPLOYED AT FORSETI LINE - SHIELDED 3S");
		}
		SetBanner(msg, 3.5f, CE_SB_TONE_FORSETI);
	}

	void TriggerNavalEscalationNow(CeSandboxStepOutput &out, bool venturerAvailable) {
		if (!IsRunning()) return;
		navalTimerSec_ = 0.0f;
		EmitNavalEscalation(out, venturerAvailable);
	}

	void OnUnitSpawn(CeEntityHandle handle, const char *unitName, int allegiance,
	                 float x, float y, float life) {
		if (!IsRunning() || !CeEntityHandleIsValid(handle) || !unitName) return;
		if (CeSandboxWorld::IsForbiddenUnit(unitName)) return;
		if (FindTrackedIndex(handle) >= 0) return;

		CeSandboxUnitRole role = CE_SB_ROLE_LINE;
		if (IsHqDef(unitName)) {
			role = CE_SB_ROLE_HQ;
			HqCoreState &hq = (allegiance == CeSandboxWorld::kAllegianceForseti) ? forsetiHq_ : muspellHq_;
			hq.handle = handle;
			hq.seen = true;
			hq.alive = true;
			hq.suppressed = false;
			hq.rebuildTimerSec = 0.0f;
		} else if (IsTurretDef(unitName)) {
			role = CE_SB_ROLE_TURRET;
		} else if (IsNavalDef(unitName)) {
			role = CE_SB_ROLE_NAVAL;
			if (allegiance == CeSandboxWorld::kAllegianceForseti) navalForsetiFlagship_ = handle;
			else if (allegiance == CeSandboxWorld::kAllegianceMuspell) navalMuspellFlagship_ = handle;
		} else if (IsAirDef(unitName)) {
			role = CE_SB_ROLE_AIR;
		}

		if (trackedCount_ < kMaxTrackedUnits) {
			tracked_[trackedCount_++] = {handle, allegiance, role, x, y, life, 0.0f, 0.0f, 2.0f};
			if (static_cast<int>(trackedCount_) > stats_.peakTrackedUnits)
				stats_.peakTrackedUnits = static_cast<int>(trackedCount_);
		}
	}

	void OnUnitDestroyed(CeEntityHandle handle) {
		if (!IsRunning() || !CeEntityHandleIsValid(handle)) return;
		++stats_.totalDeaths;

		const int idx = FindTrackedIndex(handle);
		if (idx >= 0) {
			const int deadAlleg = tracked_[idx].allegiance;
			if (deadAlleg == CeSandboxWorld::kAllegianceMuspell) {
				++stats_.forsetiKills;
				if (!endlessMode_ && matchOutcome_ == CE_SB_MATCH_PLAYING && muspellTickets_ > 0.0f) {
					muspellTickets_ -= 2.0f;
					if (muspellTickets_ < 0.0f) muspellTickets_ = 0.0f;
				}
			} else if (deadAlleg == CeSandboxWorld::kAllegianceForseti) {
				++stats_.muspellKills;
				if (!endlessMode_ && matchOutcome_ == CE_SB_MATCH_PLAYING && forsetiTickets_ > 0.0f) {
					forsetiTickets_ -= 2.0f;
					if (forsetiTickets_ < 0.0f) forsetiTickets_ = 0.0f;
				}
			}
		}

		if (handle == forsetiHq_.handle && forsetiHq_.seen && forsetiHq_.alive) {
			SuppressHq(CeSandboxWorld::kAllegianceForseti);
		} else if (handle == muspellHq_.handle && muspellHq_.seen && muspellHq_.alive) {
			SuppressHq(CeSandboxWorld::kAllegianceMuspell);
		}
		if (handle == navalForsetiFlagship_) navalForsetiFlagship_ = kCeEntityHandleInvalid;
		if (handle == navalMuspellFlagship_) navalMuspellFlagship_ = kCeEntityHandleInvalid;

		if (idx >= 0) RemoveTrackedAt(static_cast<unsigned>(idx));
	}

	void OnHqRebuildSpawnFailed(int allegiance, float retrySec = 5.0f) {
		if (!IsRunning()) return;
		HqCoreState &hq = (allegiance == CeSandboxWorld::kAllegianceForseti) ? forsetiHq_ : muspellHq_;
		hq.alive = false;
		hq.suppressed = true;
		hq.rebuildTimerSec = retrySec > 0.5f ? retrySec : 0.5f;
		if (hq.rebuildCount > 0u) --hq.rebuildCount;
		if (stats_.totalHqRebuilds > 0u) --stats_.totalHqRebuilds;
	}

	// Advances host-driven 2 Hz cadence. Returns true when a 2 Hz step executed.
	bool Tick(float dt, const CeSandboxPressure &pressure,
	          const CeSandboxNodePresence &presence,
	          const CeSandboxTrackedSample *samples, unsigned sampleCount,
	          CeSandboxStepOutput *out) {
		if (out) {
			out->spawnCount = 0;
			out->moveCount = 0;
			out->reapCount = 0;
			out->requestHeapCoalesce = false;
		}
		if (phase_ != CE_SB_ACTIVE || !(dt > 0.0f) || dt > 5.0f || !out) return false;

		stepAccumSec_ += dt;
		if (stepAccumSec_ + 1e-5f < cfg_.directorStepSec) return false;

		const float stepDt = cfg_.directorStepSec;
		stepAccumSec_ -= stepDt;
		if (stepAccumSec_ > stepDt) stepAccumSec_ = 0.0f;
		StepDirector2Hz(stepDt, pressure, presence, samples, sampleCount, *out);
		return true;
	}

	CeSandboxHudState BuildHudState() const {
		CeSandboxHudState h = {};
		h.active = IsRunning();
		h.liveUnits = lastLiveUnits_;
		h.effectiveCap = effectiveCap_;
		h.regroupActive = regroupRemainSec_ > 0.0f;
		h.navalEscalationActive = (FindTrackedIndex(navalForsetiFlagship_) >= 0 ||
		                           FindTrackedIndex(navalMuspellFlagship_) >= 0);
		h.forsetiHqSuppressed = forsetiHq_.suppressed;
		h.muspellHqSuppressed = muspellHq_.suppressed;
		h.p0StasisActive = p0StasisActive_;
		h.pressureThrottled = pressureThrottled_;
		h.endlessMode = endlessMode_;
		h.wavesPaused = wavesPaused_;
		h.matchOutcome = matchOutcome_;
		h.victoryReason = victoryReason_;
		h.forsetiTickets = forsetiTickets_;
		h.muspellTickets = muspellTickets_;
		h.maxTickets = cfg_.initialTickets > 0.0f ? cfg_.initialTickets : 1000.0f;
		h.forsetiKills = stats_.forsetiKills;
		h.muspellKills = stats_.muspellKills;
		h.totalNodeCaptures = stats_.totalNodeCaptures;
		h.totalPlayerRecalls = stats_.totalPlayerRecalls;
		h.elapsedSec = elapsedSec_;
		h.activeFrontNode = ActiveFrontNode();
		h.frontState = frontState_;
		h.bannerTone = bannerTone_;

		for (unsigned i = 0; i < CeSandboxWorld::kCaptureNodeCount; ++i) {
			h.nodeControl[i] = nodeControl_[i];
			h.nodeOwner[i] = nodeOwner_[i];
			h.nodeContested[i] = nodeContested_[i];
			h.nodeFlipSerial[i] = nodeFlipSerial_[i];
			if (nodeOwner_[i] == CE_SB_OWNER_FORSETI) ++h.forsetiNodes;
			else if (nodeOwner_[i] == CE_SB_OWNER_MUSPELL) ++h.muspellNodes;
			else ++h.contestedNodes;
		}

		// The middle of the strip says where the battle stands, in the world's own
		// words: never a unit counter or an internal state name.
		char leftRaw[32], midRaw[40], rightRaw[32];
		const int fTix = static_cast<int>(forsetiTickets_ + 0.5f);
		const int mTix = static_cast<int>(muspellTickets_ + 0.5f);
		if (endlessMode_) {
			snprintf(leftRaw, sizeof(leftRaw), "FORSETI %d", h.forsetiNodes);
			snprintf(rightRaw, sizeof(rightRaw), "%d MUSPELL", h.muspellNodes);
		} else {
			snprintf(leftRaw, sizeof(leftRaw), "FORSETI %d", fTix);
			snprintf(rightRaw, sizeof(rightRaw), "%d MUSPELL", mTix);
		}
		if (matchOutcome_ == CE_SB_MATCH_FORSETI_VICTORY) {
			snprintf(midRaw, sizeof(midRaw), "FORSETI VICTORY");
		} else if (matchOutcome_ == CE_SB_MATCH_MUSPELL_VICTORY) {
			snprintf(midRaw, sizeof(midRaw), "MUSPELL VICTORY");
		} else if (wavesPaused_) {
			snprintf(midRaw, sizeof(midRaw), "SANDBOX WAVES PAUSED");
		} else if (h.regroupActive) {
			snprintf(midRaw, sizeof(midRaw), "BOTH SIDES REGROUPING");
		} else if (h.p0StasisActive) {
			snprintf(midRaw, sizeof(midRaw), "BATTLE ENGINE SHIELDED");
		} else if (h.frontState == CE_SB_FRONT_FORSETI_ADVANCING) {
			snprintf(midRaw, sizeof(midRaw), "FORSETI ADVANCING");
		} else if (h.frontState == CE_SB_FRONT_MUSPELL_ADVANCING) {
			snprintf(midRaw, sizeof(midRaw), "MUSPELL ADVANCING");
		} else if (h.frontState == CE_SB_FRONT_LINE_HELD) {
			snprintf(midRaw, sizeof(midRaw), "BATTLE LINE HELD");
		} else {
			snprintf(midRaw, sizeof(midRaw), "FRONT: %s",
			         CeSandboxWorld::CaptureNode(static_cast<unsigned>(h.activeFrontNode)).name);
		}

		CeSandboxSanitizeHudText(leftRaw, h.headerLeft, sizeof(h.headerLeft));
		CeSandboxSanitizeHudText(midRaw, h.headerMid, sizeof(h.headerMid));
		CeSandboxSanitizeHudText(rightRaw, h.headerRight, sizeof(h.headerRight));
		CeSandboxSanitizeHudText(bannerText_, h.bannerText, sizeof(h.bannerText));
		h.showBanner = (bannerRemainSec_ > 0.0f && h.bannerText[0] != '\0');
		return h;
	}
};

// Engine C ABI entrypoints (implemented in ce_sandbox_director.cpp & ce_sandbox_world.cpp).
class CPlayer;
class CUnit;
class CInitThing;
class CCareer;

extern "C" {
bool PortCeLivingSandboxBegin(void);
bool PortCeLivingSandboxActive(void);
void PortCeLivingSandboxCancel(void);
const char *PortCeLivingSandboxMessage(void);
bool PortCeLivingSandboxLoadRefused(void);
bool PortCeLivingSandboxTakeReturn(void);
bool PortCeLivingSandboxTakeNotice(const char **sentence);

bool PortCeLivingSandboxPreflightAndBuildWorld(void);
void PortCeLivingSandboxDropWorld(void);
void PortCeLivingSandboxInstallArena(void);
bool PortCeLivingSandboxPreloadMeshes(void);
bool PortCeLivingSandboxVenturerReady(void);
int PortCeLivingSandboxReadWorld(const char *gamePath, const void **bytes, unsigned *length);
void PortCeLivingSandboxMarkRetryReset(void);
void PortCeLivingSandboxSetMessage(const char *message);
bool PortCeLivingSandboxSetLightingMode(int mode);
int PortCeLivingSandboxGetLightingMode(void);
bool PortCeLivingSandboxNodeInfo(int idx, float *x, float *y, float *control, int *owner, const char **name);
void PortCeLivingSandboxInvalidateStateBlock(void);

bool PortCeLivingSandboxRescuePlayer(int playerNumber);
int PortCeLivingSandboxBeInStasis(const void *be);
float PortCeLivingSandboxHudTopBottom(float viewportW, float viewportH);
void PortCeLivingSandboxLevelBegin(int level);
void PortCeLivingSandboxLevelEnd(int level, int quit);
void PortCeLivingSandboxTickPre(void);
void PortCeLivingSandboxDrawWorld(CPlayer *player, int viewpoint);
void PortCeLivingSandboxDrawHud(CPlayer *player, int viewpoint);
bool PortCeLivingSandboxKey(unsigned char key, bool repeat);
// The Commander's seam to the director's ground platoons. Commandable: true for
// a live squad the director formed for the player's own (Forseti) side.
// PlayerOrder: the Commander reports an order given to (active != 0) or lifted
// from such a squad; the director then leaves that platoon to the player.
bool PortCeSandboxSquadCommandable(const void *squad);
bool PortCeSandboxSquadPlayerOrder(const void *squad, int active);
void PortCeLivingSandboxUnitSpawn(CUnit *unit, CInitThing *init);
void PortCeLivingSandboxUnitDestroyed(CUnit *unit);
void PortCeLivingSandboxFilterSave(CCareer *career, void *dest);
}

#endif
