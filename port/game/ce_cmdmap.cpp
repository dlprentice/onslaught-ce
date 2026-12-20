// SPDX-License-Identifier: GPL-3.0-only
// Optional Commander controls: M enters the live view of the battlefield without pausing.
// The pilot remains present and vulnerable. A click picks a squad, a drag picks the
// squads inside its box, Shift adds or takes away, Ctrl and A picks every squad, Ctrl
// and a digit keeps the picked squads as a group and the digit picks them again. A
// right click orders an Advance (it fights on the way), Ctrl and a right click a
// Move (it holds its fire on the way), H holds, B falls back, and Delete gives the
// squads back to their own orders; a Move or a Fall back holds where it arrives. The
// buttons at the foot of the view give the same four orders. Arrows or middle-button
// dragging pan, wheel/R/F zoom, Q/E turn, and PgUp/PgDn tilt. M/Esc return to the
// pilot. V opens the paused tactical map, a tester's page, only with ce.ini's
// commander_tactical_map=1 (TacticalMapAllowed).
//
// The live view renders the native 3D scene from the strategic camera inside
// CeRenderFence (ce_render_fence.h), so the battle gets only the pilot frame's
// render side effects. Friendly unit marks are projected read-only onto the
// captured world view (ce_cmdview.cpp), and the live pointer intersects its
// forward ray with the map's heightfield. Every action refreshes squad identities
// and rechecks the current local camera owner. Orders still pass through
// ce_commander's authority gates. The paused overview retains its own input sink,
// view, zoom and ordering path.
//
// Never in faithful play: off where the CE layer is off, in a replay, a recording, under probes or the virtual clocks, for a test pilot or a
// network game, in multiplayer (but for a Commander match, ce_cmdmatch.h: a versus level one person plays), demos and the front end, and unless ce.ini says commander=1 (a test build's proof switch, BEA_PORT_COMMANDER_PROOF=1
// with BEA_PORT_COMMANDER_MAP=1 and BEA_PORT_CE_LAYER=1, lets it run under a virtual clock: ce_commander.cpp). It draws with the game's own
// sprite and font calls, allocates nothing in the game's heaps but the controller stack entry the
// pause menu also makes and the paused map's texture, and draws no random number. Squads that follow
// mission scripts, aircraft and objectives are drawn but take no orders.
#ifdef CE_VERSION

#include <algorithm>
#include <cmath>
#include <limits>
#include "ce_cmdmap_internal.h"
#include "ce_render_fence.h"

#if defined(CE_COMMANDER_TEST) && defined(__linux__)
// A test build keeps this file's own records in sections of their own, which the live view's footprint audit leaves out (ce_cmdview_audit.cpp).
#pragma clang section bss = "cecmdb" data = "cecmdd"
#endif

namespace ce_cmdmap
{
struct ControllerStackAccess : CController
{
	static SPtrSet<CActiveReader<IController> > CController::*StackField() { return &ControllerStackAccess::mToControlStack; }
};

void RelinquishBuriedController(CCONTROLLER *controller, IController *target)
{
	if (!controller || !target) return;
	SPtrSet<CActiveReader<IController> > &stack = controller->*ControllerStackAccess::StackField();
	for (;;)
	{
		CActiveReader<IController> *found = NULL;
		ListIterator<CActiveReader<IController> > it(&stack);
		for (CActiveReader<IController> *r = it.First(); r; r = it.Next())
		{
			if (r->ToRead() == target) { found = r; break; }
		}
		if (!found) break;
		stack.Remove(found);
		stack.Add(found);
		controller->RelinquishControl();
	}
}

unsigned OpenKey() { return (unsigned)PortCeActionKey(CeControlAction::Commander); }
unsigned gCloseKey = 0;

// The game's pause flag is protected; the pause menu's UnPause also wakes the menu's fade, which would show for 0.4 s over the battle.
struct GameAccess : CGame
{
	static BOOL CGame::*PauseField() { return &GameAccess::mPause; }
};

// Where the pilot's controls go while the map is open: nowhere.
class CeCmdSink : public IController
{
public:
	virtual void ReceiveButtonAction(CController *, int, float) {}
	virtual BOOL CanBeControlledWhenInPause() { return TRUE; }
	virtual EControlType GetControlType() { return CONTROL_GAME_MENU; }
};
CeCmdSink gSink;		// a global, as the game's own CReconnectInterface objects are: nothing is allocated until a controller stack entry points at it

bool gOpen;
bool gOpening;		// Open() is releasing the mouse (ShutdownMouse seeds the pointer: window pixels while this is set)
bool gArmed;			// A was pressed: the next click is an Advance
bool gShift;
bool gDown[256];		// keys the trap has seen go down and not up (a held key's repeats are not fresh presses)
bool gEscClosed;		// the Esc that closed the map is still held: the game never saw its press, so it must not see its repeats (they would open the pause menu)
int gSelected = -1;		// the picked squad's ordinal: the selection's lead (code that picks one squad sets it, and Refresh makes that the selection)
CeEntityHandle gSelectedHandle = kCeEntityHandleInvalid;
CeCmdSel gSel;			// the picked squads, the lead first (ce_cmdsel.h)
CeEntityHandle gSelHandles[kCeSelMax];
CeCmdGroups gGroups;	// the numbered groups of this level (Ctrl and a digit keeps the selection, the digit picks it again)
CeEntityHandle gGroupHandles[kCeSelGroups][kCeSelMax];
bool gSinkOnPad1;		// Open() also pushed gSink onto player 2's controller in multiplayer/match levels
int gLevelEndQuit = QT_NONE;	// quit reason threaded from PortCeCmdLevelEnd(int quit)
CeCmdMatchState gMatch;	// how a Commander match stands (ce_cmdmatch.h), read once an update while the live view is open (MatchFrame); the view's header shows it
bool gReopen;			// a Commander match: the live view closed when the commander's Battle Engine went down, and opens again when it is back
bool gPlayerClosed;		// the player closed the live view (M or Esc): a Battle Engine going down in the same update does not bring it back
bool gToldInFight;		// this level has said "Your Battle Engine is still in the fight." (once, on the first open)
bool gLiveShown;		// the live view's pointer has moved since the view opened: it is drawn only then (the game's pointer shows once the mouse moves)
bool gLooseBounds;		// the live view: its centre may reach the world's edge and its span half again the world's (it looks at a slant, and the sea is drawn)
CeCmdAlertState gAlert;		// the match's alerts (ce_cmdrules.h), from the updates the live view is open in
int gHover = -1;
CeCmdSquad gSquads[kMaxSquads];
int gCount;
char gNote[112];
unsigned gNoteUntil;
// A refusal of an order given with a click is shown where the click was ("Choose land for ground units." beside the pointer, not at the foot of the
// screen): the note's end Present names which note it belongs to.
unsigned gNoteAtUntil;
float gNoteAtX = -1.f, gNoteAtY = -1.f;
bool gNoteNotYet;			// the note on show is "the battle has not started yet": it goes when the battle does
bool gLayoutLogged;
int gUntracked;				// squads the order layer's table had no room for, or this one: not shown, not commandable
#ifdef CE_COMMANDER_TEST
unsigned long long gPeriodNs[2];	// frame periods, [1] the live view's frames and [0] the level's others, and how many of each (diagnostics)
unsigned gPeriods[2];
unsigned gFrames;			// frames drawn while open, and the milliseconds they took the processor to issue (diagnostics, never read by the game)
double gMsTotal, gMsMax;
#endif

// The map's clock, in nanoseconds, as an integer. Every time the map measures is the difference of two readings of it, taken as integers and only then
// turned into seconds: the game's x87 unit is left at single precision (Direct3D leaves it so, d3d9hooks.cpp), which rounds each double result to a
// 24-bit mantissa, so the clock as a double (milliseconds since boot) cannot hold the difference of two frames. After a day and a half of uptime it is a
// multiple of 16 ms, after three days of 32 ms: the live camera moved in steps of 16 ms of travel on the frames where the reading changed and not at all
// on the others (frame-feel log, 144 Hz: a move every second or third frame, always the same size), and the paused map's pan was quantized the same way.
// Under a virtual clock (the map is off in faithful play; only a test build's proof switch turns it on there) the time is the frames' own, 1/30 s a Present as
// the clock's default is, so that a proof run moves the camera the same way every time.
std::uint64_t Ns()
{
	if (PortClockVirtual()) return static_cast<std::uint64_t>(PortPresentCount()) * 33333333ull;
	return PortClockRawNs();
}

// Seconds from one reading of Ns() to a later one (zero if the clock went backwards).
double SecondsBetween(std::uint64_t from, std::uint64_t to)
{
	return to > from ? double(to - from) * 1e-9 : 0.0;
}

// The world: the occupied cells, and the square window of it the map shows (it opens on the action and zooms and pans).
float gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1;
float gViewX, gViewY, gViewSpan;
std::uint64_t gMapLastNs;
bool gTerrainDirty;
int gKeptLevel = -1;			// the level the kept view belongs to
float gKeptCentreX, gKeptCentreY, gKeptSpan;
DWORD gTerrain[kGrid * kGrid];
// The terrain is kGrid x kGrid cells whose colours change only with the view. Drawn as 16,384 sprites a frame it took the main thread about
// nine milliseconds of every frame the map was open (frame-feel log, 60 Hz model); as one stretched texture it takes well under one. The texture
// is made when the map first draws and freed when it closes; it is filled again every frame, which is cheap (64 KB) and means a device reset
// that empties it costs one frame. Where it cannot be made the map draws the cells as before.
CDXTexture *gTerrainTexture;
bool gTerrainTextureFailed;
bool gTerrainTexDirty = true;

Layout L;

CDXBitmapFont *gFont;
CDXTexture *gWhite;


// The paused tactical map is a tester's page (it has neither the live view's look nor all of its orders): V opens it only with ce.ini's
// commander_tactical_map=1, and in a test build with BEA_PORT_COMMANDER_TACTICAL=1 too. Read once, the first time V is pressed in the view.
bool TacticalMapAllowed()
{
	static int allowed = -1;
	if (allowed < 0)
	{
		allowed = CE_SettingGetBool("commander_tactical_map", 1) == 1 ? 1 : 0;
#ifdef CE_COMMANDER_TEST
		if (const char *v = getenv("BEA_PORT_COMMANDER_TACTICAL")) if (!strcmp(v, "1")) allowed = 1;
#endif
	}
	return allowed == 1;
}

// ---- the gate ----------------------------------------------------------------------------------------------------------------------

// Where the map may exist at all: the feature is on, and this is a single-player level of the player's own game (not a recording, a demo, the front end or a network game),
// or a Commander match (a versus level one person plays: ce_cmdmatch.h holds the one admission rule, which the order layer asks too).
bool Eligible()
{
	if (!CeCmdMapOn() || !PortCeLayer() || (PortRecording() && !(PortCeRecordFeaturesAllowed && PortCeRecordFeaturesAllowed()))) return false;
	if ((CE_BootRequested && CE_BootRequested()) || (CE_SessionActive && CE_SessionActive())) return false;
	if ((PortCeMuseumVisitActive && PortCeMuseumVisitActive()) || (PortCeEditorActive && PortCeEditorActive())) return false;
	if (PLAYABLE_DEMO || CLIPARAMS.mAutoConfigTest || CLIPARAMS.mRecordDemo || CLIPARAMS.mPlaybackDemo || CLIPARAMS.mStressTest ||
		CLIPARAMS.mAttractMode || FRONTEND.IsRunning()) return false;
	return CeCmdAdmits(!GAME.IsMultiplayer() && GAME.GetNPlayers() == 1);
}

// The font and the white texture the map draws with, and a window to draw in.
bool DrawingReady()
{
	gFont = PLATFORM.Font(FONT_SMALL);
	gWhite = HUD.GetWhiteTexture();
	return gFont && gFont->GetHeight() > 0 && gWhite && gWhite->GetRealWidth() > 0 && gWhite->GetRealHeight() > 0 &&
		   PLATFORM.GetWindowWidth() > 0 && PLATFORM.GetWindowHeight() > 0;
}

// The level is in a state the map can open in: playing, no menu up, the pilot at the controls.
bool Allowed()
{
	if (!Eligible()) return false;
	if (GAME.GetGameState() != GAME_STATE_PLAYING || GAMEINTERFACE.IsMenuUp() || GAMEINTERFACE.mShowJoypad) return false;
	if (!GAME.GetPlayer(0) || !GAME.GetPlayer(0)->GetBattleEngine() || !GAME.GetController(0) || !GAME.GetCurrentCamera(0) ||
		!GAME.GetPauseMenu() || GAME.GetPauseMenu()->mActive || GAME.IsFreeCameraOn(0)) return false;
	return DrawingReady();
}

// The level has not started playing: the game code's pre-run, or the opening camera's pan over the level (the first seconds). The open key says so, one line, rather
// than do nothing.
bool NotYet()
{
	if (!Eligible()) return false;
	const int state = GAME.GetGameState();
	return state == GAME_STATE_PRE_RUNNING || state == GAME_STATE_PANNING;
}

// The cockpit may show a note: a level the map belongs to, playing, with no menu over it and the drawing ready. The commander's Battle Engine may be down
// (the note that says so, and the open key's answer then, show while it is).
bool NoteMay()
{
	if (!Eligible() || GAME.GetGameState() != GAME_STATE_PLAYING || GAMEINTERFACE.IsMenuUp() || GAMEINTERFACE.mShowJoypad) return false;
	if (!GAME.GetPauseMenu() || GAME.GetPauseMenu()->mActive) return false;
	return DrawingReady();
}

void Note(const char *text)
{
	snprintf(gNote, sizeof(gNote), "%s", text);
	gNoteUntil = PortPresentCount() + kNoteLength;
	gNoteNotYet = false;
	CeCmdNote("map note %s", text);
}

// ---- the squads --------------------------------------------------------------------------------------------------------------------

const CeCmdSquad *ByOrdinal(int ordinal)
{
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].ordinal == ordinal) return &gSquads[i];
	return NULL;
}

