// SPDX-License-Identifier: GPL-3.0-only
// Commander mode: the small decisions the order layer and the match make, as pure functions, so that a check can hold each of them without a game run
// (port/tools/ce_cmdorders_driver.cpp runs them, and ce_cmdorders_tests.py runs mutants of them). No game types; the C library's square root only.
//
// The verbs are numbered as ce_commander.h's CeCmdVerb numbers them; ce_commander.cpp asserts that the two lists agree.
#ifndef PORT_CE_CMDRULES_H
#define PORT_CE_CMDRULES_H

#include <math.h>

enum
{
	CE_RULE_NONE = 0,
	CE_RULE_MOVE,
	CE_RULE_ADVANCE,
	CE_RULE_HOLD,
	CE_RULE_FALLBACK,
	CE_RULE_RELEASE,
	CE_RULE_ATTACK_TARGET,
	CE_RULE_PATROL,
	CE_RULE_PACK_MOVE
};

// A march with a goal to reach: Move, Advance and Fall back.
inline bool CeCmdMarches(int verb) { return verb == CE_RULE_MOVE || verb == CE_RULE_ADVANCE || verb == CE_RULE_FALLBACK; }

// A march that holds its fire on the way (Move and Fall back). Every one of them becomes a Hold where it arrives, so that the squad defends itself there;
// an Advance fights on the way and keeps its goal once there.
inline bool CeCmdHoldsOnArrival(int verb, bool arrived) { return arrived && (verb == CE_RULE_MOVE || verb == CE_RULE_FALLBACK); }

// Several squads given one march stand round its goal, each in a place of its own: Move, Advance and Fall back. Hold keeps each where it is, and Release
// has no place.
inline bool CeCmdSpreads(int verb, int squads) { return squads > 1 && CeCmdMarches(verb); }

// Tracks whether the command line's -level has been consumed so a CLI launch (e.g. -level 850)
// never sticks across later non-matching levels or subsequent Multiplayer menu matches.
struct CeCmdCliLevelLatch
{
	bool seenAny;
	bool consumed;
	int activeLevel;
};

inline void CeCmdCliLevelReset(CeCmdCliLevelLatch &l)
{
	l.seenAny = false;
	l.consumed = false;
	l.activeLevel = -1;
}

inline void CeCmdCliLevelConsume(CeCmdCliLevelLatch &l)
{
	l.consumed = true;
}

inline bool CeCmdCliLevelCheck(CeCmdCliLevelLatch &l, int cliLevel, int currentLevel)
{
	if (cliLevel < 0)
	{
		l.consumed = true;
		return true;
	}
	if (l.consumed) return true;
	if (currentLevel >= 0)
	{
		if (!l.seenAny)
		{
			l.seenAny = true;
			l.activeLevel = currentLevel;
			if (currentLevel != cliLevel) l.consumed = true;
		}
		else if (currentLevel != l.activeLevel)
		{
			l.consumed = true;
		}
	}
	return l.consumed;
}

// Resolves player 1's allegiance for the current level, caching the last known valid side (0 or 1)
// so a dead/respawning Battle Engine (Engine() == NULL) does not drop side to -1 and trigger a false
// CE_ALERT_BUILDING_LOST or collapse the friendly base rectangle.
inline int CeCmdResolveAllegiance(int &cachedSide, int &cachedLevel, int currentLevel, bool hasEngine, int engineSide)
{
	if (currentLevel != cachedLevel)
	{
		cachedLevel = currentLevel;
		cachedSide = -1;
	}
	if (hasEngine)
	{
		if (engineSide == 0 || engineSide == 1) cachedSide = engineSide;
		return engineSide;
	}
	return (cachedSide == 0 || cachedSide == 1) ? cachedSide : -1;
}

// A Commander / one-screen match (ce_cmdmatch.h): a versus/skirmish level (the game reports a multiplayer level with its two players) that one person
// plays alone — either started straight from the command line's -level (while not yet consumed), or via Solo Skirmish vs AI (levels 850..899); never a network game.
// A versus level chosen in the game's own Multiplayer menu without soloSkirmish has no -level (cliLevel is -1) and is two people's splitscreen game.
inline bool CeCmdMatchRule(bool network, bool multiplayer, int players, int cliLevel, int level, bool soloSkirmish = false, bool cliConsumed = false)
{
	const bool cliMatch = !cliConsumed && cliLevel >= 0 && cliLevel == level;
	const bool soloMatch = soloSkirmish && level >= 850 && level <= 899;
	return !network && multiplayer && players == 2 && (cliMatch || soloMatch);
}