CeEntityHandle SquadHandleOf(int ordinal)
{
	const CeCmdSquad *s = ByOrdinal(ordinal);
	return s ? s->handle : kCeEntityHandleInvalid;
}

bool SquadHandleMatches(const CeCmdSquad *s, CeEntityHandle expected)
{
	if (!s) return false;
	if (expected == kCeEntityHandleInvalid || s->handle == kCeEntityHandleInvalid) return true;
	return s->handle == expected;
}

// A fresh look at the squads. A squad picked by setting gSelected (Tab, the paused map) becomes the whole selection; squads that are gone, recycled, or take no orders
// any more leave it; each listed squad says whether it is picked.
void Refresh()
{
	gCount = CeCmdList(gSquads, kMaxSquads);
	gUntracked = CeCmdUntracked();
	if (gSelected != CeSelLead(gSel))
	{
		CeSelOnly(gSel, gSelected);
		memset(gSelHandles, 0, sizeof(gSelHandles));
		if (gSel.n > 0) gSelHandles[0] = SquadHandleOf(gSel.ids[0]);
	}
	int kept = 0;
	for (int i = 0; i < gSel.n; ++i)
	{
		const CeCmdSquad *s = ByOrdinal(gSel.ids[i]);
		if (s != NULL && s->commandable && SquadHandleMatches(s, gSelHandles[i]))
		{
			gSel.ids[kept] = gSel.ids[i];
			gSelHandles[kept] = gSelHandles[i] != kCeEntityHandleInvalid ? gSelHandles[i] : s->handle;
			++kept;
		}
	}
	for (int i = kept; i < gSel.n; ++i) gSelHandles[i] = kCeEntityHandleInvalid;
	gSel.n = kept;
	gSelected = CeSelLead(gSel);
	gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
	for (int i = 0; i < gCount; ++i) gSquads[i].selected = CeSelHas(gSel, gSquads[i].ordinal);
}

int CommandableCount()
{
	int n = 0;
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].commandable) ++n;
	return n;
}


// The next (step +1) or previous (-1) squad that takes orders, after the picked one.
void Cycle(int step)
{
	if (gCount <= 0) return;
	int at = -1;
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].ordinal == gSelected) at = i;
	for (int n = 1; n <= gCount; ++n)
	{
		const int i = ((at < 0 ? (step > 0 ? -1 : 0) : at) + step * n % gCount + gCount) % gCount;
		if (gSquads[i].commandable) { SelectOnly(gSquads[i].ordinal); return; }
	}
}

// What the map says when a click lands on a friendly squad that takes no orders.
const char *WhyText(int why)
{
	switch (why)
	{
	case CE_WHY_SCRIPTED: return "That squad follows a mission script.";
	case CE_WHY_SPAWNED: return "That squad follows its lead unit.";
	case CE_WHY_AIRCRAFT: return "Only ground squads take orders.";
	case CE_WHY_OBJECTIVE: return "That squad is a mission objective.";
	default: return "That squad takes no orders.";
	}
}

const char *OrderName(const CeCmdSquad &s)
{
	// What the squad is doing under the map's order, as the order layer follows it (ce_cmdoutcome.h); then the order's own word.
	switch (s.outcome)
	{
	case CE_OUT_FIGHTING: return "Fighting";
	case CE_OUT_ARRIVED: return "Arrived";
	case CE_OUT_STUCK: return "Stuck";
	default: break;
	}
	switch (s.verb)
	{
	case CE_CMD_MOVE: return s.arrived ? "Arrived" : "Moving";
	case CE_CMD_ADVANCE: return s.arrived ? "Arrived" : "Advancing";
	case CE_CMD_HOLD: return "Holding";
	case CE_CMD_FALLBACK: return s.arrived ? "Arrived" : "Falling back";
	default: return "None";		// no order of the map's: the squad follows its own
	}
}


// ---- the live view's pointer ---------------------------------------------------------------------------------------------------------
//
// In a running level the game takes MOUSE_X and MOUSE_Y as a movement: each frame it turns the pilot's walker by their distance from the window's
// centre and puts them back on the centre (the walker's mouse look, called by the game's render). With the mouse released, as it is while the view
// is open, a window message would write the pointer's place there: the pilot would be turned by wherever the pointer is, and the view's own
// pointer would be drawn at the centre however the mouse moved (a scripted click asked at one point landed at another). So the live view keeps a
// pointer of its own, from the window layer's record of the points it mapped (PortPointerNow), and the game is told its own mouse is active for
// as long as the view is open: window messages then leave MOUSE_X alone, and it stays on the centre, where it turns nothing.
// The view's code reads MOUSE_X and MOUSE_Y as before: a LivePointer in scope holds them at the view's pointer for the length of one entry (a
// key or button, the frame's drawing, the camera's update) and puts back what the game had.

int gLiveX, gLiveY;				// the live view's pointer, in window pixels
int gLiveMapped;				// how many points the window layer had mapped when the pointer was last taken from it
bool gLiveForced;				// a test tape's ui verb holds the pointer where its action needs it

// As the live view opens, after the mouse was released (ShutdownMouse left the released pointer's place in MOUSE_X and MOUSE_Y).
void LivePointerStart()
{
	int x = 0, y = 0;
	gLiveMapped = PortPointerNow(&x, &y);
	gLiveShown = false;
	gLiveX = MOUSE_X;
	gLiveY = MOUSE_Y;
	SetMouseInputActive(TRUE);
	MOUSE_X = PLATFORM.GetWindowWidth() / 2;
	MOUSE_Y = PLATFORM.GetWindowHeight() / 2;
}


struct LivePointer
{
	bool on;
	int keptX, keptY;
	LivePointer(bool preferDispatched = false) : on(StrategicLive()), keptX(MOUSE_X), keptY(MOUSE_Y)
	{
		if (!on) return;
		int x = 0, y = 0;
		if (!gLiveForced && preferDispatched && PortDispatchedPointer && PortDispatchedPointer(&x, &y) == 1)
		{
			gLiveX = x;
			gLiveY = y;
			gLiveShown = true;
		}
		else
		{
			const int mapped = PortPointerNow(&x, &y);
			if (!gLiveForced && mapped && mapped != gLiveMapped) { gLiveX = x; gLiveY = y; gLiveShown = true; }
			gLiveMapped = mapped;
		}
		MOUSE_X = gLiveX;
		MOUSE_Y = gLiveY;
	}
	// A view that closed, or changed to the paused map, inside the scope set the game's pointer itself: that stands.
	~LivePointer() { if (on && StrategicLive()) { MOUSE_X = keptX; MOUSE_Y = keptY; } }
};

// ---- opening and closing ------------------------------------------------------------------------------------------------------------


#ifdef CE_COMMANDER_TEST
// BEA_PORT_COMMANDER_DUMP=PREFIX (proof runs): the world's things in PREFIX-open.txt and PREFIX-close.txt, for the frozen-state check.
void DumpWorld(const char *when)
{
	const char *prefix = getenv("BEA_PORT_COMMANDER_DUMP");
	if (!prefix || !*prefix) return;
	char path[600];
	snprintf(path, sizeof(path), "%s-%s.txt", prefix, when);
	CeCmdWorldDump(path);
}
#endif



// CE_STRATEGIC_SLICE_1_BEGIN
// CE_STRATEGIC_CAMERA_BEGIN: this complete block is exercised with authored consumers.
#define CE_CMDMAP_STRATEGIC_TU 1

bool gStrategic = false;
bool gStrategicRender = false;
// The strategic camera is the Commander's own: the engine is never given it (the game renders the pilot's frame from the pilot's camera while the
// view is open, exactly as it does when it is closed). The live view's picture is drawn from it, over that frame (PortCeCmdRender).
CGenericCamera gStrategicCamera;
CGenericCamera gStrategicPresentedCamera;
CeCommanderPresentedPose gNativeEntryFrom = {}, gNativeLastPose = {}, gNativeReturnFrom = {};
CeCommanderCameraBinding gNativeReturnBinding = {};
CCamera* gNativeReturnOriginal = NULL;
std::uint64_t gNativeEntryStartNs = 0, gNativeReturnStartNs = 0;
bool gNativeEntrySeeded = false, gNativeEntering = false;
bool gNativePresented = false, gNativeReturning = false;

CCamera* gStrategicOriginal = NULL;
CPlayer* gObservedPlayer = NULL;
CBattleEngine* gObservedPilot = NULL;
CeEntityHandle gObservedPilotHandle = kCeEntityHandleInvalid;
CCamera* gObservedCamera = NULL;
std::uint64_t gMissionLifetime = 1, gPilotLifetime = 1, gCameraLifetime = 1;
CeCommanderCameraBinding gStrategicBinding;
// The live view's battlefield framing (R7: the view read as a map). Pitch 0.85 (about 49 degrees down) shows the ground in perspective with the
// horizon's haze at the top of the window instead of a plan from above; 30 world units of span puts the camera about 24 units from what it looks at,
// where a tank is about thirty pixels long at 1280 x 720 and infantry can be told from vehicles (56 left tanks at fifteen, 96 at five). The live
// view may come in to 16 (the paused map keeps its 48). The wheel and R/F still zoom out to the whole island.
int gKeptMapLevel = -1;
float gKeptMapCentreX = 0.f, gKeptMapCentreY = 0.f, gKeptMapSpan = 0.f;
std::uint64_t gKeptMission = 0, gKeptMapMission = 0;
float gKeptYaw = 0.f;
bool gHasKeptYaw = false;
float gStrategicInitialYaw = 0.f;
bool gHasStrategicInitialYaw = false;
std::uint64_t gMapPulseStartNs = 0;
std::uint64_t MapPulseStartNs() { return gMapPulseStartNs; }
// Z: one step between the battlefield and the wide view, eased (the wheel and R/F still zoom freely). The close span Z goes back to is the one it left.
StrategicZoomTrip gZoomTrip;
float gZoomBack = 30.f;
float gStrategicYaw = 0, gStrategicPitch = kLivePitch, gStrategicFocusZ = 0;
std::uint64_t gStrategicLastNs = 0;
// C frames one squad. Normal controls immediately take the camera back; this is not a follow mode.
StrategicFocusTrip gFocusTrip;
std::uint64_t gStrategicViewSession = 1;
bool gStrategicDragging = false;
float gStrategicDragX = 0, gStrategicDragY = 0;
// The left button held on the battlefield: a click when it is let go where it went down, a box of squads when it was dragged at least kBoxSlack pixels.
bool gBoxing = false;
float gBoxX = 0, gBoxY = 0;
// CE_STRATEGIC_SLICE_1_END

// CE_STRATEGIC_SLICE_2B_BEGIN
int gStrategicWheel = 0;
int gStrategicClickOrder = CE_CMD_ADVANCE;
bool gPatrolArmed = false;
bool gRallyArmed = false;

// Live hostile table for 3D target picking & focus-fire reticles.
CeCmdHostile gHostiles[kMaxHostiles];
int gHostileCount = 0;
CeEntityHandle gHoverHostile = kCeEntityHandleInvalid;

// Live 3D Tactical Minimap inset state (ON by default in 3D Commander View, toggled with N).
bool gMinimapVisible = true;
bool gMinimapDragging = false;
CeCmdMinimapLayout gMinimapLayout = {};
uint32_t gMinimapTerrain[kCeMinimapGrid * kCeMinimapGrid] = {};
int gMinimapTerrainLevel = -1;
std::uint64_t gMinimapTerrainHash = 0;
float gMinimapBoundsX0 = 0.f, gMinimapBoundsY0 = 0.f, gMinimapBoundsX1 = 0.f, gMinimapBoundsY1 = 0.f;

// The view the live picture was last drawn with: the pointer picks from it. It is the Commander's own record (no world-view capture of the game's
// render serves this view: there is no render of the game's from this camera). Refused once it is older than a Present, from another entry into
// the view, or from a window of another size.
CeWorldViewSample gStrategicSample;
bool gStrategicSampleValid = false;
std::uint64_t gStrategicSampleSession = 0;
float gStrategicSampleWidth = 0, gStrategicSampleHeight = 0;
StrategicUiFrame gStrategicUi;

// CE_STRATEGIC_SLICE_2B_END

// CE_STRATEGIC_SLICE_7_BEGIN
void AdvanceCameraLifetime(std::uint64_t& lifetime) {
    if (lifetime != 0) ++lifetime; // Overflow stays refused; never reuse an identity.
}