// The match's alerts (ce_cmdmap.cpp's MatchFrame, once an update while the live view is open): what the commander is told when the battle turns
// against him, one alert at a time, the gravest first. A building of his side destroyed; his Battle Engine hurt (below half its life) or badly hurt
// (below a quarter), each said once until the life comes back above that mark; his side's buildings losing life (under attack), said at most once
// in kCeCmdAlertQuiet updates (20 seconds at the game's 20 updates a second). The first update after a reset only records how things stand.
const unsigned kCeCmdAlertQuiet = 400;
enum { CE_ALERT_NONE = 0, CE_ALERT_BUILDING_LOST, CE_ALERT_ENGINE_BADLY_HURT, CE_ALERT_BASE_HIT, CE_ALERT_ENGINE_HURT };
struct CeCmdAlertState
{
	bool primed;
	int buildings;		// the side's live buildings at the last update
	float baseLife;		// their life, summed
	int hurt;			// 0, 1 below half, 2 below a quarter: the mark already said
	unsigned lastBaseHit;	// the update the last "under attack" was said at
};

inline void CeCmdAlertReset(CeCmdAlertState &a) { a.primed = false; a.buildings = 0; a.baseLife = 0.f; a.hurt = 0; a.lastBaseHit = 0; }

inline int CeCmdAlertStep(CeCmdAlertState &a, int buildings, float baseLife, float life, float lifeFull, unsigned tick)
{
	const unsigned quiet = kCeCmdAlertQuiet;
	const int hurt = lifeFull > 0.f && life > 0.f ? (life < lifeFull * 0.25f ? 2 : life < lifeFull * 0.5f ? 1 : 0) : 0;
	if (!a.primed)
	{
		a.primed = true; a.buildings = buildings; a.baseLife = baseLife; a.hurt = hurt; a.lastBaseHit = tick;
		return CE_ALERT_NONE;
	}
	int alert = CE_ALERT_NONE;
	if (buildings < a.buildings) { alert = CE_ALERT_BUILDING_LOST; a.lastBaseHit = tick; }
	else if (hurt > a.hurt) alert = hurt == 2 ? CE_ALERT_ENGINE_BADLY_HURT : CE_ALERT_ENGINE_HURT;
	else if (baseLife < a.baseLife - 0.001f && tick - a.lastBaseHit >= quiet) { alert = CE_ALERT_BASE_HIT; a.lastBaseHit = tick; }
	if (!(hurt > a.hurt && alert == CE_ALERT_BUILDING_LOST)) a.hurt = hurt;		// a mark passed in the update of a loss is said in the next
	a.buildings = buildings;
	a.baseLife = baseLife;
	return alert;
}

// The live view's return in a match (MatchFrame, once an update): when the commander's Battle Engine goes down while the view is open, the view closes
// and waits for it (CE_REOPEN_WAIT: the note says so); once the engine is back in the field and the view could open, it opens (CE_REOPEN_OPEN). A view
// the player closed himself (M or Esc), in the same update the engine went down or before, does not wait. Outside a match, or once the battle is over,
// nothing waits. `wanted` is the waiting, kept by the caller.
enum { CE_REOPEN_NONE = 0, CE_REOPEN_WAIT, CE_REOPEN_OPEN };
inline int CeCmdReopenStep(bool &wanted, bool wasOpen, bool open, bool match, bool pilotUp, bool playerClosed, bool canOpen)
{
	if (!match) { wanted = false; return CE_REOPEN_NONE; }
	if (wasOpen && !open && !pilotUp && !playerClosed) { wanted = true; return CE_REOPEN_WAIT; }
	if (wanted && !open && pilotUp && canOpen) { wanted = false; return CE_REOPEN_OPEN; }
	return CE_REOPEN_NONE;
}

// The open key while the commander's Battle Engine is down in a match: it answers, and it asks for the view (or stops asking) when the engine is back.
// True when the key was the reopen's; false where the open key keeps its ordinary meaning (no match, or the engine is in the field).
inline bool CeCmdReopenKey(bool &wanted, bool match, bool pilotUp)
{
	if (!match || pilotUp) return false;
	wanted = !wanted;
	return true;
}