bool SameCameraBinding(const CeCommanderCameraBinding& a, const CeCommanderCameraBinding& b) {
    return a.mission == b.mission && a.pilot == b.pilot && a.camera == b.camera;
}

CeCommanderCameraContext StrategicContext() {
    CeCommanderCameraContext c;
    c.binding.mission = gMissionLifetime; c.binding.pilot = gPilotLifetime;
    c.binding.camera = gCameraLifetime;
    // Refuse fenced/teardown paths before reading a player, actor or camera.
    if (!Allowed() || GAME.IsPaused()) return c;
    CPlayer* player = GAME.GetPlayer(0);
    CBattleEngine* pilot = player ? player->GetBattleEngine() : NULL;
    const CeEntityHandle pilotHandle = CeEntityHandleLookup(pilot);
    CCamera* camera = GAME.GetCurrentCamera(0);
    // Track pilot identity via monotonic 32-bit CE entity handles so reused storage
    // and 16-bit CThing::sThingCount wrap-around are always distinguished cleanly.
    if (player != gObservedPlayer || pilot != gObservedPilot || pilotHandle != gObservedPilotHandle) {
        AdvanceCameraLifetime(gPilotLifetime); gObservedPlayer = player; gObservedPilot = pilot;
        gObservedPilotHandle = pilotHandle;
    }
    if (camera != gObservedCamera) {
        AdvanceCameraLifetime(gCameraLifetime); gObservedCamera = camera;
    }
    c.binding.mission = gMissionLifetime; c.binding.pilot = gPilotLifetime;
    c.binding.camera = gCameraLifetime;
    c.admitted_ordinary_solo = true;
    c.live_pilot = pilot && pilot->GetLife() > 0;
    c.camera_available = camera != NULL;
    c.competing_camera_owner = LT.GetKeytrap() != Trap;
    return c;
}

class StrategicCameraConsumer : public CeCommanderCameraConsumer {
public:
    bool Capture(const CeCommanderCameraBinding& binding) noexcept override {
        CeCommanderCameraContext c = StrategicContext();
        if (!c.admitted_ordinary_solo || !c.live_pilot || !c.camera_available ||
            c.competing_camera_owner || !SameCameraBinding(c.binding, binding)) return false;
        gFocusTrip.squad = -1;
        gFocusTrip.squadHandle = kCeEntityHandleInvalid;
        AdvanceCameraLifetime(gStrategicViewSession);
        if (!gStrategicViewSession) return false;
        StrategicViewInvalidate();
        gStrategicDragging = false; gStrategicWheel = 0; gBoxing = false;
        gStrategicBinding = binding;
        gStrategicOriginal = GAME.GetCurrentCamera(0);
        gStrategicCamera.mZoom = gStrategicOriginal->GetZoom();
        if (gHasStrategicInitialYaw) {
            gStrategicYaw = gStrategicInitialYaw;
            gHasStrategicInitialYaw = false;
        } else if (gHasKeptYaw) {
            gStrategicYaw = gKeptYaw;
        } else {
            gStrategicYaw = gStrategicOriginal->GetYaw();
        }
        gStrategicPitch = kLivePitch;
        gStrategicFocusZ = GAME.GetPlayer(0)->GetBattleEngine()->GetPos().Z;
        float terrainHeight = 0.0f;
        if (StrategicHeight(gViewX + gViewSpan * 0.5f,
                            gViewY + gViewSpan * 0.5f, &terrainHeight))
            gStrategicFocusZ = terrainHeight;
        StrategicEntered();
        return true;
    }
    bool BeginStrategicView(const CeCommanderCameraBinding& binding) noexcept override {
        gStrategicRender = true;
        return UpdateStrategicView(binding, CeCommanderCameraInput());
    }
    bool UpdateStrategicView(const CeCommanderCameraBinding& binding,
                             const CeCommanderCameraInput& input) noexcept override {
        CeCommanderCameraContext c = StrategicContext();
        if (!c.admitted_ordinary_solo || !c.live_pilot || c.competing_camera_owner ||
            !SameCameraBinding(c.binding, binding) || !gStrategicOriginal) return false;
    const float dt = static_cast<float>((std::min)(input.elapsed_seconds, 0.1));
        gStrategicYaw += static_cast<float>(input.orbit_horizontal) * dt;
    gStrategicPitch = (std::max)(0.35f, (std::min)(1.5f,
            gStrategicPitch + static_cast<float>(input.orbit_vertical) * dt));
        FMatrix flat; flat.MakeRotationYawF(gStrategicYaw);
        FVector step = flat * FVector(static_cast<float>(input.pan_horizontal),
                                      static_cast<float>(input.pan_vertical), 0);
        const float speed = gViewSpan * dt;
        // The map stores its lower-left corner; SetView accepts its centre.
        float centreX = gViewX + gViewSpan * 0.5f;
        float centreY = gViewY + gViewSpan * 0.5f;
        StepStrategicFocus(input, centreX, centreY);
        float span = gViewSpan * std::exp(-static_cast<float>(input.zoom) * dt);
        if (gZoomTrip.on) {
            if (input.zoom != 0.0) gZoomTrip.on = false;     // the player's own zoom takes over
            else {
                const float phase = static_cast<float>((std::min)(1.0, SecondsBetween(gZoomTrip.start, Ns()) / 0.4));
                const float ease = phase * phase * (3.f - 2.f * phase);
                span = gZoomTrip.from * powf(gZoomTrip.to / gZoomTrip.from, ease);
                if (phase >= 1.f) gZoomTrip.on = false;
            }
        }
        SetView(centreX + step.X * speed, centreY + step.Y * speed, span);
        // The point looked at rides on the ground under the centre, eased over about a fifth of a second, so a pan across a ridge or down to the
        // shore keeps the same distance to the ground (a camera held at the height it opened at went into the hills when close) and never jumps.
        // A focus trip sets the height itself.
        float ground;
        if (gFocusTrip.squad < 0 && dt > 0.f && StrategicHeight(gViewX + gViewSpan * 0.5f, gViewY + gViewSpan * 0.5f, &ground)) {
            ground = (std::min)(ground, MAP.GetWaterLevel());     // over the sea the point looked at is the water, not the sea bed (Z grows downward)
            gStrategicFocusZ += (ground - gStrategicFocusZ) * (std::min)(1.f, dt * 5.f);
        }
        gStrategicCamera.mOrientation.MakeRotationF(gStrategicYaw, gStrategicPitch, 0);
        const FVector forward = gStrategicCamera.mOrientation * FVector(0, 1, 0);
        gStrategicCamera.mPos = FVector(gViewX + gViewSpan * 0.5f,
                                      gViewY + gViewSpan * 0.5f, gStrategicFocusZ) -
                                   forward * (gViewSpan * 0.8f);
        return true;
    }
    bool Restore(const CeCommanderCameraBinding& binding) noexcept override {
        const CeCommanderCameraContext c = StrategicContext();
        if (!c.admitted_ordinary_solo || !c.live_pilot || !c.camera_available ||
            c.competing_camera_owner || !SameCameraBinding(c.binding, binding)) return false;
        Abandon(binding); // Nothing of the game's was changed: there is nothing to put back.
        return true;
    }
    void Abandon(const CeCommanderCameraBinding&) noexcept override {
        gFocusTrip.squad = -1;
        gFocusTrip.squadHandle = kCeEntityHandleInvalid;
        StrategicViewInvalidate();
        gStrategicDragging = false; gStrategicWheel = 0; gBoxing = false;
        gStrategicRender = false; gStrategicOriginal = NULL;
        StrategicLeft();
    }
};
StrategicCameraConsumer gStrategicConsumer;
CeCommanderCameraOwner gStrategicOwner(gStrategicConsumer);

// A key that moves the camera, as it is held now. The key trap's record (gDown) is made by the game's message pump, which runs once for every update (20 a
// second), so a key's press and release reach it up to 50 ms after they happened, and the camera ran on for that long after the key was let go. The
// platform's own record of the keyboard is refreshed with every frame (PortKeyHeldNow): the camera reads that where the platform can say, and the trap's
// record where it cannot. BEA_PORT_COMMANDER_VIEW=ticks or =messages reads the trap's record, to compare the two.
bool gStrategicMessageKeys = false;
bool CameraKeyDown(WORD key) {
    if (!gStrategicMessageKeys) {
        const int held = PortKeyHeldNow(key);
        if (held >= 0) return held != 0;
    }
    return gDown[key];
}

// The camera's input for the time since it last moved: the keys that are down, the wheel and the grabbed pointer, scaled by that time.
CeCommanderCameraInput StrategicInput() {
    const std::uint64_t now = Ns();
    CeCommanderCameraInput input;
    input.elapsed_seconds = SecondsBetween(gStrategicLastNs, now);
    gStrategicLastNs = now;
    input.pan_horizontal = double((CameraKeyDown(DIK_RIGHT) || CameraKeyDown(DIK_D))) - double((CameraKeyDown(DIK_LEFT) || (CameraKeyDown(DIK_A) && !CameraKeyDown(DIK_LCONTROL) && !CameraKeyDown(DIK_RCONTROL))));
    input.pan_vertical = double(CameraKeyDown(DIK_UP) || CameraKeyDown(DIK_W)) - double(CameraKeyDown(DIK_DOWN) || CameraKeyDown(DIK_S));
    input.orbit_horizontal = double(CameraKeyDown(DIK_E)) - double(CameraKeyDown(DIK_Q));
    input.orbit_vertical = double(CameraKeyDown(DIK_NEXT)) - double(CameraKeyDown(DIK_PRIOR));
    input.zoom = double(CameraKeyDown(DIK_R)) - double(CameraKeyDown(DIK_F));
    // Shift+A/E/F issue RTS orders (Attack / Take Control / Follow BE) and must not move the camera.
    if (CameraKeyDown(DIK_LSHIFT) || CameraKeyDown(DIK_RSHIFT)) {
        if (CameraKeyDown(DIK_A) && !CameraKeyDown(DIK_LEFT) && !CameraKeyDown(DIK_RIGHT) && !CameraKeyDown(DIK_D))
            input.pan_horizontal = 0.0;
        if (CameraKeyDown(DIK_E) && !CameraKeyDown(DIK_Q))
            input.orbit_horizontal = 0.0;
        if (CameraKeyDown(DIK_F) && !CameraKeyDown(DIK_R))
            input.zoom = 0.0;
    }
    const double bounded = (std::min)(input.elapsed_seconds, .1);
    if (bounded > 0) {
        input.zoom += double(gStrategicWheel) * std::log(1.25) / bounded;
        gStrategicWheel = 0;
        if (gStrategicDragging && L.h > 0) {
            // A grabbed view follows the pointer. Pixel deltas do not acquire a
            // second frame-time multiplier; keyboard motion remains timed.
            input.pan_horizontal += (gStrategicDragX - float(MOUSE_X)) / L.h / bounded;
            input.pan_vertical += (float(MOUSE_Y) - gStrategicDragY) / L.h / bounded;
            gStrategicDragX = float(MOUSE_X); gStrategicDragY = float(MOUSE_Y);
        }
    }
    if (gMinimapDragging && gMinimapVisible && gMinimapLayout.valid) {
        if (PortMouseHeldNow(0) == 0) {
            gMinimapDragging = false;
        } else {
            float wx = 0.f, wy = 0.f;
            const float cx = (std::max)(gMinimapLayout.mapRect.x, (std::min)(gMinimapLayout.mapRect.x + gMinimapLayout.mapRect.w - 0.5f, float(MOUSE_X)));
            const float cy = (std::max)(gMinimapLayout.mapRect.y, (std::min)(gMinimapLayout.mapRect.y + gMinimapLayout.mapRect.h - 0.5f, float(MOUSE_Y)));
            if (CeCmdMinimapScreenToWorld(gMinimapLayout, cx, cy, &wx, &wy)) {
                gFocusTrip.squad = -1;
                gFocusTrip.squadHandle = kCeEntityHandleInvalid;
                SetView(wx, wy, gViewSpan);
            }
        }
    }
    return input;
}

void StrategicFrame() {
    const CeCommanderCameraResult result = gStrategicOwner.Update(StrategicContext(), StrategicInput());
    if (result == CeCommanderCameraResult::ContextLost || result == CeCommanderCameraResult::ConsumerFailed)
        Close();
    else if (result == CeCommanderCameraResult::Updated)
        Refresh(); // The battle runs here: a displayed squad may have died or changed allegiance.
}

// Once for each rendered frame, as the frame's picture is drawn (StrategicFrameCamera): the camera moves by the time since it last moved, whichever
// call that was. StrategicFrame runs once for each game update, and on its own it moved the camera in steps of one update, 20 a second: the frame-feel
// log showed the world view change on 37 of the 40 frames that held an update and on none of the others, at 60 and at 144 frames a second alike. A
// lost context or a failed update is left to the next update, which closes the view. BEA_PORT_COMMANDER_VIEW=ticks (read by PortCeCmdRender)
// gives the update-stepped camera back, to compare the two.
bool gStrategicTickOnly = false;
unsigned gStrategicAdvancedAt = ~0u;
void StrategicAdvance() {
    const unsigned frame = PortPresentCount();
    if (gStrategicTickOnly || frame == gStrategicAdvancedAt) return;		// a frame's other views (a reflection) keep the camera the first one used
    gStrategicAdvancedAt = frame;
    gStrategicOwner.Update(StrategicContext(), StrategicInput());
}

bool StrategicCanAct() {
    const CeCommanderCameraContext c = StrategicContext();
    if (!gOpen || !gStrategic || !gStrategicOwner.Active() ||
        !c.admitted_ordinary_solo || !c.live_pilot || !c.camera_available ||
        c.competing_camera_owner || !SameCameraBinding(c.binding, gStrategicBinding)) {
        Close(); return false;
    }
    return true;
}

// Recheck the live context and squad identities at the key event, not merely at
// the previous rendered frame. The order layer remains the authority for Hold.
void StrategicSquadAction(WORD key) {
    if (!StrategicUiReady()) {
        Note("Commander view is not ready");
        return;
    }

    const CeCommanderCameraContext c = StrategicContext();
    if (!gOpen || !gStrategic || !gStrategicOwner.Active() ||
        !c.admitted_ordinary_solo || !c.live_pilot || !c.camera_available ||
        c.competing_camera_owner || !SameCameraBinding(c.binding, gStrategicBinding)) {
        Close(); return;
    }
    Refresh();
    const bool shift = gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT], ctrl = gDown[DIK_LCONTROL] || gDown[DIK_RCONTROL];
    RefreshUnitFrame();
    if (key == DIK_A && ctrl) {
        gArmed = false; SelectOnly(-1); CeFactoryLeaveSelection();
        const auto selected = gUnitUi.SelectAll();
        RefreshUnitFrame();
        Note(selected.result.rejected_capacity ? "Selection limit reached. Select a smaller group for more units." : "Units selected.");
        return;
    }
    if (key >= DIK_1 && key <= DIK_0) {
        const int number = (key == DIK_0) ? 0 : int(key - DIK_1) + 1;
        const int slot = (key == DIK_0) ? 9 : int(key - DIK_1);
        if (ctrl && gUnitUi.SelectionCount()) {
            if (gUnitUi.SaveSet(slot))
                gUnitGroupSaved[slot] = true;
            CeCmdSel empty = {};
            CeGroupStore(gGroups, number, empty);
            if (number >= 0 && number < kCeSelGroups)
                memset(gGroupHandles[number], 0, sizeof(gGroupHandles[number]));
            Note("Unit selection saved."); return;
        }
        if (!ctrl && (gUnitUi.SetCount(slot) || gUnitGroupSaved[slot])) {
            if (gUnitUi.SetLiveCount(slot) == 0) {
                Note("Group has no units left.");
                return;
            }
            gUnitUi.RecallSet(slot, shift); SelectOnly(-1); CeFactoryLeaveSelection();
            RefreshUnitFrame(); return;
        }
        if (!ctrl && gUnitUi.SelectionCount()) {
            CeCmdSel squadGroup;
            if (CeGroupRecall(gGroups, number, squadGroup)) {
                gUnitUi.ClearSelection(); gUnitUi.Cancel(); CeFactoryLeaveSelection();
                gArmed = false;
                GroupKey(number, false, shift);
                RefreshUnitFrame();
                return;
            }
            GroupKey(number, false, false);
            return;
        }
    }
    if (key == DIK_TAB) { gUnitUi.ClearSelection(); gUnitUi.Cancel(); CeFactoryLeaveSelection(); }
    else if (gUnitUi.SelectionCount()) {
        gArmed = false; gPatrolArmed = false;
        if (key == DIK_C) UnitAction(UnitPanel::Action::Focus);
        else if (key == DIK_H || key == DIK_X) UnitAction(UnitPanel::Action::Hold);
        else if (key == DIK_B) RtsIssueUnitFallback();
        else if (key == DIK_DELETE) UnitAction(UnitPanel::Action::ReturnToAI);
        return;
    }
    if (key == DIK_TAB) {
        Cycle(shift ? -1 : 1);
        if (gSelected < 0) Note("There are no squads here to command.");
        else if (const CeCmdSquad *s = ByOrdinal(gSelected)) {
            // A squad picked off the picture is brought into it with the eased move C makes (the 2D map's Reveal moves a view this camera does not use).
            CeWorldViewSample view; CeViewPoint pixel;
            if (!StrategicViewRead(&view) || !StrategicPixel(view, s->x, s->y, &pixel) || !StrategicWorldArea(pixel.x, pixel.y)) StartStrategicFocus(*s);
        }
    } else if (key == DIK_C) {
        if (const CeCmdSquad *s = ByOrdinal(gSelected)) StartStrategicFocus(*s);
        else Note("Pick a squad first.");
    } else if (key == DIK_A && ctrl) {
        gArmed = false; SelectAll();
    } else if (key == DIK_A) {
        StrategicArm(CE_CMD_ADVANCE);
    } else if (key == DIK_H || key == DIK_X) {
        gArmed = false; Order(CE_CMD_HOLD, 0.f, 0.f);
    } else if (key == DIK_B) {
        gArmed = false; Order(CE_CMD_FALLBACK, 0.f, 0.f);
    } else if (key == DIK_DELETE) {
        gArmed = false; Order(CE_CMD_RELEASE, 0.f, 0.f);
    } else if (key >= DIK_1 && key <= DIK_0) {
        gArmed = false; GroupKey(key == DIK_0 ? 0 : int(key - DIK_1) + 1, ctrl, shift && !ctrl);
    }
}

// V: from the paused map to the live view (strategic) or back. The trap's record of the keys that are down goes across the switch.
// Open() alone would build a new record from the game's key state, which a key trap stops updating, and would mark M held, as it is
// for the press that opens the map from the battle: the first M after a V would then do nothing, and a key held across the V would
// repeat as a press.
void ResetStrategicGesture() {
    gUnitUi.Cancel(); gUnitPointerFence.Cancel(); gUnitPointerAvailable = false;
    if (++gUnitContextGeneration == 0) ++gUnitContextGeneration;
    gUnitFocusCount = 0;
    gStrategicUi.valid = false;
    CeHudReservationReset();
    gBoxing = false;
    gBoxX = gBoxY = 0;
    gStrategicDragging = false;
    gStrategicDragX = gStrategicDragY = 0;
    gStrategicWheel = 0;
    gArmed = false;
    gStrategicClickOrder = CE_CMD_MOVE;
    RtsHudResetState();
}

void SwitchView(bool strategic) {
    if (!strategic && gOpen && gStrategic && gSel.n == 0 && gUnitUi.SelectionCount() > 0) {
        Refresh();
        RefreshUnitFrame();
        CeSelClear(gSel);
        memset(gSelHandles, 0, sizeof(gSelHandles));
        for (int i = 0; i < gUnitNativeCount; ++i) {
            if (!gUnitUi.IsSelected(gUnitNative[i].key)) continue;
            const CeCmdSquad *sq = ByOrdinal(gUnitNative[i].ordinal);
            if (sq && sq->commandable && CeSelAdd(gSel, sq->ordinal))
                gSelHandles[gSel.n - 1] = sq->handle;
        }
        gSelected = CeSelLead(gSel);
        gSelectedHandle = gSel.n > 0 ? gSelHandles[0] : kCeEntityHandleInvalid;
    }
    bool held[sizeof(gDown)];
    memcpy(held, gDown, sizeof(gDown));
    Close();
    if (!gOpen) Open(strategic);
    memcpy(gDown, held, sizeof(gDown));
    gShift = gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT];
}

bool StrategicTrap(WORD key, KeyEventType event) {
    if (event == kMouseDown || event == kMouseUp) { StrategicPointer(key, event); return true; }
    if (key < sizeof(gDown) / sizeof(gDown[0])) {
        if (event == KEY_EVENT_UP) { gDown[key] = false; return true; }
        if (event == KEY_EVENT_DOWN) {
            const bool repeat = gDown[key]; gDown[key] = true;
            if (!repeat && key == DIK_ESCAPE && (gArmed || gPatrolArmed || gRallyArmed || gUnitUi.HasArmedTarget())) {
                // an order that waits for its click is called off first, as on the paused map; the next Esc goes back to the cockpit
                UnitPanel::Action unitAction = UnitPanel::Action::Move;
                const bool unitArmed = gUnitUi.ArmedAction(&unitAction);
                const bool wasPatrol = gPatrolArmed;
                const bool wasRally = gRallyArmed;
                const bool isAdvance = unitArmed ? (unitAction == UnitPanel::Action::Advance) : (gStrategicClickOrder == CE_CMD_ADVANCE);
                gArmed = false; gPatrolArmed = false; gRallyArmed = false; gUnitUi.CancelArmedTarget();
                Note(wasPatrol ? "Patrol cancelled." : wasRally ? "Rally cancelled." : isAdvance ? "Advance cancelled." : "Move cancelled.");
            } else if (!repeat && (key == DIK_ESCAPE || key == gCloseKey)) {
                if (key == DIK_ESCAPE) gEscClosed = true;
                gPlayerClosed = true;
                Close();
            } else if (!repeat && key == DIK_Z) {
                const bool wide = gViewSpan > (kLiveOpenSpan + kLiveWideSpan) * 0.5f;
                if (!wide) gZoomBack = gViewSpan;
                gZoomTrip.from = gViewSpan; gZoomTrip.to = wide ? gZoomBack : kLiveWideSpan; gZoomTrip.start = Ns(); gZoomTrip.on = true;
            } else if (!repeat && key == DIK_N) {
                gMinimapVisible = !gMinimapVisible;
                if (!gMinimapVisible) gMinimapDragging = false;
                Note(gMinimapVisible ? "Minimap shown." : "Minimap hidden.");
            } else if (!repeat && key == DIK_P) {
                if (StrategicCanAct() && StrategicUiReady()) {
                    Refresh(); RefreshUnitFrame();
                    StrategicArmPatrol();
                }
            } else if (!repeat && key == DIK_V && TacticalMapAllowed()) {
                SwitchView(false);
            } else if (!repeat && (key == DIK_TAB || key == DIK_C || key == DIK_H || key == DIK_X || key == DIK_A || key == DIK_B || key == DIK_DELETE ||
                                   (key >= DIK_1 && key <= DIK_0))) {
    // Ctrl+A remains select-all; plain A/D belong only to camera pan.
    if (key == DIK_A && (gDown[DIK_LCONTROL] || gDown[DIK_RCONTROL])) {
        StrategicSquadAction(key);
        return true;
    }
    if (key == DIK_A && (gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT])) {
        if (StrategicCanAct() && StrategicUiReady()) {
            Refresh(); RefreshUnitFrame();
            StrategicArm(CE_CMD_ADVANCE);
        }
        return true;
    }
    if (key == DIK_X && (gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT])) {
        if (StrategicCanAct() && StrategicUiReady()) { Refresh(); RefreshUnitFrame(); RtsHudReturnAi(); }
        return true;
    }
    if (key == DIK_A || key == DIK_D) return true;
                StrategicSquadAction(key);
            } else if (!repeat && (key == DIK_G || key == DIK_SPACE || key == DIK_RETURN ||
                                   ((gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT]) && (key == DIK_F || key == DIK_E)) ||
                                   ((key == DIK_U || key == DIK_I || key == DIK_O || key == DIK_K) &&
                                    !(gDown[DIK_LSHIFT] || gDown[DIK_RSHIFT])))) {
                if (StrategicCanAct() && StrategicUiReady()) {
                    Refresh(); RefreshUnitFrame();
                    if (key == DIK_G) {
                        StrategicArm(CE_CMD_ADVANCE);
                    } else if (key == DIK_SPACE || key == DIK_F) {
                        gArmed = false; gPatrolArmed = false; gRallyArmed = false; RtsHudOrderFollowBe();
                    } else if (key == DIK_RETURN || key == DIK_E) {
                        gArmed = false; gPatrolArmed = false; gRallyArmed = false; RtsHudTakeControl();
                    } else if (key == DIK_U || key == DIK_I || key == DIK_O || key == DIK_K) {
                        const int slot = (key == DIK_U) ? 0 : (key == DIK_I) ? 1 : (key == DIK_O) ? 2 : 3;
                        CeCmdStructureView selStruct = {};
                        if (CeCmdStructureSelected(&selStruct) && slot < selStruct.optionCount) {
                            BuildRtsHudModel(NULL, 0);
                            RtsHudExecuteCardAction(slot);
                        }
                    }
                }
            }
        }
    }
    return true;
}

// The camera this frame's picture is drawn from, moved by the time since it last moved; NULL when the view is not live. It is read by the
// Commander's own drawing only: nothing hands it to the engine.
const CGenericCamera* StrategicFrameCamera() {
    if (!gOpen || !gStrategic || !gStrategicRender || !gStrategicOwner.Active()) return NULL;
    const CeCommanderCameraContext c = StrategicContext();
    if (!c.admitted_ordinary_solo || !c.live_pilot || !c.camera_available ||
        c.competing_camera_owner || !SameCameraBinding(c.binding, gStrategicBinding)) {
        gStrategicOwner.Reset(); return NULL;
    }
    StrategicAdvance();
    return &gStrategicCamera;
}