// Where a Fall back goes: home. The caller lists the places its side holds (each with whether the ground there is land): its live buildings
// (kind 0) and the battle-line nodes it holds (kind 1). The squad goes to the nearest building on land, or where its side has none, to the nearest
// node on land; -1 when no place is on land (the caller then has nowhere to send it). Never the edge a script's Retreat sends units off by.
enum { CE_PLACE_BUILDING = 0, CE_PLACE_NODE = 1 };
struct CeCmdPlace { float x, y; int kind; bool land; };
inline int CeCmdFallbackPick(const CeCmdPlace *places, int n, float sx, float sy)
{
	int best = -1, bestKind = 2;
	float bestD = 0.f;
	for (int i = 0; i < n; ++i)
	{
		if (!places[i].land || places[i].kind < CE_PLACE_BUILDING || places[i].kind > CE_PLACE_NODE) continue;
		const float dx = places[i].x - sx, dy = places[i].y - sy, d = dx * dx + dy * dy;
		if (places[i].kind < bestKind || (places[i].kind == bestKind && d < bestD)) { best = i; bestKind = places[i].kind; bestD = d; }
	}
	return best;
}

// The squads' place at home: `standoff` units out from the place it chose, on the side that faces the battle (towards `towardX, towardY`: the other
// side's base, or where the squad stands when the caller knows none), so that squads gather in front of their base and not on its buildings.
inline void CeCmdFallbackRally(float px, float py, float towardX, float towardY, float standoff, float *rx, float *ry)
{
	const float dx = towardX - px, dy = towardY - py, d = sqrtf(dx * dx + dy * dy);
	const float maxStandoff = d * 0.5f;
	const float clamped = standoff < maxStandoff ? standoff : maxStandoff;
	const float away = d > 1e-3f && clamped > 0.f ? (clamped / d) : 0.f;		// never past half the distance to the threat
	*rx = px + dx * away;
	*ry = py + dy * away;
}

// Extended march verbs added for RTS upgrades: Patrol and explicit artillery pack-and-move.
inline bool CeCmdMarchesExtended(int verb)
{
	return CeCmdMarches(verb) || verb == CE_RULE_PATROL || verb == CE_RULE_PACK_MOVE;
}

// Pack-and-move transitions to Hold upon arrival so artillery automatically deploys and defends its new position.
inline bool CeCmdHoldsOnArrivalExtended(int verb, bool arrived)
{
	return CeCmdHoldsOnArrival(verb, arrived) || (arrived && verb == CE_RULE_PACK_MOVE);
}

// Shift-queued waypoint chain (up to 6 waypoints per squad or individual unit).
static const int kCeCmdMaxWaypoints = 6;
struct CeCmdWaypoint
{
	float x, y;
	int verb; // CE_RULE_MOVE or CE_RULE_ADVANCE
};

struct CeCmdWaypointQueue
{
	int count;
	CeCmdWaypoint items[kCeCmdMaxWaypoints];
};

inline void CeCmdWaypointsClear(CeCmdWaypointQueue &q)
{
	q.count = 0;
}

inline bool CeCmdWaypointsPush(CeCmdWaypointQueue &q, float x, float y, int verb)
{
	if (!isfinite(x) || !isfinite(y) || q.count < 0 || q.count >= kCeCmdMaxWaypoints) return false;
	if (verb != CE_RULE_MOVE && verb != CE_RULE_ADVANCE && verb != CE_RULE_PACK_MOVE) return false;
	q.items[q.count].x = x;
	q.items[q.count].y = y;
	q.items[q.count].verb = verb;
	++q.count;
	return true;
}

inline bool CeCmdWaypointsPop(CeCmdWaypointQueue &q, CeCmdWaypoint *out)
{
	if (q.count <= 0) return false;
	if (out) *out = q.items[0];
	for (int i = 1; i < q.count; ++i) q.items[i - 1] = q.items[i];
	--q.count;
	return true;
}

// 2-point loop patrol: reverses cleanly between anchor A (origin) and anchor B (clicked point) upon arrival.
struct CeCmdPatrolState
{
	bool active;
	float ax, ay;
	float bx, by;
	bool headingToB;
};

inline void CeCmdPatrolClear(CeCmdPatrolState &p)
{
	p.active = false;
	p.ax = p.ay = p.bx = p.by = 0.f;
	p.headingToB = true;
}

inline bool CeCmdPatrolStart(CeCmdPatrolState &p, float ax, float ay, float bx, float by)
{
	if (!isfinite(ax) || !isfinite(ay) || !isfinite(bx) || !isfinite(by)) return false;
	const float dx = bx - ax, dy = by - ay;
	if (dx * dx + dy * dy < 1.0f) return false;
	p.active = true;
	p.ax = ax;
	p.ay = ay;
	p.bx = bx;
	p.by = by;
	p.headingToB = true;
	return true;
}