CeCommanderPresentedPose NativeCameraPose(CCamera* camera)
{
    CeCommanderPresentedPose pose = {};
    if (!camera) return pose;
    const FVector position = camera->GetPos();
    const FMatrix orientation = camera->GetOrientation();
    pose.pos[0] = position.X; pose.pos[1] = position.Y; pose.pos[2] = position.Z;
    for (int row = 0; row < 3; ++row) {
        pose.rows[row*3] = orientation.Row[row].X;
        pose.rows[row*3+1] = orientation.Row[row].Y;
        pose.rows[row*3+2] = orientation.Row[row].Z;
    }
    pose.zoom = camera->GetZoom();
    return pose;
}

void NativePresentPose(const CeCommanderPresentedPose& pose)
{
    gStrategicPresentedCamera.mPos = FVector(pose.pos[0], pose.pos[1], pose.pos[2]);
    for (int row = 0; row < 3; ++row)
        gStrategicPresentedCamera.mOrientation.Row[row] =
            FVector(pose.rows[row*3], pose.rows[row*3+1], pose.rows[row*3+2]);
    gStrategicPresentedCamera.mZoom = pose.zoom;
    gNativeLastPose = pose;
}

void CancelNativeReturn()
{
    gNativeReturning = false;
    gNativeReturnOriginal = NULL;
}

bool NativeReturnEligible()
{
    if (!gNativeReturning) return false;
    const CeCommanderCameraContext context = StrategicContext();
    if (!context.admitted_ordinary_solo || !context.live_pilot ||
        !context.camera_available || LT.GetKeytrap() != NULL ||
        CePlayUnitOwnsPilot() || !SameCameraBinding(context.binding, gNativeReturnBinding) ||
        GAME.GetCurrentCamera(0) != gNativeReturnOriginal) {
        CancelNativeReturn();
        return false;
    }
    return true;
}

void PrepareNativeEntry()
{
    gNativeEntrySeeded = NativeReturnEligible();
    if (gNativeEntrySeeded) gNativeEntryFrom = gNativeLastPose;
    CancelNativeReturn();
    gNativeEntering = false;
    gNativePresented = false;
}

void BeginNativeReturn()
{
    if (!gOpen || !gStrategic || !gStrategicOwner.Active() || !gNativePresented) return;
    const CeCommanderCameraContext context = StrategicContext();
    if (!context.admitted_ordinary_solo || !context.live_pilot ||
        !context.camera_available || context.competing_camera_owner || CePlayUnitOwnsPilot() ||
        !SameCameraBinding(context.binding, gStrategicBinding)) return;
    gNativeReturnFrom = gNativeLastPose;
    gNativeReturnBinding = gStrategicBinding;
    gNativeReturnOriginal = gStrategicOriginal;
    gNativeReturnStartNs = Ns();
    gNativeEntering = false;
    gNativeReturning = true;
}

CCamera* NativeStrategicPresentation(CCamera* original)
{
    const std::uint64_t now = Ns();
    if (!gNativePresented) {
        if (!gNativeEntrySeeded) gNativeEntryFrom = NativeCameraPose(original);
        gNativeEntryStartNs = now;
        gNativeEntering = true;
    }
    const CeCommanderPresentedPose target = NativeCameraPose(&gStrategicCamera);
    CeCommanderPresentedPose shown = target;
    const double weight = gNativeEntering ?
        CeCommanderCameraEase(SecondsBetween(gNativeEntryStartNs, now), 0.35) : 1.0;
    if (!CeCommanderBlendPresentedPose(gNativeEntryFrom, target, weight, &shown)) {
        // An unavailable transition must not present the pilot under world controls.
        if (!ce_commander_transition_detail::Valid(target)) {
            gStrategicOwner.Reset();
            gNativePresented = false;
            return original;
        }
        shown = target;
        gNativeEntering = false;
    }
    NativePresentPose(shown);
    gNativePresented = true;
    if (weight >= 1.0) gNativeEntering = false;
    return &gStrategicPresentedCamera;
}

CCamera* NativeReturnPresentation(CCamera* original, CPlayer* player)
{
    if (!NativeReturnEligible() || original != gNativeReturnOriginal ||
        player != GAME.GetPlayer(0)) return NULL;
    const double weight = CeCommanderCameraEase(SecondsBetween(gNativeReturnStartNs, Ns()), 0.35);
    if (weight >= 1.0) { CancelNativeReturn(); return NULL; }
    const CeCommanderPresentedPose target = NativeCameraPose(original);
    CeCommanderPresentedPose shown = target;
    if (!CeCommanderBlendPresentedPose(gNativeReturnFrom, target, weight, &shown)) {
        CancelNativeReturn();
        return NULL;
    }
    NativePresentPose(shown);
    return &gStrategicPresentedCamera;
}


// A colour with its alpha scaled (0 to 1).
// The game's x87 unit may round a conversion to the nearest integer rather than cut it: 255.5 becomes 256, which shifted into the top byte is 0, a
// colour with no alpha at all (a note's text and edge vanished at full strength, frame by frame). So the result is held to 255.
DWORD Faded(DWORD colour, float alpha) {
    alpha = alpha < 0.f ? 0.f : (alpha > 1.f ? 1.f : alpha);
    DWORD a = DWORD(float(colour >> 24) * alpha + 0.5f);
    if (a > 255) a = 255;
    return (a << 24) | (colour & 0x00ffffff);
}

// A curved BEA panel using HUD's own crescent end-caps + translucent dark glass, with clean box fallback.
// CE_STRATEGIC_SLICE_7_END

// CE_STRATEGIC_SLICE_9_BEGIN
void SinkExtraController(bool attach)
{
    if (attach)
    {
        gSinkOnPad1 = false;
        if (GAME.GetNPlayers() > 1)
        {
            if (CCONTROLLER *controller1 = GAME.GetController(1))
            {
                controller1->SetToControl(&gSink);
                gSinkOnPad1 = true;
            }
        }
        return;
    }
    if (gSinkOnPad1 || GAME.GetNPlayers() > 1)
    {
        if (CCONTROLLER *controller1 = GAME.GetController(1))
            RelinquishBuriedController(controller1, &gSink);
        gSinkOnPad1 = false;
    }
}
// CE_STRATEGIC_CAMERA_END
// CE_STRATEGIC_SLICE_9_END

bool StrategicLive() { return gOpen && gStrategic; }

// CE_STRATEGIC_PICTURE_BEGIN
// The live view's overlay over the native 3D scene rendered inside CeRenderFence (ce_render_fence.h).
// Native entry and return easing live in NativeStrategicPresentation/NativeReturnPresentation.
void StrategicEntered() {}
void StrategicLeft() { CeCmdViewRelease(); }

int PilotAllegiance(const void** pilot) {
    CPlayer* player = GAME.GetPlayer(0);
    CBattleEngine* engine = player ? player->GetBattleEngine() : NULL;
    if (pilot) *pilot = engine;
    return engine ? (int)engine->GetAllegiance() : -1;
}

// Prepare one frame's live overlay from the captured native world view: project friendly unit marks and set up 2D drawing state.
// Returns the captured view for the pointer; false when no snapshot or font is ready.
bool StrategicPictureBegin(const CGenericCamera& camera, CeWorldViewSample* view) {
    (void)camera;
    if(!CeWorldViewRead(CeWorldViewOwner::Commander,gStrategicViewSession,view) || !DrawingReady()) return false;
    const void* pilot=NULL;
    const int friendly=PilotAllegiance(&pilot);
    CeCmdViewCollectUnits(*view,friendly,pilot);
    BeginDraw();
    return true;
}

void StrategicPictureEnd() {
    EndDraw();
}
// CE_STRATEGIC_PICTURE_END

void PanMapFrame()
{
	if (!gOpen || gStrategic) return;
	const std::uint64_t now = Ns();
	const double elapsed = (std::min)(0.1, SecondsBetween(gMapLastNs, now));
	// Idle frames count too; a new press must not inherit time spent waiting.
	gMapLastNs = now;
	// Keep the old distance at 60 FPS, without making slower frames pan more slowly.
	const float distance = static_cast<float>(elapsed * (0.012 * 60.0));
	const bool left = CameraKeyDown(DIK_LEFT), right = CameraKeyDown(DIK_RIGHT), up = CameraKeyDown(DIK_UP), down = CameraKeyDown(DIK_DOWN);
	if (left || right || up || down)
		Pan((float(right) - float(left)) * distance, (float(down) - float(up)) * distance);
}

#ifdef CE_COMMANDER_TEST
unsigned gTestFrameCount = 0, gTestOpenedAt = 0;		// frames seen by PortCeCmdFrame, and the frame the view last opened at
#endif
bool gDeferredMapUnpause = false;
void Close()
{
    const bool wasStrategic = gStrategic;
    const pKeyTrapper currentTrap = LT.GetKeytrap();
    const bool ownedStrategicInput = currentTrap == Trap;
    const bool competingOverlay = currentTrap != NULL && !ownedStrategicInput;
    BeginNativeReturn();
    if (gOpen && wasStrategic) {
        if (gStrategicOwner.Leave(StrategicContext()) == CeCommanderCameraResult::RestorePending) {
            CancelNativeReturn();
            Note("Press Esc again."); return;
        }
    }
    ResetStrategicGesture();
    CeFactoryLeaveSelection();
    CeCmdVoiceStop();

	if (!gOpen) return;
	CePlayUnitMapBoundary();
	gOpen = false;
	gNote[0] = 0;		// a note about the view goes with it: the cockpit shows only the notes given after the close (the Battle Engine down, the battle not started)
	if (wasStrategic)
	{
		gKeptLevel = GAME.GetCurrentLevel();
		gKeptMission = gMissionLifetime;
		gKeptCentreX = gViewX + gViewSpan * 0.5f;
		gKeptCentreY = gViewY + gViewSpan * 0.5f;
		gKeptSpan = gViewSpan;
		gKeptYaw = gStrategicYaw;
		gHasKeptYaw = true;
	}
	else
	{
		gKeptMapLevel = GAME.GetCurrentLevel();
		gKeptMapMission = gMissionLifetime;
		gKeptMapCentreX = gViewX + gViewSpan * 0.5f;
		gKeptMapCentreY = gViewY + gViewSpan * 0.5f;
		gKeptMapSpan = gViewSpan;
	}
	gArmed = false;
#ifdef CE_COMMANDER_TEST
	// The proof's mutant (BEA_PORT_COMMANDER_MUTANT_KEEP_TRAP): a view open for under forty frames leaves its key trap set when it closes;
	// the rapid arm's close judge must fail it.
	static int keepTrap = -1;
	if (keepTrap < 0) keepTrap = getenv("BEA_PORT_COMMANDER_MUTANT_KEEP_TRAP") ? 1 : 0;
	if (!(keepTrap && gTestFrameCount - gTestOpenedAt < 40))
#endif
	if (LT.GetKeytrap() == Trap) LT.SetKeytrap(NULL);
	if (CCONTROLLER *controller = GAME.GetController(0))
	{
		RelinquishBuriedController(controller, &gSink);
	}
	SinkExtraController(false);
	if (!wasStrategic)
	{
		if (competingOverlay)
		{
			// Another overlay (e.g. Console or Photo Mode) took the keytrap while paused in 2D map:
			// keep combat paused behind the overlay and do not steal mouse capture until it closes.
			gDeferredMapUnpause = true;
		}
		else
		{
			gDeferredMapUnpause = false;
			GAME.*GameAccess::PauseField() = FALSE;
		}
	}
	const bool menuOpen = GAMEINTERFACE.IsMenuUp() || (GAME.GetPauseMenu() && GAME.GetPauseMenu()->mActive);
	if (!menuOpen && !competingOverlay)
	{
		InitMouse();
	}
	else if (wasStrategic)
	{
		SetMouseInputActive(FALSE);
	}
#ifdef CE_COMMANDER_TEST
	{
		CeCmdHash h;
		CeCmdWorldHash(&h);
		CeCmdNote("map close world %08x solid %08x things %u components %u time %08x frames %u avg %.2f ms max %.2f ms", h.all, h.withoutComponents,
				  h.things, h.components, h.eventTime, gFrames, gFrames ? gMsTotal / double(gFrames) : 0.0, gMsMax);
		CeCmdViewStats view;
		CeCmdViewGetStats(&view);
		CeCmdNote("view picture frames %u pieces %u marks %u vertices %u texels %u mixer %d", view.frames, view.terrainChunks, view.markers, view.vertices,
				  view.texels, view.mixer ? 1 : 0);
		CeCmdNote("view periods live %u avg %.3f ms other %u avg %.3f ms", gPeriods[1], gPeriods[1] ? double(gPeriodNs[1]) / gPeriods[1] * 1e-6 : 0.0,
				  gPeriods[0], gPeriods[0] ? double(gPeriodNs[0]) / gPeriods[0] * 1e-6 : 0.0);
		CeCmdViewAuditReport();
		DumpWorld("close");
	}
#endif
    gStrategic = false;
}

void Open(bool strategic)
{
#ifdef CE_COMMANDER_TEST
	gTestOpenedAt = gTestFrameCount;
#endif
    ResetStrategicGesture();
    PrepareNativeEntry();
	if (GAME.IsPaused() || CePlayUnitOwnsPilot()) return;
	Refresh();
	if (!CommandableCount() && !(CeCmdHasAnyCommandableUnit && CeCmdHasAnyCommandableUnit()))
	{
		int why[8] = {0, 0, 0, 0, 0, 0, 0, 0}, friendly = 0;
		for (int i = 0; i < gCount; ++i)
			if (gSquads[i].friendly && gSquads[i].why >= 0 && gSquads[i].why < 8) { ++friendly; ++why[gSquads[i].why]; }
		CeCmdNote("map none friendly %d scripted %d spawned %d aircraft %d objective %d", friendly, why[CE_WHY_SCRIPTED], why[CE_WHY_SPAWNED], why[CE_WHY_AIRCRAFT], why[CE_WHY_OBJECTIVE]);
		Note("There are no squads here to command.");
		return;
	}
	if (!strategic) { GAME.Pause(); }
	if (!strategic) { if (!GAME.IsPaused()) return; }
	gDeferredMapUnpause = false;
    if (strategic) UnitPointerSeed();
	gOpening = true;
	ShutdownMouse();		// the pointer it starts from stays in window pixels, which the map reads (PortCeCmdMapOpen)
	if (strategic) LivePointerStart();	// the live view keeps its own pointer; the game's stays on the centre
	gOpening = false;
	if (CCONTROLLER *controller = GAME.GetController(0)) controller->SetToControl(&gSink);
	SinkExtraController(true);
	LT.SetKeytrap(Trap);
	// A key that is already held when the map opens is not a new press when it repeats (the window layer posts every auto-repeat as a key-down): the game's own
	// key state knows which ones those are, because it is not updated while a key trap is installed but cleared by every key-up.
	for (int k = 0; k < 256; ++k) gDown[k] = LT.KeyDown[k] != 0;
	for (int k = 0; k < 256; ++k) LT.KeyDown[k] = 0;
	gCloseKey = OpenKey();
	gDown[gCloseKey] = true;		// the press that opened the map may repeat; its release clears this
	gShift = false;
	gArmed = false;
	gPlayerClosed = false;
	gOpen = true;
	CePlayUnitMapBoundary();
	gLayoutLogged = false;
#ifdef CE_COMMANDER_TEST
	gFrames = 0;
	gMsTotal = gMsMax = 0.0;
#endif
	gNote[0] = 0;
	gLooseBounds = strategic;		// the live view's own bounds (SetView); the 2D map resets to false
	World();
	const bool fitted = strategic
		? (gKeptLevel != GAME.GetCurrentLevel() || gKeptMission != gMissionLifetime)
		: (gKeptMapLevel != GAME.GetCurrentLevel() || gKeptMapMission != gMissionLifetime);
	if (!fitted) SetView(strategic ? gKeptCentreX : gKeptMapCentreX,
						 strategic ? gKeptCentreY : gKeptMapCentreY,
						 strategic ? gKeptSpan : gKeptMapSpan);
	else FitView();
	Lay();		// the layout exists before the first frame draws it: a zoom or a pan in the same batch of messages as the open key works on it
	gMapLastNs = Ns(); // Reopening or leaving the live view starts a fresh pan interval.
	gMapPulseStartNs = (!strategic && gSelected < 0 && CommandableCount() > 0) ? Ns() : 0;
#ifdef CE_COMMANDER_TEST
	{
		CeCmdHash h;
		CeCmdWorldHash(&h);
		CeCmdNote("map open world %08x solid %08x things %u components %u time %08x", h.all, h.withoutComponents, h.things, h.components, h.eventTime);
		DumpWorld("open");
	}
#endif
    gStrategic = strategic;
    if (strategic && fitted) {
        // The first live view of a level opens on the battlefield the player commands, close enough to tell what things are (R7): the dry-land
        // commandable squad nearest the pilot's Battle Engine (within kMaxDrySnapDist so the camera never teleports across the whole map), or the
        // nearest dry friendly squad/structure when the pilot is over water, facing from that focus toward the enemy battle line.
        const float maxSnapSq = kMaxDrySnapDist * kMaxDrySnapDist;
        float fx = gViewX + gViewSpan * 0.5f, fy = gViewY + gViewSpan * 0.5f;
        CBattleEngine *engine = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL;
        const float ex = engine ? engine->GetPos().X : fx, ey = engine ? engine->GetPos().Y : fy;
        if (engine) { fx = ex; fy = ey; }
        float bestDry = maxSnapSq;
        bool pickedSquad = false;
        for (int i = 0; i < gCount; ++i) {
            if (!gSquads[i].commandable || gSquads[i].members <= 0) continue;
            if (!IsDryGroundPoint(gSquads[i].x, gSquads[i].y)) continue;
            const float d = (gSquads[i].x - ex) * (gSquads[i].x - ex) + (gSquads[i].y - ey) * (gSquads[i].y - ey);
            if (d <= bestDry) { bestDry = d; fx = gSquads[i].x; fy = gSquads[i].y; pickedSquad = true; }
        }
        if (!pickedSquad) {
            float bestAny = maxSnapSq;
            for (int i = 0; i < gCount; ++i) {
                if (!gSquads[i].commandable || gSquads[i].members <= 0) continue;
                const float d = (gSquads[i].x - ex) * (gSquads[i].x - ex) + (gSquads[i].y - ey) * (gSquads[i].y - ey);
                if (d <= bestAny) { bestAny = d; fx = gSquads[i].x; fy = gSquads[i].y; pickedSquad = true; }
            }
            if (!IsDryGroundPoint(fx, fy)) {
                float bestDryAlly = maxSnapSq;
                for (int i = 0; i < gCount; ++i) {
                    if (!gSquads[i].friendly || gSquads[i].members <= 0 || !IsDryGroundPoint(gSquads[i].x, gSquads[i].y)) continue;
                    const float d = (gSquads[i].x - ex) * (gSquads[i].x - ex) + (gSquads[i].y - ey) * (gSquads[i].y - ey);
                    if (d <= bestDryAlly) { bestDryAlly = d; fx = gSquads[i].x; fy = gSquads[i].y; pickedSquad = true; }
                }
                CeCmdStructureView structs[kCeMaxStructures];
                const int nStructs = CeCmdStructureList(structs, kCeMaxStructures);
                for (int i = 0; i < nStructs; ++i) {
                    if (!IsDryGroundPoint(structs[i].x, structs[i].y)) continue;
                    const float d = (structs[i].x - ex) * (structs[i].x - ex) + (structs[i].y - ey) * (structs[i].y - ey);
                    if (d <= bestDryAlly) { bestDryAlly = d; fx = structs[i].x; fy = structs[i].y; }
                }
            }
        }
        SetView(fx, fy, kLiveOpenSpan);
        const float focusX = gViewX + gViewSpan * 0.5f, focusY = gViewY + gViewSpan * 0.5f;
        gHasStrategicInitialYaw = ComputeStrategicInitialYaw(focusX, focusY, &gStrategicInitialYaw);
        gHasKeptYaw = false;
        gZoomTrip.on = false; gZoomBack = kLiveOpenSpan;
        CeCmdNote("map live focus %s %.1f %.1f", pickedSquad ? "squad" : engine ? "engine" : "view", fx, fy);
    }
    if (strategic) {
        const CeCommanderCameraResult result = gStrategicOwner.Enter(StrategicContext());
        if (result != CeCommanderCameraResult::Entered) {
            Close();
            if (fitted) { gKeptLevel = -1; gKeptMission = 0; gHasKeptYaw = false; gHasStrategicInitialYaw = false; }
            Note("The view could not open."); return;
        }
        gStrategicLastNs = Ns();
    }
}

// Keys and mouse buttons while the map is open. The mouse module reads a trap's return value (true: the button was taken).
bool Trap(WORD key, KeyEventType event)
{
	LivePointer pointer(true);	// during Win32 mouse dispatch, prefer the dispatched message's pointer
    // CE_STRATEGIC_TRAP_BEGIN
    if (gStrategic) return StrategicTrap(key, event);
    if (gOpen && key == DIK_V && event == KEY_EVENT_DOWN) {
        const bool repeat = gDown[key]; gDown[key] = true;
        if (!repeat) SwitchView(true);
        return true;
    }
    // CE_STRATEGIC_TRAP_END

	if (!gOpen || LT.GetKeytrap() != Trap) return false;
	if (event == kMouseDown && key <= 2)
	{
		const float px = float(MOUSE_X), py = float(MOUSE_Y);
		// the live view's orders and picking (ce_cmdsel.h's selection is the one both views order)
		const bool ctrl = gDown[DIK_LCONTROL] || gDown[DIK_RCONTROL];
		if (key == 0 && gArmed && OnMap(px, py)) { gArmed = false; Order(CE_CMD_ADVANCE, WorldX(px), WorldY(py)); }
		else if (key == 0)
		{
			const int hit = PickAt(px, py);
			const CeCmdSquad *s = ByOrdinal(hit);
			if (s && !s->commandable) Note(WhyText(s->why));
			else if (s && gShift) SelectToggle(hit);
			else if (s) SelectOnly(hit);
			else if (OnMap(px, py) && !gShift) SelectOnly(-1);
		}
		else if (key == 2 && OnMap(px, py))
		{
			gArmed = false;
			Order(ctrl ? CE_CMD_MOVE : CE_CMD_ADVANCE, WorldX(px), WorldY(py));
		}
		return true;
	}
	if (event == kMouseUp && (key == 3 || key == 4)) { ZoomAt(key == 3 ? 0.8f : 1.25f, float(MOUSE_X), float(MOUSE_Y)); return true; }
	if (event == kMouseUp) return true;		// a button's release
	if (event == KEY_EVENT_UP) { if (key < 256) gDown[key] = false; if (key == DIK_LSHIFT || key == DIK_RSHIFT) gShift = false; return true; }
	if (event != KEY_EVENT_DOWN || key >= 256) return true;
	if (key == DIK_LSHIFT || key == DIK_RSHIFT) { gShift = true; gDown[key] = true; return true; }
	if (gDown[key]) return true;
	gDown[key] = true;
	if (key == gCloseKey) { Close(); return true; }
	switch (key)
	{
	case DIK_ESCAPE:
		if (gArmed) { gArmed = false; Note("Advance cancelled."); }
		else if (gSelected >= 0) SelectOnly(-1);
		else { gEscClosed = true; Close(); }
		break;
	case DIK_TAB: Cycle(gShift ? -1 : 1); Reveal(gSelected); break;
	case DIK_Q: ZoomAt(1.25f, L.mapX + L.mapSide * 0.5f, L.mapY + L.mapSide * 0.5f); break;
	case DIK_E: ZoomAt(0.8f, L.mapX + L.mapSide * 0.5f, L.mapY + L.mapSide * 0.5f); break;
	case DIK_SPACE:
		if (CBattleEngine *engine = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL) SetView(engine->GetPos().X, engine->GetPos().Y, gViewSpan);
		break;
	case DIK_HOME: FitView(); break;
	case DIK_C:
		if (const CeCmdSquad *c = ByOrdinal(gSelected)) SetView(c->x, c->y, gViewSpan);
		break;
	case DIK_A:
		if (gDown[DIK_LCONTROL] || gDown[DIK_RCONTROL]) { gArmed = false; SelectAll(); }
		else if (ByOrdinal(gSelected)) { gArmed = true; Note("Advance: click the ground."); }
		else Note("Pick a squad first.");
		break;
	case DIK_H: Order(CE_CMD_HOLD, 0.f, 0.f); break;
	case DIK_X: Order(CE_CMD_HOLD, 0.f, 0.f); break;
	case DIK_B: gArmed = false; Order(CE_CMD_FALLBACK, 0.f, 0.f); break;
	case DIK_DELETE: gArmed = false; Order(CE_CMD_RELEASE, 0.f, 0.f); break;
	default:
		if (key >= DIK_1 && key <= DIK_0)
		{
			const bool ctrl = gDown[DIK_LCONTROL] || gDown[DIK_RCONTROL];
			gArmed = false;
			GroupKey(key == DIK_0 ? 0 : int(key - DIK_1) + 1, ctrl, gShift && !ctrl);
		}
		break;
	}
	return true;
}

void LogLayout()
{
	CeCmdNote("map layout window %.0f %.0f scale %.3f map %.0f %.0f %.0f k %.4f view %.1f %.1f %.1f", L.w, L.h, L.s, L.mapX, L.mapY, L.mapSide, L.k, gViewX, gViewY, gViewSpan);
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].friendly)
			CeCmdNote("map box %d %.0f %.0f %d %d why %d deploys %d %c %s", gSquads[i].ordinal, Px(gSquads[i].x), Py(gSquads[i].y), gSquads[i].members,
					  gSquads[i].commandable ? 1 : 0, gSquads[i].why, gSquads[i].deploys ? 1 : 0, gSquads[i].vehicles ? 'N' : 'R', gSquads[i].unit[0] ? gSquads[i].unit : "-");
}

#ifdef CE_COMMANDER_TEST
// ---- the order tape's ui verb -------------------------------------------------------------------------------------------------------------
// What the player does on the open map, done through the map's own trap with the pointer held exactly where the action needs it: a script cannot
// know beforehand where a squad's mark will be drawn, and the map can. The window point comes from the same view the picking uses.