// Advances patrol state when the unit/squad arrives within arriveRadius of its active leg goal.
// Returns true when the patrol reversed direction and wrote the new leg target into outGoalX/Y.
inline bool CeCmdPatrolStep(CeCmdPatrolState &p, float curX, float curY, float arriveRadius, float *outGoalX, float *outGoalY)
{
	if (!p.active || !isfinite(curX) || !isfinite(curY) || !(arriveRadius > 0.f)) return false;
	const float gx = p.headingToB ? p.bx : p.ax;
	const float gy = p.headingToB ? p.by : p.ay;
	const float dx = curX - gx, dy = curY - gy;
	if (dx * dx + dy * dy <= arriveRadius * arriveRadius)
	{
		p.headingToB = !p.headingToB;
		if (outGoalX) *outGoalX = p.headingToB ? p.bx : p.ax;
		if (outGoalY) *outGoalY = p.headingToB ? p.by : p.ay;
		return true;
	}
	if (outGoalX) *outGoalX = gx;
	if (outGoalY) *outGoalY = gy;
	return false;
}

// Continuous Follow Battle Engine cadence: re-issue escort advance every ~1.5s (30 ticks at 20 Hz)
// whenever the Battle Engine has moved more than 18 world meters from the last rallied anchor.
static const unsigned kCeCmdFollowIntervalTicks = 30u;
static const float kCeCmdFollowDriftMeters = 18.0f;

inline bool CeCmdShouldReissueFollow(bool active, unsigned tick, unsigned lastTick,
                                     float beX, float beY, float lastBeX, float lastBeY, bool hasIssuedOnce)
{
	if (!active || !isfinite(beX) || !isfinite(beY)) return false;
	if (!hasIssuedOnce) return true;
	if (!isfinite(lastBeX) || !isfinite(lastBeY)) return true;
	if (tick < lastTick || (tick - lastTick) < kCeCmdFollowIntervalTicks) return false;
	const float dx = beX - lastBeX, dy = beY - lastBeY;
	return (dx * dx + dy * dy) > (kCeCmdFollowDriftMeters * kCeCmdFollowDriftMeters);
}

// Deterministic flank/escort rally position beside the Battle Engine for slotIndex (0..7).
inline void CeCmdFollowRallyOffset(float beX, float beY, float headingX, float headingY, int slotIndex, float radius, float *outX, float *outY)
{
	if (!outX || !outY) return;
	const float hLen = sqrtf(headingX * headingX + headingY * headingY);
	const float fx = hLen > 1e-3f ? (headingX / hLen) : 0.f;
	const float fy = hLen > 1e-3f ? (headingY / hLen) : 1.f;
	const float rx = fy, ry = -fx;
	static const float kSlotAngles[8][2] = {
		{ 1.0f, -0.35f}, {-1.0f, -0.35f}, { 0.0f, -1.0f}, { 0.85f,  0.55f},
		{-0.85f,  0.55f}, { 1.35f, -0.85f}, {-1.35f, -0.85f}, { 0.0f,  1.0f}
	};
	const int idx = ((slotIndex % 8) + 8) % 8;
	const float r = radius > 0.f ? radius : 14.f;
	*outX = beX + (rx * kSlotAngles[idx][0] + fx * kSlotAngles[idx][1]) * r;
	*outY = beY + (ry * kSlotAngles[idx][0] + fy * kSlotAngles[idx][1]) * r;
}

// Factory production multi-item build queue (depth 5 per structure).
static const int kCeCmdBuildQueueDepth = 5;
struct CeCmdBuildQueue
{
	int count;
	int options[kCeCmdBuildQueueDepth];
};

inline void CeCmdBuildQueueClear(CeCmdBuildQueue &q)
{
	q.count = 0;
}

inline bool CeCmdBuildQueuePush(CeCmdBuildQueue &q, int optionIndex)
{
	if (optionIndex < 0 || q.count < 0 || q.count >= kCeCmdBuildQueueDepth) return false;
	q.options[q.count++] = optionIndex;
	return true;
}

inline bool CeCmdBuildQueuePop(CeCmdBuildQueue &q, int *outOption)
{
	if (q.count <= 0) return false;
	if (outOption) *outOption = q.options[0];
	for (int i = 1; i < q.count; ++i) q.options[i - 1] = q.options[i];
	--q.count;
	return true;
}

inline bool CeCmdBuildQueueCancelAt(CeCmdBuildQueue &q, int slotIndex)
{
	if (slotIndex < 0 || slotIndex >= q.count) return false;
	for (int i = slotIndex + 1; i < q.count; ++i) q.options[i - 1] = q.options[i];
	--q.count;
	return true;
}

inline int CeCmdBuildQueueCountFor(const CeCmdBuildQueue &q, int optionIndex)
{
	int n = 0;
	for (int i = 0; i < q.count && i < kCeCmdBuildQueueDepth; ++i)
		if (q.options[i] == optionIndex) ++n;
	return n;
}

#endif