// The window point of a world point on the open map; false when the map cannot say (no fresh view, or the point is off the screen).
bool UiPoint(float wx, float wy, float *px, float *py)
{
	if (!gStrategic) { *px = Px(wx); *py = Py(wy); return OnMap(*px, *py); }
	CeWorldViewSample view;
	CeViewPoint pixel;
	if (!StrategicViewRead(&view) || !StrategicPixel(view, wx, wy, &pixel) || !StrategicWorldArea(pixel.x, pixel.y)) return false;
	*px = pixel.x;
	*py = pixel.y;
	return true;
}

// One button press and release at a window point, as the mouse module would hand them to the trap.
void UiPress(int button, float px, float py)
{
	const int x = int(px + 0.5f), y = int(py + 0.5f);
	if (gStrategic) { gLiveX = x; gLiveY = y; gLiveForced = true; gLiveShown = true; }
	else { MOUSE_X = x; MOUSE_Y = y; }
	CeCmdNote("map pointer %d %d %d", button, x, y);
	Trap(WORD(button), kMouseDown);
	Trap(WORD(button), kMouseUp);
	gLiveForced = false;
}

void UiKey(WORD key)
{
	Trap(key, KEY_EVENT_DOWN);
	Trap(key, KEY_EVENT_UP);
}

// The left button down at one window point and up at another: a box on the live view.
void UiDrag(float x0, float y0, float x1, float y1)
{
	if (!gStrategic) return;
	gLiveX = int(x0 + 0.5f); gLiveY = int(y0 + 0.5f); gLiveForced = true;
	CeCmdNote("map pointer 0 %d %d", gLiveX, gLiveY);
	Trap(0, kMouseDown);
	gLiveX = int(x1 + 0.5f); gLiveY = int(y1 + 0.5f);
	CeCmdNote("map pointer 0 %d %d up", gLiveX, gLiveY);
	Trap(0, kMouseUp);
	gLiveForced = false;
}
#endif
}  // namespace ce_cmdmap

using namespace ce_cmdmap;

#ifdef CE_COMMANDER_TEST
void CeCmdTestUi(const char *word, const float *n, int count, char *said, unsigned room)
{
	if (!gOpen || LT.GetKeytrap() != Trap) { snprintf(said, room, "refused: the map is not open"); return; }
	Lay();
	Refresh();
	float px = 0, py = 0;
	if (!strcmp(word, "marks"))
	{
		CeWorldViewSample view;
		if (!StrategicViewRead(&view)) { snprintf(said, room, "refused: no fresh view"); return; }
		unsigned count;
		const CeCmdViewUnitMark *marks = CeCmdViewUnitMarks(count);
		for (unsigned i = 0; i < count; ++i) {
			const CeCmdViewUnitMark &m = marks[i];
			const CeCmdSquad *s = ByOrdinal(m.squad);
			if (s && StrategicWorldArea(m.x, m.y))
				CeCmdNote("map unit-mark %d %.1f %.1f %.1f %d", m.squad, m.x, m.y, m.radius, int(s->commandable));
		}
		snprintf(said, room, "read %u drawn members", count);
		return;
	}
	if (!strcmp(word, "click") || !strcmp(word, "shiftclick"))
	{
		const CeCmdSquad *s = count >= 1 ? ByOrdinal(int(n[0])) : NULL;
		if (!s) { snprintf(said, room, "refused: no such squad"); return; }
		if (!UiPoint(s->x, s->y, &px, &py)) { snprintf(said, room, "refused: the squad is not on the screen"); return; }
		const bool shift = word[0] == 's';
		if (shift) { gDown[DIK_LSHIFT] = true; gShift = true; }
		UiPress(0, px, py);
		if (shift) { gDown[DIK_LSHIFT] = false; gShift = false; }
	}
	else if (!strcmp(word, "order") || !strcmp(word, "advance") || !strcmp(word, "move"))
	{
		if (count < 2) { snprintf(said, room, "refused: arguments"); return; }
		if (!UiPoint(n[0], n[1], &px, &py)) { snprintf(said, room, "refused: the point is not on the screen"); return; }
		if (word[0] == 'a') { UiKey(DIK_A); UiPress(0, px, py); }
		else if (word[0] == 'm') { gDown[DIK_LCONTROL] = true; UiPress(2, px, py); gDown[DIK_LCONTROL] = false; }	// Ctrl and a right click
		else UiPress(2, px, py);
	}
	else if (!strcmp(word, "box"))
	{
		// Two world corners; the box is dragged between the window points they are drawn at.
		float qx = 0, qy = 0;
		if (count < 4) { snprintf(said, room, "refused: arguments"); return; }
		if (!UiPoint(n[0], n[1], &px, &py) || !UiPoint(n[2], n[3], &qx, &qy)) { snprintf(said, room, "refused: the box is not on the screen"); return; }
		UiDrag(px, py, qx, qy);
		snprintf(said, room, "ok at %d %d to %d %d", int(px + 0.5f), int(py + 0.5f), int(qx + 0.5f), int(qy + 0.5f));
		return;
	}
	else if (!strcmp(word, "at"))
	{
		if (count < 3 || n[2] < 0 || n[2] > 2) { snprintf(said, room, "refused: arguments"); return; }
		px = n[0];
		py = n[1];
		UiPress(int(n[2]), px, py);
	}
	else { snprintf(said, room, "refused: no such action"); return; }
	snprintf(said, room, "ok at %d %d", int(px + 0.5f), int(py + 0.5f));
}
#endif

static bool gCockpitPass = false;

extern "C" bool PortCeWorldViewCaptureSuspended()
{
    return gCockpitPass;
}

CCamera* PortCeCmdRenderCamera(CCamera* camera, CPlayer* player)
{
    if (gCockpitPass) return camera;
    if (!gOpen && gNativeReturning) {
        CCamera* returning = NativeReturnPresentation(camera, player);
        if (returning) return returning;
    }
#ifdef CE_COMMANDER_TEST
    if(camera!=gStrategicOriginal || !gOpen || !gStrategic || !gStrategicRender || !gStrategicOwner.Active()) return camera;
#else
    if(camera!=gStrategicOriginal || !gOpen || !gStrategic || !gStrategicRender || !gStrategicOwner.Active() || player!=GAME.GetPlayer(0)) return camera;
#endif
    LivePointer pointer;
    if(!StrategicFrameCamera()) return camera;
    return NativeStrategicPresentation(camera);
}

uint64_t PortCeCmdWorldViewToken()
{
    return gOpen && gStrategic && gStrategicRender &&
        gStrategicOwner.Active() ? gStrategicViewSession : 0;
}

bool PortCeCmdSuppressFlightHud()
{
    return false;
}

bool PortCeCmdHideCockpit()
{
    return !gCockpitPass && (PortCeCmdWorldViewToken() != 0 || NativeReturnEligible());
}

// ---- Drawing that leaves the battle alone ----------------------------------------------------------------------------------------------------
// In the original, drawing writes simulation state: CComponent::RefreshCachedTransform updates a component's cached position and orientation from
// its parent's mesh at most once a render frame, drawing rebuilds mesh pose caches and advances motion-controller poses, and SHADOWS picks the
// nearest units to the drawing camera so the next frame's SHADOWS.RenderTextures refreshes those units. While the Commander view is open or easing
// back to the cockpit, draw the cockpit's own pass first (suspending world-view snapshot capture so the displayed Commander snapshot stays intact)
// so every simulation-facing render side-effect runs identically to ordinary play, then clear colour and depth and draw the Commander view's pass
// last inside the render fence (components, motion controllers, mesh pose caches and shadow manager saved and restored, with the battle marked
// paused so once-a-frame battle side-effects do not double-run).
bool PortCeCmdRenderWorld(int viewpoint)
{
    static bool inside = false;
    if (inside || gMirrorPass || viewpoint != 0 || (PortCeCmdWorldViewToken() == 0 && !NativeReturnEligible())) return false;
    CPlayer* player = GAME.GetPlayer(0);
    CCamera* cockpit = GAME.GetCamera(0);
    if (!player || !cockpit) return false;
    inside = true;
    CViewport viewport = *ENGINE.GetViewportForViewpoint(0);
    gCockpitPass = true;
    ENGINE.SetViewpoint(0, cockpit, &viewport, player);
    ENGINE.Render(0);
    gCockpitPass = false;
    if (CeRenderFenceSave()) {
        LT.D3D_Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x00607080, 1.0f, 0L);
        ENGINE.SetViewpoint(0, cockpit, &viewport, player);
        const BOOL paused = GAME.*GameAccess::PauseField();
        GAME.*GameAccess::PauseField() = TRUE;
        ENGINE.Render(0);
        GAME.*GameAccess::PauseField() = paused;
        CeRenderFenceRestore();
    } else {
        CeWorldViewInvalidate(CeWorldViewOwner::Commander);
    }
    inside = false;
    return true;
}

// Whether the map is open (or is opening: the pointer ShutdownMouse starts it from is a window pixel too): while it is, the pointer stays in window pixels (the map reads them), not the virtual screen's that
// the game's in-game menus use (widescreen.cpp).
bool PortCeCmdMapOpen() { return gOpen || gOpening; }

// The paused map's window on the world (lower-left corner and span), for the frame-feel log (feel.h) at each Present: reads fields only. 0 when the map is
// not the paused one.
extern "C" int CeCmdFeelView(float *out)
{
	if (!gOpen || gStrategic) return 0;
	out[0] = gViewX; out[1] = gViewY; out[2] = gViewSpan;
	return 1;
}

// ---- the hooks (patch 0162) ----------------------------------------------------------------------------------------------------------

// The end of the CE key chain in the window procedure (ltshell.cpp), after photo mode's and the console's keys and before the key trap: the open key, in a level
// where the map may open; it stands aside for any key trap that is installed (the console typing, the pause menu).
bool PilotUp();		// below, with the match's frame

bool PortCeCmdKey(unsigned key, bool repeat)
{
	if (key == DIK_ESCAPE && gEscClosed)	// the press that closed the map was the map's; its auto-repeats are too, until a fresh press (the key-down message's repeat flag is clear)
	{
		if (!repeat) gEscClosed = false;
		else if (!LT.GetKeytrap()) return true;
	}
	if (LT.GetKeytrap() || !CeCmdMapOn() || key != OpenKey() || PortCeActionConflict(CeControlAction::Commander, (int)key)) return false;
	if (CePlayUnitOwnsPilot() && NoteMay())
	{
		if (!repeat) Note("Return to your Battle Engine to command.");
		// Commander stays closed; this key can be bound to a unit action.
		return false;
	}
	// In a match, while the commander's Battle Engine is down, the key answers: it asks for the view when the engine is back, or stops asking (ce_cmdrules.h).
	if (CeCmdMatch() && GAME.GetGameState() == GAME_STATE_PLAYING && NoteMay() && !PilotUp())
	{
		if (!repeat && CeCmdReopenKey(gReopen, true, PilotUp()))
		{
			Note(gReopen ? "The view opens when your Battle Engine is back." : "The view stays closed.");
			CeCmdNote("map reopen ask %d", gReopen ? 1 : 0);
		}
		return true;
	}
	if (NotYet())
	{
		if (!repeat) { Note("The battle has not started yet."); gNoteNotYet = true; }
		return true;
	}
	if (!Allowed()) return false;
	if (repeat) return true;
	Open(true);
	if (gOpen && !gToldInFight) { gToldInFight = true; Note("Your Battle Engine is still in the fight."); }		// the one line of guidance, on the level's first open
	return true;
}

#ifdef CE_COMMANDER_TEST
// Two proof-run controls for the frozen-state check, both logged as `map hashat`: BEA_PORT_COMMANDER_HASHAT=N[,M...] logs the world's hash at those Presents
// (a world that runs differs, a paused one does not), and BEA_PORT_COMMANDER_PAUSEAT=N,M pauses the game as the map does, with no map, from Present N to
// Present M (what a bare pause leaves alone).
static void HashAt(const char *what, unsigned present)
{
	CeCmdHash h;
	CeCmdWorldHash(&h);
	CeCmdNote("map hashat %u %s world %08x solid %08x things %u components %u time %08x paused %d", present, what, h.all, h.withoutComponents, h.things,
			  h.components, h.eventTime, GAME.IsPaused() ? 1 : 0);
}

static void TestFrame()
{
	if (!CeCmdMapOn() || GAME.GetGameState() != GAME_STATE_PLAYING) return;
	static const char *at = getenv("BEA_PORT_COMMANDER_HASHAT");
	static const char *pause = getenv("BEA_PORT_COMMANDER_PAUSEAT");
	static bool paused;
	const unsigned present = PortPresentCount();
	if (at && *at)
	{
		const unsigned want = (unsigned)strtoul(at, NULL, 10);
		if (want && present >= want)
		{
			HashAt("probe", present);
			const char *comma = strchr(at, ',');
			at = comma ? comma + 1 : "";
		}
	}
	if (pause && *pause)
	{
		const unsigned from = (unsigned)strtoul(pause, NULL, 10), to = (unsigned)strtoul(strchr(pause, ',') ? strchr(pause, ',') + 1 : "0", NULL, 10);
		if (!paused && from && present >= from && present < to && !gOpen && !GAME.IsPaused())
		{
			GAME.Pause();
			paused = GAME.IsPaused() != FALSE;
			HashAt("pause", present);
		}
		else if (paused && present >= to)
		{
			HashAt("unpause", present);
			GAME.*GameAccess::PauseField() = FALSE;
			paused = false;
			pause = "";
		}
	}
}
#endif

// A Commander match, once an update (from PortCeCmdFrame): how the battle stands while the live view is open, and the view again after the commander's
// Battle Engine is back in the field (a versus level gives unlimited lives) when it closed because the engine went down. It opens only where the open
// key could open it and nothing else holds the keys (the pause menu, the console).
bool PilotUp()
{
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
	return engine && engine->GetLife() > 0.f && !engine->IsDying();
}

bool gLiveLast;			// the live view was open at the end of the last update
void MatchFrame()
{
	if (!CeCmdMapOn()) return;		// the Commander is off: nothing here runs
	const bool match = CeCmdMatch() && GAME.GetGameState() == GAME_STATE_PLAYING;
	// the view's return after the engine went down (ce_cmdrules.h: CeCmdReopenStep decides; this does what it says)
	const bool up = PilotUp();
	switch (CeCmdReopenStep(gReopen, gLiveLast, gOpen, match, up, gPlayerClosed, !gOpen && up && !LT.GetKeytrap() && Allowed()))
	{
	case CE_REOPEN_WAIT:
		Note("Your Battle Engine is down. The view comes back with it.");
		CeCmdNote("map reopen wait");
		break;
	case CE_REOPEN_OPEN:
		Open(true);
		if (gOpen) { Note("Your Battle Engine is back in the field."); CeCmdNote("map reopen"); }
		break;
	default: break;
	}
	if (gOpen && gStrategic && GAME.GetGameState() == GAME_STATE_PLAYING)
	{
		CeCmdMatchRead(&gMatch);
		if (match)
		{
			static unsigned updates;
			static const char *const said[] = {"", "A building of your base is down.", "Your Battle Engine is badly hurt. Esc takes you back.",
											   "Your base is under attack.", "Your Battle Engine is hurt."};
			const int alert = CeCmdAlertStep(gAlert, gMatch.buildings[0], gMatch.baseLife, gMatch.life, gMatch.lifeFull, ++updates);	// the quiet time is the rule's
			if (alert > CE_ALERT_NONE && alert <= CE_ALERT_ENGINE_HURT) { Note(said[alert]); CeCmdNote("map alert %d", alert); }
		}
		else { CeCmdAlertReset(gAlert); }
	}
	else { gMatch = CeCmdMatchState{}; CeCmdAlertReset(gAlert); }
	gLiveLast = gOpen && gStrategic;
}

// Between frames (CGame::MainLoop): the map closes where it is no longer allowed.
void PortCeCmdFrame()
{
	LivePointer pointer;	// the camera's update reads the pointer (a grabbed view follows it)
    if (gOpen && gStrategic) { UnitPointerObserve(); StrategicFrame(); }
	if (gOpen && (!Allowed() || LT.GetKeytrap() != Trap)) Close();
	if (!gOpen && gDeferredMapUnpause && !LT.GetKeytrap())
	{
		gDeferredMapUnpause = false;
		const bool menuOpen = GAMEINTERFACE.IsMenuUp() || (GAME.GetPauseMenu() && GAME.GetPauseMenu()->mActive);
		if (!menuOpen && GAME.IsPaused())
		{
			GAME.*GameAccess::PauseField() = FALSE;
			InitMouse();
		}
	}
	MatchFrame();
#ifdef CE_COMMANDER_TEST
	TestFrame();
	// Nothing of the view's is left once it has closed (the isolation proof's toggle and rapid arms read it). Every close is judged at the first
	// frame the view is shut ("now": the cockpit's camera is the game's, no view token or key trap is held, and the cockpit and HUD are shown
	// unless the eased return to the cockpit that a close begins is still running); a close that stays shut is judged again thirty frames on
	// ("settled": the return has finished too). The settled note is skipped when the pilot has handed over to a taken unit in the meantime.
	{
		static bool wasOpen = false;
		static CCamera* openedFrom = NULL;
		static int sinceClose = -1;
		++gTestFrameCount;
		if (gOpen && !wasOpen) { openedFrom = GAME.GetCurrentCamera(0); sinceClose = -1; }
		const char* when = NULL;
		if (!gOpen && wasOpen) { sinceClose = 0; when = "now"; }
		else if (!gOpen && sinceClose >= 0 && ++sinceClose == 30) { when = CePlayUnitOwnsPilot() ? NULL : "settled"; sinceClose = -1; }
		wasOpen = gOpen;
		if (when)
			CeCmdNote("map closed %s camera %d cockpit %d token %d keytrap %d squads %d units %d returning %d", when,
					  GAME.GetCurrentCamera(0) == openedFrom ? 1 : 0, PortCeCmdHideCockpit() ? 0 : 1, PortCeCmdWorldViewToken() == 0 ? 0 : 1,
					  LT.GetKeytrap() == Trap ? 1 : 0, gSel.n, gUnitUi.SelectionCount(), gNativeReturning ? 1 : 0);
	}
#endif
}

void CeCommanderLevelEnd();

// The level is ending (CGame::ShutdownRestartLoop): put back what opening changed.
void PortCeCmdLevelEnd()
{
    const bool restarting = (gLevelEndQuit == QT_RESTART_LEVEL);
    gLevelEndQuit = QT_NONE;
    CeCmdVoiceStop();
    FreeTerrainTexture();
    CeFactoryReset();
    gUnitUi.Reset();
    memset(gUnitGroupSaved, 0, sizeof(gUnitGroupSaved));
    gUnitHiddenCount = 0;
    gHudFollowSquad = -1;
    gPatrolArmed = false;
    gRallyArmed = false;
    gMinimapDragging = false;
    gMinimapTerrainLevel = -1;
    gMinimapTerrainHash = 0;
    gHoverHostile = kCeEntityHandleInvalid;
    gHostileCount = 0;
    gStructFocusHandle = kCeEntityHandleInvalid;
    gObservedPilotHandle = kCeEntityHandleInvalid;
    gActiveNoticeRectValid = false;
    gActiveHelpRectValid = false;
    CeCmdUnitOrdersWorldEnd();
    CeCommanderLevelEnd();
    CePlayUnitLevelEnd();
    gStrategicOwner.Reset();
	Close();
    gSinkOnPad1 = false;
    gDeferredMapUnpause = false;
    CancelNativeReturn();
    gNativePresented = false;
    gNativeEntering = false;
	CeCmdMatchLevelEnd(restarting);	// a Commander match gives the screen back as it found it (keeping -level latched on retry)
	gKeptLevel = -1;
	gKeptMapLevel = -1;
	gKeptMission = 0;
	gKeptMapMission = 0;
	gHasKeptYaw = false;
	gHasStrategicInitialYaw = false;
	gMapPulseStartNs = 0;
	gSelected = -1;
	gSelectedHandle = kCeEntityHandleInvalid;
	CeSelClear(gSel);
	memset(gSelHandles, 0, sizeof(gSelHandles));
	CeGroupsClear(gGroups);
	memset(gGroupHandles, 0, sizeof(gGroupHandles));
	gFocusTrip.squad = -1;
	gFocusTrip.squadHandle = kCeEntityHandleInvalid;
	gReopen = false;
	gLiveLast = false;
	gToldInFight = false;
	gMatch.match = false;
	gNote[0] = 0;
    AdvanceCameraLifetime(gMissionLifetime);
    gObservedPlayer = NULL; gObservedPilot = NULL; gObservedCamera = NULL;
}

void PortCeCmdLevelEnd(int quit)
{
	gLevelEndQuit = quit;
	PortCeCmdLevelEnd();
}

// After the console and the photo note (CDXEngine::PostRender): the map when it is open, else the note that says why it did not open.
void PortCeCmdRender()
{
#ifdef CE_COMMANDER_TEST
	// Frame periods by the processor's own clock (never the game's), apart for frames of the live view and for the level's other frames: a proof
	// run made without the frame sleep reads the cost of the open view from them (the map's close note).
	{
		static unsigned long long last = 0;
		const unsigned long long now = PortClockRawNs();
		const bool playing = Allowed();
		if (last && playing) { const int live = gOpen && gStrategic ? 1 : 0; gPeriodNs[live] += now - last; ++gPeriods[live]; }
		last = playing ? now : 0;
	}
#endif
	// The paused map's terrain texture lives only while the map is open.
	if (!gOpen) FreeTerrainTexture();
	static bool viewSwitchRead = false;
	if (!viewSwitchRead)
	{
		viewSwitchRead = true;
		const char *mode = getenv("BEA_PORT_COMMANDER_VIEW");
		gStrategicTickOnly = mode && !strcmp(mode, "ticks");
		gStrategicMessageKeys = mode && (!strcmp(mode, "ticks") || !strcmp(mode, "messages"));
	}
	LivePointer pointer;	// the live frame's hover and its drawn pointer
    // CE_STRATEGIC_RENDER_BEGIN
    if (gOpen && gStrategic) {
        if (!Allowed() || !gStrategicOwner.Active()) { Close(); return; }
#ifdef CE_COMMANDER_TEST
        // The test build's footprint audit: the game's heaps and data copied before the view's own work of this frame (its camera's step when the
        // frame's render did not take it, its overlay) and compared after it (ce_cmdview_audit.cpp; BEA_PORT_COMMANDER_AUDIT=1). The isolation proof's
        // control (BEA_PORT_COMMANDER_CONTROL=1) changes the battle once, on purpose, while the view is open: the pilot's Battle Engine moved a hundredth
        // of a unit, so the comparison is shown to see a view that changes the battle.
        CeCmdViewAuditBefore();
        {
            static int control = -1;
            static bool controlled = false;
            if (control < 0) control = getenv("BEA_PORT_COMMANDER_CONTROL") ? 1 : 0;
            CBattleEngine *engine = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL;
            if (control && !controlled && engine) { FVector moved = engine->GetPos(); moved.X += 0.01f; engine->SetPos(moved); controlled = true; }
        }
#endif
        Lay();
        const CGenericCamera* camera = StrategicFrameCamera();
        CeWorldViewSample view;
        if (camera && StrategicPictureBegin(*camera, &view)) {
            StrategicViewSet(view);
            DrawStrategicHints();
            StrategicPictureEnd();
#ifdef CE_COMMANDER_TEST
            CeCmdViewCountFrame();		// a frame of the native picture: the isolation proof's evidence that the view was open
#endif
        } else StrategicViewInvalidate();
#ifdef CE_COMMANDER_TEST
        CeCmdViewAuditAfter();
#endif
        return;
    }
    // CE_STRATEGIC_RENDER_END

	if (gNoteNotYet && !NotYet()) { gNote[0] = 0; gNoteNotYet = false; }	// the battle has started: the note that it had not is stale
	if (!gOpen && !(gNote[0] && PortPresentCount() < gNoteUntil)) return;
	// the note that the battle has not started is drawn before the level can host the map, and the cockpit's notes while the Battle Engine is down
	if (!Allowed() && !(!gOpen && ((NotYet() && DrawingReady()) || NoteMay()))) { Close(); return; }
	Lay();
	BeginDraw();
	if (!gOpen)
	{
		// The note on the cockpit: the message box's panel and edge, above the HUD's message bar (whose top is about 89 units above the foot of the screen).
		const float w = TextWidth(gNote, L.s), pad = 8.f * L.s, x = floorf((L.w - w) * 0.5f), y = L.h - 89.f * L.s - LineHeight() - pad;
		const float edge = floorf(2.f * L.s) > 1.f ? floorf(2.f * L.s) : 1.f;
		Box(x - pad, y - pad, w + 2.f * pad, LineHeight() + 2.f * pad, kPanel);
		Outline(x - pad, y - pad, w + 2.f * pad, LineHeight() + 2.f * pad, edge, kEdge);
		Text(x, y, 0xffffffff, gNote);
		EndDraw();
		return;
	}
#ifdef CE_COMMANDER_TEST
	const std::uint64_t began = Ns();
#endif
	Refresh();
	// CE_MAP_PAN_BEGIN
	PanMapFrame();
	// CE_MAP_PAN_END
	gHover = OnMap(float(MOUSE_X), float(MOUSE_Y)) ? PickAt(float(MOUSE_X), float(MOUSE_Y)) : -1;
	if (!gLayoutLogged) { LogLayout(); gLayoutLogged = true; }
	if (gTerrainDirty) BuildTerrain();
	Box(0.f, 0.f, L.w, L.h, 0xfa0a1018);
	char title[64];
	snprintf(title, sizeof(title), "Commander   Paused");
	Text(12.f * L.s, 8.f * L.s, kText, title, L.w * 0.42f);
	DrawTerrain();
	DrawGrid();
	DrawSquads();
	DrawPanel();
	DrawLegend();
	DrawHints();
	DrawNote();
	DrawCursor();
	EndDraw();
#ifdef CE_COMMANDER_TEST
	const double took = SecondsBetween(began, Ns()) * 1000.0;
	++gFrames;
	gMsTotal += took;
	if (took > gMsMax) gMsMax = took;
#endif
}

bool CeCmdUnitOrdersEligible() {
    return Eligible() && GAME.GetGameState() == GAME_STATE_PLAYING;
}

#endif
