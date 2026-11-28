// SPDX-License-Identifier: GPL-3.0-only
// Play as a unit: an option that hands the local player's controls to a friendly ground tank the player chooses.
//
// The player looks at one of their side's units and presses the take key (E, read every frame from the platform's record of the keyboard, edge by edge, only while the
// level plays unpaused with no menu, console or map holding the keys): the unit nearest the middle of the view within reach that a class accepts is taken
// (CePlayUnitAtScreen, CePlayUnitChoose in ce_playunit_rules.h). A refused press plays the cancel cue and says why in one sentence (CePlayUnitRefusalSentence); a take
// plays the select cue and names the unit and the way back in the HUD's message capsule (ce_playunit_hud.cpp). Morph returns, E while driving takes the unit in the middle
// of the driven unit's view instead, and E again after a return takes another: there is no limit for a level. Nothing is taken without a press.
//
// The original wires the player to the Battle Engine in one place: CPlayer::ReceiveButtonAction turns every BUTTON_MECH_* action into a call on the engine. Everything above
// it is generic: the controller keeps a stack of IController objects, sends each button action to the one on top (CController::SendButtonAction), and CGame pushes and pops
// that stack for the pause menu, the free camera and the commander map. This module takes the same road: a small IController (the driver) goes on the stack with
// CController::SetToControl, receives the player's actions, and drives the tank through what every other unit is driven through, an AI state and a guide:
//
// - the tank's own AI is switched off (AI_OFF) and the tank leaves its squad (the squad would send it back to its place and its own AI would pick targets and steer; a unit with
//   no squad and its AI off keeps the destination it is given, as commander's Move order relies on);
// - forward sends it to a point ahead of it along its heading, turned by the steering, with the guide's go-to-point (CUnit::GoToPoint), again every few ticks while the player
//   keeps driving; releasing the key sends it to where it stands;
// - held fire aims at the ground point under the middle of the view and fires through the unit's own aim, arm and discharge calls with no target (free fire, "free fire" below; the class
//   table in ce_playunit_rules.h says which classes have it); where free fire is not allowed, or the class has none, it calls the stock ground vehicle AI's targeting/aim/arm/fire
//   handler as the first experiment did; either way the movement AI stays off and the driver retains the guide orders;
// - the Battle Engine stays where it is, powered down (CBattleEngine::Deactivate) so it takes no input; it is still a target;
// - the view uses CThing3rdPersonCamera on the tank, owned by the game's camera slot; the player's preferred control view is recreated when the tank is let go. The slot's camera must be the game's: a camera substituted only where the viewpoint
//   is set (CEngine::SetViewpoint) draws the sky and the distant islands but none of the terrain or units near it (PARITY.md, "Play as a unit"). The game's camera is an input
//   of the simulation (units near it think more often), so the battle runs a little differently while a tank is driven than without. The frame is drawn from another camera, made
//   in the render hook (PortCePlayUnitRenderCamera) from the game's: carried to the unit's displayed pose and hung from the unit's displayed position with its tilt and offset
//   settled over about a fifth of a second (ce_playunit_view.h), which spreads what uneven ground does to the game's camera in each update. The game's own camera is not changed;
// - everything the driver does not use goes on to the player: pause, help, skip, the console and the menus work as before.
// Hand-back rejoins the same surviving compatible squad through its native membership operation and adopts its current AI state. A newer side, squad or AI owner wins; a missing squad gets an independent hold with the prior AI state.
// Morph hands the controls back. Enabling the free camera also leaves possession (use F again, with its cheat enabled, for ordinary free camera). Death, an external view, and level end relinquish control too.
// A cutscene or remote view may borrow the tank camera; cleanup waits for that view to return or destroy it. New possession is refused meanwhile.
//
// It is part of every CE build and off unless ce.ini says play_unit=1 under [Experimental], or the older play_unit=tank (CePlayUnitAllowed, ce_playunit_rules.h): never under a replay, a recording, probes, a virtual
// clock, a test pilot or a network game (the variables below), in a demo or a multiplayer level, while the Commander view owns the controls, or with a second player. The opted-in firing handler
// can use the game's RNG. The module writes no career/options and directly allocates only a game-owned camera: its driver is built once in static memory and never destroyed, so the
// controller stack can hold it until the process ends.
//
// A test build (-DCE_PLAYUNIT_TEST, build.py --play-unit-test) adds the proof switch (BEA_PORT_PLAYUNIT_PROOF=1 lets the option run under the virtual clock, a tape, probes or a
// recording, as photo mode's and commander's proof switches do), a probe file (BEA_PORT_PLAYUNIT_PROBE=PATH, one line a tick, also when the option is off, so that a run that
// drives can be set beside one that does not), god mode for the Battle Engine (BEA_PORT_PLAYUNIT_GOD=1) and a control (BEA_PORT_PLAYUNIT_KEEPAI=1 leaves the tank's AI and squad
// as they are, to show what drives it then) BEA_PORT_PLAYUNIT_KILL=N, which takes the driven unit's life and starts its death at tick N, and BEA_PORT_PLAYUNIT_FIRE=A,B, which has the driver fire from tick A up to tick B. The probe's lines:
//   # ...                                                                                  notes: the level, the units found, why a take-over did not happen
//   U thing class name behaviour types friendly squad-class scripted spawned objective deploys armed x y z   a friendly unit the option looked at (once, at the first look)
//   P tick present thing x y z fx fy life ai-state in-squad guide-x guide-y moving forward turn fire own-rounds reasserts engine-x engine-y engine-up engine-state engine-grounded rounds
//        the unit the option drives (or would drive: mode O) and the Battle Engine, every tick; mode D when the controls are the tank's, O when the option only observes
//   A tick button value                                                                    a button action the driver received
//   E tick what                                                                            an event: start, release and why, a squad's detach
#ifdef CE_VERSION
#define GROUNDATTACK_FULL

#include "common.h"
#include "game.h"
#include "world.h"
#include "Line.h"
#ifdef CE_PLAYUNIT_TEST
#include "UnitAI.h"
#endif
#include "round.h"
#include "SpawnerThng.h"
#include "squad.h"
#include "unit.h"
#include "component.h"
#include "map.h"
#include "thing.h"
#include "mesh.h"
#include "rtmesh.h"
#include "meshrenderer.h"
#include "ce_entity_handles.h"
#include "ce_sandbox_telemetry.h"
#include "renderqueue.h"
#include "player.h"
#include "BattleEngine.h"
#include "Controller.h"
#include "Guide.h"
#include "Career.h"
#include "MessageBox.h"
#include "Camera.h"
#include "DXEngine.h"
#include "viewport.h"
#define DXCOMPASS_CPP	// CDXCompass::Render: draws both rings and CCompass's markers, as Hud.cpp calls it
#include "Compass.h"
#undef DXCOMPASS_CPP
#include "frontend.h"
#include "ltshell.h"
#include "Hud.h"
#include "SpriteRenderer.h"
#include "renderinfo.h"
#include "Texture.h"
#include "CLIParams.h"
#include "WorldPhysicsManager.h"
#include "eventmanager.h"
#include "ce_playunit.h"
#include "hud_scale.h"
#include "ce_cmdorders.h"
#include "ce_cmdproduction.h"
#include "ce_playunit_rules.h"
#include "ce_playunit_tactics.h"
#include "ce_dodge_binding.h"
#include "ce_playunit_infantry.h"
#include "ce_playunit_view.h"
#include "ce_playunit_look.h"
#include "ce_playunit_camera.h"
#include "ce_playunit_hud.h"
#include "ce_playunit_textures.h"
#include "ce_commander.h"
#include "ce_hooks.h"
#include "../platform/common/portlog.h"
#include "../platform/common/feel.h"

extern "C" bool PortCeMuseumVisitActive(void) __attribute__((weak));
extern "C" bool PortCeSandboxSquadCommandable(const void *squad) __attribute__((weak));
extern "C" bool PortCeSanctuaryFire(bool release, float value) __attribute__((weak));
extern "C" bool PortCeTestBenchActive(void) __attribute__((weak));
bool CePlayUnitSlotsIsLeased(const CUnit *u) __attribute__((weak));
void CePlayUnitSlotsReleaseUnit(CUnit *u) __attribute__((weak));

#include <d3dx9.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern "C" int PortCeRecordFeaturesAllowed(void) __attribute__((weak));

#ifdef CE_PLAYUNIT_TEST
// The probe is the test build's own file, written where the caller asks: the C library's fopen, not the game's (port.h sends game files' fopen through the path layer, which
// refuses absolute paths).
#undef fopen
#endif

extern "C" int CE_SettingIs(const char *key, const char *value);		// ce.cpp: the ce.ini line
extern float gMouseSensitivity;											// Controller.cpp: the options' mouse sensitivity
bool PortCeExperimental(const char *mode);	// ce.cpp: the ce.ini [Experimental] lines, each read once
#if !defined(_WIN32)
extern "C" { extern char **environ; }
#endif
extern "C" int CE_BootRequested(void) __attribute__((weak));			// the network boot boundary (absent from a build without the network)
extern "C" int CE_LockstepRequested(void) __attribute__((weak));
extern "C" int CE_SessionActive(void) __attribute__((weak));
bool PortCeNetActive() __attribute__((weak));
extern "C" unsigned PortPresentCount(void);								// d3d9hooks.cpp
bool PortClockVirtual();												// clock.cpp: a virtual clock (a replay, a recording, probes, or a test build's proof run)
unsigned long long PortClockRawNs();									// clock.cpp: the operating system's monotonic clock in nanoseconds
bool PortCeLayer();
bool PortRecording();
bool PortCeOneScreenMatch();											// ce_cmdmatch.cpp: solo Commander/Versus match on one screen
bool CeCmdMatch();														// ce_cmdmatch.cpp: true already during level load for solo Versus/Commander matches
bool PortCePhotoOn();													// ce_photo.cpp: photo mode hides the HUD
bool PortCePhotoSavedNext();											// ce_photo.cpp: the next frame is saved as a picture
extern "C" int PortKeyHeldNow(unsigned dik);							// window.cpp: 1 a key is held, 0 it is not, -1 the platform cannot say
int PortCeGamepadEdge(int pad, int button, bool release);				// ce_gamepad.cpp
int PortCeGamepadOn(int pad, int button);								// ce_gamepad.cpp
bool PortCeGamepadIsStick(int pad);										// ce_gamepad.cpp
int PortCeGamepadInputs(int id, int pad, SControlInput *out);			// ce_gamepad.cpp

namespace
{
uint64_t gSelectionWorld = 1;
void SelectionWorldEnded()
{
    if (++gSelectionWorld == 0) ++gSelectionWorld;
}

const char *const kFenced[] = {"BEA_PORT_CLOCK", "BEA_PORT_TAPE", "BEA_PORT_PROBES", "BEA_PORT_RECORD",
							   "BEA_PORT_PILOT", "BEA_PORT_AUTOPILOT", "BEA_NET_HOST", "BEA_NET_JOIN"};

#ifdef CE_PLAYUNIT_TEST
const unsigned kFirstLook = 5;			// ticks of play before the census and the observing probe's first look (the level has settled)
const unsigned kLookEvery = 30;			// ticks between the observing probe's looks while there is none
const unsigned kMaxLooks = 20;			// looks before the observing probe gives up for the level
#endif

// The take key: E, polled every frame from the platform's own record of the keyboard (the game binds nothing to it by default; where the player has bound it to one of
// the game's controls the take key is off, so that it never does two things).
unsigned TakeKey() { return (unsigned)PortCeActionKey(CeControlAction::TakeUnit); }

// How the driven class is driven (ce_playunit_rules.h: the table of classes, the tank's the only row that is on), and what the reticle says of the held fire.
const CePlayUnitLaw *gLaw;
int gFireState = CE_PLAYUNIT_FIRE_NONE;
FVector gAimPoint;
static bool gAimValid = false;						// the point the gun is turned toward: the weapon's aim call reads it where it stands

bool gConfigured, gWanted, gProof;
bool gBackPending;						// the unit was given back while another view held the screen: say so when the player's own view is back
bool gDriving;							// the controls are the tank's
bool gControllerPending;			// a menu may temporarily sit above the inactive driver
int gLevel = -1;
unsigned gTick;							// updates of this level in which it was playing and not paused
#ifdef CE_PLAYUNIT_TEST
unsigned gLooks, gNextLook;
CUnit *gFootObservedUnit;
CGuide *gFootObservedGuide;
CSquad *gFootObservedSquad;
bool gObserveDone;						// the observing probe found nothing to follow and stopped looking for this level
#endif
CePlayUnitKey gTakeKey;					// the take key as the frames saw it
bool gTakePressed;						// a press of the take key that the next tick answers
CePlayUnitKey gViewToggleKey;			// the view toggle key (V) as the frames saw it
bool gViewTogglePressed;				// a press of the view toggle key that the next tick answers
CePlayUnitKey gUnloadKey;				// U key: manual landing craft beach unload / dropship drop / artillery deploy toggle
bool gUnloadPressed;
CePlayUnitKey gSpotKey;					// C key: artillery aerial spotting / shot-follow camera toggle
bool gSpotPressed;
CePlayUnitKey gWeaponSwitchKey;			// Q key: infantry primary/secondary weapon switch
bool gWeaponSwitchPressed;
CePlayUnitWeaponSlotState gInfantryWeaponSlot;
int &LockedWeaponSlot();
CePlayUnitKey gHelpHintKey;				// F1 key: re-open the upper-center Play Any Unit mode hint capsule
CePlayUnitHintState gHintState;
int gDrivenClass = -1;					// active CePlayUnitClassId while driving
bool gIsDropship;
bool gIsBomber;
bool gIsCarrier;
bool gIsSubmarine;
bool gBoostHeld;
bool gSubAscendHeld;
bool gSubDescendHeld;
bool gFootNormalSquad;					// true when an infantry unit was detached from a CNormalSquad on Take
FVector gLastMuzzlePos;
FVector gLastBarrelWorldPt;
bool gLastBarrelValid;
bool gAimTooNear;
float gAimMinRange;
bool gDriveFireKeepWeapon;
unsigned gHudTelFrame = ~0u;
bool gHudTelValid;
CePlayUnitHudTelemetry gHudTelCache;
bool gBenchForceFire;
float gChildMissileNextFireTime;
bool gUnloadPending;					// player requested beach-unload / cargo drop; complete once ramp/door opens
unsigned gUnloadWaitTicks;
CePlayUnitFlightState gFlightState;
CePlayUnitBallisticArc gBallisticArc;
CePlayUnitSpotterState gSpotter;
CePlayUnitWeaponViewState gWeaponView;
float gLastWeaponViewYaw;
unsigned long long gWeaponViewNs;
CThing *gSpotShellThing;
int gSpotShellNumber = -1;
CeEntityHandle gSpotShellHandle = kCeEntityHandleInvalid;
bool gFirstPersonBarrelPass;
const void *gFirstPersonBarrelThing;
int gFirstPersonBarrelDrawn;
bool gUsedGamepad;						// true once a gamepad input drives the unit; selects gamepad hints in the prompt banner
CUnit *gSwitchUnit;						// a unit the player switched to from the one driven: taken as soon as the Battle Engine's own view is back
int gSwitchThing = -1;
CeEntityHandle gSwitchHandle = kCeEntityHandleInvalid;
unsigned gSwitchWait;					// ticks the switch may still wait

CUnit *gUnit;							// the driven (or observed) unit: compared by address with the world's things, never followed until found there
int gThing = -1;
CeEntityHandle gUnitHandle = kCeEntityHandleInvalid;
EAIState gPrevAI = AI_ON;
CSquad *gPreviousSquad;
int gPreviousSquadNumber = -1;
CeEntityHandle gPreviousSquadHandle = kCeEntityHandleInvalid;
// The sole delivered vehicle must keep its live order owner while the pilot drives.
bool gDeliveryAssigned;
// Eligible non-infantry units (aircraft, naval, artillery, turrets) in a CRelaxedSquad keep
// their relaxed-squad assignment while possessed instead of being detached or ejected on Tick 1.
bool gRelaxedAssigned;
bool gOnFoot;
bool gFootFirstPerson;
const CCamera *gFootRenderedView;
bool gFootZoomIn, gFootZoomOut, gFootWeaponSwitch;
int gPossessedAllegiance;
CBattleEngine *gParkedEngine;
int gParkedEngineNumber = -1;
CeEntityHandle gParkedEngineHandle = kCeEntityHandleInvalid;
bool gEngineDeactivated;
class CeTankCamera;
CeTankCamera *gCamera;			// the game's own third-person camera on the unit, while the game's camera is the unit's

// How the camera is made (BEA_PORT_TANK_VIEW, read once with the ini): "look", the default, is the player's look (CeLookCamera, ce_playunit_look.h): the mouse turns and tilts
// it, the ground cannot, and it hangs behind and above the unit; the others are the game's own third-person camera on the unit, "smooth" hung from the unit's displayed
// position with its tilt and offset settled (ce_playunit_view.h), "rigid" fixed to the unit's displayed pose, as the first version of the render hook did, and "stock" as the
// game makes it. All are on one build so that they can be compared.
enum { kViewSmooth, kViewRigid, kViewStock, kViewLook };
int gViewMode = kViewSmooth;
CeUnitViewSmoother gSmoother;			// where the displayed camera's tilt and offset are, settling toward the game's camera
unsigned gShownFrame = ~0u;				// the Present the displayed camera was made for: a frame's other views (a reflection) take the one the first view used
bool gShownMade;
FVector gShownPos;
FMatrix gShownOri;
unsigned long long gShownNs;			// the clock at that frame
void ViewReset();

float gLookYaw, gLookPitch;				// the player's look while a unit is driven (ce_playunit_look.h's angles)
unsigned gMouseQuiet = ~0u;				// ticks since the mouse last moved the look: the yaw actions (a pad's stick, the game's filtered mouse) turn it only when the mouse is still

CePlayUnitDrive gIn;					// the actions of the last flush, reduced
bool gPathDrive;						// BEA_PORT_TANK_DRIVE=path: the first experiment's law (go-to-points through the stock guide) instead of the direct one
CePlayUnitDrive gApplied;				// the ones the last tick applied (the probe prints them)
bool gMoving;
float gDesired, gLastAngle;				// the heading asked for, and the one the last go-to-point was made for (radians)
float gLastTime;						// the event manager's time at the last tick
bool gHaveTime;
FVector gLastPoint;
unsigned gLastIssue;
unsigned gFired, gReasserts;
#ifdef CE_PLAYUNIT_TEST
unsigned gKitRounds;						// rounds launched since the take, the last one's impact and its aim at launch (CePlayUnitRoundsNow)
FVector gKitImpact, gKitLaunchAim;
bool gKitImpactSeen;
#endif
int gLastNotedState = -1;

#ifdef CE_PLAYUNIT_TEST
bool gGod, gKeepAI, gObserve, gCombat, gReleasePaused, gStockFire;
bool gTakeOnce;				// a press while a unit is driven is let go (a scripted scan that presses the take key until something is taken)
unsigned gKillAt;			// kills the driven unit at this tick (0: never)
unsigned gFireFrom, gFireTo;	// the driver is told to fire from this tick up to the next (0: never)
unsigned gFireNotes;
unsigned gCameraReplaceAt;
unsigned gBorrowAt, gBorrowUntil, gBorrowDestroy;
unsigned gFreeAt, gFreeAgain;
CCamera *gBorrowView, *gBorrowed;
unsigned gCameraMade, gCameraDestroyed, gCameraRestored;
int gLastFreeCamera = -1;
int gLastPaused = -1;
unsigned gReturnedAt;		// the tick of the last return: the probe notes the radio's capsule for the next ticks (LOOK 9: whose is the capsule at the bottom)
CSquad *gObservedOriginalSquad;
int gObservedOriginalSquadNumber = -1;
int gObservedAllegiance;
char gHandbackMode[16];
unsigned gHandbackAt;
bool gHandbackFixtureApplied;
CSquad *gExpectedSquad;
EAIState gExpectedAI;
FVector gHandbackIssuedDestination;
bool gHandbackIssuedPoint = false;
bool gHandbackExpectStop = false;
CUnit *gReturnedWitness = NULL;
int gReturnedWitnessNumber = -1, gReturnedWitnessTick = 0, gReturnedWitnessLevel = -1;
FVector gReturnedWitnessStart;
FVector gExpectedDestination;
bool gExpectedGuide;
int gExpectedAllegiance;
const char *gProbePath;
unsigned gProbeEvery = 1;
FILE *gOut;
bool gCensus;
#endif

bool Present(const char *name)
{
	const char *value = getenv(name);
	return value && *value;
}

bool FencedEnv()
{
	for (const char *name : kFenced)
		if (Present(name)) return true;
	return false;
}

void Log(const char *fmt, ...)
{
	char line[256];
	va_list args;
	va_start(args, fmt);
	vsnprintf(line, sizeof(line), fmt, args);
	va_end(args);
	fprintf(stderr, PORT_LOG_PREFIX "play unit: %s\n", line);
	if (PORT_FEEL_ON()) PortFeelNote(line);		// frame-feel log (feel.h): when possession began and ended, on the same timeline
#ifdef CE_PLAYUNIT_TEST
	if (gOut)
	{
		fprintf(gOut, "E %u %s\n", gTick, line);
		fflush(gOut);
	}
#endif
}

#ifdef CE_PLAYUNIT_TEST
void Note(const char *fmt, ...)
{
	if (!gOut) return;
	va_list args;
	va_start(args, fmt);
	fputs("# ", gOut);
	vfprintf(gOut, fmt, args);
	fputc('\n', gOut);
	va_end(args);
	fflush(gOut);
}
#endif

// ---- the driver on the controller stack --------------------------------------------------------------------------------------------

// Everything but the drive actions goes to the player, who handles pause, help and skipping. The actions of the player's Battle Engine controls (BUTTON_MECH_*) that the driver
// does not use are dropped, not passed on: the engine is powered down while a tank is driven, and a mission that powered it up again must not find it steered by the same keys.
class CePilot : public IController
{
public:
	bool mDriving;

	CePilot() : mDriving(false) {}
	virtual void ReceiveButtonAction(CController *from, int button, float val)
	{
		CPlayer *player = GAME.GetPlayer(0);
		if (!mDriving)
		{
			if (player) player->ReceiveButtonAction(from, button, val);
			return;
		}
		switch (button)
		{
		// The values are signed deflections, as the walker's own controls take them: a held W arrives as -1 on BUTTON_MECH_FORWARD, S as 1 on BUTTON_MECH_BACKWARD, A as -1
		// on BUTTON_MECH_STRAFE_LEFT and D as 1 on BUTTON_MECH_STRAFE_RIGHT; the mouse's sideways axis arrives on both yaw buttons each tick (0 when it is still).
		case BUTTON_MECH_FORWARD: if (-val > gIn.forward) gIn.forward = -val; break;
		case BUTTON_MECH_BACKWARD: if (val > gIn.back) gIn.back = val; break;
		case BUTTON_MECH_STRAFE_LEFT: case BUTTON_MECH_STRAFE_RIGHT: gIn.turn += val; break;
		// the yaw actions (a pad's right stick, and the game's own filtered copy of the mouse) turn the look when it is the player's, and steer as before otherwise
		case BUTTON_MECH_YAW_LEFT: case BUTTON_MECH_YAW_RIGHT: if (gViewMode == kViewLook) gIn.look += val; else gIn.turn += val; break;
		// the pitch actions (a pad's right stick up and down, and the game's filtered mouse) tilt the look when it is the player's, with the player's Invert Y as the
		// Battle Engine on the ground takes it (CPlayer::ReceiveButtonAction); dropped otherwise, as before
		case BUTTON_MECH_PITCH_UP: case BUTTON_MECH_PITCH_DOWN:
			if (gViewMode == kViewLook)
			{
				const bool invY = (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
					? (CAREER.GetInvertJetYAxis(0) != FALSE)
					: (CAREER.GetInvertYAxis(0) != FALSE);
				gIn.pitch += invY ? val : -val;
			}
			break;
		// The mouse button (and a pad's right trigger) is BUTTON_MECH_CHARGE_GUN_POD while it is held and BUTTON_MECH_FIRE_GUN_POD when it is let go: either one fires the tank's gun.
		case BUTTON_MECH_CHARGE_GUN_POD: case BUTTON_MECH_FIRE_GUN_POD:
#ifdef CE_VERSION
			if (PortCeSanctuaryFire && PortCeSanctuaryFire(button == BUTTON_MECH_FIRE_GUN_POD, val)) break;
#endif
			if (val > 0.5f) gIn.fire = true;
			break;
		case BUTTON_MECH_CHANGE_ZOOM_IN:
            case BUTTON_MECH_CHANGE_ZOOM_OUT:
                if (gViewMode == kViewLook)
                {
                    if (val > 0.f) { if (button == BUTTON_MECH_CHANGE_ZOOM_IN) gFootZoomIn = true; else gFootZoomOut = true; }
                }
                // These are engine actions. Outside soldier look, the parked pilot still does not receive them.
                break;
            case BUTTON_MECH_CHANGE_WEAPON:
                if (val > 0.5f) gFootWeaponSwitch = true;
                break;
            case BUTTON_MECH_MORPH: if (val > 0.5f) gIn.leave = true; break;
		default:
			if (player && !IsEngineButton(button)) player->ReceiveButtonAction(from, button, val);
			return;
		}
#ifdef CE_PLAYUNIT_TEST
		if (gOut) fprintf(gOut, "A %u %d %.3f\n", gTick, button, val);
#endif
	}
	virtual BOOL CanBeControlledWhenInPause()
	{
		CPlayer *player = GAME.GetPlayer(0);
		return player ? player->CanBeControlledWhenInPause() : FALSE;
	}
	virtual EControlType GetControlType()
	{
		CPlayer *player = GAME.GetPlayer(0);
		return player ? player->GetControlType() : CONTROL_MECH;
	}

private:
	static bool IsEngineButton(int button)
	{
		switch (button)
		{
		case BUTTON_MECH_CHANGE_ZOOM_IN: case BUTTON_MECH_CHANGE_ZOOM_OUT: case BUTTON_MECH_FIRE_GUN_POD: case BUTTON_MECH_CHARGE_GUN_POD:
		case BUTTON_MECH_CHANGE_WEAPON: case BUTTON_MECH_LANDING_JETS: case BUTTON_MECH_JET_AFTERBURNER: case BUTTON_MECH_YAW_LEFT:
		case BUTTON_MECH_PITCH_UP: case BUTTON_MECH_YAW_RIGHT: case BUTTON_MECH_PITCH_DOWN: case BUTTON_MECH_STRAFE_LEFT:
		case BUTTON_MECH_STRAFE_RIGHT: case BUTTON_MECH_FORWARD: case BUTTON_MECH_BACKWARD: case BUTTON_MECH_MORPH: case BUTTON_MECH_CLOAK:
		case BUTTON_MECH_CONFIGURATION_DOWN: case BUTTON_MECH_CONFIGURATION_UP:
			return true;
		default:
			return false;
		}
	}
};

// One driver for the process, built on first use in static storage and never destroyed: the controller's stack holds monitored readers of it, and a destructor that ran at exit
// while the game's own objects were being torn down could leave them pointing at nothing. (A union member is constructed by the union's own initializer and never destroyed
// by its empty destructor; the game's `new` macro rules out a placement new here.)
union PilotHolder
{
	CePilot pilot;
	PilotHolder() : pilot() {}
	~PilotHolder() {}
};

CePilot *Pilot()
{
	static PilotHolder holder;
	return &holder.pilot;
}

struct PlayUnitControllerStackAccess : CController
{
	static SPtrSet<CActiveReader<IController> > CController::*StackField() { return &PlayUnitControllerStackAccess::mToControlStack; }
};

// A pause/menu controller can be above the driver when a camera or level transition relinquishes possession. Pop only our own top entry when that menu returns.
void ReconcileController()
{
	if (gDriving || !gControllerPending) return;
	if (CCONTROLLER *controller = GAME.GetController(0))
	{
		SPtrSet<CActiveReader<IController> > &stack = controller->*PlayUnitControllerStackAccess::StackField();
		if (stack.First() && controller->GetToControl() == Pilot())
		{
			controller->RelinquishControl();
			gControllerPending = false;
#ifdef CE_PLAYUNIT_TEST
			Note("controller reconciliation: pending=0 player_on_top=%d", stack.First() && controller->GetToControl() == GAME.GetPlayer(0));
#endif
		}
	}
}

// ---- the world ----------------------------------------------------------------------------------------------------------------------

bool IsNormal(CSquad *squad) { return !strcmp(squad->_GetClassName(), "CNormalSquad"); }
bool IsRelaxed(CSquad *squad) { return squad && !strcmp(squad->_GetClassName(), "CRelaxedSquad"); }

bool IsOrdinaryFoot(CUnit *unit, CSquad *squad)
{
	return unit && unit->mGuide && !strcmp(unit->_GetClassName(), "CInfantryUnit")
	    && (!squad || ((!strcmp(squad->_GetClassName(), "CRelaxedSquad") || !strcmp(squad->_GetClassName(), "CNormalSquad"))
	                   && !squad->IsShuttingDown() && !squad->IsDying()));
}

// Keep a lone soldier independent, or keep the original relaxed-squad / delivery assignment.
bool FootKeepsAssignment(CUnit *unit)
{
	if (((!gOnFoot || gFootNormalSquad) && !gDeliveryAssigned && !gRelaxedAssigned) || !unit || unit->GetSquad() != gPreviousSquad || gLevel != GAME.GetCurrentLevel()) return false;
	if (!gPreviousSquad) return true;
	ListIterator<CSquad> squads(&WORLD.GetSquadNB());
	for (CSquad *s = squads.First(); s; s = squads.Next())
		if (s == gPreviousSquad && s->GetThingNumber() == gPreviousSquadNumber
		    && (gPreviousSquadHandle == kCeEntityHandleInvalid || CeEntityHandleMatches(s, gPreviousSquadHandle)))
			return !s->IsShuttingDown() && !s->IsDying();
	return false;
}

FVector Ground(float x, float y)
{
	FVector p(x, y, 0);
	p.Z = MAP.Collide(p);
	return p;
}

// The unit the option holds, found in the world's things by address and 32-bit generation handle; NULL when it is gone. The world is walked, never the held address followed, so a unit that was
// deleted since the last look is never touched.
CUnit *Held()
{
	if (!gUnit) return NULL;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
		if ((void *)t == (void *)gUnit)
		{
			const bool handleOk = gUnitHandle != kCeEntityHandleInvalid ? CeEntityHandleMatches(t, gUnitHandle) : (t->GetThingNumber() == gThing);
			return (handleOk && (t->GetThingType() & THING_TYPE_UNIT)) ? (CUnit *)t : NULL;
		}
	return NULL;
}

// What kind of unit the thing-type bits say it is, for the sentence a refused unit gets (CePlayUnitFamily). A gun mounted on a carrier or a ship (a component with a
// weapon) is a turret; a component without one (a carrier's health pad) is not.
int FamilyOf(unsigned long type, bool armed)
{
	if (type & THING_TYPE_INFANTRY) return CE_PLAYUNIT_FAMILY_INFANTRY;
	if (type & THING_TYPE_AIR_UNIT) return CE_PLAYUNIT_FAMILY_AIRCRAFT;
	if (type & THING_TYPE_NAVAL) return CE_PLAYUNIT_FAMILY_NAVAL;
	if (type & THING_TYPE_MECH) return CE_PLAYUNIT_FAMILY_WALKER;
	if (type & THING_TYPE_BUILDING) return CE_PLAYUNIT_FAMILY_OTHER;
	if (type & THING_TYPE_EMPLACEMENT) return CE_PLAYUNIT_FAMILY_EMPLACEMENT;
	if (type & THING_TYPE_COMPONENT) return armed ? CE_PLAYUNIT_FAMILY_EMPLACEMENT : CE_PLAYUNIT_FAMILY_OTHER;
	if (type & THING_TYPE_VEHICLE) return CE_PLAYUNIT_FAMILY_GROUND_VEHICLE;
	return CE_PLAYUNIT_FAMILY_OTHER;
}

int TransportCargoCount(CUnit *u)
{
	if (!u) return 0;
	int total = 0;
	ListIterator<CSpawner> spawners(&u->mSpawners);
	for (CSpawner *s = spawners.First(); s; s = spawners.Next())
	{
		if (!s->mData) continue;
		const int rem = s->mData->mAmount - s->mUnknown3D8;
		if (rem > 0) total += rem * (s->mData->mSquadSize > 0 ? s->mData->mSquadSize : 1);
	}
	return total;
}

bool HasArmedChildren(const CUnit *u)
{
	if (!u) return false;
	SPtrSet<CActiveReader<CUnit> > &children = const_cast<CUnit *>(u)->mChildren;
	ListIterator<CActiveReader<CUnit> > it(&children);
	for (CActiveReader<CUnit> *r = it.First(); r; r = it.Next())
	{
		CUnit *child = r->ToRead();
		if (!child || child->IsDying() || child->GetLife() <= 0.f) continue;
		if (child->mCurrentWeapon && child->mCurrentWeapon->mMode) return true;
		ListIterator<CWeapon> weapons(&child->mWeapons);
		for (CWeapon *w = weapons.First(); w; w = weapons.Next())
			if (w->mMode) return true;
	}
	return false;
}

CePlayUnitFacts Facts(CUnit *u, CBattleEngine *engine)
{
	CePlayUnitFacts f;
	memset(&f, 0, sizeof(f));
	const CUnitData *d = u->GetUnitData();
	CSquad *squad = u->GetSquad();
	const unsigned long type = u->GetThingType();
	const char *cls = u->_GetClassName();
	f.friendly = u->GetAllegiance() == engine->GetAllegiance();
	f.alive = !u->IsDying() && u->GetLife() > 0.f;
	f.aircraft = (type & THING_TYPE_AIR_UNIT) != 0 && strcmp(cls, "CHiveBoss") != 0 && !(type & THING_TYPE_BATTLE_ENGINE);
	f.naval = (type & THING_TYPE_NAVAL) != 0 && !f.aircraft;
	const bool isMechBehaviour = d && (d->mBehaviour == UB_MECH || d->mBehaviour == UB_WARSPITE ||
	                                   d->mBehaviour == UB_THUNDERHEAD || d->mBehaviour == UB_GILLM);
	f.mech = ((type & THING_TYPE_MECH) != 0 || isMechBehaviour) && !(type & THING_TYPE_BATTLE_ENGINE) && !f.aircraft && !f.naval;
	f.vehicle = (type & THING_TYPE_VEHICLE) != 0 && !f.aircraft && !f.naval && !f.mech;
	f.groundUnit = d && d->mBehaviour == UB_GROUND_UNIT && (type & THING_TYPE_GROUND_UNIT) != 0 && !f.aircraft && !f.naval && !f.mech;
	f.deploys = d && (d->mUnknown108 || (d->mName && strstr(d->mName, "Artillery")));
	const bool sandboxCommandable = squad && PortCeSandboxSquadCommandable && PortCeSandboxSquadCommandable(squad);
	const bool aiLeased = CePlayUnitSlotsIsLeased && CePlayUnitSlotsIsLeased(u);
	// Standalone, CNormalSquad, and CRelaxedSquad ground vehicles can all be taken and returned safely.
	f.normalSquad = !squad || IsNormal(squad) || IsRelaxed(squad) || (aiLeased && f.vehicle && f.groundUnit && !f.deploys);
	f.ordinaryFoot = IsOrdinaryFoot(u, squad);
	f.spawned = squad && squad->mUnknown84 && !sandboxCommandable;
	// Armed: a current weapon, one carried with a mode, or an armed attached child component (e.g. CCarrier/CThunderHead/CWarspite).
	f.armed = u->mCurrentWeapon != NULL;
	if (!f.armed)
	{
		ListIterator<CWeapon> weapons(&u->mWeapons);
		for (CWeapon *w = weapons.First(); w && !f.armed; w = weapons.Next())
			if (w->mMode) f.armed = true;
	}
	if (!f.armed) f.armed = HasArmedChildren(u);
	const bool hasSpawner = u->mSpawners.First() != NULL;
	f.transport = TransportCargoCount(u) > 0 || hasSpawner || f.naval || !strcmp(cls, "CDropship") || !strcmp(cls, "CCarrier");
	// Stationary gun turrets & armed emplacements (CCannon, CSentinel, CWarspiteDome, armed CComponent), excluding mines & buildings.
	f.turret = !f.aircraft && !f.naval && !f.vehicle && !f.mech && !f.ordinaryFoot
		&& !(type & THING_TYPE_BUILDING) && strcmp(cls, "CMine") != 0
		&& ((type & THING_TYPE_EMPLACEMENT) != 0 || ((type & THING_TYPE_COMPONENT) != 0 && f.armed));
	// Retail missions commonly attach patrol scripts or escort-objective markers to friendly aircraft, landing craft, mechs, and base turrets;
	// allow player takeover of those combat/transport classes (AI & squad resume cleanly on hand-back) while keeping ground squad fences intact.
	const bool exemptMission = f.aircraft || f.naval || f.turret || f.mech;
	f.spawned = !exemptMission && !sandboxCommandable && (squad && squad->mUnknown84);
	f.scripted = !exemptMission && (u->GetMissionScript() != NULL || (squad && squad->GetMissionScript() != NULL));
	f.objective = !exemptMission && (u->IsObjective() != FALSE);
	f.family = FamilyOf(type, f.armed);
	return f;
}

#ifdef CE_PLAYUNIT_TEST
// The census (once a level, at the first look): every friendly unit, with its class, its name, its facts and why it may not be taken (or "ok"), then a count. Also the first
// unit in the world's creation order that may be taken, which the observing probe follows.
CUnit *Census(CBattleEngine *engine, int *friendlies)
{
	CUnit *found = NULL;
	*friendlies = 0;
	int takeable = 0;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
	{
		if (!(t->GetThingType() & THING_TYPE_UNIT) || t == (CThing *)engine) continue;
		CUnit *u = (CUnit *)t;
		const CePlayUnitFacts f = Facts(u, engine);
		if (!f.friendly) continue;
		++*friendlies;
		const int refusal = CePlayUnitRefusalFor(f);
		const int kind = CePlayUnitClassFor(f);
		if (refusal == CE_PLAYUNIT_TAKE_OK) ++takeable;
		if (gOut && !gCensus)
		{
			const CUnitData *d = u->GetUnitData();
			CSquad *squad = u->GetSquad();
			fprintf(gOut, "U %d %s %s %d %08lx %d %s %d %d %d %d %d %.1f %.1f %.1f %d %s %s\n", (int)u->GetThingNumber(), u->_GetClassName(), d && d->mName ? d->mName : "-", d ? (int)d->mBehaviour : -1,
					(unsigned long)u->GetThingType(), f.friendly, squad ? squad->_GetClassName() : "-", f.scripted, f.spawned, f.objective, f.deploys, f.armed,
					u->GetPos().X, u->GetPos().Y, u->GetPos().Z, f.family, CePlayUnitRefusalName(refusal), kind >= 0 ? CePlayUnitClasses()[kind].name : "-");
		}
		if (!found && kind >= 0)
		{
			if (gCombat)
			{
				CUnit *target = u->mAI ? u->mAI->mTarget.ToRead() : NULL;
				if (!target || target->IsDying() || target->GetLife() <= 0.f || !u->IsTargetAlligence(target->GetAllegiance()) || !u->CanFireAt(target, FALSE)) continue;
			}
			found = u;
		}
	}
	if (gOut && !gCensus) Note("census: level %d friendly %d takeable %d", gLevel, *friendlies, takeable);
	if (gOut) gCensus = true;
	return found;
}
#endif

float TerrainHeight(void *, float x, float y);

// The picture the player saw at the last frame: the eye of the camera the engine last drew from (CEngine::SetViewpoint keeps it, after the render hook has put the driven
// unit's displayed camera in place of the game's), and a unit's place on that frame's screen, projected as the HUD projects its own reticle and markers (the world, view and
// projection matrices CDXEngine keeps from the frame for the HUD, the frame's viewport, the screen shape; CRenderInfo::Project), so that a unit is where it was drawn.
bool RenderedEye(CCamera *logical, float *eye)
{
	// the eye the frame was drawn from: where the inverse of its world and view matrices puts the origin of the view
	const CViewport *vp = ENGINE.GetViewportForViewpoint(0);
	if (vp && vp->Width && vp->Height)
	{
		D3DXMATRIX wv, inv;
		D3DXMatrixMultiply(&wv, (const D3DXMATRIX *)&ENGINE.mWorldMatrices[0], (const D3DXMATRIX *)&ENGINE.mViewMatrices[0]);
		float det = 0.f;
		if (D3DXMatrixInverse(&inv, &det, &wv) && isfinite(det) && det != 0.f)
		{
			eye[0] = inv._41; eye[1] = inv._42; eye[2] = inv._43;
			if (isfinite(eye[0]) && isfinite(eye[1]) && isfinite(eye[2])) return true;
		}
	}
	// no frame drawn yet: the camera the engine was last given, or the game's own
	CCamera *cam = ENGINE.GetCameraForViewpoint(0);
	if (!cam) cam = logical;
	if (!cam) return false;
	const FVector e = cam->GetPos();
	eye[0] = e.X; eye[1] = e.Y; eye[2] = e.Z;
	return isfinite(e.X) && isfinite(e.Y) && isfinite(e.Z);
}

bool ScreenPlace(CUnit *u, const float *eye, CePlayUnitScreenPlace *out)
{
	const CViewport *vp = ENGINE.GetViewportForViewpoint(0);
	if (!vp || !vp->Width || !vp->Height) return false;
	const FVector p = u->GetPos();
	const D3DXMATRIX *world = (const D3DXMATRIX *)&ENGINE.mWorldMatrices[0], *view = (const D3DXMATRIX *)&ENGINE.mViewMatrices[0];
	const D3DXMATRIX *proj = (const D3DXMATRIX *)&ENGINE.mProjectionMatrices[0];
	D3DXMATRIX wv;
	D3DXMatrixMultiply(&wv, world, view);
	// the depth along the view (the row-vector convention of the matrices: x' = x * m11 + y * m21 + z * m31 + m41, and so on)
	const float depth = p.X * wv._13 + p.Y * wv._23 + p.Z * wv._33 + wv._43;
	D3DVIEWPORT9 v;
	v.X = vp->X; v.Y = vp->Y; v.Width = vp->Width; v.Height = vp->Height; v.MinZ = vp->MinZ; v.MaxZ = vp->MaxZ;
	D3DXVECTOR3 in(p.X, p.Y, p.Z), at;
	D3DXVec3Project(&at, &in, &v, proj, view, world);
	const float centre = float(vp->Height) * 0.5f;
	out->x = at.x;
	out->y = (at.y - centre) * LT.mScreenShapeScale + centre;
	out->depth = depth;
	out->radius = depth > 0.f ? u->GetRadius() * kCePlayUnitSightBody * proj->_11 * float(vp->Width) * 0.5f / depth : 0.f;
	const float dx = p.X - eye[0], dy = p.Y - eye[1], dz = p.Z - eye[2];
	out->distance = sqrtf(dx * dx + dy * dy + dz * dz);
	return true;
}

// ---- the take key's sight (begin): compiled with fake units by ce_playunit_sight_tests.py
// The unit the take key means: of the units in the picture the player saw (not the Battle Engine, not the one driven now, not one the ground hides), the one nearest the
// reticle at the middle of the screen that may be taken (CePlayUnitAtScreen, CePlayUnitChoose). NULL when none may; *why says why not (the refusal of the unit nearest
// the reticle, or CE_PLAYUNIT_REFUSE_COUNT when no unit was at the reticle) and *family what that unit is. The world is read, nothing in it is changed.
CUnit *Sight(CBattleEngine *engine, const float *eye, float w, float h, CUnit *exclude, int *why, int *family, int *kindOut)
{
	static CePlayUnitSighted seen[512];
	static CUnit *units[512];
	static int families[512];
	int n = 0;
	*why = CE_PLAYUNIT_REFUSE_COUNT;
	*family = CE_PLAYUNIT_FAMILY_OTHER;
	*kindOut = -1;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t && n < 512; t = it.Next())
	{
		if (!(t->GetThingType() & THING_TYPE_UNIT) || t == (CThing *)engine || t == (CThing *)exclude) continue;
		CUnit *u = (CUnit *)t;
		CePlayUnitScreenPlace place = {-1.f, -1.f, 0.f, 0.f, 0.f};
		float score = -1.f;
		if (!ScreenPlace(u, eye, &place) || !CePlayUnitAtScreen(place, w, h, kCePlayUnitSightReach, &score) || score > kCePlayUnitSightReticle) continue;
		// a unit the ground hides (behind a hill, over a ridge) is not in sight: the line from the eye to a point a little above its place must clear the terrain
		const FVector p = u->GetPos();
		const float above[3] = {p.X, p.Y, p.Z - kCePlayUnitSightLift};
		if (!CePlayUnitLineClear(eye, above, kCePlayUnitSightSamples, kCePlayUnitSightTolerance, TerrainHeight, NULL)) continue;
		const CePlayUnitFacts f = Facts(u, engine);
		seen[n].angle = score;
		seen[n].refusal = CePlayUnitRefusalFor(f);
		families[n] = f.family;
		units[n] = u;
		++n;
	}
	const int chosen = CePlayUnitChoose(seen, n, why);
	if (chosen >= 0)
	{
		*kindOut = CePlayUnitClassFor(Facts(units[chosen], engine));
		*family = families[chosen];
		return units[chosen];
	}
	// the unit nearest the reticle, whose refusal the player is told
	int nearest = -1;
	for (int i = 0; i < n; ++i)
		if (nearest < 0 || seen[i].angle < seen[nearest].angle) nearest = i;
	if (nearest >= 0) *family = families[nearest];
	return NULL;
}
// ---- the take key's sight (end)

// The frame's size for the sight: the viewport the engine drew the last frame into.
void FrameSize(float *w, float *h)
{
	const CViewport *vp = ENGINE.GetViewportForViewpoint(0);
	*w = vp ? float(vp->Width) : 0.f;
	*h = vp ? float(vp->Height) : 0.f;
}

#ifdef CE_PLAYUNIT_TEST
// The press as the player saw it: the eye of the drawn view, and where the chosen unit and the friendly units nearest the middle are on the screen, in pixels of the frame,
// so that a picture taken at the press can be set beside it.
void NoteSight(const char *what, const float *eye, CUnit *chosen, CBattleEngine *engine)
{
	if (!gOut) return;
	float w = 0.f, h = 0.f;
	FrameSize(&w, &h);
	CCamera *cam = ENGINE.GetCameraForViewpoint(0);
	const FVector ce = cam ? cam->GetPos() : FVector(0.f, 0.f, 0.f);
	const FVector cf = cam ? cam->GetOrientation().GetColumnY() : FVector(0.f, 0.f, 0.f);
	Note("%s view eye %.1f %.1f %.1f frame %.0f %.0f camera %.1f %.1f %.1f forward %.3f %.3f %.3f", what, eye[0], eye[1], eye[2], w, h, ce.X, ce.Y, ce.Z, cf.X, cf.Y, cf.Z);
	int listed = 0;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t && listed < 16; t = it.Next())
	{
		if (!(t->GetThingType() & THING_TYPE_UNIT) || t == (CThing *)engine) continue;
		CUnit *u = (CUnit *)t;
		CePlayUnitScreenPlace place = {-1.f, -1.f, 0.f, 0.f, 0.f};
		float score = -1.f;
		if (!ScreenPlace(u, eye, &place) || !CePlayUnitAtScreen(place, w, h, kCePlayUnitSightReach, &score)) continue;
		if (u != chosen && (score > 0.5f || u->GetAllegiance() != engine->GetAllegiance())) continue;
		const FVector p = u->GetPos();
		Note("%s unit %d%s at %.1f %.1f %.1f screen %.0f %.0f radius %.0f depth %.1f score %.3f", what, (int)u->GetThingNumber(), u == chosen ? " (chosen)" : "", p.X, p.Y, p.Z,
			 place.x, place.y, place.radius, place.depth, score);
		++listed;
	}
}
#endif

// ---- the take-over ------------------------------------------------------------------------------------------------------------------

void ClearInput()
{
	memset(&gIn, 0, sizeof(gIn));
	gFootZoomIn = gFootZoomOut = gFootWeaponSwitch = false;
	gViewTogglePressed = false;
	gUnloadPressed = false;
	gSpotPressed = false;
	gWeaponSwitchPressed = false;
}

// The game can delete a camera when another view replaces it. A virtual destructor notification records that ownership transfer without dereferencing a stale pointer.
class CeTankCamera : public CThing3rdPersonCamera
{
public:
	explicit CeTankCamera(CUnit *unit) : CThing3rdPersonCamera(unit)
	{
#ifdef CE_PLAYUNIT_TEST
		++gCameraMade;
#endif
	}
	virtual ~CeTankCamera()
	{
		if (gCamera == this) gCamera = NULL;
#ifdef CE_PLAYUNIT_TEST
		++gCameraDestroyed;
		Note("camera destruction: made=%u destroyed=%u restored=%u pending=%d", gCameraMade, gCameraDestroyed, gCameraRestored, gCamera != NULL);
#endif
	}
};

// The look camera's pose: the orientation is the player's look alone; the eye hangs behind and above the unit's place on the look's line (ce_playunit_look.h) and never
// goes into the ground.
const float kLookClearance = 1.f;		// how far above the ground the eye stays (world units)
const float kLookStartPitch = 0.12f;	// a take starts looking a little down, along the unit's heading
const unsigned kLookStickQuiet = 15;	// ticks the mouse must be still before the yaw actions turn the look (the game's filter dies away in about ten)
const float kLookTickSeconds = 0.05f;	// one update of the game

FMatrix LookOrientation()
{
	float r[3], f[3], d[3];
	CePlayUnitLookAxes(gLookYaw, gLookPitch, r, f, d);
	// the engine's matrices are built from rows: the camera's axes are the columns
	return FMatrix(FVector(r[0], f[0], d[0]), FVector(r[1], f[1], d[1]), FVector(r[2], f[2], d[2]));
}

// Model-relative view positions are private to the currently possessed unit.
// The camera rotates directly; only the near/far view rail is eased.
CePlayUnitCameraRig gUnitViewRig = {};
CePlayUnitCameraState gUnitViewState = {};
bool gUnitViewMade = false, gUnitViewHideBody = false;
bool gUnitViewModeChanged = false;
float gUnitViewAimStart = 0.f;
CePlayUnitCameraPose gUnitViewLastPose = {};
int gUnitViewThird = kCePlayUnitCameraWide;
unsigned long long gUnitViewFrame = 0, gUnitViewNs = 0;
unsigned long long ViewNs();

void ResetUnitView() {
    gUnitViewRig = CePlayUnitCameraRig();
    CePlayUnitCameraReset(&gUnitViewState, 0, kCePlayUnitCameraWide);
    gUnitViewMade = gUnitViewHideBody = false;
    gUnitViewModeChanged = false;
    gUnitViewAimStart = 0.f;
    gUnitViewLastPose = CePlayUnitCameraPose();
    gUnitViewThird = kCePlayUnitCameraWide;
    gUnitViewFrame = gUnitViewNs = 0;
}

bool MakeUnitView(CUnit *unit) {
    if (!gDriving || gViewMode != kViewLook || !unit) return false;
    const size_t identity = reinterpret_cast<size_t>(unit);
    if (gUnitViewMade && gUnitViewState.identity == identity) return gUnitViewRig.valid;
    const CBoundingBox *box = unit->GetBoundingBox();
    if (!box || !box->mValid) return false;
    const float scale = unit->GetRenderScale();
    if (!(scale > 0.0f)) return false;
    const float origin[3] = {box->mOrigin.X, box->mOrigin.Y, box->mOrigin.Z};
    const float axes[3] = {box->mAxes.X, box->mAxes.Y, box->mAxes.Z};
    float lo[3], hi[3], eye[3];
    for (int i = 0; i != 3; ++i) {
        lo[i] = (origin[i] - axes[i]) * scale;
        hi[i] = (origin[i] + axes[i]) * scale;
    }
    const bool haveEye = gOnFoot ? CePlayUnitCameraFootEye(lo, hi, eye) : CePlayUnitCameraVehicleEye(lo, hi, eye);
    const CePlayUnitCameraLaw &camLaw = gOnFoot ? CePlayUnitCameraFootLaw()
#ifdef CE_VERSION
        : (gIsCarrier ? CePlayUnitCameraCarrierLaw()
            : (gIsBomber ? CePlayUnitCameraBomberLaw()
                : (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT ? CePlayUnitCameraAircraftLaw() : CePlayUnitCameraVehicleLaw())));
#else
        : CePlayUnitCameraVehicleLaw();
#endif
    if (!CePlayUnitCameraBuild(&gUnitViewRig, lo, hi, camLaw, haveEye ? eye : NULL)) return false;
    // every unit starts in the wide view: a soldier whole in the picture, over his right shoulder, the reticle clear beside him (Close cuts him at the knees)
    CePlayUnitCameraReset(&gUnitViewState, identity, kCePlayUnitCameraWide);
    gUnitViewMade = true;
    gUnitViewHideBody = false;
    gUnitViewAimStart = 0.f;
    gUnitViewLastPose = CePlayUnitCameraPose();
    gUnitViewThird = kCePlayUnitCameraWide;
    gUnitViewFrame = gUnitViewNs = 0;
    return true;
}

bool IsOwnOrAttached(const CUnit *root, const CThing *candidate);

bool QueryUnitViewLimits(CUnit *unit, const float *at, const CePlayUnitCameraPose &wanted, CePlayUnitCameraLimits *limits)
{
#ifdef CE_VERSION
	if (!unit || !at || !limits || !MAP.mGeometryLoaded || WORLD.mWorldLevel < 0 ||
	    MAP.mGridWidth <= 1 || MAP.mGridHeight <= 1)
		return false;
	limits->arm = -1.f;
	limits->headroom = -1.f;
	bool any = false;
	const ULONG ignoreTypes = THING_TYPE_AMMUNITION | THING_TYPE_EXPLOSION |
	                          THING_TYPE_TREE | THING_TYPE_INFANTRY | THING_TYPE_ANIMAL;
	// 1. Overhead ceiling / bridge / roof check above the unit's root toward the camera anchor,
	//    skipping attached child/parent components so multi-part hulls never collapse their own headroom.
	if (wanted.anchor[2] < at[2] - 0.25f)
	{
		const FVector headStart(at[0], at[1], at[2] - 0.25f);
		const FVector headEnd(wanted.anchor[0], wanted.anchor[1], wanted.anchor[2] - 0.45f);
		const float headLen = (headEnd - headStart).Magnitude();
		if (headLen > 1e-3f)
		{
			const FVector headDir = (headEnd - headStart) * (1.f / headLen);
			float headOff = 0.f;
			for (int hop = 0; hop < 8 && headOff < headLen; ++hop)
			{
				CWorldLineColReport headHit;
				if (WORLD.FindFirstThingToHitLine(CLine(headStart + headDir * headOff, headEnd), unit, &headHit,
				        FALSE, TRUE, 2, ignoreTypes, FALSE) != kCollideNothing &&
				    isfinite(headHit.mDistToImpact) && headHit.mDistToImpact >= 0.f)
				{
					if (headHit.mHitThing && IsOwnOrAttached(unit, headHit.mHitThing))
					{
						headOff += headHit.mDistToImpact + 0.35f;
						continue;
					}
					const float d = headOff + headHit.mDistToImpact;
					if (d < headLen)
					{
						float freeHead = (0.25f + d) - 0.45f;
						if (freeHead < 0.f) freeHead = 0.f;
						limits->headroom = freeHead;
						any = true;
					}
				}
				break;
			}
		}
	}
	// 2. Third-person arm line-of-sight & terrain slope clearance from anchor toward eye,
	//    skipping attached child/parent components of multi-part units.
	if (!wanted.firstPerson && wanted.arm > 1e-3f)
	{
		float anchorZ = wanted.anchor[2];
		if (limits->headroom >= 0.f && at[2] - anchorZ > limits->headroom)
			anchorZ = at[2] - limits->headroom;
		const FVector anchor(wanted.anchor[0], wanted.anchor[1], anchorZ);
		const FVector armVec(wanted.eye[0] - wanted.anchor[0],
		                     wanted.eye[1] - wanted.anchor[1],
		                     wanted.eye[2] - wanted.anchor[2]);
		const float armLen = armVec.Magnitude();
		if (armLen > 1e-3f)
		{
			const FVector armDir = armVec * (1.f / armLen);
			const float wallPad = 0.45f;
			float maxArm = armLen;
			float armOff = 0.f;
			const float totalArm = armLen + wallPad;
			for (int hop = 0; hop < 8 && armOff < totalArm; ++hop)
			{
				CWorldLineColReport armHit;
				if (WORLD.FindFirstThingToHitLine(CLine(anchor + armDir * armOff, anchor + armDir * totalArm), unit, &armHit,
				        FALSE, TRUE, 2, ignoreTypes, FALSE) != kCollideNothing &&
				    isfinite(armHit.mDistToImpact) && armHit.mDistToImpact >= 0.f)
				{
					if (armHit.mHitThing && IsOwnOrAttached(unit, armHit.mHitThing))
					{
						armOff += armHit.mDistToImpact + 0.35f;
						continue;
					}
					float safeArm = (armOff + armHit.mDistToImpact) - wallPad;
					if (safeArm < 0.f) safeArm = 0.f;
					if (safeArm < maxArm)
					{
						maxArm = safeArm;
						limits->arm = maxArm;
						any = true;
					}
				}
				break;
			}
			const float minClear = gOnFoot ? (gUnitViewRig.span * 0.10f) : kLookClearance;
			FVector aGround = anchor;
			const float anchorFloor = MAP.Collide(aGround);
			if (isfinite(anchorFloor) && anchor.Z <= anchorFloor - 0.05f && maxArm > 1e-3f)
			{
				const int kSteps = 12;
				float prevS = 0.f;
				for (int i = 1; i <= kSteps; ++i)
				{
					const float s = maxArm * (float(i) / float(kSteps));
					FVector sample = anchor + armDir * s;
					const float gZ = MAP.Collide(sample);
					if (isfinite(gZ) && sample.Z > gZ - minClear)
					{
						float loS = prevS, hiS = s;
						for (int b = 0; b < 6; ++b)
						{
							const float midS = 0.5f * (loS + hiS);
							FVector midPt = anchor + armDir * midS;
							const float midG = MAP.Collide(midPt);
							if (isfinite(midG) && midPt.Z > midG - minClear)
								hiS = midS;
							else
								loS = midS;
						}
						limits->arm = loS;
						any = true;
						break;
					}
					prevS = s;
				}
			}
		}
	}
	return any;
#else
	(void)unit;
	(void)at;
	(void)wanted;
	(void)limits;
	return false;
#endif
}

FVector ClampUnitViewGround(FVector eye) {
    FVector ground = eye;
	const float groundZ = MAP.Collide(ground);
	const float waterZ = MAP.GetWaterLevel();
	const bool submerged = gIsSubmarine && gUnit && gUnit->GetPos().Z > waterZ + 1.f;
	const float surfZ = (!submerged && isfinite(waterZ) && waterZ < groundZ) ? waterZ : groundZ;
	const float floor = surfZ - (gOnFoot ? (gUnitViewRig.span * 0.10f) : kLookClearance);
	if (eye.Z > floor) eye.Z = floor;
	return eye;
}

bool UnitViewPose(const FVector &place, CePlayUnitCameraPose &pose) {
    CUnit *unit = Held();
    if (!MakeUnitView(unit)) return false;
    const unsigned long long frame = PortPresentCount();
    if (frame != gUnitViewFrame || !gUnitViewNs) {
        const unsigned long long now = ViewNs();
        const float dt = gUnitViewNs && now >= gUnitViewNs
            ? float(double(now - gUnitViewNs) * 1.0e-9) : 0.0f;
        CePlayUnitCameraAdvance(&gUnitViewState, gUnitViewRig,
            reinterpret_cast<size_t>(unit), GAME.IsPaused() ? 0.0f : dt);
        gUnitViewFrame = frame;
        gUnitViewNs = now;
    }
    const float at[3] = {place.X, place.Y, place.Z};
    if (!CePlayUnitCameraPoseFor(gUnitViewState, gUnitViewRig, at,
            gLookYaw, gLookPitch, NULL, NULL, &pose)) return false;
    CePlayUnitCameraLimits limits;
    if (QueryUnitViewLimits(unit, at, pose, &limits)) {
        if (!CePlayUnitCameraPoseFor(gUnitViewState, gUnitViewRig, at,
                gLookYaw, gLookPitch, NULL, &limits, &pose)) return false;
    }
    const FVector eye = ClampUnitViewGround(FVector(pose.eye[0], pose.eye[1], pose.eye[2]));
    pose.eye[0] = eye.X; pose.eye[1] = eye.Y; pose.eye[2] = eye.Z;
    gUnitViewAimStart = pose.aimStart;
    gUnitViewLastPose = pose;
#ifdef CE_VERSION
    gUnitViewHideBody = (gSpotter.enabled && gSpotter.mode != CE_SPOTTER_OFF) ? false : pose.hideBody;
#else
    gUnitViewHideBody = pose.hideBody;
#endif
    return true;
}

bool UnitViewHidesBody() {
#ifdef CE_VERSION
    if (gSpotter.enabled && gSpotter.mode != CE_SPOTTER_OFF) return false;
#endif
    return gUnitViewMade && gUnitViewRig.valid ? gUnitViewHideBody : gFootFirstPerson;
}

CePlayUnitLookLaw UnitLookLaw() {
    CePlayUnitLookLaw law = gOnFoot ? CePlayUnitFootLook() : CePlayUnitTankLook();
    if (gOnFoot) { law.pitchUp = -1.30f; law.pitchDown = 1.30f; }
    float *CeUnitLookExtraPitch();
    float *extra = CeUnitLookExtraPitch();
    if (extra[0] < law.pitchUp) law.pitchUp = extra[0];
    if (extra[1] > law.pitchDown) law.pitchDown = extra[1];
    return law;
}
float *CeUnitLookExtraPitch() { static float extra[2] = {0.f, 0.f}; return extra; }

const char *UnitViewName(int view) {
    if (view == kCePlayUnitCameraFirst) return "First person";
    if (gOnFoot) return view == kCePlayUnitCameraClose ? "Close shoulder" : "Wide shoulder";
    return view == kCePlayUnitCameraClose ? "Close view" : "Wide view";
}

FVector FootAimEye(const FVector &place)
{
    const float at[3] = {place.X, place.Y, place.Z};
    float point[3];
    CePlayUnitFootFirstEye(at, point);
    FVector eye(point[0], point[1], point[2]), ground(eye);
    const float floor = MAP.Collide(ground) - 0.25f;
    if (eye.Z > floor) eye.Z = floor;
    return eye;
}

FVector LookEye(const FVector &place)
{
    CePlayUnitCameraPose pose;
    if (UnitViewPose(place, pose)) return FVector(pose.eye[0], pose.eye[1], pose.eye[2]);
	const float at[3] = {place.X, place.Y, place.Z};
	float eye[3];
	if (gOnFoot && gFootFirstPerson) return FootAimEye(place);
	CePlayUnitLookEye(at, gLookYaw, gLookPitch, (gOnFoot ? CePlayUnitFootLook() : CePlayUnitTankLook()), eye);
	if (gOnFoot) { eye[0] += 0.42f*cosf(gLookYaw); eye[1] += 0.42f*sinf(gLookYaw); }
	FVector p(eye[0], eye[1], eye[2]);
	FVector ground = p;
	const float floor = MAP.Collide(ground) - (gOnFoot ? 0.3f : kLookClearance);
	if (p.Z > floor) p.Z = floor;
	return p;
}

FVector AdjustedFirstPersonEye(const FVector &eye)
{
	if (!gDriving || gOnFoot || !UnitViewHidesBody() || !gUnitViewMade || !gUnitViewRig.valid) return eye;
	const float firstFrac = gUnitViewState.rail > 1.f ? (gUnitViewState.rail >= 2.f ? 1.f : (gUnitViewState.rail - 1.f)) : 0.f;
	if (!(firstFrac > 0.f)) return eye;
	float adj[3] = {0.f, 0.f, 0.f};
	CePlayUnitFirstPersonEyeAdjust(gDrivenClass, gUnitViewRig.span, adj);
	const float cy = cosf(gLookYaw), sy = sinf(gLookYaw);
	FVector out = eye;
	out.X += (cy * adj[0] - sy * adj[1]) * firstFrac;
	out.Y += (sy * adj[0] + cy * adj[1]) * firstFrac;
	out.Z += adj[2] * firstFrac;
	FVector g = out;
	const float floorZ = MAP.Collide(g) - 0.35f;
	if (out.Z > floorZ) out.Z = floorZ;
	return out;
}

// The driven unit's camera: the player's look while the view is the look (the default), the game's own third-person camera on the unit otherwise. The game's interpolation
// between updates moves only the unit's place (GetOldPos), never the look, which is the player's at every frame.
class CeLookCamera : public CeTankCamera
{
public:
	explicit CeLookCamera(CUnit *unit) : CeTankCamera(unit) {}
	virtual FVector GetPos() { CThing *t = GetThing(); return t && gViewMode == kViewLook ? AdjustedFirstPersonEye(LookEye(t->GetPos())) : CeTankCamera::GetPos(); }
	virtual FMatrix GetOrientation() { return gViewMode == kViewLook ? LookOrientation() : CeTankCamera::GetOrientation(); }
	virtual FVector GetOldPos() { CThing *t = GetThing(); return t && gViewMode == kViewLook ? AdjustedFirstPersonEye(LookEye(t->GetOldPos())) : CeTankCamera::GetOldPos(); }
	virtual FMatrix GetOldOrientation() { return gViewMode == kViewLook ? LookOrientation() : CeTankCamera::GetOldOrientation(); }
};

void LookShown(CUnit *unit, CGenericCamera *view)
{
	if (gSpotter.enabled && gSpotter.mode != CE_SPOTTER_OFF)
	{
		const FVector upos = unit->GetRenderPos();
		const float uArr[3] = {upos.X, upos.Y, upos.Z};
		const float focusX = gSpotter.hasShell ? gSpotter.shellPos[0] : (gSpotter.hasImpact ? gSpotter.impactPos[0] : upos.X);
		const float focusY = gSpotter.hasShell ? gSpotter.shellPos[1] : (gSpotter.hasImpact ? gSpotter.impactPos[1] : upos.Y);
		const float waterZ = MAP.GetWaterLevel();
		auto surfaceAt = [](void *ctx, float x, float y) -> float
		{
			const float wz = *static_cast<const float *>(ctx);
			return CePlayUnitSurfaceAt(TerrainHeight, NULL, x, y, wz);
		};
		const float terrainZ = CePlayUnitSurfaceAt(TerrainHeight, NULL, focusX, focusY, waterZ);
		float e[3], r[3], f[3], d[3];
		if (CePlayUnitSpotterCameraPose(gSpotter, uArr, gLookYaw, terrainZ, e, r, f, d, surfaceAt, const_cast<float *>(&waterZ)))
		{
			gUnitViewHideBody = false;
			view->mPos = FVector(e[0], e[1], e[2]);
			view->mOrientation = FMatrix(FVector(r[0], f[0], d[0]), FVector(r[1], f[1], d[1]), FVector(r[2], f[2], d[2]));
			view->mZoom = 1.f;
			return;
		}
	}
	view->mPos = AdjustedFirstPersonEye(LookEye(unit->GetRenderPos()));
	view->mOrientation = LookOrientation();
	view->mZoom = 1.f;
}

#ifdef CE_PLAYUNIT_TEST
// Pointers are identity witnesses only; never dereference objects captured before release.
void ObserveSuccessorMotion()
{
	if (!gReturnedWitness || gTick < gReturnedWitnessTick) return;
	CUnit *witness = gReturnedWitness;
	gReturnedWitness = NULL;
	if (gReturnedWitnessLevel != GAME.GetCurrentLevel()) return;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
	{
		if ((void *)t != (void *)witness) continue;
		if (t->GetThingNumber() != gReturnedWitnessNumber || !(t->GetThingType() & THING_TYPE_UNIT)) return;
		CUnit *unit = (CUnit *)t;
		const FVector pos = unit->GetPos();
		const float dx = gHandbackIssuedDestination.X - gReturnedWitnessStart.X;
		const float dy = gHandbackIssuedDestination.Y - gReturnedWitnessStart.Y;
		const float mx = pos.X - gReturnedWitnessStart.X, my = pos.Y - gReturnedWitnessStart.Y;
		const bool advanced = (mx * dx + my * dy > 0.1f) &&
			((dx - mx) * (dx - mx) + (dy - my) * (dy - my) < dx * dx + dy * dy);
		Note("handback successor motion: active=%d advanced=%d", unit->GetAIState() != AI_OFF, advanced);
		return;
	}
}
// After a hand-back, "H tick x y z ai-state speed move-multiplier" for the returned unit every tick for 400 ticks (found by identity each tick, never read once gone): whether
// the AI carries it on.
CThing *gFollow = NULL;
int gFollowNumber = -1, gFollowLevel = -1;
unsigned gFollowUntil = 0;
void FollowReturned()
{
	if (!gFollow || !gOut) return;
	if (gTick > gFollowUntil || gFollowLevel != GAME.GetCurrentLevel()) { gFollow = NULL; return; }
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
	{
		if (t != gFollow || t->GetThingNumber() != gFollowNumber) continue;
		CUnit *u = (CUnit *)t;
		const FVector p = u->GetPos(), v = u->GetVelocity();
		fprintf(gOut, "H %u %.3f %.3f %.3f %d %.3f %.1f\n", gTick, p.X, p.Y, p.Z, (int)u->GetAIState(), sqrtf(v.X * v.X + v.Y * v.Y) * 20.f, u->GetMoveMultiplier());
		return;
	}
	fprintf(gOut, "H %u gone\n", gTick);
	gFollow = NULL;
}
void ObserveHandback()
{
	const bool sameLevel = gLevel == GAME.GetCurrentLevel();
	CUnit *unit = sameLevel ? Held() : NULL;
	if (unit && !unit->IsDying())
	{
		gFollow = unit;
		gFollowNumber = unit->GetThingNumber();
		gFollowLevel = GAME.GetCurrentLevel();
		gFollowUntil = gTick + 400;
	}
	CSquad *original = NULL;
	if (sameLevel)
	{
		ListIterator<CSquad> squads(&WORLD.GetSquadNB());
		for (CSquad *candidate = squads.First(); candidate; candidate = squads.Next())
			if (candidate == gObservedOriginalSquad && candidate->GetThingNumber() == gObservedOriginalSquadNumber
				&& !candidate->IsShuttingDown() && !candidate->IsDying()) original = candidate;
	}
	bool member = false;
	if (original && unit)
	{
		SPtrSet<CUnit> *members = original->GetUnits();
		ListIterator<CUnit> units(members);
		for (CUnit *candidate = units.First(); candidate; candidate = units.Next()) if (candidate == unit) member = true;
		delete members;
	}
	Note("handback observation: unit_live=%d same_team=%d original_squad_live=%d unit_link_restored=%d member_link_restored=%d ai_resumed=%d squad_ai_current=%d",
		unit && !unit->IsDying() && unit->GetLife() > 0.f, unit && unit->GetAllegiance() == gObservedAllegiance, original != NULL,
		unit && original && unit->GetSquad() == original, member, unit && unit->GetAIState() == gPrevAI,
		unit && original && unit->GetAIState() == original->GetAIState());
	if (gOnFoot && unit && unit == gFootObservedUnit)
		Note("foot handback: guide_restored=%d assignment_restored=%d ai_restored=%d",
		    unit->mGuide == gFootObservedGuide, unit->GetSquad() == gFootObservedSquad, unit->GetAIState() == gPrevAI);
	if (gHandbackIssuedPoint && unit)
	{
		const bool kept = unit->mGuide && unit->mGuide->mDestination.X == gHandbackIssuedDestination.X &&
			unit->mGuide->mDestination.Y == gHandbackIssuedDestination.Y && unit->mGuide->mDestination.Z == gHandbackIssuedDestination.Z;
		if (gHandbackExpectStop)
		{
			const FVector at = unit->GetPos();
			const bool stopped = unit->mGuide && unit->mGuide->mDestination.X == at.X &&
				unit->mGuide->mDestination.Y == at.Y && unit->mGuide->mDestination.Z == at.Z;
			Note("handback successor stop: accepted=%d", stopped);
		}
		Note("handback successor point: accepted=%d ai_active=%d", kept, unit->GetAIState() != AI_OFF);
		gReturnedWitness = unit;
		gReturnedWitnessNumber = unit->GetThingNumber();
		gReturnedWitnessLevel = GAME.GetCurrentLevel();
		gReturnedWitnessStart = unit->GetPos();
		gReturnedWitnessTick = gTick + 60;
	}
	if (gHandbackFixtureApplied && unit)
	{
		const bool destination = !gExpectedGuide || (unit->mGuide && unit->mGuide->mDestination.X == gExpectedDestination.X
			&& unit->mGuide->mDestination.Y == gExpectedDestination.Y && unit->mGuide->mDestination.Z == gExpectedDestination.Z);
		Note("handback fixture after: same_assignment=%d same_ai=%d same_destination=%d same_allegiance=%d",
			unit->GetSquad() == gExpectedSquad, unit->GetAIState() == gExpectedAI, destination, unit->GetAllegiance() == gExpectedAllegiance);
	}
}

// Isolated test worlds only: remove the other squad memberships through the native operation.
void TestLeaveOneMember(CNormalSquad *squad, CUnit *keep)
{
	SPtrSet<CUnit> *members = squad->GetUnits();
	ListIterator<CUnit> units(members);
	unsigned removed = 0;
	for (CUnit *candidate = units.First(); candidate; candidate = units.Next())
		if (candidate != keep && candidate->GetSquad() == squad) { squad->Unknown4e6f70(candidate); ++removed; }
	delete members;
	Note("handback fixture: other memberships removed=%u", removed);
}

#endif

// ---- the soldier's cadence (begin)
// A soldier moves every fourth tick (CInfantryUnit::Init's move multiplier), so a key waited up to two of his moves (eight ticks) before he stepped, and
// as long before he stopped. While he is driven he moves every tick, as a driven tank does (patch 0242); his own cadence comes back at the release.
CInfantryUnit *gFootCadenceUnit = NULL;
float gFootCadence = 0.f;
void FootCadenceTake(CUnit *u)
{
	if (!gOnFoot || !u || !(u->GetThingType() & THING_TYPE_INFANTRY)) return;
	CInfantryUnit *foot = (CInfantryUnit *)u;
	gFootCadenceUnit = foot;
	gFootCadence = foot->mMoveMultiplier;
	foot->mMoveMultiplier = 1.f;
}
void FootCadenceRelease(CUnit *u)
{
	if (gFootCadenceUnit && (CUnit *)gFootCadenceUnit == u && gFootCadence > 0.f) gFootCadenceUnit->mMoveMultiplier = gFootCadence;
	gFootCadenceUnit = NULL;
	gFootCadence = 0.f;
}
// ---- the soldier's cadence (end)

// ---- the direct law's guide (begin) ----------------------------------------------------------------------------------------------------
// While a unit is driven by the direct law its guide is this one; the unit's own guide is kept aside and restored on release. Each update the
// unit's move (CUnit::Move) asks its guide to steer: this one sets the two things the stock guide sets when it follows a path (CGroundVehicleGuide::Unknown3: the
// heading, then a velocity request along its facing), from what the player's keys ask (ce_playunit_rules.h, CePlayUnitTankMotionOf: speed, reverse, steering while
// it moves) eased in and out over a few ticks (CePlayUnitTankEaseLaw). The request is solved from the mover's own rule (CePlayUnitMoverRequest), so the hull moves at
// the eased speed along its facing after its next move; the heading is placed where the hull's own turning (CUnit::Unknown77: a tenth of the gap a move, at most
// its turn rate) gives the eased turn. Like the stock guide
// Player steering sets aside movement orders only while the player still owns the unit.
// weapon's own arming still holds the unit still (CUnit::Unknown76), as the original's units stop to shoot. When the unit is shut down with this guide in it (destroyed,
// the level cleared), the unit deletes it, and it deletes the kept guide with it.

class CeDriveGuide;
CeDriveGuide *gDriveGuide;				// the guide in the driven unit, NULL when there is none (cleared by its destructor)
void (*gClassDriveFn)(CUnit *) = NULL;	// optional class-specific motion handler (turret, aircraft, naval, artillery)
unsigned gOrdersSetAside;
CePlayUnitTankMotion gMotion;			// what the guide last applied (the probe prints it)
float gFootWalkX = 0.f, gFootWalkY = 0.f;	// the soldier's last walk direction: a glide to a stop keeps it

// Whether the grid lets a unit stand at p: a place off the grid's map is closed.
bool GridOpen(COccupancyGrid *grid, const FVector &p)
{
	if (!grid || !(p.X >= 0.f && p.X < 512.f && p.Y >= 0.f && p.Y < 512.f)) return false;
	return grid->UnknownCell(p) != FALSE;
}

// Walk with the view. The native infantry mover owns terrain and animation. The speed eases toward the soldier's own cruise, the speed the game's own
// infantry guide gives him (CInfantryGuide asks a fifth of his top speed a move, which the mover settles at), with the tank's ease law (CePlayUnitTankEaseLaw):
// most of it in two ticks, the walker's glide when the keys are let go. On the ground the eased speed is this tick's velocity along the walk, and the request
// is the one that holds it through his next move (CePlayUnitMoverRequest).
void WalkFoot(CUnit *unit)
{
	float x, y;
	const bool moving = CePlayUnitFootDirection(gLookYaw, gApplied.forward, gApplied.back, gApplied.turn, x, y);
	unit->mUnknown120.mYaw = gLookYaw;
	const FVector pos = unit->GetPos(), v = unit->GetVelocity();
	COccupancyGrid *grid = unit->GetOccupancyGrid();
	const bool blocked = moving && grid && GridOpen(grid, pos) && !GridOpen(grid, pos + FVector(x, y, 0.f));
	const float now = sqrtf(v.X * v.X + v.Y * v.Y);
	if (moving && !blocked) { gFootWalkX = x; gFootWalkY = y; }
	if (!moving && now < 1e-5f) return;
	const float top = unit->Unknown111() / 20.f, friction = unit->Unknown72();
	const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	const float speed = blocked ? 0.f : CePlayUnitEaseToward(now, moving ? cruise : 0.f, ease.speedRise, ease.speedFall, ease.settle * top);
	const FVector want(gFootWalkX * speed, gFootWalkY * speed, 0.f);
	FVector from = v;
	if ((unit->IsOnGround() || unit->IsInWater()) && unit->Unknown76())
	{
		from.X = want.X;
		from.Y = want.Y;
		unit->SetVelocity(from);
	}
	float rx, ry;
	if (CePlayUnitMoverRequest(from.X, want.X, friction, 1, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, 1, ry))
		unit->SetUnknown14C(FVector(rx, ry, 0.f));
	else if (moving && !blocked)
		unit->SetUnknown14C(FVector(x * top * 4.f, y * top * 4.f, 0.f));
}

// A new AI state, allegiance, or squad can reclaim the unit before the next input tick.
bool AnotherUnitOwner(CUnit *unit)
{
	return unit->GetAllegiance() != gPossessedAllegiance || unit->GetAIState() != AI_OFF ||
		(((gOnFoot && !gFootNormalSquad) || gDeliveryAssigned || gRelaxedAssigned) ? !FootKeepsAssignment(unit) : unit->GetSquad() != NULL);
}

class CeDriveGuide : public CGuide
{
public:
	CGuide *mStock;
	bool mSuccessorOrder = false;
	float mTurn;	// the eased turn, radians a tick, left positive
	CeDriveGuide(CUnit *unit, CGuide *stock) : CGuide(unit), mStock(stock), mTurn(0.f) {}
	virtual ~CeDriveGuide()
	{
		if (gDriveGuide == this) gDriveGuide = NULL;
		if (gFootCadenceUnit && (CUnit *)gFootCadenceUnit == mUnit) { gFootCadenceUnit = NULL; gFootCadence = 0.f; }
		CGuide *stock = mStock;
		mStock = NULL;
		if (stock) delete stock;
	}
	virtual void Unknown3()
	{
		CUnit *u = GetUnit();
		if (u->IsDying()) { u->Stop(); return; }
		u->SetUnknown14C(FVector(0, 0, 0));
		if (gOnFoot) { WalkFoot(u); return; }
		if (gClassDriveFn) { gClassDriveFn(u); return; }
		const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_TANK].law;
		CePlayUnitTankMotion m = CePlayUnitTankMotionOf(u->GetCurrentOrientation().mYaw, gApplied.forward, gApplied.back, gApplied.turn, law.steerLead, law.reverseShare, law.turnSlow);
		const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
		const float yaw = u->GetCurrentOrientation().mYaw;
		const float mult = u->GetMoveMultiplier() > 1.f ? u->GetMoveMultiplier() : 1.f;
		const float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.f;
		const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
		mTurn = CePlayUnitEaseToward(mTurn, -steer * rate, ease.turnRise, ease.turnFall, ease.settle * rate);
		m.yaw = CePlayUnitWrap(yaw + mTurn / (0.1f * mult));
		u->mUnknown120.mYaw = m.yaw;
		const FVector ahead(-sinf(yaw), cosf(yaw), 0.f);
		bool blocked = false;
		if (m.share != 0.f)
		{
			const FVector pos = u->GetPos();
			COccupancyGrid *grid = u->GetOccupancyGrid();
			if (grid)
			{
				const float guarded = CePlayUnitTankGuard(m.share, GridOpen(grid, pos), GridOpen(grid, pos + ahead), GridOpen(grid, pos - ahead));
				blocked = guarded != m.share;
				m.share = guarded;
			}
		}
		gMotion = m;
		const float top = u->Unknown111() / 20.f;
		const float friction = u->Unknown72();
		const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);	// the class's own speed under the stock guide's request
		const FVector v = u->GetVelocity();
		const float along = v.X * ahead.X + v.Y * ahead.Y;
		// a closed cell stops the tank at once, as the stock guide does; otherwise the speed eases from what the hull is doing now toward the share of its cruise
		const float speed = blocked ? 0.f : CePlayUnitEaseToward(along, cruise * m.share, ease.speedRise, ease.speedFall, ease.settle * top);
		const FVector want = u->GetOrientation() * FVector(0.f, speed, 0.f);
		const int steps = (int)mult;
		// The mover has already used last tick's request this tick (CGroundUnit::Move runs before CUnit::Move asks the guide), so on the ground, where that
		// request is all that drives the hull, the eased speed is this tick's velocity, and the request is the one that holds it through the next move. In the
		// air (a bump, a fall) the mover's own physics stand and only the request is set.
		const bool grounded = (u->IsOnGround() || u->IsInWater() || !u->ObeyGravity()) && u->Unknown76();
		FVector from = v;
		if (grounded)
		{
			from.X = want.X;
			from.Y = want.Y;
			u->SetVelocity(from);
		}
		float rx, ry;
		if (CePlayUnitMoverRequest(from.X, want.X, friction, steps, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, steps, ry))
			u->SetUnknown14C(FVector(rx, ry, 0.f));
		else if (m.share != 0.f)
			u->SetUnknown14C(u->GetOrientation() * FVector(0.f, top * 4.f * m.share, 0.f));
	}
	virtual void GoToPoint(FVector destination, BOOL how)
	{
		if (mStock && AnotherUnitOwner(mUnit))
		{
			mStock->GoToPoint(destination, how);
			mSuccessorOrder = true;
		}
		else ++gOrdersSetAside;
	}
	virtual void Unknown5(FVector) { ++gOrdersSetAside; }
	virtual void Unknown6(FVector) { ++gOrdersSetAside; }
	virtual void Unknown7(FVector) { ++gOrdersSetAside; }
	virtual void Stop()
	{
		if (mStock && AnotherUnitOwner(mUnit))
		{
			mStock->Stop();
			mSuccessorOrder = true;
		}
		mMode = 0; mDestination = mUnit->GetPos(); mUnit->mUnknown14C = FVector(0, 0, 0);
	}
	virtual CNormalSquadUnknownD4 *GetPath() { return mStock ? mStock->GetPath() : NULL; }
};

// The direct law's guide goes into the unit (it keeps the unit's own); false when the unit has no guide of its own, which leaves the first experiment's law.
bool InstallDriveGuide(CUnit *u)
{
	if (gPathDrive || gDriveGuide || !u->mGuide) return false;
	CeDriveGuide *g = new (MEMTYPE_GUIDE) CeDriveGuide(u, u->mGuide);
	u->mGuide = g;
	gDriveGuide = g;
	FootCadenceTake(u);
	gOrdersSetAside = 0;
	memset(&gMotion, 0, sizeof(gMotion));
	return true;
}

// Restore the stock guide. Stop player motion unless a new AI owner already gave it an order.
void RemoveDriveGuide()
{
	gClassDriveFn = NULL;
	CeDriveGuide *g = gDriveGuide;
	if (!g) return;
	gDriveGuide = NULL;
	CUnit *u = g->GetUnit();
	FootCadenceRelease(u);
	if (u && u->mGuide == g)
	{
		u->mGuide = g->mStock;
		g->mStock = NULL;
		if (u->mGuide && !gOnFoot && !g->mSuccessorOrder) u->mGuide->Stop();
	}
	delete g;
}
// ---- the direct law's guide (end) ------------------------------------------------------------------------------------------------------

// ---- all-class locomotion, transport unload, ballistic arc & spotter helpers -----------------------------------------------------------

CePlayUnitFlightParams FlightParamsFor(CUnit *u)
{
	if (!u) return CePlayUnitFighterParams();
	const char *cls = u->_GetClassName();
	if (!strcmp(cls, "CCarrier") || !strcmp(cls, "CFenrir"))
		return CePlayUnitCarrierParams();
	if (!strcmp(cls, "CDropship"))
		return CePlayUnitDropshipParams();
	if (!strcmp(cls, "CBomber") || !strcmp(cls, "CDiveBomber") || !strcmp(cls, "CGroundAttackAircraft"))
		return CePlayUnitBomberParams();
	return CePlayUnitFighterParams();
}

void DriveTurret(CUnit *u)
{
	// Stationary gun turret / emplacement: zero linear motion, native turret slew tracks player aim point.
	u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
	u->SetVelocity(FVector(0.f, 0.f, 0.f));
}

void DriveAircraft(CUnit *u)
{
	const CePlayUnitFlightParams params = FlightParamsFor(u);
	const FVector pos = u->GetPos();
	const float groundZ = MAP.Collide(pos);
	const float waterZ = MAP.GetWaterLevel();
	const float surfaceZ = groundZ < waterZ ? groundZ : waterZ;
	float velTick[3] = {0.f, 0.f, 0.f};
	CePlayUnitFlightStep(&gFlightState, params, 0.05f, gApplied.forward, gApplied.back, gApplied.turn,
	                     gLookYaw, gLookPitch, gBoostHeld, pos.Z, surfaceZ, velTick);
	// Keep aircraft safely inside the playable 512x512 sector.
	if (pos.X < 14.f && velTick[0] < 0.f) velTick[0] = 0.f;
	if (pos.X > 498.f && velTick[0] > 0.f) velTick[0] = 0.f;
	if (pos.Y < 14.f && velTick[1] < 0.f) velTick[1] = 0.f;
	if (pos.Y > 498.f && velTick[1] > 0.f) velTick[1] = 0.f;

	u->mUnknown120 = CEulerAngles(gFlightState.yaw, gFlightState.pitch, gFlightState.roll);
	u->mCurrentOrientation = u->mUnknown120;
	u->GetOrientation() = FMatrix(gFlightState.yaw, gFlightState.pitch, gFlightState.roll);
	u->SetVelocity(FVector(velTick[0], velTick[1], velTick[2]));
	u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
	u->SetUnknown174(fabsf(gFlightState.roll) > 0.12f || gBoostHeld ? 1.f : 0.f);
	if (!strcmp(u->_GetClassName(), "CPlane")) ((CPlane *)u)->OpenWings();
	else if (!strcmp(u->_GetClassName(), "CCarver")) ((CCarver *)u)->OpenWings();
	else if (!strcmp(u->_GetClassName(), "CDiveBomber")) ((CDiveBomber *)u)->OpenBay();
	else if (!strcmp(u->_GetClassName(), "CGroundAttackAircraft")) ((CGroundAttackAircraft *)u)->OpenBay();
	else if (!strcmp(u->_GetClassName(), "CDropship"))
	{
		CDropship *ship = (CDropship *)u;
		if (ship->mDoorState == 5 && ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh() &&
		    ship->GetRenderAnimation() == ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("wingflat"))
			ship->mDoorState = 0;
	}
}

void DriveNaval(CUnit *u)
{
	const bool isBoat = !strcmp(u->_GetClassName(), "CBoat");
	const bool isSub = !strcmp(u->_GetClassName(), "CSubmarine");
	CBoat *boat = isBoat ? (CBoat *)u : NULL;
	const float yaw = u->GetCurrentOrientation().mYaw;
	const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_NAVAL].law;
	const CePlayUnitTankMotion m = CePlayUnitTankMotionOf(yaw, gApplied.forward, gApplied.back, gApplied.turn,
	                                                      law.steerLead, law.reverseShare, law.turnSlow);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.03f;
	const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
	// If already beached/landed, clear stale open-water event 8000 landings immediately and allow reverse off beaches once ramp is closed or cargo is empty.
	if (boat && boat->mLanded)
	{
		const FVector bowDir = u->GetOrientation().GetColumnY();
		const FVector bowPos = u->GetPos() + bowDir * (u->GetRadius() > 3.f ? u->GetRadius() : 6.f);
		const bool bowInOpenWater = MAP.Collide(bowPos) >= MAP.GetWaterLevel() + 1.2f &&
		                            MAP.Collide(u->GetPos()) >= MAP.GetWaterLevel() + 1.2f;
		if ((!gUnloadPending && bowInOpenWater) ||
		    (gApplied.back > 0.1f && (!boat->mDeploying || TransportCargoCount(u) <= 0)))
		{
			if (boat->mDeploying)
			{
				if (boat->mUnknown1F0 != 0) boat->Unknown83();
				boat->mDeploying = FALSE;
			}
			boat->mLanded = FALSE;
			boat->mBeachCount = 0;
			if (u->mUnitData) u->mUnknown12C.mYaw = u->mUnitData->mTurnRate;
			rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.03f;
		}
		else
		{
			u->SetVelocity(FVector(0.f, 0.f, 0.f));
			u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
			return;
		}
	}
	const float nextYaw = CePlayUnitWrap(yaw - steer * rate);
	u->mUnknown120.mYaw = nextYaw;
	u->mCurrentOrientation.mYaw = nextYaw;
	u->GetOrientation() = FMatrix(nextYaw, u->mCurrentOrientation.mPitch, u->mCurrentOrientation.mRoll);

	const FVector ahead(-sinf(nextYaw), cosf(nextYaw), 0.f);
	const FVector pos = u->GetPos();
	float share = m.share;
	// Prevent driving deep inland over hills while still letting the bow nose right up onto beaches.
	const float waterZ = MAP.GetWaterLevel();
	const float shoreGuard = isSub ? (waterZ + 1.5f) : (waterZ - 1.4f);
	if (share > 0.f)
	{
		FVector probe = pos + ahead * 6.f;
		const float aheadGround = MAP.Collide(probe);
		if (aheadGround < shoreGuard) share = 0.f;
	}
	else if (share < 0.f)
	{
		FVector probe = pos - ahead * 6.f;
		const float backGround = MAP.Collide(probe);
		if (backGround < shoreGuard) share = 0.f;
	}
	if (pos.X + ahead.X * share * 6.f < 10.f || pos.X + ahead.X * share * 6.f > 502.f
		|| pos.Y + ahead.Y * share * 6.f < 10.f || pos.Y + ahead.Y * share * 6.f > 502.f)
		share = 0.f;

	const float top = u->Unknown111() / 20.f;
	const FVector v = u->GetVelocity();
	const float along = v.X * ahead.X + v.Y * ahead.Y;
	const float speed = CePlayUnitEaseToward(along, top * share, ease.speedRise, ease.speedFall, ease.settle * top);
	float vz = isBoat ? 0.f : (isfinite(v.Z) ? v.Z : 0.f);
	if (isSub)
	{
		CSubmarine *sub = (CSubmarine *)u;
		const int prevState = sub->mDiveState;
		int wantState = prevState;
		CePlayUnitSubmarineDepthStep(pos.Z, waterZ, MAP.Collide(pos), gSubAscendHeld, gSubDescendHeld, 0.05f, &vz, &wantState);
		if (wantState == 1 && prevState != 1 && prevState != 0)
			sub->Dive();
		else if (wantState == 3 && prevState != 3 && prevState != 2)
			sub->Surface();
		sub->mDiveState = wantState;
		// CSubmarine::Dive() deactivates attached deck guns while CSubmarine::Surface() does not reactivate them.
		// Reactivate only on the surfacing edge (prevState != 2) so CComponent::Activate() is never restarted
		// mid-animation every tick while free fire is off, and keep children under AI_OFF while piloted.
		if (wantState == 2 && prevState != 2)
		{
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (child && !child->IsDying())
				{
					if (!child->Active()) child->Activate();
					child->SetAIState(AI_OFF);
					if (child->mUnknown168 == 1)
					{
						child->mUnknown168 = 0;
						child->mUnknown1E8 = 0;
						child->mUnknown1EC = 0;
					}
				}
			}
		}
	}
	u->SetVelocity(FVector(ahead.X * speed, ahead.Y * speed, vz));
	u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
}

void DriveArtillery(CUnit *u)
{
	// Deployed artillery holds firm while firing; W/S automatically packs up so the player can relocate.
	if (u->mUnitData && u->mUnitData->mUnknown108 && u->mDeployState != 0)
	{
		if (u->mDeployState == 4 && (gApplied.forward > 0.25f || gApplied.back > 0.25f))
			u->StartUndeploying();
		u->SetVelocity(FVector(0.f, 0.f, 0.f));
		u->SetUnknown14C(FVector(0.f, 0.f, 0.f));
		return;
	}
	// Mobile artillery uses the standard tracked vehicle direct law.
	const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_ARTILLERY].law;
	CePlayUnitTankMotion m = CePlayUnitTankMotionOf(u->GetCurrentOrientation().mYaw, gApplied.forward, gApplied.back, gApplied.turn, law.steerLead, law.reverseShare, law.turnSlow);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	const float yaw = u->GetCurrentOrientation().mYaw;
	const float mult = u->GetMoveMultiplier() > 1.f ? u->GetMoveMultiplier() : 1.f;
	const float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.f;
	const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
	const float turnStep = -steer * rate;
	m.yaw = CePlayUnitWrap(yaw + turnStep / (0.1f * mult));
	u->mUnknown120.mYaw = m.yaw;
	const FVector ahead(-sinf(yaw), cosf(yaw), 0.f);
	bool blocked = false;
	if (m.share != 0.f)
	{
		const FVector pos = u->GetPos();
		COccupancyGrid *grid = u->GetOccupancyGrid();
		if (grid)
		{
			const float guarded = CePlayUnitTankGuard(m.share, GridOpen(grid, pos), GridOpen(grid, pos + ahead), GridOpen(grid, pos - ahead));
			blocked = guarded != m.share;
			m.share = guarded;
		}
	}
	gMotion = m;
	const float top = u->Unknown111() / 20.f;
	const float friction = u->Unknown72();
	const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);
	const FVector v = u->GetVelocity();
	const float along = v.X * ahead.X + v.Y * ahead.Y;
	const float speed = blocked ? 0.f : CePlayUnitEaseToward(along, cruise * m.share, ease.speedRise, ease.speedFall, ease.settle * top);
	const FVector want = u->GetOrientation() * FVector(0.f, speed, 0.f);
	const int steps = (int)mult;
	const bool grounded = (u->IsOnGround() || u->IsInWater() || !u->ObeyGravity()) && u->Unknown76();
	FVector from = v;
	if (grounded) { from.X = want.X; from.Y = want.Y; u->SetVelocity(from); }
	float rx, ry;
	if (CePlayUnitMoverRequest(from.X, want.X, friction, steps, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, steps, ry))
		u->SetUnknown14C(FVector(rx, ry, 0.f));
	else if (m.share != 0.f)
		u->SetUnknown14C(u->GetOrientation() * FVector(0.f, top * 4.f * m.share, 0.f));
}

void DriveMech(CUnit *u)
{
	// Walkers & mechs (CMech, CWarspite, CThunderHead, CGillM): direct leg-driven locomotion plus torso/pitch aim tracking.
	const CePlayUnitLaw &law = gLaw ? *gLaw : CePlayUnitClasses()[CE_PLAYUNIT_CLASS_MECH].law;
	const float yaw = u->GetCurrentOrientation().mYaw;
	CePlayUnitTankMotion m = CePlayUnitTankMotionOf(yaw, gApplied.forward, gApplied.back, gApplied.turn, law.steerLead, law.reverseShare, law.turnSlow);
	const CePlayUnitTankEase &ease = CePlayUnitTankEaseLaw();
	const float mult = u->GetMoveMultiplier() > 1.f ? u->GetMoveMultiplier() : 1.f;
	const float rate = u->mUnknown12C.mYaw > 0.f ? u->mUnknown12C.mYaw : 0.04f;
	const float steer = gApplied.turn > 1.f ? 1.f : (gApplied.turn < -1.f ? -1.f : gApplied.turn);
	const float turnStep = -steer * rate;
	m.yaw = CePlayUnitWrap(yaw + turnStep / (0.1f * mult));
	u->mUnknown120.mYaw = m.yaw;

	const FVector ahead(-sinf(yaw), cosf(yaw), 0.f);
	bool blocked = false;
	if (m.share != 0.f)
	{
		const FVector pos = u->GetPos();
		COccupancyGrid *grid = u->GetOccupancyGrid();
		if (grid)
		{
			const float guarded = CePlayUnitTankGuard(m.share, GridOpen(grid, pos), GridOpen(grid, pos + ahead), GridOpen(grid, pos - ahead));
			blocked = guarded != m.share;
			m.share = guarded;
		}
	}
	gMotion = m;
	const float top = u->Unknown111() / 20.f;
	const float friction = u->Unknown72();
	const float cruise = CePlayUnitMoverCruise(top * 4.f, friction, top);
	const FVector v = u->GetVelocity();
	const float along = v.X * ahead.X + v.Y * ahead.Y;
	const float speed = blocked ? 0.f : CePlayUnitEaseToward(along, cruise * m.share, ease.speedRise, ease.speedFall, ease.settle * top);
	const FVector want = u->GetOrientation() * FVector(0.f, speed, 0.f);
	const int steps = (int)mult;
	const bool grounded = (u->IsOnGround() || u->IsInWater() || !u->ObeyGravity()) && u->Unknown76();
	FVector from = v;
	if (grounded) { from.X = want.X; from.Y = want.Y; u->SetVelocity(from); }
	float rx, ry;
	if (CePlayUnitMoverRequest(from.X, want.X, friction, steps, rx) && CePlayUnitMoverRequest(from.Y, want.Y, friction, steps, ry))
		u->SetUnknown14C(FVector(rx, ry, 0.f));
	else if (m.share != 0.f)
		u->SetUnknown14C(u->GetOrientation() * FVector(0.f, top * 4.f * m.share, 0.f));

	// CThunderHead tracks torso elevation toward player aim point so its child weapon mounts align cleanly.
	if (!strcmp(u->_GetClassName(), "CThunderHead") && gAimValid)
	{
		CThunderHead *th = (CThunderHead *)u;
		const FVector d = gAimPoint - u->GetPos();
		const float horiz = sqrtf(d.X * d.X + d.Y * d.Y);
		if (horiz > 1.f)
			th->mTargetPitch = CePlayUnitClamp(atan2f(d.Z, horiz), -0.75f, 0.55f);
	}
}

int EvaluateUnloadFor(CUnit *u)
{
	if (!u) return CE_NAVAL_NO_CARGO;
	const int cargo = TransportCargoCount(u);
	if (!strcmp(u->_GetClassName(), "CBoat"))
	{
		CBoat *boat = (CBoat *)u;
		const FVector ahead = u->GetOrientation().GetColumnY();
		const FVector bowProbe = u->GetPos() + ahead * (u->GetRadius() > 3.f ? u->GetRadius() : 6.f);
		const float bowGround = MAP.Collide(bowProbe);
		return CePlayUnitNavalEvaluateUnload(cargo, boat->mDeploying != FALSE, boat->mLanded != FALSE,
		                                     boat->mUnknown1F0 != 0, bowGround, MAP.GetWaterLevel());
	}
	if (!strcmp(u->_GetClassName(), "CDropship"))
	{
		CDropship *ship = (CDropship *)u;
		const FVector pos = u->GetPos();
		const float groundZ = MAP.Collide(pos);
		const float alt = groundZ - pos.Z;
		return CePlayUnitDropshipEvaluateUnload(cargo, ship->mDoorState == 4, alt, groundZ, MAP.GetWaterLevel());
	}
	return CE_NAVAL_NO_CARGO;
}

bool SpawnEmbarkedCargo(CUnit *u)
{
	if (!u) return false;
	bool spawnedAny = false;
	const float now = EVENT_MANAGER.GetTime();
	ListIterator<CSpawner> spawners(&u->mSpawners);
	for (CSpawner *s = spawners.First(); s; s = spawners.Next())
	{
		if (!s->mData) continue;
		if (s->mUnknown3D8 >= s->mData->mAmount) continue;
		if (s->Unknown4e4420()) continue;
		s->mEnabled = TRUE;
		if (s->mUnknown3E0 >= now) s->mUnknown3E0 = now - 0.05f;
		if (s->DoSpawn()) spawnedAny = true;
	}
	return spawnedAny;
}

bool HandleManualUnload(CUnit *u, bool pressed)
{
	if (!u) return false;
	const int status = EvaluateUnloadFor(u);
	if (pressed)
	{
		if (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY && u->mUnitData && u->mUnitData->mUnknown108)
		{
			if (u->mDeployState == 4) { u->StartUndeploying(); CePlayUnitNotice("Packing artillery.", NULL); }
			else if (u->mDeployState == 0) { u->StartDeploying(); CePlayUnitNotice("Deploying artillery.", NULL); }
			CFrontEnd::PlaySound(FES_SELECT);
			return true;
		}
		if (!strcmp(u->_GetClassName(), "CBoat"))
		{
			if (TransportCargoCount(u) <= 0) { CePlayUnitNotice("No embarked troops left.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			if (status == CE_NAVAL_AT_SEA) { CePlayUnitNotice("Move closer to shore to unload.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			CBoat *boat = (CBoat *)u;
			if (!boat->mLanded) boat->Unknown93();
			if (!boat->mDeploying) boat->Unknown82();
			gUnloadPending = true;
			gUnloadWaitTicks = 0;
			CePlayUnitNotice("Lowering landing ramp.", "Deploying embarked troops.");
			CFrontEnd::PlaySound(FES_SELECT);
			return true;
		}
		if (!strcmp(u->_GetClassName(), "CDropship"))
		{
			if (TransportCargoCount(u) <= 0) { CePlayUnitNotice("No embarked troops left.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			if (status == CE_NAVAL_AT_SEA) { CePlayUnitNotice("Descend over land to drop cargo.", NULL); CFrontEnd::PlaySound(FES_BACK); return true; }
			CDropship *ship = (CDropship *)u;
			ship->mDoorState = 4;
			ship->mUnknown2A4 = 1.0f;
			if (ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh())
			{
				EAnimMode anim = ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("dooropen");
				if (anim != AM_INVALID) ship->SetAnimMode(anim, TRUE, TRUE);
			}
			gUnloadPending = true;
			gUnloadWaitTicks = 0;
			CePlayUnitNotice("Opening bay doors.", "Deploying embarked troops.");
			CFrontEnd::PlaySound(FES_SELECT);
			return true;
		}
	}
	if (gUnloadPending)
	{
		++gUnloadWaitTicks;
		const bool isDropship = !strcmp(u->_GetClassName(), "CDropship");
		const bool readyNow = (isDropship ? (((CDropship *)u)->mDoorState == 4) : (u->mUnknown1F0 != 0)) || gUnloadWaitTicks >= 24;
		if (readyNow)
		{
			if (TransportCargoCount(u) <= 0)
			{
				if (isDropship && ((CDropship *)u)->AnySpawnerUnknown4e4420())
					return false;
				gUnloadPending = false;
				if (!strcmp(u->_GetClassName(), "CBoat"))
				{
					CBoat *boat = (CBoat *)u;
					if (boat->mDeploying) boat->Unknown83();
				}
				else if (isDropship)
				{
					CDropship *ship = (CDropship *)u;
					ship->mUnknown1F0 = 0;
					if (ship->mDoorState == 4)
					{
						if (ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh() &&
						    ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("doorclosing") != AM_INVALID)
						{
							ship->Unknown448120();
						}
						else
						{
							ship->mDoorState = 0;
							if (ship->GetRenderThing() && ship->GetRenderThing()->GetRTMesh())
							{
								EAnimMode anim = ship->GetRenderThing()->GetRTMesh()->GetAnimModeByName("wingflat");
								if (anim != AM_INVALID) ship->SetAnimMode(anim, TRUE, TRUE);
							}
						}
					}
				}
			}
			else if (gUnloadWaitTicks % 10 == 0 || gUnloadWaitTicks == 1)
			{
				SpawnEmbarkedCargo(u);
			}
		}
	}
	return false;
}

// Resolves a weapon's real launch emitter position and orientation (zero-seeded so CUnit::GetLaunchPosition's
// own fallback runs cleanly; falls back to w->GetPrimaryPosition()/Orientation() and finally root + lift).
void WeaponMuzzle(CUnit *u, CWeapon *w, float fallbackLift, bool renderPos, FVector *outPos, FMatrix *outOri)
{
	FVector pos(0.f, 0.f, 0.f);
	FMatrix ori = ID_FMATRIX;
	if (u && w)
	{
		u->GetLaunchPosition(w, 0, pos, ori, renderPos ? TRUE : FALSE);
		if (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f)
		{
			pos = w->GetPrimaryPosition();
			ori = w->GetPrimaryOrientation();
			if (renderPos && u)
				pos = pos + (u->GetRenderPos() - u->GetPos());
		}
	}
	if (!isfinite(pos.X) || !isfinite(pos.Y) || !isfinite(pos.Z) || (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f))
	{
		if (u)
		{
			pos = (renderPos ? u->GetRenderPos() : u->GetPos()) + FVector(0.f, 0.f, -fallbackLift);
			ori = renderPos ? u->GetRenderOrientation() : u->GetOrientation();
		}
	}
	if (outPos) *outPos = pos;
	if (outOri) *outOri = ori;
}

// Matches CWeapon::Unknown509140 (src/weapon.cpp:1090-1114): in BEA +Z-down, mMaxDeflection is the lower
// (more negative / higher-elevation) bound and mMinDeflection is the upper bound; unless mUnknown98 is set,
// both are relative to GetPrimaryOrientation()'s elevation. Returns false when the deflection band is empty.
bool WeaponBallisticBounds(CWeapon *w, float speed, float *outMinPitch, float *outMaxPitch)
{
	float lo = -1.22f, hi = 0.35f;
	if (w && w->mMode)
	{
		float loRaw = w->mMode->mMaxDeflection;
		float hiRaw = w->mMode->mMinDeflection;
		if (isfinite(loRaw) && isfinite(hiRaw))
		{
			if (!w->mUnknown98)
			{
				const FVector baseVel = w->GetPrimaryOrientation() * FVector(0.f, speed, 0.f);
				const float el = baseVel.Elevation();
				if (isfinite(el)) { loRaw += el; hiRaw += el; }
			}
			if (loRaw >= hiRaw) return false; // empty deflection band: native pitch is undefined
			lo = loRaw;
			hi = hiRaw;
		}
	}
	if (lo < -1.50f) lo = -1.50f;
	if (hi >  1.50f) hi =  1.50f;
	if (!(lo < hi)) return false;
	if (outMinPitch) *outMinPitch = lo;
	if (outMaxPitch) *outMaxPitch = hi;
	return true;
}

CWeapon *FireWeapon(CUnit *u, bool assign);

bool UnitHasBallisticWeapon(CUnit *u, CWeapon **outWeapon)
{
	if (outWeapon) *outWeapon = NULL;
	if (!u || (gDrivenClass != CE_PLAYUNIT_CLASS_ARTILLERY && gDrivenClass != CE_PLAYUNIT_CLASS_TURRET && gDrivenClass != CE_PLAYUNIT_CLASS_AIRCRAFT))
		return false;
	CWeapon *w = u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false);
	if (gDrivenClass == CE_PLAYUNIT_CLASS_TURRET)
	{
		// Only show a ballistic arc when the turret's active weapon itself fires ballistic shells
		// (e.g. Warspite Pulse Laser is straight-line; do not fall back to its secondary Warspite Shell).
		if (!w || !w->mMode || !w->mMode->mRound) return false;
		if (!w->mMode->mRound->IsBallistic()) return false;
		if (outWeapon) *outWeapon = w;
		return true;
	}
	if (!w || !w->mMode || !w->mMode->mRound || (!w->mMode->mRound->IsBallistic() && !(w->mMode->mRound->mGravity > 0.01f)))
	{
		ListIterator<CWeapon> weapons(&u->mWeapons);
		for (CWeapon *cand = weapons.First(); cand; cand = weapons.Next())
			if (cand->mMode && cand->mMode->mRound)
			{
				if (cand->mMode->mRound->IsBallistic() || cand->mMode->mRound->mGravity > 0.01f) { w = cand; break; }
				if (!w) w = cand;
			}
	}
	if (!w || !w->mMode || !w->mMode->mRound) return false;
	if (outWeapon) *outWeapon = w;
	if (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
		return w->mMode->mRound->IsBallistic() != FALSE || w->mMode->mRound->mGravity > 0.01f;
	return w->mMode->mRound->IsBallistic() != FALSE || gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY;
}

void UpdateBallisticAndSpotter(CUnit *u)
{
	memset(&gBallisticArc, 0, sizeof(gBallisticArc));
	CWeapon *w = NULL;
	if (!u || !UnitHasBallisticWeapon(u, &w) || !w || !w->mMode || !w->mMode->mRound)
	{
		CePlayUnitSpotterUpdate(&gSpotter, 0.05f, false, NULL, NULL, false, NULL);
		return;
	}
	CRoundData *rd = w->mMode->mRound;
	FVector muzzlePos;
	FMatrix muzzleOri;
	WeaponMuzzle(u, w, gLaw ? gLaw->muzzleLift : 2.f, false, &muzzlePos, &muzzleOri);

	const float speed = rd->mSpeed > 1.f ? rd->mSpeed : 60.f;
	const float grav = rd->mGravity > 0.f ? rd->mGravity : 1.0f;
	const float life = rd->mLifeSpan > 0.5f ? rd->mLifeSpan : 12.f;

	if (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
	{
		// CCIP bomb sight: center along the bomber fuselage belly (instead of lopsided Emitter 0)
		// matching native SpawnRound release velocity (pos + unit->GetVelocity(), orient * (0, mSpeed/20, 0)).
		const FVector relPos = (gIsBomber ? (u->GetPos() + FVector(0.f, 0.f, 1.0f)) : muzzlePos) + u->GetVelocity();
		const FVector fwd = gIsBomber ? u->GetOrientation().GetColumnY() : muzzleOri.GetColumnY();
		const float relMuzzle[3] = {relPos.X, relPos.Y, relPos.Z};
		const float velPerSec[3] = {fwd.X * speed, fwd.Y * speed, fwd.Z * speed};
		CePlayUnitBallisticSolveVel(relMuzzle, velPerSec, grav, life, MAP.GetWaterLevel(), TerrainHeight, NULL, &gBallisticArc);
		CePlayUnitSpotterUpdate(&gSpotter, 0.05f, false, NULL, NULL, false, NULL);
		return;
	}

	// Artillery / ballistic turret: solve launch pitch from GetPrimaryPosition() with native deflection bounds
	// (matching CWeapon::Unknown509140), then integrate the visible arc from the real emitter muzzle.
	float minPitch = -1.22f, maxPitch = 0.35f;
	if (!WeaponBallisticBounds(w, speed, &minPitch, &maxPitch))
	{
		CePlayUnitSpotterUpdate(&gSpotter, 0.05f, false, NULL, NULL, false, NULL);
		return;
	}
	FVector solveOrigin = w->GetPrimaryPosition();
	if (!isfinite(solveOrigin.X) || !isfinite(solveOrigin.Y) || !isfinite(solveOrigin.Z) ||
	    (solveOrigin.X == 0.f && solveOrigin.Y == 0.f && solveOrigin.Z == 0.f))
		solveOrigin = muzzlePos;
	const float solveArr[3] = {solveOrigin.X, solveOrigin.Y, solveOrigin.Z};
	const float muzzle[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};

	float pitch = gLookPitch;
	if (gAimValid)
	{
		const float target[3] = {gAimPoint.X, gAimPoint.Y, gAimPoint.Z};
		CePlayUnitBallisticPitchForTarget(solveArr, target, speed, grav, minPitch, maxPitch, false, &pitch);
	}
	else
	{
		pitch = CePlayUnitClamp(gLookPitch - 0.35f, minPitch, maxPitch);
	}
	const float yaw = gAimValid ? (gAimPoint - solveOrigin).Azimuth() : gLookYaw;
	CePlayUnitBallisticSolve(muzzle, yaw, pitch, speed, grav, life, MAP.GetWaterLevel(), TerrainHeight, NULL, &gBallisticArc);

	// Track live artillery shells in flight for Aerial Spotting / Shot-Follow camera.
	bool shellAlive = false;
	float shellPos[3] = {0.f, 0.f, 0.f}, shellVel[3] = {0.f, 0.f, 0.f};
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *th = it.First(); th; th = it.Next())
	{
		if (!(th->GetThingType() & THING_TYPE_AMMUNITION)) continue;
		CRound *r = (CRound *)th;
		if (gSpotShellThing && th == gSpotShellThing
		    && (gSpotShellHandle != kCeEntityHandleInvalid ? CeEntityHandleMatches(th, gSpotShellHandle) : (th->GetThingNumber() == gSpotShellNumber)))
		{
			const FVector p = th->GetPos(), v = ((CActor *)th)->GetVelocity();
			shellPos[0] = p.X; shellPos[1] = p.Y; shellPos[2] = p.Z;
			shellVel[0] = v.X; shellVel[1] = v.Y; shellVel[2] = v.Z;
			shellAlive = true;
			break;
		}
		if (!gSpotShellThing && r->mUnknownEC.ToRead() == (CThing *)u)
		{
			gSpotShellThing = th;
			gSpotShellNumber = th->GetThingNumber();
			gSpotShellHandle = CeEntityHandleFor(th);
			const FVector p = th->GetPos(), v = ((CActor *)th)->GetVelocity();
			shellPos[0] = p.X; shellPos[1] = p.Y; shellPos[2] = p.Z;
			shellVel[0] = v.X; shellVel[1] = v.Y; shellVel[2] = v.Z;
			CePlayUnitSpotterOnShellLaunch(&gSpotter, shellPos, shellVel);
			shellAlive = true;
			break;
		}
	}
	if (!shellAlive) {
		if (gSpotShellHandle != kCeEntityHandleInvalid) CeEntityHandleUnregisterHandle(gSpotShellHandle);
		gSpotShellThing = NULL; gSpotShellNumber = -1; gSpotShellHandle = kCeEntityHandleInvalid;
	}
	CePlayUnitSpotterUpdate(&gSpotter, 0.05f, shellAlive, shellPos, shellVel,
	                        gBallisticArc.valid && gBallisticArc.hitsGround, gBallisticArc.impact);
}

// The ordinary camera slot owns this camera, just as it owns the player's control view. Do not detach a second saved camera: recreating the preferred control view releases ours.
void PutCameraOn(CUnit *u)
{
	const FVector heading = u->GetOrientation().GetColumnY();
	gLookYaw = CePlayUnitLookYawOf(heading.X, heading.Y);
	gLookPitch = gOnFoot ? 0.08f : kLookStartPitch;
	gMouseQuiet = ~0u;
	gCamera = new (MEMTYPE_CAMERA) CeLookCamera(u);
	GAME.SetCurrentCamera(0, gCamera, TRUE);
}

// A cutscene or remote camera can borrow our still-live camera and restore it later. Wait for that hand-back rather than deleting a pointer the borrower still retains.
void ReconcileCamera()
{
	if (gDriving || !gCamera || GAME.IsFreeCameraOn(0) || GAME.GetCamera(0) != gCamera) return;
	CPlayer *player = GAME.GetPlayer(0);
	if (player && player->GetBattleEngine())
	{
		player->GotoControlView();
#ifdef CE_PLAYUNIT_TEST
		++gCameraRestored;
		Note("camera reconciliation: made=%u destroyed=%u restored=%u pending=%d", gCameraMade, gCameraDestroyed, gCameraRestored, gCamera != NULL);
#endif
	}
}

// Resolve a remembered squad only through this level's live registry. Pointer equality alone
// is not identity, and a former last-member squad may already have been retired.
CNormalSquad *PreviousSquad()
{
	if (!gPreviousSquad || gLevel != GAME.GetCurrentLevel()) return NULL;
	ListIterator<CSquad> squads(&WORLD.GetSquadNB());
	for (CSquad *candidate = squads.First(); candidate; candidate = squads.Next())
		if (candidate == gPreviousSquad && candidate->GetThingNumber() == gPreviousSquadNumber
		    && (gPreviousSquadHandle == kCeEntityHandleInvalid || CeEntityHandleMatches(candidate, gPreviousSquadHandle)))
			return IsNormal(candidate) && !candidate->IsShuttingDown() && !candidate->IsDying() ? (CNormalSquad *)candidate : NULL;
	return NULL;
}

// Squads derive their allegiance from their members. Never join a surviving squad that has
// acquired a member from another side while the possessed unit was away.
bool SquadCompatible(CNormalSquad *squad)
{
	if (!squad) return false;
	ListIterator<CThing> things(&WORLD.GetThingNB());
	for (CThing *thing = things.First(); thing; thing = things.Next())
		if (thing->GetThingType() & THING_TYPE_UNIT)
		{
			CUnit *unit = (CUnit *)thing;
			if (!unit->IsDying() && unit->GetSquad() == squad && unit->GetAllegiance() != gPossessedAllegiance) return false;
		}
	return true;
}

#ifdef CE_PLAYUNIT_TEST
// Causal ownership controls for isolated test worlds. These controls are absent in shipped builds.
void TestHandback(CUnit *unit)
{
	if (!unit || !gHandbackAt || gTick != gHandbackAt || gHandbackFixtureApplied) return;
	CNormalSquad *previous = PreviousSquad();
	bool changed = false;
	if (!strcmp(gHandbackMode, "orphan") && previous)
	{
		TestLeaveOneMember(previous, unit);
		previous->Shutdown();
		changed = true;
	}
	else if (!strcmp(gHandbackMode, "identity") && previous)
	{
		gPreviousSquadNumber = -1;
		changed = true;
	}
	else if (!strcmp(gHandbackMode, "orders") && previous)
	{
		previous->SetAIState(AI_OFF);
		changed = true;
	}
	else if (!strcmp(gHandbackMode, "squad-side") && previous)
	{
		CUnit *member = NULL, *enemy = NULL;
		ListIterator<CThing> things(&WORLD.GetThingNB());
		for (CThing *thing = things.First(); thing; thing = things.Next())
			if (thing->GetThingType() & THING_TYPE_UNIT)
			{
				CUnit *candidate = (CUnit *)thing;
				if (!candidate->IsDying())
				{
					if (candidate->GetSquad() == previous) member = candidate;
					if (candidate->GetAllegiance() != gPossessedAllegiance) enemy = candidate;
				}
			}
		if (member && enemy) { member->SetAllegiance(enemy->GetAllegiance()); changed = true; }
	}
	else if (!strcmp(gHandbackMode, "reassigned") || !strcmp(gHandbackMode, "squad-point"))
	{
		ListIterator<CThing> things(&WORLD.GetThingNB());
		for (CThing *thing = things.First(); thing; thing = things.Next())
			if (thing->GetThingType() & THING_TYPE_UNIT)
			{
				CUnit *other = (CUnit *)thing;
				CSquad *squad = other->GetSquad();
				if (other != unit && !other->IsDying() && other->GetAllegiance() == gPossessedAllegiance && squad
					&& squad != previous && IsNormal(squad) && !squad->IsShuttingDown() && !squad->IsDying())
				{
					((CNormalSquad *)squad)->Unknown67(unit, 0, 0);
					unit->SetAIState(squad->GetAIState());
					if (!strcmp(gHandbackMode, "squad-point"))
					{
						gHandbackIssuedDestination = Ground(unit->GetPos().X + CePlayUnitClasses()[CE_PLAYUNIT_CLASS_TANK].law.reach, unit->GetPos().Y);
						gHandbackIssuedPoint = true;
						unit->GoToPoint(gHandbackIssuedDestination, TRUE);
					}
					changed = unit->GetSquad() == squad;
					break;
				}
			}
	}
	else if (!strcmp(gHandbackMode, "ai") || !strcmp(gHandbackMode, "ai-stop"))
	{
		unit->SetAIState(AI_ON);
		gHandbackIssuedDestination = Ground(unit->GetPos().X + CePlayUnitClasses()[CE_PLAYUNIT_CLASS_TANK].law.reach, unit->GetPos().Y);
		gHandbackIssuedPoint = true;
		unit->GoToPoint(gHandbackIssuedDestination, FALSE);
		if (!strcmp(gHandbackMode, "ai-stop") && unit->mGuide)
		{
			gHandbackExpectStop = true;
			unit->mGuide->Stop();
		}
		changed = true;
	}
	else if (!strcmp(gHandbackMode, "side"))
	{
		ListIterator<CThing> things(&WORLD.GetThingNB());
		for (CThing *thing = things.First(); thing; thing = things.Next())
			if (thing->GetThingType() & THING_TYPE_UNIT)
			{
				CUnit *other = (CUnit *)thing;
				if (!other->IsDying() && other->GetAllegiance() != gPossessedAllegiance)
				{
					unit->SetAllegiance(other->GetAllegiance()); changed = true; break;
				}
			}
	}
	else if (!strcmp(gHandbackMode, "removed"))
	{
		unit->Shutdown();
		gHandbackFixtureApplied = true;
		Note("handback fixture: mode=removed applied=1");
		return;
	}
	gHandbackFixtureApplied = changed;
	if (changed)
	{
		gExpectedSquad = unit->GetSquad();
		gExpectedAI = unit->GetAIState();
		gExpectedAllegiance = unit->GetAllegiance();
		gExpectedGuide = unit->mGuide != NULL;
		if (gExpectedGuide) gExpectedDestination = unit->mGuide->mDestination;
	}
	Note("handback fixture: mode=%s applied=%d", gHandbackMode, changed);
}
#endif

// Safely resume the current assignment without replaying a saved destination.
void ResumeDeliveryAssignment(CUnit *unit)
{
	if (unit && CeFactoryIsVehicle(unit) && unit->GetAIState() == AI_OFF
		&& FootKeepsAssignment(unit) && unit->GetSquad())
		unit->SetAIState(unit->GetSquad()->GetAIState());
}

void RestoreChildTurrets(CUnit *unit, EAIState ai)
{
	if (!unit || unit->IsDying() || unit->GetLife() <= 0.f || !unit->mChildren.First()) return;
	const EAIState targetAi = (ai == AI_OFF) ? AI_ON : ai;
	ListIterator<CActiveReader<CUnit> > cit(&unit->mChildren);
	for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
	{
		CUnit *child = cr->ToRead();
		if (child && !child->IsDying() && child->GetLife() > 0.f &&
		    child->GetAllegiance() == gPossessedAllegiance && child->GetAIState() == AI_OFF)
			child->SetAIState(targetAi);
	}
}

void ReturnUnitControl()
{
	const bool sameLevel = gLevel == GAME.GetCurrentLevel();
	CUnit *unit = sameLevel ? Held() : NULL;
	if (sameLevel && unit)
		RestoreChildTurrets(unit, gPrevAI);
	if (gDeliveryAssigned)
	{
		ResumeDeliveryAssignment(unit);
		gPreviousSquad = NULL;
		gDeliveryAssigned = false;
		return;
	}
	if (gOnFoot && !gFootNormalSquad)
	{
		if (unit && CePlayUnitFootReturnsToAI(!unit->IsDying() && unit->GetLife() > 0.f,
		    unit->GetAllegiance() == gPossessedAllegiance, unit->GetAIState() == AI_OFF,
		    FootKeepsAssignment(unit), !unit->GetSquad()))
		{
			unit->SetUnknown14C(FVector(0.f, 0.f, 0.f));
			unit->SetAIState(gPrevAI);
		}
		gPreviousSquad = NULL;
		gPreviousSquadNumber = 0;
		return;
	}
	if (gOnFoot && gFootNormalSquad)
	{
		if (unit && !unit->IsDying() && unit->GetLife() > 0.f)
			unit->SetUnknown14C(FVector(0.f, 0.f, 0.f));
		gFootNormalSquad = false;
	}
	if (gRelaxedAssigned)
	{
		if (unit && !unit->IsDying() && unit->GetLife() > 0.f &&
		    unit->GetAllegiance() == gPossessedAllegiance && unit->GetAIState() == AI_OFF &&
		    (FootKeepsAssignment(unit) || !unit->GetSquad()))
		{
			if (gDrivenClass != CE_PLAYUNIT_CLASS_TURRET && gDrivenClass != CE_PLAYUNIT_CLASS_AIRCRAFT)
				unit->GoToPoint(unit->GetPos(), FALSE);
			unit->SetAIState(gPrevAI);
		}
		gPreviousSquad = NULL;
		gPreviousSquadNumber = -1;
		gRelaxedAssigned = false;
		return;
	}
	CNormalSquad *squad = PreviousSquad();
	CePlayUnitReturnFacts facts = {};
	facts.sameLevel = sameLevel;
	facts.unitLive = unit && !unit->IsDying() && unit->GetLife() > 0.f;
	facts.sameTeam = unit && unit->GetAllegiance() == gPossessedAllegiance;
	facts.currentSquad = unit && unit->GetSquad();
	facts.aiStillOwned = unit && unit->GetAIState() == AI_OFF;
	facts.originalSquadLive = squad != NULL;
	facts.originalSquadCompatible = SquadCompatible(squad);
	switch (CePlayUnitChooseReturn(facts))
	{
	case CE_PLAYUNIT_RETURN_GONE:
		Log("unit hand-back: the former unit is no longer live here");
		break;
	case CE_PLAYUNIT_RETURN_EXTERNAL:
		Log("unit hand-back: keeping the unit's newer owner or AI orders");
		break;
	case CE_PLAYUNIT_RETURN_SQUAD:
		// Clear the last player destination first. The native membership operation is also
		// used by normal squad merging; the squad now supplies its current formation/orders.
		unit->GoToPoint(unit->GetPos(), FALSE);
		squad->Unknown67(unit, 0, 0);
		if (unit->GetSquad() == squad)
		{
			unit->SetAIState(squad->GetAIState());
			Log("unit hand-back: returned to the original squad's current orders");
			break;
		}
		// A declined native join still gets a valid independent hand-back.
		unit->SetAIState(gPrevAI);
		Log("unit hand-back: squad join declined; holding with the former AI state");
		break;
	case CE_PLAYUNIT_RETURN_INDEPENDENT:
		unit->GoToPoint(unit->GetPos(), FALSE);
		unit->SetAIState(gPrevAI);
		Log("unit hand-back: original squad unavailable; holding with the former AI state");
		break;
	}
	gPreviousSquad = NULL;
	gPreviousSquadNumber = -1;
}

// Gives the controls back. notice, when there is one, is what the player is told (with the return cue), hint a second line under it; a release the player did not cause
// and needs no word on (a new level, the level's end, a switch to the next unit) passes NULL. A release while another view holds the screen (a cutscene, a mission camera)
// says it when the player's own view is back (gBackPending).
void Release(const char *why, const char *notice = NULL, const char *hint = NULL)
{
	if (!gDriving) return;
	Log("giving the controls back (%s)", why);
	CePlayUnitPrompt(NULL);
	if (notice)
	{
		CePlayUnitNotice(notice, hint);
		CFrontEnd::PlaySound(FES_BACK);
	}
#ifdef CE_PLAYUNIT_TEST
	CCONTROLLER *observedController = GAME.GetController(0);
	Note("release state: paused=%d driver_on_top=%d player_on_top=%d", GAME.IsPaused(),
		observedController && observedController->GetToControl() == Pilot(),
		observedController && observedController->GetToControl() == GAME.GetPlayer(0));
#endif
	gDriving = false;
	Pilot()->mDriving = false;
	RemoveDriveGuide();
	ViewReset();
	// Enabling free camera exits this prototype and returns to the normal view. A later free-camera action works normally.
	if (GAME.IsFreeCameraOn(0)) GAME.ToggleFreeCameraOff(0);
	ReconcileController();
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
	if (engine && engine == gParkedEngine
	    && (gParkedEngineHandle != kCeEntityHandleInvalid ? CeEntityHandleMatches(engine, gParkedEngineHandle) : (engine->GetThingNumber() == gParkedEngineNumber))
	    && gLevel == GAME.GetCurrentLevel()
		&& gEngineDeactivated && !engine->IsDying() && !engine->GetIsPoweredUp()) engine->Activate();
	gEngineDeactivated = false;
#ifdef CE_PLAYUNIT_TEST
	if (!gKeepAI)
#endif
	ReturnUnitControl();
	ReconcileCamera();
#ifdef CE_PLAYUNIT_TEST
	ObserveHandback();
	gReturnedAt = gTick;
	Note("camera lifetime: made=%u destroyed=%u restored=%u pending=%d engine_up=%d", gCameraMade, gCameraDestroyed,
		gCameraRestored, gCamera != NULL, engine && engine->GetIsPoweredUp());
#endif
	gOnFoot = false; gDeliveryAssigned = false; gRelaxedAssigned = false; gFootNormalSquad = false;
	gDrivenClass = -1;
	gIsDropship = false;
	gIsBomber = false;
	gIsCarrier = false;
	gIsSubmarine = false;
	gBoostHeld = false;
	gSubAscendHeld = false;
	gSubDescendHeld = false;
	gLastBarrelValid = false;
	gAimTooNear = false;
	gAimMinRange = 0.f;
	gHudTelFrame = ~0u;
	gHudTelValid = false;
	gBenchForceFire = false;
	gChildMissileNextFireTime = 0.f;
	gUnloadPending = false;
	gUnloadWaitTicks = 0;
	if (gSpotShellHandle != kCeEntityHandleInvalid) CeEntityHandleUnregisterHandle(gSpotShellHandle);
	gSpotShellThing = NULL;
	gSpotShellNumber = -1;
	gSpotShellHandle = kCeEntityHandleInvalid;
	gUnitHandle = kCeEntityHandleInvalid;
	gPreviousSquadHandle = kCeEntityHandleInvalid;
	gParkedEngineHandle = kCeEntityHandleInvalid;
	CePlayUnitHintReset(&gHintState);
	memset(&gFlightState, 0, sizeof(gFlightState));
	memset(&gBallisticArc, 0, sizeof(gBallisticArc));
	CePlayUnitSpotterReset(&gSpotter);
	CePlayUnitWeaponViewReset(&gWeaponView);
	CePlayUnitWeaponSlotReset(&gInfantryWeaponSlot);
	LockedWeaponSlot() = -1;
	CeUnitLookExtraPitch()[0] = 0.f;
	CeUnitLookExtraPitch()[1] = 0.f;
	gFootFirstPerson = false;
	gFootRenderedView = NULL;
	gUsedGamepad = false;
	gMoving = false;
	gFireState = CE_PLAYUNIT_FIRE_NONE;
	ClearInput();
}

// The name of the key the player's Battle Engine morphs with (the one that gives the controls back), as a player reads it on a key: the first keyboard binding of Morph.
void UnitKeyName(char *out, int n, int action, const char *fallback)
{
	snprintf(out, n, "%s", fallback);
	for (SControlBinding *b = CONTROL_BINDINGS; b->mId != -1; b++)
	{
		if (b->mId != action) continue;
		for (int i = 0; i < 2; i++)
		{
			const SControlInput &in = b->mInput[i];
			if (in.mPad == -1) continue;
			if (in.mType == MOUSE_BUTTON_ON || in.mType == MOUSE_BUTTON_ONCE ||
            in.mType == MOUSE_BUTTON_RELEASE) {
            const char *mouse[] = {"Left mouse", "Middle mouse", "Right mouse",
                                   "Wheel up", "Wheel down"};
            if (in.mKey >= 0 && in.mKey < (int)(sizeof(mouse) / sizeof(mouse[0]))) {
                snprintf(out, n, "%s", mouse[in.mKey]);
                return;
            }
        }
        if (in.mType != KEY_ON && in.mType != KEY_ONCE && in.mType != KEY_RELEASE) continue;
			const char *name = NULL;
			switch (in.mKey)
			{
			case DIK_SPACE: name = "Space"; break;
        case DIK_UP: name = "Up arrow"; break;
        case DIK_DOWN: name = "Down arrow"; break;
        case DIK_LEFT: name = "Left arrow"; break;
        case DIK_RIGHT: name = "Right arrow"; break;
        case DIK_ESCAPE: name = "Escape"; break;
        case DIK_MINUS: name = "-"; break;
        case DIK_EQUALS: name = "="; break;
        case DIK_COMMA: name = ","; break;
        case DIK_PERIOD: name = "."; break;
        case DIK_SLASH: name = "/"; break;
        case DIK_SEMICOLON: name = ";"; break;
        case DIK_APOSTROPHE: name = "'"; break;
        case DIK_LBRACKET: name = "Left Bracket"; break;
        case DIK_RBRACKET: name = "Right Bracket"; break;
        case DIK_BACKSLASH: name = "Backslash"; break;
        case DIK_GRAVE: name = "Backtick"; break;
        case DIK_HOME: name = "Home"; break;
        case DIK_END: name = "End"; break;
        case DIK_INSERT: name = "Insert"; break;
        case DIK_DELETE: name = "Delete"; break;
        case DIK_PRIOR: name = "Page Up"; break;
        case DIK_NEXT: name = "Page Down"; break;
			case DIK_TAB: name = "Tab"; break;
			case DIK_RETURN: name = "Enter"; break;
			case DIK_BACK: name = "Backspace"; break;
			case DIK_LSHIFT: name = "Left Shift"; break;
			case DIK_RSHIFT: name = "Right Shift"; break;
			case DIK_LCONTROL: name = "Left Ctrl"; break;
			case DIK_RCONTROL: name = "Right Ctrl"; break;
			case DIK_LMENU: name = "Left Alt"; break;
			case DIK_RMENU: name = "Right Alt"; break;
			default: break;
			}
			if (name) { snprintf(out, n, "%s", name); return; }
			if (in.mVKey >= VK_F1 && in.mVKey <= VK_F12) {
            snprintf(out, n, "F%d", in.mVKey - VK_F1 + 1);
            return;
        }
        if (in.mVKey >= '0' && in.mVKey <= '9') {
            snprintf(out, n, "%c", (char)in.mVKey);
            return;
        }
        if ((in.mVKey >= 'A' && in.mVKey <= 'Z') || (in.mVKey >= '0' && in.mVKey <= '9')) { snprintf(out, n, "%c", (char)in.mVKey); return; }
		}
	}
}
void MorphKeyName(char *out, int n)
{
    UnitKeyName(out, n, BUTTON_MECH_MORPH, "Morph");
}

// Whether the take key is the module's: the player has not bound it to one of the game's own controls.
bool TakeKeyFree()
{
	return !PortCeActionConflict(CeControlAction::TakeUnit, (int)TakeKey());
}
void UnitViewHelp(char *out, int n)
{
    char closer[24], wider[24], back[24], zoom[52];
    UnitKeyName(closer, sizeof(closer), BUTTON_MECH_CHANGE_ZOOM_IN, "Zoom In");
    UnitKeyName(wider, sizeof(wider), BUTTON_MECH_CHANGE_ZOOM_OUT, "Zoom Out");
    MorphKeyName(back, sizeof(back));
    const char *gap = strchr(closer, ' ');
    const size_t word = gap ? (size_t)(gap - closer) : 0;
    if (word && !strncmp(closer, wider, word) && wider[word] == ' ' && !strncmp(closer, "Wheel ", 6))
        snprintf(zoom, sizeof(zoom), "%.*s", (int)word, closer);
    else
        snprintf(zoom, sizeof(zoom), "%s/%s", closer, wider);
    const bool first = (gUnitViewMade && gUnitViewRig.valid) ? gUnitViewRig.firstPerson : true;
    const char *views = first ? "Wide/Close/First" : "Wide/Close";
    if (TakeKeyFree())
        snprintf(out, n, "%s: %s  %s: Return  %s: Take", zoom,
                 views, back, PortCeActionName(CeControlAction::TakeUnit));
    else
        snprintf(out, n, "%s: %s  %s: Return", zoom, views, back);
}

// Whether a class-specific shortcut key (V view, U unload, C spotter) is unbound by the player's own controls and CE action bindings.
bool ClassKeyFree(int dik)
{
    for (SControlBinding *b = CONTROL_BINDINGS; b->mId != -1; b++)
        if (b->mConfigurable)
            for (int i = 0; i < 2; ++i)
            {
                const SControlInput &in = b->mInput[i];
                if (in.mPad != -1 && (in.mType == KEY_ON || in.mType == KEY_ONCE || in.mType == KEY_RELEASE) && in.mKey == dik)
                    return false;
            }
    return !(PortCeActionEnabled(CeControlAction::TakeUnit) && PortCeActionKey(CeControlAction::TakeUnit) == dik)
        && !(PortCeActionEnabled(CeControlAction::Dodge) && PortCeActionKey(CeControlAction::Dodge) == dik)
        && !(PortCeActionEnabled(CeControlAction::Commander) && PortCeActionKey(CeControlAction::Commander) == dik);
}

// Whether V is free to toggle between third-person and first-person while driving a unit.
bool ViewToggleKeyFree()
{
    return ClassKeyFree(DIK_V);
}

bool GamepadDefaultActive()
{
    if (PortCeGamepadIsStick(0)) return false;
    SControlInput extra[2];
    return PortCeGamepadInputs(BUTTON_MECH_CHANGE_ZOOM_IN, 0, extra) > 0;
}

// Gamepad Y (bound to cloak under default gamepad layout, unused by driven units) toggles 3rd-person <-> 1st-person.
bool GamepadViewToggleEdge()
{
    if (LT.GetKeytrap() || PortCeCmdMapOpen() || GAME.IsFreeCameraOn(0) || GAME.IsPaused() || GAME.GetGameState() != GAME_STATE_PLAYING || PortCeGamepadIsStick(0))
        return false;
    SControlInput extra[2];
    const int n = PortCeGamepadInputs(BUTTON_MECH_CLOAK, 0, extra);
    for (int i = 0; i < n; ++i)
        if (extra[i].mType == BUTTON_ONCE && PortCeGamepadEdge(0, extra[i].mKey, false) > 0)
            return true;
    return false;
}

bool GamepadActionActive(int actionId)
{
    SControlInput extra[2];
    const int n = PortCeGamepadInputs(actionId, 0, extra);
    for (int i = 0; i < n; ++i)
        if (PortCeGamepadOn(0, extra[i].mKey) > 0 || PortCeGamepadEdge(0, extra[i].mKey, false) > 0)
            return true;
    return false;
}

bool GamepadDrivingActive()
{
    if (!GamepadDefaultActive()) return false;
    if (LT.mJoypads > 0 && LT.JoyState(0))
    {
        const DIJOYSTATE2 *js = LT.JoyState(0);
        const float lx = float(js->lX) / 1000.f;
        const float ly = float(js->lY) / 1000.f;
        const float rx = float(js->lZ) / 1000.f;
        const float ry = LT.mJoypadHasRz[0] ? float(js->lRz) / 1000.f : 0.f;
        if (fabsf(lx) > 0.25f || fabsf(ly) > 0.25f || fabsf(rx) > 0.25f || fabsf(ry) > 0.25f)
            return true;
    }
    return GamepadActionActive(BUTTON_MECH_CHANGE_ZOOM_IN)
        || GamepadActionActive(BUTTON_MECH_CHANGE_ZOOM_OUT)
        || GamepadActionActive(BUTTON_MECH_CHARGE_GUN_POD);
}

// The standing prompt while a unit is held: "AV-14B Sabre Pulse Tank | Space: Return | Wheel: Zoom | V: View". The two zoom keys are named once when they are one
// control's two ways (a wheel, a pad's shoulder pair: the same first word), else both.
void UnitPromptLine(char *out, int n, const char *name)
{
    char closer[24], wider[24], back[24], zoom[52];
    UnitKeyName(closer, sizeof(closer), BUTTON_MECH_CHANGE_ZOOM_IN, "Zoom In");
    UnitKeyName(wider, sizeof(wider), BUTTON_MECH_CHANGE_ZOOM_OUT, "Zoom Out");
    MorphKeyName(back, sizeof(back));
    const char *gap = strchr(closer, ' ');
    const size_t word = gap ? (size_t)(gap - closer) : 0;
    if (word && !strncmp(closer, wider, word) && wider[word] == ' ') snprintf(zoom, sizeof(zoom), "%.*s", (int)word, closer);
    else snprintf(zoom, sizeof(zoom), "%s/%s", closer, wider);
    const bool first = (gUnitViewMade && gUnitViewRig.valid) ? gUnitViewRig.firstPerson : true;
    const char *views = "Zoom";
    if (gUsedGamepad && GamepadDefaultActive())
    {
        snprintf(out, n, "%s | A: Return | RB/LB: %s", name, views);
        if (first)
        {
            const size_t len = strlen(out);
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | Y: View");
        }
    }
    else
    {
        snprintf(out, n, "%s | %s: Return | %s: %s", name, back, zoom, views);
        if (first && ViewToggleKeyFree())
        {
            const size_t len = strlen(out);
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | V: View");
        }
    }
    if (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY && ClassKeyFree(DIK_C))
    {
        const size_t len = strlen(out);
        snprintf(out + len, n > (int)len ? n - (int)len : 0, " | C: Spot");
    }
    else if (gIsSubmarine && ClassKeyFree(DIK_Q) && ClassKeyFree(DIK_Z))
    {
        const size_t len = strlen(out);
        snprintf(out + len, n > (int)len ? n - (int)len : 0, " | Q/Z: Depth");
    }
    else if ((gDrivenClass == CE_PLAYUNIT_CLASS_NAVAL || gIsDropship) && ClassKeyFree(DIK_U))
    {
        const size_t len = strlen(out);
        snprintf(out + len, n > (int)len ? n - (int)len : 0, " | U: Unload");
    }
    else if (gOnFoot && gInfantryWeaponSlot.usableCount > 1)
    {
        const size_t len = strlen(out);
        if (gUsedGamepad && GamepadDefaultActive())
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | X: Weapon");
        else if (ClassKeyFree(DIK_Q))
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | Q: Weapon");
        else
            snprintf(out + len, n > (int)len ? n - (int)len : 0, " | RMB: Weapon");
    }
}

void RefreshUnitPrompt(CUnit *u)
{
    if (!gDriving || !u || !gHintState.visible) return;
    const char *name = u->GetUnitData() && u->GetUnitData()->mName ? u->GetUnitData()->mName : (gOnFoot ? "soldier" : "tank");
    char standing[160];
    UnitPromptLine(standing, sizeof(standing), name);
    CePlayUnitPrompt(standing);
}

// Selects an infantry unit's primary firearm (preferring rifle/gun over thrown plasma grenade or wrist blade)
// so takeover defaults cleanly to the carried firearm.
CWeapon *SelectInfantryPrimaryWeapon(CUnit *u, bool assign)
{
    if (!u) return NULL;
    CWeapon *list[16];
    bool hasMode[16], ready[16];
    const char *names[16];
    int count = 0, curIdx = -1;
    ListIterator<CWeapon> weapons(&u->mWeapons);
    for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
    {
        if (w == u->mCurrentWeapon) curIdx = count;
        list[count] = w;
        hasMode[count] = w->mMode != NULL;
        ready[count] = w->mMode && w->ReadyToFire() != FALSE;
        names[count] = (w->mData && w->mData->mName) ? w->mData->mName : "";
        ++count;
    }
    const int pick = CePlayUnitSelectInfantryPrimaryWeapon(count, curIdx, u->mUnknown168 == 1, hasMode, ready, names);
    if (pick >= 0)
    {
        if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];
        return list[pick];
    }
    return u->mCurrentWeapon;
}

// Resolves the player's currently selected infantry weapon mount, honoring manual Q / Right-Click
// switching even while the chosen weapon recovers between shots, and synchronizing firing, HUD, and 1P viewmodel.
CWeapon *SelectInfantryWeapon(CUnit *u, bool assign)
{
    if (!u) { LockedWeaponSlot() = -1; return NULL; }
    CWeapon *list[16];
    bool hasMode[16], ready[16];
    const char *names[16];
    int count = 0, curIdx = -1;
    ListIterator<CWeapon> weapons(&u->mWeapons);
    for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
    {
        if (w == u->mCurrentWeapon) curIdx = count;
        list[count] = w;
        hasMode[count] = w->mMode != NULL;
        ready[count] = w->mMode && w->ReadyToFire() != FALSE;
        names[count] = (w->mData && w->mData->mName) ? w->mData->mName : "";
        ++count;
    }
    const int pick = CePlayUnitResolveInfantryWeapon(&gInfantryWeaponSlot, count, curIdx, u->mUnknown168 == 1, hasMode, ready, names);
    LockedWeaponSlot() = pick;
    if (pick >= 0)
    {
        if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];
        return list[pick];
    }
    return u->mCurrentWeapon;
}

CWeapon *CycleInfantryWeapon(CUnit *u, bool *changedOut)
{
    if (changedOut) *changedOut = false;
    if (!u) return NULL;
    CWeapon *list[16];
    bool hasMode[16], ready[16];
    const char *names[16];
    int count = 0, curIdx = -1;
    ListIterator<CWeapon> weapons(&u->mWeapons);
    for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
    {
        if (w == u->mCurrentWeapon) curIdx = count;
        list[count] = w;
        hasMode[count] = w->mMode != NULL;
        ready[count] = w->mMode && w->ReadyToFire() != FALSE;
        names[count] = (w->mData && w->mData->mName) ? w->mData->mName : "";
        ++count;
    }
    bool changed = false;
    const int pick = CePlayUnitCycleInfantryWeapon(&gInfantryWeaponSlot, count, curIdx, u->mUnknown168 == 1, hasMode, ready, names, 1, &changed);
    LockedWeaponSlot() = pick;
    if (changedOut) *changedOut = changed;
    if (pick >= 0)
    {
        if (changed)
        {
            u->mCurrentWeapon = list[pick];
            u->mUnknown168 = 0;
            u->mUnknown1E8 = 0;
        }
        return list[pick];
    }
    return u->mCurrentWeapon;
}

const char *DisplayUnitName(CUnit *u, const char *fallback)
{
	const char *raw = (u && u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : fallback;
	if (!raw) return "Unit";
	const char *a = raw, *b = "aircarrier";
	while (*a && *b)
	{
		unsigned char ca = (unsigned char)*a++;
		if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
		if (ca != (unsigned char)*b++) return raw;
	}
	return (*a == '\0' && *b == '\0') ? "F.S. Venturer" : raw;
}

bool Take(CPlayer *player, CBattleEngine *engine, CCONTROLLER *controller, CUnit *u, int kind)
{
#ifdef CE_PLAYUNIT_TEST
	if (!strcmp(gHandbackMode, "last") && IsNormal(u->GetSquad()))
		TestLeaveOneMember((CNormalSquad *)u->GetSquad(), u);
#endif
	if (kind == CE_PLAYUNIT_CLASS_INFANTRY && (gPathDrive || gDriveGuide || !IsOrdinaryFoot(u, u->GetSquad()))) return false;
	CeCmdUnitOrderRelease(u);
	if (CePlayUnitSlotsReleaseUnit) CePlayUnitSlotsReleaseUnit(u);
	gOnFoot = kind == CE_PLAYUNIT_CLASS_INFANTRY;
	gFootNormalSquad = gOnFoot && u->GetSquad() && IsNormal(u->GetSquad());
	gDeliveryAssigned = !gOnFoot && CeFactoryIsVehicle(u) && CeCmdDeliveredSquad() >= 0;
	gRelaxedAssigned = !gOnFoot && !gDeliveryAssigned && IsRelaxed(u->GetSquad());
	gFootFirstPerson = false;
	gFootRenderedView = NULL;
	gLaw = &CePlayUnitClasses()[kind].law;
	gFireState = CE_PLAYUNIT_FIRE_NONE;
	gChildMissileNextFireTime = 0.f;
	gLastNotedState = -1;
	gUnit = u;
	gThing = u->GetThingNumber();
	gUnitHandle = CeEntityHandleFor(u);
	gPrevAI = u->GetAIState();
	gPreviousSquad = u->GetSquad();
	gPreviousSquadNumber = gPreviousSquad ? gPreviousSquad->GetThingNumber() : -1;
	gPreviousSquadHandle = gPreviousSquad ? CeEntityHandleFor(gPreviousSquad) : kCeEntityHandleInvalid;
	gPossessedAllegiance = u->GetAllegiance();
	gParkedEngine = engine;
	gParkedEngineNumber = engine->GetThingNumber();
	gParkedEngineHandle = CeEntityHandleFor(engine);
	gDrivenClass = kind;
	gIsCarrier = kind == CE_PLAYUNIT_CLASS_AIRCRAFT && (!strcmp(u->_GetClassName(), "CCarrier") || !strcmp(u->_GetClassName(), "CFenrir"));
	gIsDropship = kind == CE_PLAYUNIT_CLASS_AIRCRAFT && !strcmp(u->_GetClassName(), "CDropship");
	gIsBomber = kind == CE_PLAYUNIT_CLASS_AIRCRAFT && (!strcmp(u->_GetClassName(), "CBomber") || !strcmp(u->_GetClassName(), "CDiveBomber") || !strcmp(u->_GetClassName(), "CGroundAttackAircraft"));
	gIsSubmarine = kind == CE_PLAYUNIT_CLASS_NAVAL && !strcmp(u->_GetClassName(), "CSubmarine");
	gBoostHeld = false;
	gSubAscendHeld = false;
	gSubDescendHeld = false;
	gLastBarrelValid = false;
	gAimTooNear = false;
	gAimMinRange = 0.f;
	gHudTelFrame = ~0u;
	gHudTelValid = false;
	gUnloadPending = false;
	gUnloadWaitTicks = 0;
	if (gSpotShellHandle != kCeEntityHandleInvalid) CeEntityHandleUnregisterHandle(gSpotShellHandle);
	gSpotShellThing = NULL;
	gSpotShellNumber = -1;
	gSpotShellHandle = kCeEntityHandleInvalid;
	CePlayUnitWeaponSlotReset(&gInfantryWeaponSlot);
	LockedWeaponSlot() = -1;
	if (gOnFoot)
	{
		SelectInfantryPrimaryWeapon(u, true);
		SelectInfantryWeapon(u, true);
	}
	memset(&gBallisticArc, 0, sizeof(gBallisticArc));
	CePlayUnitSpotterReset(&gSpotter);
	CePlayUnitWeaponViewReset(&gWeaponView);
	gWeaponViewNs = 0;
	if (kind == CE_PLAYUNIT_CLASS_TURRET) { CeUnitLookExtraPitch()[0] = -1.15f; CeUnitLookExtraPitch()[1] = 0.70f; }
	else if (kind == CE_PLAYUNIT_CLASS_AIRCRAFT) { CeUnitLookExtraPitch()[0] = -0.85f; CeUnitLookExtraPitch()[1] = 0.85f; }
	else if (kind == CE_PLAYUNIT_CLASS_ARTILLERY) { CeUnitLookExtraPitch()[0] = -0.95f; CeUnitLookExtraPitch()[1] = 0.55f; }
	else if (kind == CE_PLAYUNIT_CLASS_NAVAL) { CeUnitLookExtraPitch()[0] = -0.55f; CeUnitLookExtraPitch()[1] = 0.45f; }
	else if (kind == CE_PLAYUNIT_CLASS_MECH) { CeUnitLookExtraPitch()[0] = -0.85f; CeUnitLookExtraPitch()[1] = 0.55f; }
	else { CeUnitLookExtraPitch()[0] = 0.f; CeUnitLookExtraPitch()[1] = 0.f; }
	if (kind == CE_PLAYUNIT_CLASS_AIRCRAFT)
	{
		const FVector hdg = u->GetOrientation().GetColumnY();
		CePlayUnitFlightReset(&gFlightState, CePlayUnitLookYawOf(hdg.X, hdg.Y), FlightParamsFor(u));
	}
	else memset(&gFlightState, 0, sizeof(gFlightState));
#ifdef CE_PLAYUNIT_TEST
	gHandbackIssuedPoint = gHandbackExpectStop = false;
	gObservedOriginalSquad = u->GetSquad();
	gObservedOriginalSquadNumber = gObservedOriginalSquad ? gObservedOriginalSquad->GetThingNumber() : -1;
	gObservedAllegiance = u->GetAllegiance();
	if (gOnFoot) { gFootObservedUnit = u; gFootObservedGuide = u->mGuide; gFootObservedSquad = u->GetSquad(); }
#endif
	ClearInput();
	gMoving = false;
	gDesired = gLastAngle = 0.f;
	gHaveTime = false;
	gLastIssue = gTick;
	gFired = gReasserts = 0;
#ifdef CE_PLAYUNIT_TEST
	gKitRounds = 0;
	gKitImpactSeen = false;
#endif
#ifdef CE_PLAYUNIT_TEST
	if (!gKeepAI)
#endif
	{
		u->SetAIState(AI_OFF);
		if (u->mUnknown168 == 1)
		{
			u->mUnknown168 = 0;
			u->mUnknown1E8 = 0;
			u->mUnknown1EC = 0;
		}
		if (u->mChildren.First())
		{
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (child && !child->IsDying())
				{
					child->SetAIState(AI_OFF);
					if (child->mUnknown168 == 1)
					{
						child->mUnknown168 = 0;
						child->mUnknown1E8 = 0;
						child->mUnknown1EC = 0;
					}
				}
			}
		}
		if (CSquad *squad = (gDeliveryAssigned || gRelaxedAssigned) ? NULL : u->GetSquad())
			if (IsNormal(squad)) ((CNormalSquad *)squad)->Unknown4e6f70(u);
		if (!gOnFoot && kind != CE_PLAYUNIT_CLASS_TURRET && kind != CE_PLAYUNIT_CLASS_AIRCRAFT) u->GoToPoint(u->GetPos(), FALSE);
		InstallDriveGuide(u);
		if (kind == CE_PLAYUNIT_CLASS_TURRET)
		{
			if (!u->Active()) u->Activate();
			gClassDriveFn = DriveTurret;
		}
		else if (kind == CE_PLAYUNIT_CLASS_AIRCRAFT) gClassDriveFn = DriveAircraft;
		else if (kind == CE_PLAYUNIT_CLASS_NAVAL) gClassDriveFn = DriveNaval;
		else if (kind == CE_PLAYUNIT_CLASS_ARTILLERY) gClassDriveFn = DriveArtillery;
		else if (kind == CE_PLAYUNIT_CLASS_MECH) gClassDriveFn = DriveMech;
		else gClassDriveFn = NULL;
	}
	gEngineDeactivated = engine->GetIsPoweredUp() != FALSE;
	if (gEngineDeactivated) engine->Deactivate();
#ifdef CE_PLAYUNIT_TEST
	if (gGod) player->SetIsGod(TRUE);
#endif
	Pilot()->mDriving = true;
	controller->SetToControl(Pilot());
	gControllerPending = true;
	PutCameraOn(u);
	ViewReset();
	gDriving = true;
	MakeUnitView(u);
	gViewTogglePressed = false;
	gViewToggleKey.wasDown = PortKeyHeldNow(DIK_V) > 0;
	gUnloadPressed = false;
	gUnloadKey.wasDown = PortKeyHeldNow(DIK_U) > 0;
	gSpotPressed = false;
	gSpotKey.wasDown = PortKeyHeldNow(DIK_C) > 0;
	gWeaponSwitchPressed = false;
	gWeaponSwitchKey.wasDown = PortKeyHeldNow(DIK_Q) > 0;
	gHelpHintKey.wasDown = PortKeyHeldNow(DIK_F1) > 0;
	CePlayUnitHintOpen(&gHintState);
	gLastWeaponViewYaw = gLookYaw;
	gUsedGamepad = false;
	const char *name = DisplayUnitName(u, gOnFoot ? "soldier" : "tank");
	Log("driving unit %d, a %s", (int)gThing, name);
#ifdef CE_PLAYUNIT_TEST
	Note("unit stats: life %.3f full %.3f shields %.3f max %.3f regeneration %.5f energy %.3f", u->GetLife(), u->GetMaxLife(), u->mShields,
		u->mMaxShields, u->mShieldRegeneration, u->GetEnergy());
#endif
	// what the player is told: the unit, and the way back and on (the Battle Engine's own Morph key, as the player has it bound)
	char first[96], second[96], key[24];
	snprintf(first, sizeof(first), "%s: %s", CePlayUnitControlVerb(kind), name);
	MorphKeyName(key, sizeof(key));
	if (gViewMode == kViewLook)
        UnitViewHelp(second, sizeof(second));
    else if (gOnFoot)
        snprintf(second, sizeof(second), "Zoom In: First Person, %s: Return", key);
    else if (!TakeKeyFree())
		snprintf(second, sizeof(second), "%s: Return to Battle Engine", key[0] ? key : "Morph");
	else if (strcmp(key, "Morph")) snprintf(second, sizeof(second), "%s: Return   %s: Take Another", key, PortCeActionName(CeControlAction::TakeUnit));
	else snprintf(second, sizeof(second), "Morph: Return   %s: Take Another", PortCeActionName(CeControlAction::TakeUnit));
	CePlayUnitNotice(first, second, true);
	// the line that stays while the unit is held: what it is first, then the way back, then the views
	char standing[160];
	UnitPromptLine(standing, sizeof(standing), name);
	CePlayUnitPrompt(standing);
	CFrontEnd::PlaySound(FES_SELECT);
	return true;
}

// Whether the driver may take the controls now: the level is playing, the player's own engine is up and standing as a walker with the normal control view, and nothing else
// holds the controller.
bool Ready(CPlayer **playerOut, CBattleEngine **engineOut, CCONTROLLER **controllerOut)
{
	if (gCamera || GAME.GetGameState() != GAME_STATE_PLAYING || GAME.IsPaused()) return false;
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
	CCONTROLLER *controller = GAME.GetController(0);
	if (!engine || !controller || engine->IsDying() || engine->GetLife() <= 0.f || !engine->GetIsPoweredUp()) return false;
	// A powered-down engine that is not standing falls: levels that drop the engine in (level 201 does) are lost when it reaches the sea.
	if (engine->GetState() != BATTLE_ENGINE_STATE_WALKER || !engine->IsWalkerOnGroundOrObject()) return false;
	if ((controller->GetToControl() != player && !PortCeCmdMapOpen()) || GAME.IsFreeCameraOn(0) || GAME.mRemoteCamera || GAME.mOldRemoteCamera) return false;
	CCamera *camera = GAME.GetCurrentCamera(0);
	if (!camera || !camera->GetShowHUD()) return false;		// the player's own control view (not the opening pan, a cutscene or a mission camera)
	*playerOut = player;
	*engineOut = engine;
	*controllerOut = controller;
	return true;
}

// Why a press of the take key cannot be answered now, in a sentence for the player, or NULL when nothing needs saying (a cutscene, a mission camera or another view
// holds the screen: the press is let go quietly).
const char *NotReadySentence()
{
	if (GAME.GetGameState() != GAME_STATE_PLAYING || GAME.IsPaused() || GAME.IsFreeCameraOn(0) || GAME.mRemoteCamera || GAME.mOldRemoteCamera) return NULL;
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
	if (!engine || engine->IsDying() || engine->GetLife() <= 0.f) return NULL;
	CCONTROLLER *controller = GAME.GetController(0);
	if (!controller || (controller->GetToControl() != player && !PortCeCmdMapOpen())) return NULL;		// a menu (the level's end, a message) has the controls
	CCamera *camera = GAME.GetCurrentCamera(0);
	if (!camera || !camera->GetShowHUD()) return NULL;
	if (engine->GetState() != BATTLE_ENGINE_STATE_WALKER || !engine->IsWalkerOnGroundOrObject()) return "Land your Battle Engine first.";
	if (!engine->GetIsPoweredUp()) return "Your Battle Engine is not ready.";
	return NULL;
}

bool NetworkOrLockstepActive()
{
	if (CE_BootRequested && CE_BootRequested()) return true;
	if (CE_LockstepRequested && CE_LockstepRequested()) return true;
	if (CE_SessionActive && CE_SessionActive()) return true;
	if (PortCeNetActive && PortCeNetActive()) return true;
#if defined(_WIN32)
	char **environment = _environ;
#else
	char **environment = environ;
#endif
	for (char **entry = environment; entry && *entry; ++entry)
		if (!strncmp(*entry, "BEA_NET_", 8) || !strncmp(*entry, "BEA_LOCKSTEP_", 13))
			return true;
	return false;
}

// The gate, filled from the game and the environment.
CePlayUnitGate FillGate(bool optionOn)
{
	CePlayUnitGate g;
	memset(&g, 0, sizeof(g));
	g.optionOn = optionOn;
	const bool ceRecord = (PortCeRecordFeaturesAllowed && PortCeRecordFeaturesAllowed())
		|| (PortCeTestBenchActive && PortCeTestBenchActive());
	g.ceLayer = PortCeLayer();
	g.recording = PortRecording() && !ceRecord;
	g.fencedEnv = FencedEnv() && !ceRecord;
	g.networkBoot = Present("BEA_NET_HOST") || Present("BEA_NET_JOIN") || (CE_BootRequested && CE_BootRequested()) || NetworkOrLockstepActive();
	g.demo = PLAYABLE_DEMO || CLIPARAMS.mAutoConfigTest || CLIPARAMS.mRecordDemo || CLIPARAMS.mPlaybackDemo || CLIPARAMS.mStressTest || CLIPARAMS.mAttractMode;
	g.multiplayer = GAME.IsMultiplayer() != FALSE && !PortCeOneScreenMatch();
	g.players = PortCeOneScreenMatch() ? 1 : GAME.GetNPlayers();
	g.proof = gProof;
	return g;
}

bool Allowed(bool optionOn)
{
	const CePlayUnitGate g = FillGate(optionOn);
	return CePlayUnitAllowed(g);
}

void ReadConfiguration()
{
	gConfigured = true;
#ifdef CE_PLAYUNIT_TEST
	gProof = Present("BEA_PORT_PLAYUNIT_PROOF") && !strcmp(getenv("BEA_PORT_PLAYUNIT_PROOF"), "1");
	gGod = Present("BEA_PORT_PLAYUNIT_GOD") && !strcmp(getenv("BEA_PORT_PLAYUNIT_GOD"), "1");
	gKeepAI = Present("BEA_PORT_PLAYUNIT_KEEPAI") && !strcmp(getenv("BEA_PORT_PLAYUNIT_KEEPAI"), "1");
	gCombat = Present("BEA_PORT_PLAYUNIT_COMBAT") && !strcmp(getenv("BEA_PORT_PLAYUNIT_COMBAT"), "1");
	gReleasePaused = Present("BEA_PORT_PLAYUNIT_RELEASE_PAUSED") && !strcmp(getenv("BEA_PORT_PLAYUNIT_RELEASE_PAUSED"), "1");
	gStockFire = Present("BEA_PORT_PLAYUNIT_STOCKFIRE") && !strcmp(getenv("BEA_PORT_PLAYUNIT_STOCKFIRE"), "1");
	gTakeOnce = Present("BEA_PORT_PLAYUNIT_TAKE_ONCE") && !strcmp(getenv("BEA_PORT_PLAYUNIT_TAKE_ONCE"), "1");
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_HANDBACK")) sscanf(v, "%15[^,],%u", gHandbackMode, &gHandbackAt);
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_KILL")) gKillAt = (unsigned)strtoul(v, NULL, 10);
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_CAMERA")) gCameraReplaceAt = (unsigned)strtoul(v, NULL, 10);
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_BORROW")) sscanf(v, "%u,%u,%u", &gBorrowAt, &gBorrowUntil, &gBorrowDestroy);
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_FREE")) sscanf(v, "%u,%u", &gFreeAt, &gFreeAgain);
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_FIRE")) sscanf(v, "%u,%u", &gFireFrom, &gFireTo);
	gProbePath = getenv("BEA_PORT_PLAYUNIT_PROBE");
	if (gProbePath && !*gProbePath) gProbePath = NULL;
	if (const char *v = getenv("BEA_PORT_PLAYUNIT_PROBE_EVERY")) { const long n = strtol(v, NULL, 10); if (n > 0 && n < 1000000) gProbeEvery = unsigned(n); }
#endif
	gPathDrive = getenv("BEA_PORT_TANK_DRIVE") && !strcmp(getenv("BEA_PORT_TANK_DRIVE"), "path");
	gViewMode = kViewLook;
	if (const char *v = getenv("BEA_PORT_TANK_VIEW"))
		gViewMode = !strcmp(v, "rigid") ? kViewRigid : !strcmp(v, "stock") ? kViewStock : !strcmp(v, "smooth") ? kViewSmooth : kViewLook;
	// Wanted at all, and allowed here: the ini is not even read where a replay path refuses the option (the fences that need no game object are asked first).
	const bool fenced = FencedEnv() && !gProof;
	// One of the unfinished features: ce.ini's play_unit=1 under [Experimental], or the older play_unit=tank (read once in ce.cpp).
	gWanted = !fenced && PortCeExperimental("play_unit");
#ifdef CE_PLAYUNIT_TEST
	gObserve = gProbePath != NULL;
#endif
}

void Reset()
{
	gTick = 0;
	gTakePressed = false;
	gSwitchUnit = NULL;
	gSwitchThing = -1;
	gSwitchHandle = kCeEntityHandleInvalid;
	gSwitchWait = 0;
	gBackPending = false;
	gUnit = NULL;
	gOnFoot = false; gDeliveryAssigned = false; gRelaxedAssigned = false; gFootNormalSquad = false;
	gDrivenClass = -1;
	gIsDropship = false;
	gIsBomber = false;
	gIsCarrier = false;
	gIsSubmarine = false;
	gBoostHeld = false;
	gSubAscendHeld = false;
	gSubDescendHeld = false;
	gLastBarrelValid = false;
	gAimTooNear = false;
	gAimMinRange = 0.f;
	gHudTelFrame = ~0u;
	gHudTelValid = false;
	gBenchForceFire = false;
	gChildMissileNextFireTime = 0.f;
	gUnloadPending = false;
	gUnloadWaitTicks = 0;
	if (gSpotShellHandle != kCeEntityHandleInvalid) CeEntityHandleUnregisterHandle(gSpotShellHandle);
	gSpotShellThing = NULL;
	gSpotShellNumber = -1;
	gSpotShellHandle = kCeEntityHandleInvalid;
	memset(&gFlightState, 0, sizeof(gFlightState));
	memset(&gBallisticArc, 0, sizeof(gBallisticArc));
	CePlayUnitSpotterReset(&gSpotter);
	CePlayUnitWeaponViewReset(&gWeaponView);
	CePlayUnitWeaponSlotReset(&gInfantryWeaponSlot);
	LockedWeaponSlot() = -1;
	CePlayUnitHintReset(&gHintState);
	CeUnitLookExtraPitch()[0] = 0.f;
	CeUnitLookExtraPitch()[1] = 0.f;
	gFootFirstPerson = false;
	gFootRenderedView = NULL;
	gUsedGamepad = false;
	gThing = -1;
	gUnitHandle = kCeEntityHandleInvalid;
	gPreviousSquad = NULL;
	gPreviousSquadNumber = -1;
	gPreviousSquadHandle = kCeEntityHandleInvalid;
	gParkedEngine = NULL;
	gParkedEngineNumber = -1;
	gParkedEngineHandle = kCeEntityHandleInvalid;
	gMoving = false;
	ClearInput();
#ifdef CE_PLAYUNIT_TEST
	gLooks = 0;
	gNextLook = kFirstLook;
	gObserveDone = false;
	gCensus = false;
#endif
}

#ifdef CE_PLAYUNIT_TEST
// The fixture follows the existing cutscene/remote-camera ownership contract: borrow the current camera without deleting it, and later restore or destroy the borrowed view.
void FinishBorrow(bool destroy)
{
	if (!gBorrowed) return;
	if (destroy)
	{
		if (gBorrowed == gCamera) delete gBorrowed;
		gBorrowed = NULL;
		// The replacement view stays game-owned until ordinary shutdown.
		gBorrowView = NULL;
		Note("borrow fixture: destroyed saved camera");
	}
	else if (GAME.GetCamera(0) == gBorrowView || GAME.IsFreeCameraOn(0))
	{
		GAME.SetCamera(0, gBorrowed);
		delete gBorrowView;
		gBorrowed = gBorrowView = NULL;
		Note("borrow fixture: restored saved camera");
	}
}

void TestBorrow(CBattleEngine *engine)
{
	// Exercise the real camera/controller transition without changing a saved career's cheat flags or inventing a key binding.
	if ((gFreeAt && gTick == gFreeAt) || (gFreeAgain && gTick == gFreeAgain))
	{
		if (GAME.IsFreeCameraOn(0)) GAME.ToggleFreeCameraOff(0);
		else GAME.ToggleFreeCameraOn(0);
		Note("free camera fixture: active=%d", GAME.IsFreeCameraOn(0));
	}
	if (gBorrowAt && gTick == gBorrowAt && gDriving && gCamera && GAME.GetCamera(0) == gCamera && engine)
	{
		gBorrowed = gCamera;
		gBorrowView = new (MEMTYPE_CAMERA) CThing3rdPersonCamera(engine);
		GAME.SetCamera(0, gBorrowView);
		Note("borrow fixture: captured camera");
	}
	if (gBorrowUntil && gTick == gBorrowUntil) FinishBorrow(gBorrowDestroy != 0);
}

#ifdef CE_PLAYUNIT_TEST
// The aim probe (test build): each driving tick, "AIM tick valid ax ay az turret-yaw aim-yaw hull-yaw ai-target fire-state rx ry rz ground" (r: the
// reticle's own point, ground 1 when the view's ray met the terrain), the turret's world heading (the hull's plus
// the turret's own, CUnit::Move's mUnknownE0) beside the heading from the muzzle to the player's aim point. And the unit's rounds, by identity: a round
// whose launcher is the driven unit is followed, "R tick number x y z" each tick, and "RI tick number x y z" gives the last place it
// was seen when it is gone (where it hit). The identities are compared only, never read once gone.
struct ProbeRound { CThing *thing; int number; CeEntityHandle handle; FVector last; FVector aim; };
FVector gProbeReticle; bool gProbeReticleGround;
ProbeRound gProbeRounds[32];
void ProbeAim(CUnit *u)
{
	const FVector muzzle = (u->GetOrientation() * u->mUnknown1F8) + u->GetPos();
	const float aimYaw = gAimValid ? (gAimPoint - muzzle).Azimuth() : 0.f;
	const bool aiTarget = u->mAI && u->mAI->mTarget.ToRead() != NULL;
	fprintf(gOut, "AIM %u %d %.3f %.3f %.3f %.4f %.4f %.4f %d %d %.3f %.3f %.3f %d\n", gTick, gAimValid ? 1 : 0, gAimPoint.X, gAimPoint.Y, gAimPoint.Z,
			CePlayUnitWrap(u->Unknown92() + u->mUnknownE0), aimYaw, u->Unknown92(), aiTarget ? 1 : 0, gFireState, gProbeReticle.X, gProbeReticle.Y, gProbeReticle.Z,
			gProbeReticleGround ? 1 : 0);
	bool seen[32] = {};
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *th = it.First(); th; th = it.Next())
	{
		if (!(th->GetThingType() & THING_TYPE_AMMUNITION)) continue;
		int slot = -1, empty = -1;
		for (int i = 0; i < 32; ++i)
		{
			if (gProbeRounds[i].thing == th
			    && (gProbeRounds[i].handle != kCeEntityHandleInvalid ? CeEntityHandleMatches(th, gProbeRounds[i].handle) : (gProbeRounds[i].number == th->GetThingNumber())))
				slot = i;
			else if (!gProbeRounds[i].thing && empty < 0) empty = i;
		}
		const FVector pos = th->GetPos();
		if (slot < 0)
		{
			if (empty < 0 || ((CRound *)th)->mUnknownEC.ToRead() != (CThing *)u) continue;
			slot = empty;
			gProbeRounds[slot].thing = th;
			gProbeRounds[slot].number = th->GetThingNumber();
			gProbeRounds[slot].handle = CeEntityHandleFor(th);
			gProbeRounds[slot].aim = gAimPoint;
			++gKitRounds;
		}
		seen[slot] = true;
		gProbeRounds[slot].last = pos;
		fprintf(gOut, "R %u %d %.3f %.3f %.3f\n", gTick, gProbeRounds[slot].number, pos.X, pos.Y, pos.Z);
	}
	for (int i = 0; i < 32; ++i)
		if (gProbeRounds[i].thing && !seen[i])
		{
			const FVector &l = gProbeRounds[i].last;
			fprintf(gOut, "RI %u %d %.3f %.3f %.3f\n", gTick, gProbeRounds[i].number, l.X, l.Y, l.Z);
			gKitImpact = l;
			gKitLaunchAim = gProbeRounds[i].aim;
			gKitImpactSeen = true;
			if (gProbeRounds[i].handle != kCeEntityHandleInvalid) CeEntityHandleUnregisterHandle(gProbeRounds[i].handle);
			gProbeRounds[i].thing = NULL;
			gProbeRounds[i].handle = kCeEntityHandleInvalid;
		}
}
#endif

unsigned Rounds()
{
	unsigned n = 0;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
		if (t->GetThingType() & THING_TYPE_AMMUNITION) ++n;
	return n;
}

// Units not on the driven unit's side, alive, within radius of it: what a free-fire note says about whether an enemy was there to shoot at.
unsigned EnemiesWithin(CUnit *u, float radius)
{
	unsigned n = 0;
	const FVector p = u->GetPos();
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
	{
		if (!(t->GetThingType() & THING_TYPE_UNIT) || t == (CThing *)u) continue;
		CUnit *o = (CUnit *)t;
		if (o->IsDying() || o->GetLife() <= 0.f || o->GetAllegiance() == gPossessedAllegiance) continue;
		const FVector d = o->GetPos() - p;
		if (d.X * d.X + d.Y * d.Y + d.Z * d.Z < radius * radius) ++n;
	}
	return n;
}

unsigned gHideCalls, gHideTrue, gHideFail[8];	// the probe's "HIDE" line: calls for the driven soldier, true answers, the first clause that failed
void Probe(CUnit *u, CBattleEngine *engine)
{
	if (!gOut || gTick % gProbeEvery) return;
	const FVector &p = u->GetPos();
	const FVector f = u->GetOrientation().GetColumnY();
	CGuide *guide = u->mGuide;
	const FVector e = engine ? engine->GetPos() : FVector(0, 0, 0);
	fprintf(gOut, "P %u %u %d %.3f %.3f %.3f %.3f %.3f %.1f %d %d %.3f %.3f %d %.2f %.2f %d %u %u %.3f %.3f %d %d %d %u %c\n", gTick, PortPresentCount(), (int)gThing, p.X, p.Y, p.Z,
			f.X, f.Y, u->GetLife(), (int)u->GetAIState(), u->GetSquad() ? 1 : 0, guide ? guide->mDestination.X : -1.f, guide ? guide->mDestination.Y : -1.f, gMoving ? 1 : 0,
			gApplied.forward, gApplied.turn, gApplied.fire ? 1 : 0, gFired, gReasserts, e.X, e.Y, engine && engine->GetIsPoweredUp() ? 1 : 0,
			engine ? (int)engine->GetState() : -1, engine && engine->IsWalkerOnGroundOrObject() ? 1 : 0,
			Rounds(), gDriving ? 'D' : 'O');
	if (gDriving)
	{
		const FVector v = u->GetVelocity();
		fprintf(gOut, "V %u %c %.3f %.4f %.4f %.3f %.2f %.2f %.2f %u %d\n", gTick, gDriveGuide && u->mGuide == gDriveGuide ? 'D' : 'S', sqrtf(v.X * v.X + v.Y * v.Y),
				u->GetCurrentOrientation().mYaw, gMotion.yaw, gMotion.share, gApplied.forward, gApplied.back, gApplied.turn, gOrdersSetAside, (int)u->Unknown76());
		ProbeAim(u);
		if (gOnFoot && gTick % 20 == 0)
		{
			fprintf(gOut, "HIDE %u calls %u true %u fail mirror %u body %u cam %u view %u engine %u game %u level %u free %u first %d\n", gTick, gHideCalls, gHideTrue,
				gHideFail[0], gHideFail[1], gHideFail[2], gHideFail[3], gHideFail[4], gHideFail[5], gHideFail[6], gHideFail[7], gFootFirstPerson ? 1 : 0);
			gHideCalls = gHideTrue = 0;
			memset(gHideFail, 0, sizeof(gHideFail));
		}
		if (gOnFoot && gTick % 5 == 0)
		{
			// what stands near a soldier while he is driven (test build): "NEAR tick class type distance dx dy dz", things within 4 units but himself
			const FVector at = u->GetPos();
			ListIterator<CThing> around(&WORLD.GetThingNB());
			for (CThing *th = around.First(); th; th = around.Next())
			{
				if (th == (CThing *)u) continue;
				const FVector d = th->GetPos() - at;
				const float dist = sqrtf(d.X * d.X + d.Y * d.Y + d.Z * d.Z);
				if (dist < 4.f) fprintf(gOut, "NEAR %u %s %08lx %.3f %.2f %.2f %.2f\n", gTick, th->_GetClassName(), (unsigned long)th->GetThingType(), dist, d.X, d.Y, d.Z);
			}
		}
	}
	if (gOnFoot && gDriving && gCamera)
	{
		const FVector at = u->GetPos(), eye = gCamera->GetPos();
		Note("foot view: eye_above=%.4f horizontal=%.4f assignment_kept=%d",
		   at.Z-eye.Z, hypotf(eye.X-at.X,eye.Y-at.Y), FootKeepsAssignment(u));
        if (gFootFirstPerson)
        {
            const FVector dir = gCamera->GetOrientation().GetColumnY();
            const FVector rayEnd = eye + dir * 12.f;
            CLine ray(eye, rayEnd);
            CWorldLineColReport nearby;
            const bool contact = WORLD.FindFirstThingToHitLine(ray, u, &nearby) != kCollideNothing;
            FVector ground = eye;
            const float clearance = MAP.Collide(ground) - eye.Z;
            const FVector aimEye = FootAimEye(at);
            bool nearbySolid = false;
            for (int height = 0; height < 2 && !nearbySolid; ++height)
            {
                FVector sample = eye;
                if (height) sample.Z += 0.85f;
                for (int side = 0; side < 8 && !nearbySolid; ++side)
                {
                    const float bearing = 6.28318531f * float(side)/8.f;
                    CLine around(sample, sample + FVector(8.f*cosf(bearing), 8.f*sinf(bearing), 0.f));
                    CWorldLineColReport found;
                    nearbySolid = WORLD.FindFirstThingToHitLine(around, u, &found) != kCollideNothing &&
                        found.mHitThing && !(found.mHitThing->GetThingType() & THING_TYPE_UNIT);
                }
            }
            Note("first view: centered=%d clearance=%.4f line_contact=%d world_object=%d ground_contact=%d common_origin=%d solid_nearby=%d",
                hypotf(eye.X - at.X, eye.Y - at.Y) < 0.01f, clearance, contact,
                contact && nearby.mHitThing != NULL, contact && nearby.mHitType == kCollideGround,
                (aimEye - eye).MagnitudeSq() < 0.001f, nearbySolid);
        }
	}
	fflush(gOut);
}
#endif

// Converges straight-fire non-homing, non-ballistic mounts from their actual launch emitter onto the player's
// aimed 3D point so flat/non-mAdjustAim mounts (e.g. Broadsword MBT M44 Blaster & Twin IS2 Pulse Cannon) depress
// cleanly onto targets instead of shooting horizontally above them, while preserving physical turret yaw slew.
void ApplyStraightFireConvergence(CUnit *u, const FVector &aim)
{
	if (!u || gOnFoot) return;
	CWeapon *w = u->mCurrentWeapon;
	if (!w || !w->mMode || !w->mMode->mRound) return;
	CRoundData *rd = w->mMode->mRound;
	if (rd->IsBallistic() || rd->mGravity > 0.f || rd->mUnknown28 > 0.f) return;
	SINT launchIndex = 1;
	if (w->mMode->mSet4c.Size() > 0)
	{
		SINT nextIdx = w->mUnknown70 + 1;
		if (nextIdx < 0 || nextIdx >= w->mMode->mSet4c.Size()) nextIdx = 0;
		launchIndex = w->mMode->GetLaunchSequence(nextIdx);
	}
	FVector muzzlePos(0.f, 0.f, 0.f);
	FMatrix muzzleOri = ID_FMATRIX;
	u->GetLaunchPosition(w, launchIndex, muzzlePos, muzzleOri, TRUE);
	if (muzzlePos.X == 0.f && muzzlePos.Y == 0.f && muzzlePos.Z == 0.f)
	{
		muzzlePos = w->GetPrimaryPosition();
		muzzleOri = w->GetPrimaryOrientation();
	}
	const FVector d = aim - muzzlePos;
	const float horiz = sqrtf(d.X * d.X + d.Y * d.Y);
	if (!isfinite(horiz) || horiz < 1.f) return;
	const FVector baseFwd = muzzleOri.GetColumnY();
	const float baseYaw = baseFwd.Azimuth();
	const float baseEl = baseFwd.Elevation();
	const bool hasExplicitDefl = isfinite(w->mMode->mMaxDeflection) && isfinite(w->mMode->mMinDeflection) &&
	                             w->mMode->mMaxDeflection < w->mMode->mMinDeflection;
	float wantEl = d.Elevation();
	float wantYaw = d.Azimuth();
	if (w->mData && w->mData->mAdjustAim)
	{
		// Retail mAdjustAim=TRUE non-ballistic mounts aim unconstrained in 3D unless explicit deflection limits exist.
		if (hasExplicitDefl)
		{
			const float elRef = w->mUnknown98 ? 0.f : baseEl;
			wantEl = CePlayUnitClamp(wantEl, elRef + w->mMode->mMaxDeflection, elRef + w->mMode->mMinDeflection);
		}
	}
	else
	{
		float lo = -0.35f, hi = 0.25f;
		if (hasExplicitDefl)
		{
			if (w->mMode->mMaxDeflection < lo) lo = w->mMode->mMaxDeflection;
			if (w->mMode->mMinDeflection > hi) hi = w->mMode->mMinDeflection;
		}
		const float elRef = w->mUnknown98 ? 0.f : baseEl;
		wantEl = CePlayUnitClamp(wantEl, elRef + lo, elRef + hi);
		const float dyaw = CePlayUnitClamp(CePlayUnitWrap(wantYaw - baseYaw), -0.09f, 0.09f);
		wantYaw = CePlayUnitWrap(baseYaw + dyaw);
	}
	w->mOrientation = FMatrix(wantYaw, wantEl, 0.f);
}

// ---- free fire (begin) --------------------------------------------------------------------------------------------------------------
// Held fire at the 3D target or surface point under the middle of the view, with no AI target needed, through the unit's own weapon calls:
// aim, then arm (the unit stops to shoot, as in the original) or discharge once armed. The weapon's own readiness, recovery and arming are the
// game's. The view ray starts at pose.aimStart (at/ahead of the unit plane), tests 3D entities/buildings FIRST via WORLD.FindFirstThingToHitLine
// (ignoring self and attached child/parent components), falls back to the nearer of entity hit and terrain/water heightfield, measures range and
// line of sight from the real emitter muzzle, pulls out-of-range targets cleanly along the camera ray, and honestly reports OUT_OF_RANGE when a
// real hit lies beyond maxRange (while keeping open-sky shots clampable at weapon reach along the camera ray).

float TerrainHeight(void *, float x, float y)
{
	FVector p(x, y, 0);
	return MAP.Collide(p);
}

int &LockedWeaponSlot()
{
	static int slot = -1;
	return slot;
}

bool IsOwnOrAttached(const CUnit *root, const CThing *candidate)
{
	if (!root || !candidate) return false;
	if ((const CThing *)root == candidate) return true;
#ifdef CE_VERSION
	CUnit *mutRoot = const_cast<CUnit *>(root);
	if (mutRoot->GetThingType() & THING_TYPE_COMPONENT)
	{
		CUnit *parent = ((CComponent *)mutRoot)->mParent.ToRead();
		if (parent)
		{
			if ((const CThing *)parent == candidate) return true;
			ListIterator<CActiveReader<CUnit> > pit(&parent->mChildren);
			for (CActiveReader<CUnit> *pr = pit.First(); pr; pr = pit.Next())
				if ((const CThing *)pr->ToRead() == candidate) return true;
		}
	}
#endif
	SPtrSet<CActiveReader<CUnit> > &children = const_cast<CUnit *>(root)->mChildren;
	ListIterator<CActiveReader<CUnit> > it(&children);
	for (CActiveReader<CUnit> *r = it.First(); r; r = it.Next())
	{
		CUnit *child = r->ToRead();
		if (!child) continue;
		if ((const CThing *)child == candidate) return true;
		ListIterator<CActiveReader<CUnit> > it2(&child->mChildren);
		for (CActiveReader<CUnit> *r2 = it2.First(); r2; r2 = it2.Next())
			if ((const CThing *)r2->ToRead() == candidate) return true;
	}
	return false;
}

void ResolveFireMuzzle(CUnit *u, CWeapon *w, float fallbackLift, FVector *outPos)
{
	FVector pos(0.f, 0.f, 0.f);
	FMatrix ori;
	if (u && w)
	{
		u->GetLaunchPosition(w, 0, pos, ori, FALSE);
		if (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f)
			pos = w->GetPrimaryPosition();
	}
	if (!isfinite(pos.X) || !isfinite(pos.Y) || !isfinite(pos.Z) ||
	    (pos.X == 0.f && pos.Y == 0.f && pos.Z == 0.f))
	{
		const FVector root = u ? u->GetPos() : FVector(0.f, 0.f, 0.f);
		pos = FVector(root.X, root.Y, root.Z - fallbackLift);
	}
	*outPos = pos;
}

bool IsUtilityRepairWeapon(const CWeapon *w)
{
	if (!w) return false;
	if (w->mData && w->mData->mName)
	{
		const char *n = w->mData->mName;
		for (const char *p = n; *p; ++p)
		{
			if ((p[0] == 'R' || p[0] == 'r') && (p[1] == 'E' || p[1] == 'e') &&
			    (p[2] == 'P' || p[2] == 'p') && (p[3] == 'A' || p[3] == 'a') &&
			    (p[4] == 'I' || p[4] == 'i') && (p[5] == 'R' || p[5] == 'r'))
				return true;
		}
	}
	return false;
}

int FireStatePriority(int state)
{
	switch (state)
	{
	case CE_PLAYUNIT_FIRE_READY:        return 5;
	case CE_PLAYUNIT_FIRE_ARMING:       return 4;
	case CE_PLAYUNIT_FIRE_RECOVERING:   return 3;
	case CE_PLAYUNIT_FIRE_BLOCKED:      return 2;
	case CE_PLAYUNIT_FIRE_OUT_OF_RANGE: return 1;
	default:                            return 0;
	}
}

CWeapon *FireWeapon(CUnit *u, bool assign);

CWeapon *PickBestChildWeapon(CUnit *u, CUnit **outOwner)
{
	if (outOwner) *outOwner = u;
	if (!u || !u->mChildren.First()) return NULL;
	CWeapon *bestOff = NULL;
	CUnit *bestOffOwner = NULL;
	bool bestOffReady = false;
	float bestOffRange = -1.f;
	CWeapon *fallback = NULL;
	CUnit *fallbackOwner = NULL;
	ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
	for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
	{
		CUnit *child = cr->ToRead();
		if (!child || child->IsDying() || child->GetLife() <= 0.f || !child->Active()) continue;
		CWeapon *cw = child->mCurrentWeapon ? child->mCurrentWeapon : FireWeapon(child, false);
		if (!cw || !cw->mMode) continue;
		if (!fallback) { fallback = cw; fallbackOwner = child; }
		if (IsUtilityRepairWeapon(cw)) continue;
		const bool ready = cw->ReadyToFire() != FALSE;
		const float r = cw->mMode->mMaxRange;
		if (!bestOff || (ready && !bestOffReady) || (ready == bestOffReady && r > bestOffRange))
		{
			bestOff = cw;
			bestOffOwner = child;
			bestOffReady = ready;
			bestOffRange = r;
		}
	}
	if (bestOff)
	{
		if (outOwner) *outOwner = bestOffOwner;
		return bestOff;
	}
	if (fallback && outOwner) *outOwner = fallbackOwner;
	return fallback;
}

// The weapon that fires: honors an explicit player-selected slot (e.g., infantry manual weapon switching) when valid,
// otherwise the unit's current one while ready or arming, or the first ready mount with a range so a recovering secondary never locks out a ready primary.
CWeapon *FireWeapon(CUnit *u, bool assign)
{
	CWeapon *list[16];
	bool hasMode[16], ready[16];
	int count = 0, curIdx = -1;
	ListIterator<CWeapon> weapons(&u->mWeapons);
	for (CWeapon *w = weapons.First(); w && count < 16; w = weapons.Next())
	{
		if (w == u->mCurrentWeapon) curIdx = count;
		list[count] = w;
		hasMode[count] = w->mMode != NULL;
		ready[count] = w->mMode && w->ReadyToFire() != FALSE;
		++count;
	}
	const int pick = CePlayUnitSelectLockedOrReadyWeapon(count, curIdx, LockedWeaponSlot(), u->mUnknown168 == 1, hasMode, ready);
	if (pick >= 0)
	{
		if (assign && list[pick] != u->mCurrentWeapon) u->mCurrentWeapon = list[pick];
		return list[pick];
	}
	return u->mCurrentWeapon;
}

struct CePlayUnitAimRayResult
{
	float startPt[3];
	float look[3];
	float hit[3];
	CUnit *hitUnit;
	bool entityHit;
	bool surfaceHit;
	float waterZ;
	float aimStart;
};

// Casts the view ray ONCE starting from pose.aimStart: 3D entity/building collision first (hopping past self & attached
// components up to 16 times; hop exhaustion counts as no entity hit), then compares against terrain/water heightfield
// and applies CePlayUnitCameraAimPoint's aimNear convergence guard.
void CastAimWorldRay(CUnit *u, const FVector &eye, const FVector &look, const CePlayUnitLaw &law, CePlayUnitAimRayResult *out)
{
	memset(out, 0, sizeof(*out));
	const float e[3] = {eye.X, eye.Y, eye.Z}, l[3] = {look.X, look.Y, look.Z};
	out->look[0] = l[0]; out->look[1] = l[1]; out->look[2] = l[2];
	out->waterZ = MAP.GetWaterLevel();
	if (!CePlayUnitFinite3(e) || !CePlayUnitFinite3(l)) return;

	const float aimStart = (gUnitViewMade && gUnitViewRig.valid && isfinite(gUnitViewAimStart) && gUnitViewAimStart > 0.f)
		? gUnitViewAimStart : 0.f;
	out->aimStart = aimStart;
	out->startPt[0] = e[0] + l[0] * aimStart;
	out->startPt[1] = e[1] + l[1] * aimStart;
	out->startPt[2] = e[2] + l[2] * aimStart;

	const float reach = law.viewReach > 1.f ? law.viewReach : 400.f;
	float bestDist = reach + 1.f;
	float entityPt[3] = {0.f, 0.f, 0.f};
	CUnit *entityUnit = NULL;
	bool entityHit = false;

	// 1. 3D Entity / Building raycast FIRST (exact mesh collision, level = 2), hopping past self & attached components.
	float rayOffset = 0.f;
	const ULONG ignoreTypes = THING_TYPE_AMMUNITION | THING_TYPE_TREE | THING_TYPE_EXPLOSION;
	for (int hop = 0; hop < 16 && rayOffset < reach; ++hop)
	{
		const FVector segStart(out->startPt[0] + l[0] * rayOffset, out->startPt[1] + l[1] * rayOffset, out->startPt[2] + l[2] * rayOffset);
		const FVector segEnd(out->startPt[0] + l[0] * reach, out->startPt[1] + l[1] * reach, out->startPt[2] + l[2] * reach);
		CWorldLineColReport wlcr;
		const ECollisionType col = WORLD.FindFirstThingToHitLine(CLine(segStart, segEnd), u, &wlcr, FALSE, TRUE, 2, ignoreTypes, TRUE, -1);
		if (col == kCollideThing && wlcr.mHitThing && isfinite(wlcr.mDistToImpact) && wlcr.mDistToImpact >= 0.f)
		{
			if (IsOwnOrAttached(u, wlcr.mHitThing))
			{
				rayOffset += wlcr.mDistToImpact + 0.5f;
				continue;
			}
			const float d = rayOffset + wlcr.mDistToImpact;
			if (d <= reach)
			{
				entityPt[0] = out->startPt[0] + l[0] * d;
				entityPt[1] = out->startPt[1] + l[1] * d;
				entityPt[2] = out->startPt[2] + l[2] * d;
				if ((wlcr.mHitThing->GetThingType() & THING_TYPE_UNIT) && !wlcr.mHitThing->IsDying())
					entityUnit = (CUnit *)wlcr.mHitThing;
				bestDist = d;
				entityHit = true;
			}
		}
		break;
	}

	// 2. Terrain & water heightfield fallback starting at startPt; take the nearer of 3D entity hit and ground/water hit.
	float groundPt[3] = {0.f, 0.f, 0.f};
	const bool groundHit = CePlayUnitViewGround(out->startPt, l, reach, law.viewStep, TerrainHeight, NULL, groundPt, out->waterZ);
	if (groundHit && CePlayUnitFinite3(groundPt))
	{
		const float gdx = groundPt[0] - out->startPt[0];
		const float gdy = groundPt[1] - out->startPt[1];
		const float gdz = groundPt[2] - out->startPt[2];
		const float gDist = sqrtf(gdx * gdx + gdy * gdy + gdz * gdz);
		if (!entityHit || gDist + 0.25f < bestDist)
		{
			out->hit[0] = groundPt[0]; out->hit[1] = groundPt[1]; out->hit[2] = groundPt[2];
			out->hitUnit = NULL;
			out->entityHit = false;
			out->surfaceHit = true;
			bestDist = gDist;
		}
		else
		{
			out->hit[0] = entityPt[0]; out->hit[1] = entityPt[1]; out->hit[2] = entityPt[2];
			out->hitUnit = entityUnit;
			out->entityHit = true;
			out->surfaceHit = true;
		}
	}
	else if (entityHit)
	{
		out->hit[0] = entityPt[0]; out->hit[1] = entityPt[1]; out->hit[2] = entityPt[2];
		out->hitUnit = entityUnit;
		out->entityHit = true;
		out->surfaceHit = true;
	}

	// Wire up CePlayUnitCameraAimPoint so close hits right beside the hull respect pose.aimNear convergence.
	if (out->surfaceHit && gUnitViewMade && gUnitViewLastPose.valid)
	{
		const float hitFromEye = aimStart + bestDist;
		if (hitFromEye < gUnitViewLastPose.aimNear)
		{
			float conv[3] = {0.f, 0.f, 0.f};
			if (CePlayUnitCameraAimPoint(gUnitViewLastPose, hitFromEye, conv))
			{
				out->hit[0] = conv[0]; out->hit[1] = conv[1]; out->hit[2] = conv[2];
			}
		}
	}
}

int FireAimForWeapon(CUnit *u, CWeapon *w, const CePlayUnitAimRayResult &ray, const CePlayUnitLaw &law, FVector *aim, bool *haveAim)
{
	*haveAim = false;
#ifdef CE_VERSION
	gAimTooNear = false;
	gAimMinRange = 0.f;
#endif
	if (!u || !w || !w->mMode) return CE_PLAYUNIT_FIRE_NONE;
	if (!CePlayUnitFinite3(ray.startPt) || !CePlayUnitFinite3(ray.look)) return CE_PLAYUNIT_FIRE_OUT_OF_RANGE;

	FVector muzzlePos;
	ResolveFireMuzzle(u, w, law.muzzleLift, &muzzlePos);
	const float muzzle[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};
	const float waterZ = ray.waterZ;

	float hit[3] = {ray.hit[0], ray.hit[1], ray.hit[2]};
	bool surfaceHit = ray.surfaceHit;
#ifdef CE_PLAYUNIT_TEST
	gProbeReticle = FVector(hit[0], hit[1], hit[2]);
	gProbeReticleGround = surfaceHit;
#endif

	// Open sky (no entity or terrain/water hit): converge cleanly along the camera ray at weapon reach so
	// aircraft, anti-air turrets, and lobbed shots can still fire skyward without false OUT_OF_RANGE.
	if (!surfaceHit)
	{
		const float reach = law.viewReach > 1.f ? law.viewReach : 400.f;
		const FVector farPt(ray.startPt[0] + ray.look[0] * reach,
		                    ray.startPt[1] + ray.look[1] * reach,
		                    ray.startPt[2] + ray.look[2] * reach);
		const float skyMaxR = w->GetMaxRange(farPt);
		const float skyR = (isfinite(skyMaxR) && skyMaxR > 0.f && skyMaxR < reach) ? (skyMaxR * 0.99f) : reach;
		if (!CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, skyR, hit, waterZ))
		{
			hit[0] = ray.startPt[0] + ray.look[0] * skyR;
			hit[1] = ray.startPt[1] + ray.look[1] * skyR;
			hit[2] = ray.startPt[2] + ray.look[2] * skyR;
		}
	}

	float shot[3] = {0.f, 0.f, 0.f};
	int range = CE_PLAYUNIT_RANGE_NONE;
	bool line = false;
	if (CePlayUnitFinite3(hit))
	{
		const FVector target(hit[0], hit[1], hit[2]);
		const float minR = w->GetMinRange(target);
		const float maxR = w->GetMaxRange(target);
		const bool submerged = isfinite(waterZ) && muzzle[2] > waterZ + 0.5f;
		const float effWaterZ = submerged ? NAN : waterZ;
		const bool isGravityBomb = gIsBomber && !submerged && w->mMode && w->mMode->mRound &&
		                           w->mMode->mRound->mGravity > 0.f && maxR <= 20.f;
		if (isGravityBomb)
		{
			// Gravity bombs release from the underside bomb bay onto the live CCIP ground impact point:
			// retail's tiny mMaxRange (~1m) is the AI overflight trigger radius, not a firing range limit.
			if (gBallisticArc.valid)
			{
				shot[0] = gBallisticArc.impact[0];
				shot[1] = gBallisticArc.impact[1];
				shot[2] = gBallisticArc.impact[2];
			}
			else
			{
				shot[0] = muzzle[0];
				shot[1] = muzzle[1];
				shot[2] = TerrainHeight(NULL, muzzle[0], muzzle[1]);
			}
			range = CE_PLAYUNIT_RANGE_OK;
			line = true;
		}
		else
		{
			range = CePlayUnitRange(muzzle, hit, minR, maxR, shot, effWaterZ);
			if (range == CE_PLAYUNIT_RANGE_TOO_FAR)
			{
				float rayShot[3] = {0.f, 0.f, 0.f};
				if (CePlayUnitClampToCameraRay(ray.startPt, ray.look, muzzle, maxR, rayShot, effWaterZ))
				{
					shot[0] = rayShot[0]; shot[1] = rayShot[1]; shot[2] = rayShot[2];
				}
			}
			// Waterline mounts (naval guns/torpedo tubes near waterZ) must not falsely self-block against the flat water surface.
			float losFrom[3] = {muzzle[0], muzzle[1], muzzle[2]};
			if (!submerged && isfinite(waterZ) && losFrom[2] >= waterZ - 0.5f)
				losFrom[2] = waterZ - 0.6f;
			line = CePlayUnitLineClear(losFrom, range == CE_PLAYUNIT_RANGE_TOO_FAR ? shot : hit, law.lineSamples, law.lineTolerance, TerrainHeight, NULL, effWaterZ);
#ifdef CE_VERSION
			// Matches CWeapon::Unknown507ab0 (src/weapon.cpp:703): submerged surface-only weapons cannot fire underwater.
			if (submerged && w->mMode && w->mMode->mRound && !w->mMode->mRound->mCanGoUnderWater)
				line = false;
#endif
		}
#ifdef CE_VERSION
		gAimTooNear = (range == CE_PLAYUNIT_RANGE_TOO_NEAR);
		gAimMinRange = (isfinite(minR) && minR > 0.f) ? minR : 0.f;
#endif
		if (range != CE_PLAYUNIT_RANGE_NONE)
		{
			*aim = FVector(shot[0], shot[1], shot[2]);
			*haveAim = true;
		}
	}
#ifdef CE_VERSION
	gLastMuzzlePos = muzzlePos;
#endif
	// mUnknown168: 1 = arming/pre-fire delay; 2/3 = post-fire recovery/stow cooldown (not arming).
	const bool weaponReady = (w->ReadyToFire() != FALSE) && (u->mUnknown168 != 2) && (u->mUnknown168 != 3);
	const bool weaponArming = (u->mUnknown168 == 1);
	return CePlayUnitFireStateOf(true, *haveAim, range, line, weaponReady, u->Unknown84() != FALSE, weaponArming);
}

int FireAimForRay(CUnit *u, const CePlayUnitAimRayResult &ray, const CePlayUnitLaw &law, FVector *aim, bool *haveAim)
{
	return FireAimForWeapon(u, u ? FireWeapon(u, false) : NULL, ray, law, aim, haveAim);
}

// What the middle of the view is on and what the unit can do about it: the state the reticle shows, and where the gun is turned when there is such a point.
int FireAim(CUnit *u, const FVector &eye, const FVector &look, const CePlayUnitLaw &law, FVector *aim, bool *haveAim)
{
	CePlayUnitAimRayResult ray;
	CastAimWorldRay(u, eye, look, law, &ray);
	return FireAimForRay(u, ray, law, aim, haveAim);
}

// The native calls of one held tick, in the stock handler's order: aim, then discharge if the unit stands armed, otherwise arm.
void DriveFire(CUnit *u, const FVector &aim, bool haveAim, int state, bool held)
{
    gAimValid = haveAim;
    if (haveAim) gAimPoint = aim;
	if (!haveAim || !CePlayUnitFireAims(held, state)) return;
#ifdef CE_VERSION
	if (gDriveFireKeepWeapon) { if (!u->mCurrentWeapon || !u->mCurrentWeapon->mMode) return; }
	else
#endif
	if (!FireWeapon(u, true)) return;
	gAimPoint = aim;
	u->WeaponUnknown509140(0, (SINT)&gAimPoint);
	if (!CePlayUnitFireActs(held, state)) return;
#ifdef CE_VERSION
	ApplyStraightFireConvergence(u, gAimPoint);
#endif
	if (u->Unknown84()) u->Unknown74();
	else u->Unknown86();
}
// ---- free fire (end) ----------------------------------------------------------------------------------------------------------------

// For homing missiles (CRoundData::mUnknown28 > 0, e.g. Super Sub vertical VLS missiles), CWeapon::SpawnRound reads
// GetAttachedTo()->GetCurrentTarget() (u->mAI->mTarget) to guide the missile onto a live hostile unit.
// CRound::Move() immediately calls ReleaseTarget() if !target->CanBeLocked(), and several capital/boss hulls
// (e.g. Manticore BB, Super Sub) have Lockable=FALSE while their mounted weapon components are lockable.
bool IsLockableHomingHostile(CUnit *cand, int ownSide)
{
	return cand && !cand->IsDying() && !cand->IsShuttingDown() &&
	       cand->GetLife() > 0.f && (int)cand->GetAllegiance() != ownSide &&
	       cand->CanBeLocked() != FALSE;
}

CUnit *PickNearestLockableChild(CUnit *parent, int ownSide, const FVector &aim, const FVector &origin, float maxR)
{
	if (!parent || !parent->mChildren.First()) return NULL;
	CUnit *best = NULL;
	float bestD2 = 1e30f;
	ListIterator<CActiveReader<CUnit> > cit(&parent->mChildren);
	for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
	{
		CUnit *child = cr->ToRead();
		if (!IsLockableHomingHostile(child, ownSide)) continue;
		const FVector p = child->GetPos();
		const float rdx = p.X - origin.X, rdy = p.Y - origin.Y, rdz = p.Z - origin.Z;
		if (isfinite(maxR) && maxR > 0.f && (rdx * rdx + rdy * rdy + rdz * rdz) > maxR * maxR) continue;
		const float dx = p.X - aim.X, dy = p.Y - aim.Y, dz = p.Z - aim.Z;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < bestD2) { bestD2 = d2; best = child; }
	}
	return best;
}

CUnit *ResolveHomingTarget(CUnit *u, const CePlayUnitAimRayResult &ray, const FVector &aim, CWeapon *w)
{
	if (!u || !w || !w->mMode || !w->mMode->mRound || !(w->mMode->mRound->mUnknown28 > 0.f)) return NULL;
	const int ownSide = (int)u->GetAllegiance();
	const float maxR = w->GetMaxRange(aim);
	const FVector origin = u->GetPos();
	if (ray.hitUnit && !ray.hitUnit->IsDying() && !ray.hitUnit->IsShuttingDown() &&
	    ray.hitUnit->GetLife() > 0.f && (int)ray.hitUnit->GetAllegiance() != ownSide)
	{
		CUnit *hit = ray.hitUnit;
#ifdef CE_VERSION
		if (hit->GetThingType() & THING_TYPE_COMPONENT)
		{
			CUnit *parent = ((CComponent *)hit)->mParent.ToRead();
			if (IsLockableHomingHostile(parent, ownSide))
				return parent;
			if (IsLockableHomingHostile(hit, ownSide))
				return hit;
			if (CUnit *sib = PickNearestLockableChild(parent, ownSide, aim, origin, maxR))
				return sib;
		}
		else
#endif
		{
			if (IsLockableHomingHostile(hit, ownSide))
				return hit;
			if (CUnit *child = PickNearestLockableChild(hit, ownSide, aim, origin, maxR))
				return child;
		}
	}
	CUnit *bestHull = NULL;
	float bestHullD2 = 40.f * 40.f;
	CUnit *bestComp = NULL;
	float bestCompD2 = 40.f * 40.f;
	ListIterator<CUnit> it(&WORLD.GetUnitNB());
	for (CUnit *cand = it.First(); cand; cand = it.Next())
	{
		if (cand == u || !IsLockableHomingHostile(cand, ownSide)) continue;
		const FVector p = cand->GetPos();
		const float rdx = p.X - origin.X, rdy = p.Y - origin.Y, rdz = p.Z - origin.Z;
		if (isfinite(maxR) && maxR > 0.f && (rdx * rdx + rdy * rdy + rdz * rdz) > maxR * maxR) continue;
		const float dx = p.X - aim.X, dy = p.Y - aim.Y, dz = p.Z - aim.Z;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (cand->GetThingType() & THING_TYPE_COMPONENT)
		{
			if (d2 < bestCompD2) { bestCompD2 = d2; bestComp = cand; }
		}
		else
		{
			if (d2 < bestHullD2) { bestHullD2 = d2; bestHull = cand; }
		}
	}
	return bestHull ? bestHull : bestComp;
}

void UpdateHomingTarget(CUnit *u, CWeapon *w, const CePlayUnitAimRayResult &ray, const FVector &aim)
{
	if (!u || !u->mAI || !w || !w->mMode || !w->mMode->mRound || !(w->mMode->mRound->mUnknown28 > 0.f)) return;
	u->mAI->mTarget = ResolveHomingTarget(u, ray, aim, w);
}

void KeepPilotedComponentOpen(CUnit *unit, bool allowSubSurfaceReactivate)
{
	if (!unit || unit->IsDying() || unit->GetLife() <= 0.f) return;
	if (!(unit->GetThingType() & THING_TYPE_COMPONENT)) return;
	CComponent *comp = (CComponent *)unit;
	// Respect mission-script Deactivate() (which leaves mActive == FALSE with mUnknown264 == FALSE)
	// except when a surfaced CSubmarine is recovering from CSubmarine::Dive().
	const bool selfClosed = (comp->mUnknown264 != 0);
	if (!comp->Active() && !selfClosed && !allowSubSurfaceReactivate) return;
	// CComponent::Move() auto-closes & deactivates pop-up mounts 2.0s after mAI->mTarget becomes NULL
	// (which happens while piloted under AI_OFF). Keep the dwell clock fresh and the mount deployed.
	comp->mUnknown268 = EVENT_MANAGER.GetTime();
	if (!comp->Active() || selfClosed)
	{
		comp->mUnknown264 = FALSE;
		comp->CUnit::Activate();
		if (comp->GetRenderThing() && comp->GetRenderThing()->GetRTMesh())
		{
			EAnimMode anim = comp->GetRenderThing()->GetRTMesh()->GetAnimModeByName("Activated");
			if (anim != AM_INVALID && comp->GetRenderAnimation() != anim)
				comp->SetAnimMode(anim, TRUE, TRUE);
		}
		comp->SetAIState(AI_OFF);
		if (comp->mUnknown168 == 1)
		{
			comp->mUnknown168 = 0;
			comp->mUnknown1E8 = 0;
			comp->mUnknown1EC = 0;
		}
	}
}

// One tick of fire. A class with free fire, where the option's gate allows it, aims at the view's target/ground point; otherwise (and for the fallback a test build can force) the held
// fire is what the first experiment did, the stock ground vehicle handler on the unit's own target.
void FireTick(CUnit *u, bool held)
{
    gAimValid = false;
	gFireState = CE_PLAYUNIT_FIRE_NONE;
#ifdef CE_PLAYUNIT_TEST
	const unsigned before = Rounds();
	const bool stockOnly = gStockFire;
#else
	const bool stockOnly = false;
#endif
	if (!stockOnly && gCamera && CePlayUnitFreeFireAllowed(FillGate(true), gLaw->freeFire, PortCeCmdMapOpen()))
	{
		if (u->GetThingType() & THING_TYPE_COMPONENT)
			KeepPilotedComponentOpen(u, false);
		if (u->mChildren.First())
		{
			const bool allowChildOpen = !gIsSubmarine ||
			                            (u->GetPos().Z <= MAP.GetWaterLevel() + 1.5f && ((CSubmarine *)u)->mDiveState != 1);
			if (allowChildOpen)
			{
				ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
				for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
					KeepPilotedComponentOpen(cr->ToRead(), gIsSubmarine);
			}
		}
		if (gOnFoot)
			SelectInfantryWeapon(u, u->mUnknown168 == 0);
		const FVector eye = (gOnFoot && gViewMode != kViewLook) ? FootAimEye(u->GetPos()) : gCamera->GetPos();
		const FVector look = gCamera->GetOrientation().GetColumnY();
		CePlayUnitAimRayResult ray;
		CastAimWorldRay(u, eye, look, *gLaw, &ray);
		FVector aim;
		bool haveAim = false;
		const bool multiMount = (gDrivenClass == CE_PLAYUNIT_CLASS_TURRET || gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT ||
		                         gDrivenClass == CE_PLAYUNIT_CLASS_NAVAL || gDrivenClass == CE_PLAYUNIT_CLASS_TANK ||
		                         gDrivenClass == CE_PLAYUNIT_CLASS_MECH);
		const bool armingOrArmed = (u->mUnknown168 == 1 || u->Unknown84() != FALSE);
		CWeapon *promotedWeapon = NULL;

		if (multiMount && !gOnFoot && !armingOrArmed && u->mWeapons.First())
		{
			// Multi-mount vehicles/turrets/ships/aircraft/mechs: evaluate every mount individually via
			// FireAimForWeapon so a ready-but-out-of-range secondary (e.g. Warspite Main Gun min 205m)
			// never masks an in-range primary (e.g. Warspite Pulse Laser), keeping reticle, HUD label, and fire aligned.
			CWeapon *bestW = NULL;
			int bestState = CE_PLAYUNIT_FIRE_NONE;
			FVector bestAim(0.f, 0.f, 0.f);
			bool bestHave = false;
#ifdef CE_VERSION
			FVector winMuzzle(0.f, 0.f, 0.f);
			bool winTooNear = false;
			float winMinRange = 0.f;
#endif
			// Seed with current weapon first so ties stay sticky on the active mount.
			if (u->mCurrentWeapon && u->mCurrentWeapon->mMode)
			{
				bestW = u->mCurrentWeapon;
				bestState = FireAimForWeapon(u, bestW, ray, *gLaw, &bestAim, &bestHave);
#ifdef CE_VERSION
				winMuzzle = gLastMuzzlePos;
				winTooNear = gAimTooNear;
				winMinRange = gAimMinRange;
#endif
			}
			ListIterator<CWeapon> wit(&u->mWeapons);
			for (CWeapon *cw = wit.First(); cw; cw = wit.Next())
			{
				if (!cw->mMode || cw == bestW) continue;
				FVector cAim(0.f, 0.f, 0.f);
				bool cHave = false;
				const int cs = FireAimForWeapon(u, cw, ray, *gLaw, &cAim, &cHave);
				if (!bestW || FireStatePriority(cs) > FireStatePriority(bestState))
				{
					bestW = cw;
					bestState = cs;
					bestAim = cAim;
					bestHave = cHave;
#ifdef CE_VERSION
					winMuzzle = gLastMuzzlePos;
					winTooNear = gAimTooNear;
					winMinRange = gAimMinRange;
#endif
				}
			}
			if (bestW)
			{
				promotedWeapon = bestW;
				u->mCurrentWeapon = bestW;
				gFireState = bestState;
				aim = bestAim;
				haveAim = bestHave;
#ifdef CE_VERSION
				gLastMuzzlePos = winMuzzle;
				gAimTooNear = winTooNear;
				gAimMinRange = winMinRange;
#endif
			}
		}
		else
		{
			CWeapon *evalW = (armingOrArmed && u->mCurrentWeapon && u->mCurrentWeapon->mMode)
				? u->mCurrentWeapon : FireWeapon(u, false);
			promotedWeapon = evalW;
			gFireState = FireAimForWeapon(u, evalW, ray, *gLaw, &aim, &haveAim);
		}

		// Child-only armed hulls (e.g. CBoat / FSV Marshall / CCarrier / CSubmarine whose guns live on attached mChildren):
		// scan ALL live active children, skipping utility repair pads whenever offensive turrets exist, and pick the
		// best fire state (READY > ARMING > RECOVERING > BLOCKED > OUT_OF_RANGE) with longest offensive reach.
		if (gFireState == CE_PLAYUNIT_FIRE_NONE && u->mChildren.First())
		{
			bool anyOffensive = false;
			int bestPrio = -1;
			float bestRange = -1.f;
			int bestState = CE_PLAYUNIT_FIRE_NONE;
			FVector bestAim(0.f, 0.f, 0.f);
			bool bestHaveAim = false;
#ifdef CE_VERSION
			FVector bestMuzzle(0.f, 0.f, 0.f);
			bool bestTooNear = false;
			float bestMinRange = 0.f;
#endif
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (!child || child->IsDying() || child->GetLife() <= 0.f || !child->Active()) continue;
				CWeapon *cw = FireWeapon(child, false);
				if (!cw || !cw->mMode) continue;
				const bool utility = IsUtilityRepairWeapon(cw);
				if (utility && anyOffensive) continue;
				FVector cAim(0.f, 0.f, 0.f);
				bool cHaveAim = false;
				const int cs = FireAimForWeapon(child, cw, ray, *gLaw, &cAim, &cHaveAim);
				if (cs == CE_PLAYUNIT_FIRE_NONE) continue;
				const int prio = FireStatePriority(cs);
				const float range = cw->mMode->mMaxRange;
				const bool upgradeFromUtility = (!utility && !anyOffensive);
				if (upgradeFromUtility || prio > bestPrio || (prio == bestPrio && range > bestRange))
				{
					if (!utility) anyOffensive = true;
					bestPrio = prio;
					bestRange = range;
					bestState = cs;
					bestAim = cAim;
					bestHaveAim = cHaveAim;
#ifdef CE_VERSION
					bestMuzzle = gLastMuzzlePos;
					bestTooNear = gAimTooNear;
					bestMinRange = gAimMinRange;
#endif
				}
			}
			if (bestState != CE_PLAYUNIT_FIRE_NONE)
			{
				gFireState = bestState;
				aim = bestAim;
				haveAim = bestHaveAim;
#ifdef CE_VERSION
				gLastMuzzlePos = bestMuzzle;
				gAimTooNear = bestTooNear;
				gAimMinRange = bestMinRange;
#endif
			}
		}

		// For artillery parabolic shots, check actual ballistic arc clearance over ridges using native weapon deflection bounds.
		if (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY && gFireState == CE_PLAYUNIT_FIRE_BLOCKED && haveAim)
		{
			CWeapon *bw = FireWeapon(u, false);
			if (bw && bw->mMode && bw->mMode->mRound)
			{
				CRoundData *rd = bw->mMode->mRound;
				FVector muzzlePos;
				WeaponMuzzle(u, bw, gLaw ? gLaw->muzzleLift : 2.f, false, &muzzlePos, NULL);
				const float mArr[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};
				const float tArr[3] = {aim.X, aim.Y, aim.Z};
				const float speed = rd->mSpeed > 1.f ? rd->mSpeed : 60.f;
				const float grav = rd->mGravity > 0.f ? rd->mGravity : 1.0f;
				const float life = rd->mLifeSpan > 0.5f ? rd->mLifeSpan : 12.f;
				float minPitch = -1.22f, maxPitch = 0.35f;
				if (WeaponBallisticBounds(bw, speed, &minPitch, &maxPitch) &&
				    CePlayUnitBallisticArcClearsRidge(mArr, tArr, speed, grav, life, MAP.GetWaterLevel(), TerrainHeight, NULL, minPitch, maxPitch, false))
				{
					const bool bwReady = (bw->ReadyToFire() != FALSE) && (u->mUnknown168 != 2) && (u->mUnknown168 != 3);
					gFireState = CePlayUnitFireStateOf(true, haveAim, CE_PLAYUNIT_RANGE_OK, true, bwReady, u->Unknown84() != FALSE, u->mUnknown168 == 1);
				}
			}
		}

		if (held && multiMount && haveAim && u->mWeapons.First())
		{
			// Multi-mount turrets, aircraft, naval ships, tanks, and mechs: honor an active arming/armed mount
			// (mUnknown168 == 1 or Unknown84() != 0) without discharge theft; otherwise fire every ready,
			// in-range mount individually via FireAimForWeapon while preserving the winning HUD mount telemetry.
			if ((u->mUnknown168 == 1 || u->Unknown84()) && u->mCurrentWeapon && u->mCurrentWeapon->mMode)
			{
				UpdateHomingTarget(u, u->mCurrentWeapon, ray, aim);
				gDriveFireKeepWeapon = true;
				DriveFire(u, aim, haveAim, gFireState, true);
				gDriveFireKeepWeapon = false;
			}
			else
			{
#ifdef CE_VERSION
				const FVector keepMuzzle = gLastMuzzlePos;
				const bool keepTooNear = gAimTooNear;
				const float keepMinRange = gAimMinRange;
#endif
				bool firedAny = false;
				ListIterator<CWeapon> weapons(&u->mWeapons);
				for (CWeapon *w = weapons.First(); w; w = weapons.Next())
				{
					if (!w->mMode || !w->ReadyToFire()) continue;
					FVector wAim = aim;
					bool wHaveAim = false;
					const int wState = FireAimForWeapon(u, w, ray, *gLaw, &wAim, &wHaveAim);
					if (!wHaveAim || !CePlayUnitFireActs(true, wState)) continue;
					u->mCurrentWeapon = w;
					UpdateHomingTarget(u, w, ray, wAim);
					gDriveFireKeepWeapon = true;
					DriveFire(u, wAim, wHaveAim, wState, true);
					gDriveFireKeepWeapon = false;
					if (FireStatePriority(wState) > FireStatePriority(gFireState))
						gFireState = wState;
					firedAny = true;
					if (u->mUnknown168 == 1 || u->Unknown84()) break;
				}
				if (!firedAny)
				{
					if (promotedWeapon) u->mCurrentWeapon = promotedWeapon;
					// Aim without discharging any out-of-range mount (if promotedWeapon is recovering, keep it locked).
					const int aimOnlyState = (gFireState == CE_PLAYUNIT_FIRE_RECOVERING) ? CE_PLAYUNIT_FIRE_OUT_OF_RANGE : gFireState;
					gDriveFireKeepWeapon = true;
					DriveFire(u, aim, haveAim, aimOnlyState, true);
					gDriveFireKeepWeapon = false;
				}
				else if (!(u->mUnknown168 == 1 || u->Unknown84()))
				{
					if (promotedWeapon) u->mCurrentWeapon = promotedWeapon;
				}
#ifdef CE_VERSION
				if (!(u->mUnknown168 == 1 || u->Unknown84()))
				{
					gLastMuzzlePos = keepMuzzle;
					gAimTooNear = keepTooNear;
					gAimMinRange = keepMinRange;
				}
#endif
			}
		}
		else
		{
			if (held && haveAim)
				UpdateHomingTarget(u, (armingOrArmed && u->mCurrentWeapon) ? u->mCurrentWeapon : FireWeapon(u, false), ray, aim);
			CWeapon *preW = gOnFoot ? u->mCurrentWeapon : NULL;
			const bool preReady = preW && preW->mMode && preW->ReadyToFire() != FALSE;
			const bool preArmed = u->Unknown84() != FALSE;
			DriveFire(u, aim, haveAim, gFireState, held);
			const bool postReady = preW && preW->mMode && preW->ReadyToFire() != FALSE;
			const bool postArmed = u->Unknown84() != FALSE;
			const bool shotDischarged = (preReady && !postReady) || (preArmed && !postArmed);
			if (held && (shotDischarged || (gFireState == CE_PLAYUNIT_FIRE_READY && gWeaponView.recoil < 0.25f)))
				CePlayUnitWeaponViewStep(&gWeaponView, 0.f, 0.f, 0.f, true);
		}

		// Aim and fire live armed child components (CCarrier defense guns, CSubmarine VLS, CThunderHead weapon arms, CWarspite/CGillM).
		if (haveAim && u->mChildren.First())
		{
			const FVector savedAim = gAimPoint;
			const bool savedValid = gAimValid;
#ifdef CE_VERSION
			const FVector savedMuzzle = gLastMuzzlePos;
			const bool savedTooNear = gAimTooNear;
			const float savedMinRange = gAimMinRange;
#endif
			// Retail CMissile (mUnknown70, e.g. Super Sub Polaris VLS) collides with other meshes including sibling
			// missiles; ripple-fire one missile tube every 0.85s so simultaneous salvoes never self-collide mid-air.
			const float nowTime = EVENT_MANAGER.GetTime();
			bool missileTubeBusy = false;
			{
				ListIterator<CActiveReader<CUnit> > mit(&u->mChildren);
				for (CActiveReader<CUnit> *cr = mit.First(); cr; cr = mit.Next())
				{
					CUnit *ch = cr->ToRead();
					if (!ch || ch->IsDying() || ch->GetLife() <= 0.f || !ch->Active()) continue;
					CWeapon *mw = FireWeapon(ch, false);
					if (mw && mw->mMode && mw->mMode->mRound && mw->mMode->mRound->mUnknown70 &&
					    (ch->Unknown84() || ch->mUnknown168 == 1))
					{
						missileTubeBusy = true;
						break;
					}
				}
			}
			bool startedNewMissileTube = false;
			ListIterator<CActiveReader<CUnit> > cit(&u->mChildren);
			for (CActiveReader<CUnit> *cr = cit.First(); cr; cr = cit.Next())
			{
				CUnit *child = cr->ToRead();
				if (!child || child->IsDying() || child->GetLife() <= 0.f || !child->Active()) continue;
				CWeapon *cw = FireWeapon(child, false);
				if (!cw || IsUtilityRepairWeapon(cw)) continue;
				const bool isMissileTube = cw->mMode && cw->mMode->mRound && cw->mMode->mRound->mUnknown70 != FALSE;
				const bool childAlreadyArmed = child->Unknown84() != FALSE || child->mUnknown168 == 1;
				bool childHeld = held;
				if (isMissileTube && held && !childAlreadyArmed)
				{
					if (missileTubeBusy || startedNewMissileTube || nowTime < gChildMissileNextFireTime)
						childHeld = false;
				}
				FVector cAim = aim;
				bool cHaveAim = false;
				const int cState = FireAimForWeapon(child, cw, ray, *gLaw, &cAim, &cHaveAim);
				if (cHaveAim)
				{
					if (childHeld)
						UpdateHomingTarget(child, cw, ray, cAim);
					const bool preReady = cw->ReadyToFire() != FALSE;
					const bool preArmed = child->Unknown84() != FALSE;
					DriveFire(child, cAim, cHaveAim, cState, childHeld);
					if (isMissileTube && childHeld)
					{
						const bool postReady = cw->ReadyToFire() != FALSE;
						const bool postArmed = child->Unknown84() != FALSE;
						if (preReady && !postReady)
							gChildMissileNextFireTime = nowTime + 0.85f;
						else if (!preArmed && (postArmed || child->mUnknown168 == 1))
							startedNewMissileTube = true;
					}
				}
			}
			gAimPoint = savedAim;
			gAimValid = savedValid;
#ifdef CE_VERSION
			gLastMuzzlePos = savedMuzzle;
			gAimTooNear = savedTooNear;
			gAimMinRange = savedMinRange;
#endif
		}
		if (held && !gOnFoot && gFireState == CE_PLAYUNIT_FIRE_READY)
			CePlayUnitWeaponViewStep(&gWeaponView, 0.f, 0.f, 0.f, true);
		UpdateBallisticAndSpotter(u);
#ifdef CE_PLAYUNIT_TEST
        if (gOnFoot && held && haveAim)
            Note("foot aim: eye=%d actor=%d origin=%.4f,%.4f,%.4f marker=%.4f,%.4f,%.4f yaw=%.6f pitch=%.6f",
                gFootFirstPerson, (int)gThing, eye.X, eye.Y, eye.Z, aim.X, aim.Y, aim.Z, gLookYaw, gLookPitch);
#endif
#ifdef CE_PLAYUNIT_TEST
		const unsigned spawned = Rounds() > before ? Rounds() - before : 0;
		gFired += spawned;
		if (gOut && (gFireState != gLastNotedState || spawned))
		{
			gLastNotedState = gFireState;
			const FVector pos = u->GetPos();
			const float dx = aim.X - pos.X, dy = aim.Y - pos.Y, dz = aim.Z - pos.Z;
			Note("free fire at tick %u: state %d held %d point %d dist %.1f own_rounds=%u weapon %d armed %d arming %d ai_target %d enemies_within_300 %u", gTick, gFireState, held ? 1 : 0,
				haveAim ? 1 : 0, haveAim ? sqrtf(dx * dx + dy * dy + dz * dz) : -1.f, spawned, u->mCurrentWeapon ? 1 : 0, (int)(u->Unknown84() != FALSE), (int)(u->mUnknown168 != 0),
				u->mAI ? (u->mAI->mTarget.ToRead() ? 1 : 0) : -1, EnemiesWithin(u, 300.f));
		}
#endif
		return;
	}
	if (held && u->mAI)
	{
		// The stock ground vehicle owns a CUnitAI. Reuse its targeting/aim/arm/fire handler, not its movement driver. AI_OFF and our guide orders still own locomotion.
		// This handler applies the game's enemy, weapon-type, range, line-of-fire, aim, warm-up and burst rules; it can consume the game's RNG while this option is active.
		u->mAI->CUnitAI::Unknown3();
#ifdef CE_PLAYUNIT_TEST
		const unsigned after = Rounds();
		const unsigned spawned = after > before ? after - before : 0;
		gFired += spawned;
		if (gFireNotes < 16 && (spawned || gFireNotes < 4))
		{
			++gFireNotes;
			CUnit *target = u->mAI->mTarget.ToRead();
			Note("fire at tick %u: ready %d, target %s, own_rounds=%u", gTick,
				u->mCurrentWeapon ? (int)u->mCurrentWeapon->ReadyToFire() : -1,
				target ? target->_GetClassName() : "none", spawned);
		}
#endif
	}
}

// One tick of driving: the actions the last flush delivered become the unit's orders.
void Drive(CUnit *u, CPlayer *player, CBattleEngine *engine)
{
	(void)player;
	(void)engine;
	CePlayUnitDrive in = gIn;
	bool zoomIn = gFootZoomIn, zoomOut = gFootZoomOut;
	const bool unloadPressed = gUnloadPressed;
	const bool spotPressed = gSpotPressed;
	const bool weaponSwitchReq = gOnFoot && (gWeaponSwitchPressed || gFootWeaponSwitch);
	gBoostHeld = !LT.GetKeytrap() && !PortCeCmdMapOpen() && !GAME.IsPaused()
		&& (PortKeyHeldNow(DIK_LSHIFT) > 0 || PortKeyHeldNow(DIK_RSHIFT) > 0
		    || GamepadActionActive(BUTTON_MECH_JET_AFTERBURNER)
		    || GamepadActionActive(BUTTON_MECH_LANDING_JETS));
	const bool subKeysOk = !LT.GetKeytrap() && !PortCeCmdMapOpen() && !GAME.IsPaused() && !gOnFoot && gIsSubmarine;
	gSubAscendHeld = subKeysOk && ClassKeyFree(DIK_Q) && PortKeyHeldNow(DIK_Q) > 0;
	gSubDescendHeld = subKeysOk && ClassKeyFree(DIK_Z) && PortKeyHeldNow(DIK_Z) > 0;
	const bool padToggle = gViewMode == kViewLook && GamepadViewToggleEdge();
	const bool keyToggle = gViewTogglePressed;
	const bool toggleView = keyToggle || padToggle;
	const bool padActive = padToggle || GamepadDrivingActive();
	if (padActive && !gUsedGamepad) { gUsedGamepad = true; RefreshUnitPrompt(u); }
	else if ((keyToggle || (!padActive && (in.forward > 0.f || in.back > 0.f || in.turn != 0.f || zoomIn || zoomOut))) && gUsedGamepad) { gUsedGamepad = false; RefreshUnitPrompt(u); }
#ifdef CE_PLAYUNIT_TEST
	// BEA_PORT_PLAYUNIT_ZOOM=+T,-T,...: Zoom In (+) or Zoom Out (-) on tick T, as the wheel's press arrives (a feel script has no wheel)
	if (const char *z = getenv("BEA_PORT_PLAYUNIT_ZOOM"))
		for (const char *c = z; *c; )
		{
			const char sign = *c;
			const unsigned at = (unsigned)strtoul(c + 1, NULL, 10);
			if (at == gTick) { if (sign == '+') zoomIn = true; else if (sign == '-') zoomOut = true; }
			const char *comma = strchr(c, ',');
			if (!comma) break;
			c = comma + 1;
		}
#endif
	ClearInput();
	in.forward = CePlayUnitClamp(in.forward, 0.f, 1.f);
	in.back = CePlayUnitClamp(in.back, 0.f, 1.f);
	in.turn = CePlayUnitClamp(in.turn, -1.f, 1.f);
	in.look = CePlayUnitClamp(in.look, -1.f, 1.f);
	in.pitch = CePlayUnitClamp(in.pitch, -1.f, 1.f);
	gApplied = in;
	// The stick turns and tilts the look when the mouse has been still for a moment: the game's own filtered copy of the mouse arrives on the same actions and dies away
	// after it.
	if (gViewMode == kViewLook)
	{
		if (gMouseQuiet == 0 && !padActive && gUsedGamepad) { gUsedGamepad = false; RefreshUnitPrompt(u); }
		if (gMouseQuiet < kLookStickQuiet) ++gMouseQuiet;
		if (gMouseQuiet >= kLookStickQuiet && (in.look != 0.f || in.pitch != 0.f))
			CePlayUnitLookStick(&gLookYaw, &gLookPitch, in.look, in.pitch, kLookTickSeconds, UnitLookLaw());
	}
	if (in.leave)
	{
		Release("the Morph key", "Back in your Battle Engine.");
		return;
	}
	// Free-camera and external view changes end this first possession experiment. Restore ownership without overriding the external camera or commandeering its input.
	if (GAME.IsFreeCameraOn(0)) { Release("free camera", "Back in your Battle Engine."); return; }
	if (!gCamera || GAME.GetCamera(0) != gCamera) { Release("another camera"); gBackPending = true; return; }
	// A changed side, a squad assignment, or resumed AI is a newer owner. Relinquish the
	// lease instead of repeatedly detaching the unit or overwriting that owner's orders.
#ifdef CE_PLAYUNIT_TEST
	if (!gKeepAI)
#endif
	{
		if (AnotherUnitOwner(u))
		{
			Release("another owner or AI took control of the unit", "Your unit has new orders.");
			return;
		}
	}
	gUnitViewModeChanged = false;
    if (gViewMode == kViewLook && zoomIn != zoomOut) {
        const bool ready = MakeUnitView(u);
        const int previous = ready ? gUnitViewState.view :
            (gFootFirstPerson ? kCePlayUnitCameraFirst : kCePlayUnitCameraClose);
        const int view = ready ? CePlayUnitCameraZoom(&gUnitViewState, gUnitViewRig, zoomIn, zoomOut) :
            (gOnFoot ? (zoomIn ? kCePlayUnitCameraFirst : kCePlayUnitCameraClose) : previous);
        if (view != previous) {
            gUnitViewModeChanged = true;
            if (view != kCePlayUnitCameraFirst) gUnitViewThird = view;
            gFootFirstPerson = view == kCePlayUnitCameraFirst;
            gFootRenderedView = NULL;
            if (gFootFirstPerson && gSpotter.enabled) CePlayUnitSpotterReset(&gSpotter);
            char tip[96];
            UnitViewHelp(tip, sizeof(tip));
            CePlayUnitNotice(UnitViewName(view), tip, true);
        }
    }
    else if (gViewMode == kViewLook && toggleView) {
        const bool ready = MakeUnitView(u);
        const int previous = ready ? gUnitViewState.view :
            (gFootFirstPerson ? kCePlayUnitCameraFirst : kCePlayUnitCameraClose);
        const int view = ready ? CePlayUnitCameraToggleFirst(&gUnitViewState, gUnitViewRig, &gUnitViewThird) :
            (gOnFoot ? (gFootFirstPerson ? kCePlayUnitCameraClose : kCePlayUnitCameraFirst) : previous);
        if (view != previous) {
            gUnitViewModeChanged = true;
            gFootFirstPerson = view == kCePlayUnitCameraFirst;
            gFootRenderedView = NULL;
            if (gFootFirstPerson && gSpotter.enabled) CePlayUnitSpotterReset(&gSpotter);
            char tip[96];
            UnitViewHelp(tip, sizeof(tip));
            CePlayUnitNotice(UnitViewName(view), tip, true);
        }
    }
    const bool helpPressed = CePlayUnitPressed(&gHelpHintKey, PortKeyHeldNow(DIK_F1) > 0, !LT.GetKeytrap() && !GAME.IsPaused() && !PortCeCmdMapOpen());
    if (CePlayUnitHintStep(&gHintState, gUnitViewModeChanged, helpPressed))
    {
        if (gHintState.visible)
        {
            RefreshUnitPrompt(u);
            if (helpPressed)
            {
                const int curView = (gUnitViewMade && gUnitViewRig.valid) ? gUnitViewState.view
                    : (gFootFirstPerson ? kCePlayUnitCameraFirst : kCePlayUnitCameraWide);
                char tip[96];
                UnitViewHelp(tip, sizeof(tip));
                CePlayUnitNotice(UnitViewName(curView), tip, true);
            }
        }
        else
        {
            CePlayUnitPrompt(NULL);
        }
    }
    if (spotPressed && (gDrivenClass == CE_PLAYUNIT_CLASS_ARTILLERY || UnitHasBallisticWeapon(u, NULL)))
    {
        const bool nowOn = CePlayUnitSpotterToggle(&gSpotter, gBallisticArc.valid && gBallisticArc.hitsGround, gBallisticArc.impact);
        if (nowOn) { gUnitViewHideBody = false; gFootFirstPerson = false; }
        else if (gUnitViewMade && gUnitViewRig.valid) { gFootFirstPerson = (gUnitViewState.view == kCePlayUnitCameraFirst); }
        gFootRenderedView = NULL;
        CePlayUnitNotice(nowOn ? "Spotter camera active." : "Spotter camera off.", nowOn ? "Press C to return to gun view." : NULL);
        CFrontEnd::PlaySound(FES_SELECT);
    }
    HandleManualUnload(u, unloadPressed);
    if (weaponSwitchReq)
    {
        bool switched = false;
        CWeapon *picked = CycleInfantryWeapon(u, &switched);
        if (switched && picked)
        {
            CePlayUnitWeaponViewTriggerSwitch(&gWeaponView);
            const char *wname = (picked->mData && picked->mData->mName) ? picked->mData->mName : "Weapon";
            char cleanWpn[36], wpnNotice[64];
            CePlayUnitSanitizeHudText(wname, cleanWpn, sizeof(cleanWpn));
            snprintf(wpnNotice, sizeof(wpnNotice), "Weapon %d/%d: %s",
                     gInfantryWeaponSlot.usableRank, gInfantryWeaponSlot.usableCount, cleanWpn);
            CePlayUnitNotice(wpnNotice, NULL);
            RefreshUnitPrompt(u);
            CFrontEnd::PlaySound(FES_SELECT);
        }
    }

	const FVector pos = u->GetPos();
	const FVector heading = u->GetOrientation().GetColumnY();
	const float actual = atan2f(heading.Y, heading.X);
	const float now = EVENT_MANAGER.GetTime();
	float dt = gHaveTime ? now - gLastTime : 0.f;
	if (!(dt > 0.f)) dt = 0.f;
	if (dt > 0.1f) dt = 0.1f;
	gLastTime = now;
	gHaveTime = true;
	const bool pivot = in.forward <= 0.1f && fabsf(in.turn) > 0.05f;
	// The direct law: the drive guide in the unit reads this tick's wishes (gApplied) when the unit moves (CeDriveGuide).
	if (gDriveGuide && gDriveGuide->GetUnit() == u && u->mGuide == gDriveGuide)
	{
		gMoving = in.forward > 0.f || in.back > 0.f || in.turn != 0.f;
	}
	// The first experiment's law (BEA_PORT_TANK_DRIVE=path, or a unit with no guide of its own): go-to-points through the stock guide.
	else if (in.forward > 0.1f || pivot)
	{
		gDesired = CePlayUnitSteer(gMoving ? gDesired : actual, actual, in.turn, dt, gLaw->turnRate, gLaw->maxLead);
		float tx, ty;
		if (CePlayUnitPoint(pos.X, pos.Y, gDesired, pivot ? gLaw->pivotReach : gLaw->reach, &tx, &ty))
		{
			const bool changed = !gMoving || fabsf(CePlayUnitWrap(gDesired - gLastAngle)) > 0.05f;
			const float dx = gLastPoint.X - pos.X, dy = gLastPoint.Y - pos.Y;
			if (CePlayUnitReissue(changed, gTick, gLastIssue, pivot ? gLaw->pivotReissue : gLaw->reissue, sqrtf(dx * dx + dy * dy), pivot ? gLaw->pivotNear : gLaw->nearRadius))
			{
				gLastPoint = Ground(tx, ty);
				u->GoToPoint(gLastPoint, FALSE);
				gLastIssue = gTick;
				// Compare future turns with the heading actually issued, so small per-tick turns accumulate.
				gLastAngle = gDesired;
			}
			gMoving = true;
		}
	}
	else
	{
		gDesired = actual;
		if (gMoving)
		{
			u->GoToPoint(pos, FALSE);
			gMoving = false;
		}
	}
#ifdef CE_PLAYUNIT_TEST
	if (gFireFrom && gTick >= gFireFrom && gTick < gFireTo) in.fire = true;
#endif
	if (gBenchForceFire && PortCeTestBenchActive && PortCeTestBenchActive()) in.fire = true;
	gApplied.fire = in.fire;
	FireTick(u, in.fire);
}

// ---- the displayed camera ---------------------------------------------------------------------------------------------------------------

// The clock the settling reads, in nanoseconds as an integer, so that the time between two frames is exact whatever the machine's uptime (the game's x87 unit is left at single
// precision, which cannot hold the difference of two readings of a clock in milliseconds after a day or two; PARITY.md, "Frame feel"). A virtual clock gives the frames' own 1/30 s.
unsigned long long ViewNs()
{
	if (PortClockVirtual()) return (unsigned long long)PortPresentCount() * 33333333ull;
	return PortClockRawNs();
}

void ViewReset()
{
    ResetUnitView();
	memset(&gSmoother, 0, sizeof(gSmoother));
	gShownFrame = ~0u;
	gShownMade = false;
}

// The displayed camera for this frame: the rigid one (pos, ori), hung from the unit's displayed position with its tilt and offset settled (ce_playunit_view.h). The settling moves
// once for each frame, by the time since the last one; a frame's other views are shown the camera the first one was.
void SmoothView(CUnit *unit, FVector *pos, FMatrix *ori)
{
	const unsigned frame = PortPresentCount();
	if (frame == gShownFrame)
	{
		if (gShownMade) { *pos = gShownPos; *ori = gShownOri; }
		return;
	}
	gShownFrame = frame;
	gShownMade = false;
	const unsigned long long now = ViewNs();
	const float dt = gSmoother.valid && now > gShownNs ? (float)((double)(now - gShownNs) * 1e-9) : 0.f;
	gShownNs = now;
	const FVector anchor = unit->GetRenderPos();
	const FVector heading = unit->GetRenderOrientation().GetColumnY();
	const float unitYaw = atan2f(heading.Y, heading.X);
	const FVector right = ori->GetColumnX(), forward = ori->GetColumnY(), offset = *pos - anchor;
	const float r[3] = {right.X, right.Y, right.Z}, f[3] = {forward.X, forward.Y, forward.Z}, o[3] = {offset.X, offset.Y, offset.Z};
	CeUnitView target, shown;
	if (!CeUnitViewDescribe(r, f, o, unitYaw, &target))
	{
		gSmoother.valid = false;
		return;
	}
	CeUnitViewStep(&gSmoother, target, dt, kUnitViewOmega, &shown);
	float sr[3], sf[3], so[3];
	CeUnitViewBuild(shown, unitYaw, sr, sf, so);
	const float su[3] = {sr[1] * sf[2] - sr[2] * sf[1], sr[2] * sf[0] - sr[0] * sf[2], sr[0] * sf[1] - sr[1] * sf[0]};
	// the engine's matrices are built from rows: the camera's axes are the columns
	gShownOri = FMatrix(FVector(sr[0], sf[0], su[0]), FVector(sr[1], sf[1], su[1]), FVector(sr[2], sf[2], su[2]));
	gShownPos = anchor + FVector(so[0], so[1], so[2]);
	gShownMade = true;
	*pos = gShownPos;
	*ori = gShownOri;
}
}

// ---- the hooks ----------------------------------------------------------------------------------------------------------------------


// Rendering may follow an actor's displayed transform without changing the
// logical camera queried by gameplay. The returned camera is never installed
// in GAME and carries no unit pointer or lease across frames. The displayed
// camera is the game's camera carried to the unit's displayed pose; unless
// BEA_PORT_TANK_VIEW says otherwise its tilt and offset are then settled
// (ce_playunit_view.h), which spreads what uneven ground does to the game's
// camera in each update over the frames of about a fifth of a second.
// The soldier remains a normal world object. Only its own image is omitted
// when it is the live first-person camera's owner.
// The engine draws a viewpoint through its own copy of the camera it was given (CEngine::SetViewpoint makes a CInterpolatedCamera of it), never the one this
// module hands the hook, so the first-person view is recognised by where the drawing camera stands: exactly at the view's eye. (Compared by identity, the hide
// never held in the game: the body was out of sight only because the eye is inside the head, and the raised rifle showed when the soldier stood to fire.)
bool DrawnFromFootEye()
{
	CCamera *drawing = ENGINE.GetCamera();
	if (!drawing || !gFootRenderedView) return false;
	const FVector a = drawing->GetPos(), b = const_cast<CCamera *>(gFootRenderedView)->GetPos();
	return fabsf(a.X - b.X) < 1e-4f && fabsf(a.Y - b.Y) < 1e-4f && fabsf(a.Z - b.Z) < 1e-4f;
}

bool PortCePlayUnitHidesOwnMesh(const CThing *thing)
{
#ifdef CE_PLAYUNIT_TEST
    if (thing && thing == gUnit && gDriving)
    {
        ++gHideCalls;
        const int fail = gMirrorPass ? 0 : !UnitViewHidesBody() ? 1 : !gCamera ? 2 : !gFootRenderedView ? 3 : !DrawnFromFootEye() ? 4 :
            GAME.GetCamera(0) != gCamera ? 5 : GAME.GetCurrentLevel() != gLevel ? 6 : GAME.IsFreeCameraOn(0) ? 7 : -1;
        if (fail < 0) ++gHideTrue; else ++gHideFail[fail];
    }
#endif
    return !gMirrorPass && gDriving && UnitViewHidesBody() && thing && thing == gUnit &&
        gCamera && gFootRenderedView && DrawnFromFootEye() &&
	    GAME.GetCamera(0) == gCamera && GAME.GetCurrentLevel() == gLevel && !GAME.IsFreeCameraOn(0);
}

// While a player steers, the tank needs a new heading each simulation tick.
// With the normal ground vehicle cadence the renderer keeps showing the
// old turn until the next full move, even after the keys have reversed.
float CGroundVehicle::GetMoveMultiplier()
{
	return gDriving && !gOnFoot && this == gUnit && gDriveGuide ? 1.f : CGroundUnit::GetMoveMultiplier();
}

CCamera *PortCePlayUnitRenderCamera(CCamera *original, CPlayer *player) {
    if (!gDriving || !gCamera || original != gCamera ||
        GAME.GetCurrentCamera(0) != gCamera || player != GAME.GetPlayer(0) ||
        GAME.GetCurrentLevel() != gLevel || !Allowed(true)) return original;
    CUnit *unit = Held();
    if (!unit || unit != gUnit || unit->IsDying() || gViewMode == kViewStock) return original;
    static CGenericCamera view;
    if (gViewMode == kViewLook)
    {
        LookShown(unit, &view);
        gFootRenderedView = UnitViewHidesBody() ? &view : NULL;
        return &view;
    }
    const FVector rawPos = unit->GetPos();
    const FMatrix correction = unit->GetRenderOrientation() * unit->GetOrientation().Transpose();
    FVector pos = unit->GetRenderPos() + correction * (original->GetPos() - rawPos);
    FMatrix ori = correction * original->GetOrientation();
    if (gViewMode == kViewSmooth) SmoothView(unit, &pos, &ori);
    view.mPos = pos;
    view.mOrientation = ori;
    view.mZoom = original->GetZoom();
    return &view;
}

// Read-only state for a test kit (ce_playunit.h): no behaviour of their own.
bool CePlayUnitDrivingNow()
{
	return gDriving && Held() != NULL;
}

const char *CePlayUnitDrivenClass()
{
	CUnit *u = gDriving ? Held() : NULL;
	if (!u || !u->GetUnitData() || !u->GetUnitData()->mName) return "";
	return u->GetUnitData()->mName;
}

bool CePlayUnitDrivenPose(float pos[3], float *headingDeg, float *speedUps)
{
	CUnit *u = gDriving ? Held() : NULL;
	if (!u) return false;
	const FVector p = u->GetPos(), v = u->GetVelocity();
	if (pos) { pos[0] = p.X; pos[1] = p.Y; pos[2] = p.Z; }
	if (headingDeg) *headingDeg = u->GetCurrentOrientation().mYaw * (180.f / 3.14159265f);
	if (speedUps) *speedUps = sqrtf(v.X * v.X + v.Y * v.Y) * 20.f;
	return true;
}

bool CePlayUnitAimNow(float point[3], int *fireState)
{
	if (fireState) *fireState = gFireState - CE_PLAYUNIT_FIRE_READY;	// the rules' order: none, ready, arming, recovering, out of range, blocked
	if (point) { point[0] = gAimPoint.X; point[1] = gAimPoint.Y; point[2] = gAimPoint.Z; }
	return gDriving && gAimValid;
}

unsigned CePlayUnitRoundsNow(float lastImpact[3], float lastAim[3])
{
	const float none = NAN;
	for (int i = 0; i < 3; ++i)
	{
		if (lastImpact) lastImpact[i] = none;
		if (lastAim) lastAim[i] = none;
	}
#ifdef CE_PLAYUNIT_TEST
	if (gKitImpactSeen)
	{
		const float a[3] = {gKitImpact.X, gKitImpact.Y, gKitImpact.Z}, b[3] = {gKitLaunchAim.X, gKitLaunchAim.Y, gKitLaunchAim.Z};
		for (int i = 0; i < 3; ++i)
		{
			if (lastImpact) lastImpact[i] = a[i];
			if (lastAim) lastAim[i] = b[i];
		}
	}
	return gKitRounds;
#else
	return 0;
#endif
}

extern float HUD_SAFE_AREA;	// Hud.cpp: the HUD's safe area, as a share of the window
// The HUD's focus and overlay while a unit is driven with the look (ce_playunit.h, patch 0285).
bool CePlayUnitHudFocusOf(CePlayUnitHudFocus *out)
{
	if (!out || !gDriving || !gCamera || gViewMode != kViewLook || GAME.GetCurrentCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel || !Allowed(true))
		return false;
	CUnit *u = Held();
	if (!u || u != gUnit || u->IsDying() || !(u->GetMaxLife() > 0.0001f)) return false;
	const FVector p = u->GetRenderPos();
	out->x = p.X; out->y = p.Y; out->z = p.Z;
	out->yaw = gLookYaw;
	out->life = u->GetLife() > 0.f ? u->GetLife() : 0.f;
	out->fullLife = u->GetMaxLife();
	out->allegiance = (int)u->GetAllegiance();
	return true;
}

bool CePlayUnitHudTelemetryOf(CePlayUnitHudTelemetry *out)
{
	if (!out) return false;
	memset(out, 0, sizeof(*out));
	if (!gDriving || !gCamera || GAME.GetCurrentCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel || !Allowed(true))
		return false;
	CUnit *u = Held();
	if (!u || u != gUnit || u->IsDying() || !(u->GetMaxLife() > 0.0001f)) return false;

	// Cache per rendered frame: CePlayUnitHudRender queries telemetry from ClassPanel, Reticle, and caption helpers.
	const unsigned frame = PortPresentCount();
	if (gHudTelValid && gHudTelFrame == frame)
	{
		*out = gHudTelCache;
		return true;
	}

	out->valid = true;
	out->classId = gDrivenClass >= 0 ? gDrivenClass : CE_PLAYUNIT_CLASS_TANK;
	out->allegiance = (int)u->GetAllegiance();
	out->firstPerson = UnitViewHidesBody();
	out->isDropship = gIsDropship;
	out->isBomber = gIsBomber;
	out->isCarrier = gIsCarrier;
	out->isSubmarine = gIsSubmarine;
	const char *uname = DisplayUnitName(u, "Unit");
	CePlayUnitSanitizeHudText(uname, out->unitName, sizeof(out->unitName));
	CUnit *wpnOwner = u;
	CWeapon *w = gOnFoot ? SelectInfantryWeapon(u, false) : (u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false));
	if (!w) w = u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false);
	if (!w && u->mChildren.First())
		w = PickBestChildWeapon(u, &wpnOwner);
	const char *wname = (w && w->mData && w->mData->mName) ? w->mData->mName : "PRIMARY";
	CePlayUnitSanitizeHudText(wname, out->weaponName, sizeof(out->weaponName));
	if (gOnFoot)
	{
		out->weaponSlot = gInfantryWeaponSlot.usableRank;
		out->weaponCount = gInfantryWeaponSlot.usableCount;
	}

	const float maxLife = u->GetMaxLife();
	float ratio = maxLife > 0.f ? (u->GetLife() / maxLife) : 0.f;
	if (!(ratio > 0.f)) ratio = 0.f;
	if (ratio > 1.f) ratio = 1.f;
	out->hullPct = int(ratio * 100.f + 0.5f);
	out->headingDeg = int(CePlayUnitHeadingDegFromYaw(u->GetCurrentOrientation().mYaw) + 0.5f) % 360;
	const FVector vel = u->GetVelocity();
	out->speedUps = sqrtf(vel.X * vel.X + vel.Y * vel.Y + vel.Z * vel.Z) * 20.f;
	const FVector pos = u->GetPos();
	const float groundZ = MAP.Collide(pos);
	const float waterZ = MAP.GetWaterLevel();
	const float surfZ = groundZ < waterZ ? groundZ : waterZ;
	out->altitude = surfZ - pos.Z;
	if (out->altitude < 0.f) out->altitude = 0.f;
	out->subDepthMeters = gIsSubmarine && isfinite(waterZ) && pos.Z > waterZ ? (pos.Z - waterZ) : 0.f;
	out->pitchDeg = -(gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT ? gFlightState.pitch : gLookPitch) * (180.f / 3.14159265f);
	out->azDeg = CePlayUnitHeadingDegFromYaw(CePlayUnitWrap(u->Unknown92() + u->mUnknownE0));
	out->elDeg = gBallisticArc.valid ? gBallisticArc.elevationDeg : (-gLookPitch * (180.f / 3.14159265f));
	out->rangeMeters = gBallisticArc.valid ? gBallisticArc.rangeMeters : 0.f;
#ifdef CE_PLAYUNIT_HUD_HAS_MAX_RANGE
	out->maxRangeMeters = (w && w->mMode) ? w->GetMaxRange(gAimValid ? gAimPoint : u->GetPos()) : 0.f;
	out->tooNear = gAimTooNear;
	out->minRangeMeters = gAimMinRange;
#endif
	out->arcOn = gBallisticArc.valid;
	out->spotterMode = gSpotter.mode;
	out->deployState = (int)u->mDeployState;
	out->cargoCount = TransportCargoCount(u);
	out->unloadStatus = EvaluateUnloadFor(u);
	out->fireState = gFireState;
	out->stance = gApplied.fire ? 2 : (out->speedUps > 0.35f ? 1 : 0);

	// World-space barrel-true aim pipper: cast along the weapon's real rendered barrel/nose orientation
	// and project into viewport pixels (cached once per frame; hidden when behind camera, on gravity bombs, or vertical-VLS submarines).
	gLastBarrelValid = false;
	const bool isGravityBombHud = gIsBomber && w && w->mMode && w->mMode->mRound &&
	                              w->mMode->mRound->mGravity > 0.f && w->GetMaxRange(u->GetPos()) <= 20.f;
	if (!gOnFoot && !gIsSubmarine && !isGravityBombHud && w && w->mMode)
	{
		FVector muzzlePos;
		FMatrix muzzleOri;
		WeaponMuzzle(wpnOwner, w, gLaw ? gLaw->muzzleLift : 1.5f, true, &muzzlePos, &muzzleOri);
		FVector bDir = muzzleOri.GetColumnY();
		if (gAimValid && w->mMode && w->mMode->mRound &&
		    !w->mMode->mRound->IsBallistic() && !(w->mMode->mRound->mGravity > 0.f) && !(w->mMode->mRound->mUnknown28 > 0.f))
		{
			const FVector d = gAimPoint - muzzlePos;
			const float horiz = sqrtf(d.X * d.X + d.Y * d.Y);
			if (isfinite(horiz) && horiz >= 1.f)
			{
				const float baseYaw = bDir.Azimuth();
				const float baseEl = bDir.Elevation();
				const bool hasExplicitDefl = isfinite(w->mMode->mMaxDeflection) && isfinite(w->mMode->mMinDeflection) &&
				                             w->mMode->mMaxDeflection < w->mMode->mMinDeflection;
				float wantEl = d.Elevation();
				float wantYaw = d.Azimuth();
				if (w->mData && w->mData->mAdjustAim)
				{
					if (hasExplicitDefl)
					{
						const float elRef = w->mUnknown98 ? 0.f : baseEl;
						wantEl = CePlayUnitClamp(wantEl, elRef + w->mMode->mMaxDeflection, elRef + w->mMode->mMinDeflection);
					}
				}
				else
				{
					float lo = -0.35f, hi = 0.25f;
					if (hasExplicitDefl)
					{
						if (w->mMode->mMaxDeflection < lo) lo = w->mMode->mMaxDeflection;
						if (w->mMode->mMinDeflection > hi) hi = w->mMode->mMinDeflection;
					}
					const float elRef = w->mUnknown98 ? 0.f : baseEl;
					wantEl = CePlayUnitClamp(wantEl, elRef + lo, elRef + hi);
					const float dyaw = CePlayUnitClamp(CePlayUnitWrap(wantYaw - baseYaw), -0.09f, 0.09f);
					wantYaw = CePlayUnitWrap(baseYaw + dyaw);
				}
				bDir = FMatrix(wantYaw, wantEl, 0.f).GetColumnY();
			}
		}
		const float bLen = sqrtf(bDir.X * bDir.X + bDir.Y * bDir.Y + bDir.Z * bDir.Z);
		if (isfinite(bLen) && bLen > 1e-4f)
		{
			bDir = bDir * (1.f / bLen);
			float projDist = gAimValid ? (gAimPoint - muzzlePos).Magnitude() : 120.f;
			const float maxR = w->GetMaxRange(gAimValid ? gAimPoint : (muzzlePos + bDir * 100.f));
			if (!isfinite(projDist) || projDist < 12.f) projDist = 12.f;
			if (isfinite(maxR) && maxR > 12.f && projDist > maxR) projDist = maxR;

			FVector barrelPt = muzzlePos + bDir * projDist;
			const ULONG ignoreTypes = THING_TYPE_AMMUNITION | THING_TYPE_TREE | THING_TYPE_EXPLOSION;
			float bOff = 0.f;
			bool bHit = false;
			for (int hop = 0; hop < 8 && bOff < projDist; ++hop)
			{
				const FVector s0 = muzzlePos + bDir * bOff;
				const FVector s1 = muzzlePos + bDir * projDist;
				CWorldLineColReport wlcr;
				const ECollisionType col = WORLD.FindFirstThingToHitLine(CLine(s0, s1), wpnOwner, &wlcr, FALSE, TRUE, 2, ignoreTypes, TRUE, -1);
				if (col == kCollideThing && wlcr.mHitThing && isfinite(wlcr.mDistToImpact) && wlcr.mDistToImpact >= 0.f)
				{
					if (IsOwnOrAttached(u, wlcr.mHitThing))
					{
						bOff += wlcr.mDistToImpact + 0.5f;
						continue;
					}
					barrelPt = s0 + bDir * wlcr.mDistToImpact;
					bHit = true;
				}
				break;
			}
			if (!bHit)
			{
				const float mArr[3] = {muzzlePos.X, muzzlePos.Y, muzzlePos.Z};
				const float dArr[3] = {bDir.X, bDir.Y, bDir.Z};
				float gHit[3] = {0.f, 0.f, 0.f};
				if (CePlayUnitViewGround(mArr, dArr, projDist, 2.5f, TerrainHeight, NULL, gHit, waterZ))
					barrelPt = FVector(gHit[0], gHit[1], gHit[2]);
			}
			gLastBarrelWorldPt = barrelPt;
			gLastBarrelValid = true;

			const CViewport *vp = ENGINE.GetViewportForViewpoint(0);
			if (vp && vp->Width && vp->Height)
			{
				const D3DXMATRIX *worldM = (const D3DXMATRIX *)&ENGINE.mWorldMatrices[0];
				const D3DXMATRIX *viewM = (const D3DXMATRIX *)&ENGINE.mViewMatrices[0];
				const D3DXMATRIX *projM = (const D3DXMATRIX *)&ENGINE.mProjectionMatrices[0];
				D3DXVECTOR3 wvPt(barrelPt.X, barrelPt.Y, barrelPt.Z), vPt(0.f, 0.f, 0.f);
				D3DXMATRIX wv;
				D3DXMatrixMultiply(&wv, worldM, viewM);
				D3DXVec3TransformCoord(&vPt, &wvPt, &wv);
				if (isfinite(vPt.z) && vPt.z > 0.5f)
				{
					D3DVIEWPORT9 dvp = {DWORD(vp->X), DWORD(vp->Y), DWORD(vp->Width), DWORD(vp->Height), 0.f, 1.f};
					D3DXVECTOR3 scr(0.f, 0.f, 0.f);
					D3DXVec3Project(&scr, &wvPt, &dvp, projM, viewM, worldM);
					if (isfinite(scr.x) && isfinite(scr.y) && isfinite(scr.z) && scr.z >= 0.f && scr.z <= 1.f)
					{
						out->barrelPipperValid = true;
						out->barrelPipperX = scr.x;
						out->barrelPipperY = scr.y;
						const float cx = float(vp->X) + float(vp->Width) * 0.5f;
						const float cy = float(vp->Y) + float(vp->Height) * 0.5f;
						out->barrelOnTarget = hypotf(scr.x - cx, scr.y - cy) <= 12.f;
					}
				}
			}
		}
	}

	gHudTelFrame = frame;
	gHudTelValid = true;
	gHudTelCache = *out;
	return true;
}

bool CePlayUnitHudOverlay(CPlayer *player, int viewpoint)
{
	CePlayUnitHudFocus focus;
	if (viewpoint != 0 || !player || player != GAME.GetPlayer(0) || GAME.GetCamera(0) != gCamera || !CePlayUnitHudFocusOf(&focus)) return false;
	CBattleEngine *be = player->GetBattleEngine();
	if (!be || be->IsDying()) return false;
	// the viewport and its safe area, as CHud::RenderOverlayForViewpoint sets them for the Battle Engine's view
	ENGINE.SelectViewpoint(viewpoint);
	CViewport *vp = ENGINE.GetViewportForViewpoint(viewpoint);
	if (!vp) return false;
	HUD.mViewportWidth = float(vp->Width);
	HUD.mViewportHeight = float(vp->Height);
	HUD.mViewportX = float(vp->X);
	HUD.mViewportY = float(vp->Y);
	HUD.mSafeWidth = HUD.mViewportWidth;
	HUD.mSafeHeight = HUD.mViewportWidth;
	HUD.mSafeX = HUD.mViewportX;
	HUD.mSafeY = HUD.mViewportY;
	const float sw = float(PLATFORM.GetWindowWidth()), sh = float(PLATFORM.GetWindowHeight());
	const float aw = HUD_SAFE_AREA * sw, ah = HUD_SAFE_AREA * sh, left = (sw - aw) * 0.5f, top = (sh - ah) * 0.5f;
	if (HUD.mSafeX < left) { HUD.mSafeWidth -= left - HUD.mSafeX; HUD.mSafeX = left; }
	if (HUD.mSafeY < top) { HUD.mSafeHeight -= top - HUD.mSafeY; HUD.mSafeY = left; }
	if (HUD.mSafeX + HUD.mSafeWidth > left + aw) HUD.mSafeWidth = left + aw - HUD.mSafeX;
	if (HUD.mSafeY + HUD.mSafeHeight > top + ah) HUD.mSafeHeight = top + ah - HUD.mSafeY;
	HUD.mBattleEngine = be;
	HUD.mViewport = vp;
	HUD.mViewpoint = viewpoint;
	HUD.mViewportBottom = HUD.mViewportY + HUD.mViewportHeight;
	HUD.mViewportRight = HUD.mViewportX + HUD.mViewportWidth;
	HUD.mSafeBottom = HUD.mSafeY + HUD.mSafeHeight;
	HUD.mSafeRight = HUD.mSafeX + HUD.mSafeWidth;
	HUD.SetOverlayRenderStates();
	RENDERINFO.SRS(D3DRS_ALPHATESTENABLE, FALSE);
	// Each part inside the HUD scale scope the Battle Engine's overlay gives it (CHud::RenderOverlayForViewpoint, patches 0089, 0190, 0387).
	const int eligible = (!PortCeIsSplitScreen() || PortCeOneScreenMatch()) && ENGINE.GetNumViewpoints() == 1;
	{
		// Projected world target & objective markers (mScreenMarker diamonds), scaled about each marker's own screen position.
		CeHudScope scope(eligible, HUD.mViewportWidth, HUD.mViewportHeight, 0.f, 0.f);
		HUD.RenderWorldTargets();
	}
	{
		CeHudScope scope(eligible, HUD.mViewportWidth, HUD.mViewportHeight, HUD.mViewportRight - HUD_OFFSET_X, HUD.mViewportY + HUD_OFFSET_Y);
		HUD.Render00483530();				// the objective panel
	}
	// Retail Battle Engine mode keeps its centered 300px compass/armour ring via CHud::RenderOverlayForViewpoint.
	// Driven non-BE units suppress the giant BE compass ring so Play Any Unit's compact per-class reticle owns center aim.
	HUD.SetOverlayRenderStates();
	{
		CeHudScope scope(eligible, HUD.mViewportWidth, HUD.mViewportHeight, HUD.mViewportX + HUD_OFFSET_X, HUD.mViewportBottom - HUD_OFFSET_Y);
		// the radar's panel as CHud::RenderWeaponPanel draws it (its backing, outline and north pointer) without the Battle Engine's weapon charge, turned with the look
		HUD.SetOverlayRenderStates();
		RENDERINFO.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
		RENDERINFO.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		RENDERINFO.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		RENDERINFO.Apply();
		const CePlayUnitHudPalette pal = CePlayUnitHudPaletteFor(focus.allegiance);
		const float x = HUD.mViewportX + HUD_OFFSET_X + 17.f, y = HUD.mViewportBottom + 16.f - HUD_OFFSET_Y;
		CSPRITERENDERER::DrawSprite(x, y, 0.001f, HUD.mRadioView, (ESpriteAlignment)2, SPT_NONE, 1.f, 0.f, 0x6fffffff, 1.f, 1.f, 0.f, 1.f, 0.f, 1.f);
		if (HUD.IsComponentVisible(HP_RADAR))
		{
			HUD.SetAdditive();
			CSPRITERENDERER::DrawSprite(x, y, 0.001f, HUD.mRadarOutline, (ESpriteAlignment)2, SPT_NONE, 1.f, 0.f, pal.radarOutline, 1.f, 1.f, 0.f, 1.f, 0.f, 1.f);
		}
		HUD.SetAlphaBlend();
		const float sn = sinf(focus.yaw), cs = cosf(focus.yaw);
		RENDERINFO.SRS(D3DRS_ZENABLE, FALSE);
		CSPRITERENDERER::DrawSprite(x + 48.f + sn * 45.f, (y - 128.f + 48.f) - cs * 45.f, 0.001f, HUD.mRadioNorth, SA_CENTRE, SPT_NONE, 1.f, focus.yaw, pal.radarNorth, 1.f, 1.f, 0.f, 1.f, 0.f, 1.f);
		HUD.RenderRadar(96.f);				// the radar, centred on the unit and turned with the look (the focus)
	}
	HUD.SetAlphaBlend();
	ce_hook_draw_hud(player, viewpoint);
	return true;
}

// Each poll of the game's mouse (dinput.cpp, after the movement is known and before the game reads it; weakly, so a program without this module has none): while a unit is
// driven with the look camera, the movement turns the look. The game's own use of the movement is not changed.
// ---- the look's mouse (begin)
extern "C" void PortCePlayUnitMouse(long dx, long dy)
{
	if (!gDriving || !gCamera || gViewMode != kViewLook || GAME.IsPaused() || GAME.GetGameState() != GAME_STATE_PLAYING) return;
	if (LT.GetKeytrap() || GAME.IsFreeCameraOn(0) || PortCeCmdMapOpen()) return;
	if (!dx && !dy) return;
	// Match the Battle Engine's own Invert Y (and Jet Invert Y for aircraft) and mouse sensitivity scale.
	const bool invY = (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
		? (CAREER.GetInvertJetYAxis(0) != FALSE)
		: (CAREER.GetInvertYAxis(0) != FALSE);
	if (!invY) dy = -dy;
	const float sens = (gMouseSensitivity > 0.f ? gMouseSensitivity : 7.0f) / 7.0f;
	CePlayUnitLookTurn(&gLookYaw, &gLookPitch, float(dx) * sens, float(dy) * sens, UnitLookLaw());
	gMouseQuiet = 0;
}
// ---- the look's mouse (end)

// The engine's battle-line pass (patch 0240, DXEngine.cpp; weakly, so a program without this module has none): a unit's view shows no HUD (the Battle Engine's
// cockpit, its rings and its radar are the engine's), but while the player drives a unit the mission radio's capsule with its words and portrait, and the battle line's
// map, are drawn as they are over the Battle Engine's view. The radio then also opens and closes as the messages come, instead of all at once on the return.
extern "C" int PortCePlayUnitShowsBattleline(int viewpoint)
{
	if (viewpoint != 0 || !gDriving || !gCamera || GAME.GetCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel) return 0;
	CUnit *unit = Held();
	return unit && unit == gUnit && !unit->IsDying() ? 1 : 0;
}

extern "C" int PortCePlayUnitIsDriven(const void *unit)
{
	if (!gDriving || !unit || unit != (const void *)gUnit || GAME.GetCurrentLevel() != gLevel) return 0;
	return 1;
}

extern "C" void *PortCePlayUnitControlled(void)
{
	if (!gDriving || !gUnit || GAME.GetCurrentLevel() != gLevel) return NULL;
	CUnit *unit = Held();
	return (unit && unit == gUnit && !unit->IsDying()) ? (void *)unit : NULL;
}

extern "C" int PortCePlayUnitInvertSides(void)
{
	if (!PortCeLayer() || (!(PortCeRecordFeaturesAllowed && PortCeRecordFeaturesAllowed()) && (PortRecording() || FencedEnv()))) return 0;
	if (Present("BEA_NET_HOST") || Present("BEA_NET_JOIN") || NetworkOrLockstepActive()) return 0;
	const int level = GAME.GetCurrentLevel();
	if (!WORLD.IsMultiplayer() || WORLD.GetType() != CWorld::kVersusMultiplayer || level < 850 || level > 899 || CLIPARAMS.mLevelNo != level) return 0;
	return CE_SettingIs("play_side", "muspell") ? 1 : 0;
}

extern "C" int PortCePlayUnitSkipsMeshPart(const void *thing, const char *partName)
{
	if (!gFirstPersonBarrelPass || !thing || thing != gFirstPersonBarrelThing) return 0;
	if (CePlayUnitFirstPersonShouldSkipPart(true, partName)) return 1;
	++gFirstPersonBarrelDrawn;
	return 0;
}

namespace
{
struct CeWorldTriVert
{
	float x, y, z;
	DWORD color;
};

struct CeWeaponVert
{
	float x, y, z;
	DWORD color;
	float u, v;
};

struct CeUvQuad
{
	float u0, v0, u1, v1;
};

DWORD ScaleRgb(DWORD base, float rScale, float gScale, float bScale)
{
	const DWORD a = (base >> 24) & 0xffu;
	int r = int(float((base >> 16) & 0xffu) * rScale + 0.5f);
	int g = int(float((base >> 8) & 0xffu) * gScale + 0.5f);
	int b = int(float(base & 0xffu) * bScale + 0.5f);
	if (r < 0) r = 0; else if (r > 255) r = 255;
	if (g < 0) g = 0; else if (g > 255) g = 255;
	if (b < 0) b = 0; else if (b > 255) b = 255;
	return (a << 24) | (DWORD(r) << 16) | (DWORD(g) << 8) | DWORD(b);
}

// Directional sunlit + sky/ground hemisphere + subtle grazing rim lighting for 1P textured weapon geometry.
// Normal n, view-from-surface vector vDir, and camera-relative sunlight keyDir are in world space (Z down).
DWORD ShadeWeaponNormal(const FVector &n, const FVector &vDir, const FVector &keyDir, DWORD tint, float ao, bool emissive)
{
	if (emissive)
		return ScaleRgb(tint, 1.15f, 1.15f, 1.15f);
	const float ndl = n.X * keyDir.X + n.Y * keyDir.Y + n.Z * keyDir.Z;
	const float key = ndl > 0.f ? ndl : 0.f;
	// Bright outdoor hemisphere ambient so weapon blends naturally with sunlit BEA armor & terrain.
	const float upFrac = 0.5f - 0.5f * n.Z;
	const float hemiR = 0.56f + 0.24f * upFrac;
	const float hemiG = 0.58f + 0.25f * upFrac;
	const float hemiB = 0.62f + 0.26f * upFrac;
	// Subtle grazing metallic rim highlight from view vector.
	const float ndv = n.X * vDir.X + n.Y * vDir.Y + n.Z * vDir.Z;
	const float fresnel = (1.f - (ndv > 0.f ? ndv : 0.f));
	const float rim = fresnel * fresnel * 0.22f;
	// Blinn-Phong metallic glint along half-vector.
	FVector halfV(keyDir.X + vDir.X, keyDir.Y + vDir.Y, keyDir.Z + vDir.Z);
	const float hLen = sqrtf(halfV.X * halfV.X + halfV.Y * halfV.Y + halfV.Z * halfV.Z);
	float spec = 0.f;
	if (hLen > 1e-4f)
	{
		const float ndh = (n.X * halfV.X + n.Y * halfV.Y + n.Z * halfV.Z) / hLen;
		if (ndh > 0.f) { const float p2 = ndh * ndh; const float p4 = p2 * p2; spec = p4 * p4 * 0.34f; }
	}
	const float rL = (hemiR + key * 0.44f + rim + spec) * ao;
	const float gL = (hemiG + key * 0.43f + rim + spec) * ao;
	const float bL = (hemiB + key * 0.42f + rim * 1.12f + spec) * ao;
	return ScaleRgb(tint, rL, gL, bL);
}

void PushWeaponTri(CeWeaponVert *buf, int *count, int cap,
                   const FVector &a, const FVector &na, float ua, float va,
                   const FVector &b, const FVector &nb, float ub, float vb,
                   const FVector &c, const FVector &nc, float uc, float vc,
                   const FVector &vDir, const FVector &keyDir, DWORD tint, float ao, bool emissive)
{
	if (!buf || !count || *count + 3 > cap) return;
	const int idx = *count;
	buf[idx + 0] = {a.X, a.Y, a.Z, ShadeWeaponNormal(na, vDir, keyDir, tint, ao, emissive), ua, va};
	buf[idx + 1] = {b.X, b.Y, b.Z, ShadeWeaponNormal(nb, vDir, keyDir, tint, ao, emissive), ub, vb};
	buf[idx + 2] = {c.X, c.Y, c.Z, ShadeWeaponNormal(nc, vDir, keyDir, tint, ao, emissive), uc, vc};
	*count += 3;
}

// Emits a sleek tapered octagonal beveled hull (chamfered top & bottom shoulders, ZERO harsh cube corners)
// stretching from y0 (rear) to y1 (front) in weapon-local coordinates (lx right, ly forward, lz down).
void EmitSculptedHull(CeWeaponVert *buf, int *count, int cap,
                      const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                      const FVector &vDir, const FVector &keyDir,
                      float cx0, float cz0, float hx0, float hz0, float bev0, float y0,
                      float cx1, float cz1, float hx1, float hz1, float bev1, float y1,
                      const CeUvQuad &uv, DWORD tint, float ao, bool emissive = false)
{
	const float bx0 = hx0 * bev0, bz0 = hz0 * bev0;
	const float bx1 = hx1 * bev1, bz1 = hz1 * bev1;
	const float rx0[8] = {-hx0 + bx0,  hx0 - bx0,  hx0,        hx0,        hx0 - bx0, -hx0 + bx0, -hx0,       -hx0};
	const float rz0[8] = {-hz0,       -hz0,       -hz0 + bz0,  hz0 - bz0,  hz0,        hz0,        hz0 - bz0, -hz0 + bz0};
	const float rx1[8] = {-hx1 + bx1,  hx1 - bx1,  hx1,        hx1,        hx1 - bx1, -hx1 + bx1, -hx1,       -hx1};
	const float rz1[8] = {-hz1,       -hz1,       -hz1 + bz1,  hz1 - bz1,  hz1,        hz1,        hz1 - bz1, -hz1 + bz1};
	static const float nxL[8] = { 0.0f,  0.707f,  1.0f,  0.707f,  0.0f, -0.707f, -1.0f, -0.707f};
	static const float nzL[8] = {-1.0f, -0.707f,  0.0f,  0.707f,  1.0f,  0.707f,  0.0f, -0.707f};

	FVector p0[8], p1[8];
	for (int i = 0; i < 8; ++i)
	{
		p0[i] = origin + wr * (cx0 + rx0[i]) + wf * y0 + wd * (cz0 + rz0[i]);
		p1[i] = origin + wr * (cx1 + rx1[i]) + wf * y1 + wd * (cz1 + rz1[i]);
	}
	const float du = uv.u1 - uv.u0, dv = uv.v1 - uv.v0;
	(void)du;
	for (int i = 0; i < 8; ++i)
	{
		const int j = (i + 1) & 7;
		const FVector fn = wr * nxL[i] + wd * nzL[i];
		const float vA = uv.v0 + dv * (float(i) / 8.f);
		const float vB = uv.v0 + dv * (float(i + 1) / 8.f);
		PushWeaponTri(buf, count, cap, p0[i], fn, uv.u0, vA, p1[i], fn, uv.u1, vA, p1[j], fn, uv.u1, vB, vDir, keyDir, tint, ao, emissive);
		PushWeaponTri(buf, count, cap, p0[i], fn, uv.u0, vA, p1[j], fn, uv.u1, vB, p0[j], fn, uv.u0, vB, vDir, keyDir, tint, ao, emissive);
	}
	// Front & rear beveled end caps
	const FVector c0 = origin + wr * cx0 + wf * y0 + wd * cz0;
	const FVector c1 = origin + wr * cx1 + wf * y1 + wd * cz1;
	const FVector nBack = wf * -1.f;
	const float uc = 0.5f * (uv.u0 + uv.u1), vc = 0.5f * (uv.v0 + uv.v1);
	for (int i = 0; i < 8; ++i)
	{
		const int j = (i + 1) & 7;
		PushWeaponTri(buf, count, cap, c1, wf, uc, vc, p1[i], wf, uv.u1, vc, p1[j], wf, uv.u1, uv.v1, vDir, keyDir, tint, ao * 0.92f, emissive);
		PushWeaponTri(buf, count, cap, c0, nBack, uc, vc, p0[j], nBack, uv.u0, uv.v1, p0[i], nBack, uv.u0, vc, vDir, keyDir, tint, ao * 0.85f, emissive);
	}
}

// Emits a smooth-shaded tapered cylindrical barrel/tube with continuous radial UV wrap.
void EmitCylinderTube(CeWeaponVert *buf, int *count, int cap,
                      const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                      const FVector &vDir, const FVector &keyDir,
                      float cx, float cz, float y0, float y1, float r0, float r1, int segs,
                      const CeUvQuad &uv, DWORD tint, float ao, bool darkBoreCap, bool emissive = false)
{
	if (segs < 6) segs = 6;
	if (segs > 12) segs = 12;
	FVector p0[12], p1[12], nr[12];
	for (int i = 0; i < segs; ++i)
	{
		const float a = float(i) * (6.2831853f / float(segs));
		const float ca = cosf(a), sa = sinf(a);
		nr[i] = wr * ca + wd * sa;
		p0[i] = origin + wr * (cx + ca * r0) + wf * y0 + wd * (cz + sa * r0);
		p1[i] = origin + wr * (cx + ca * r1) + wf * y1 + wd * (cz + sa * r1);
	}
	const float dv = uv.v1 - uv.v0;
	for (int i = 0; i < segs; ++i)
	{
		const int j = (i + 1) % segs;
		const float vA = uv.v0 + dv * (float(i) / float(segs));
		const float vB = uv.v0 + dv * (float(i + 1) / float(segs));
		PushWeaponTri(buf, count, cap, p0[i], nr[i], uv.u0, vA, p1[i], nr[i], uv.u1, vA, p1[j], nr[j], uv.u1, vB, vDir, keyDir, tint, ao, emissive);
		PushWeaponTri(buf, count, cap, p0[i], nr[i], uv.u0, vA, p1[j], nr[j], uv.u1, vB, p0[j], nr[j], uv.u0, vB, vDir, keyDir, tint, ao, emissive);
	}
	const FVector c1 = origin + wr * cx + wf * y1 + wd * cz;
	const float capAo = darkBoreCap ? 0.25f : ao * 0.9f;
	const float uc = 0.5f * (uv.u0 + uv.u1), vc = 0.5f * (uv.v0 + uv.v1);
	for (int i = 0; i < segs; ++i)
	{
		const int j = (i + 1) % segs;
		PushWeaponTri(buf, count, cap, c1, wf, uc, vc, p1[i], wf, uv.u1, vc, p1[j], wf, uv.u1, uv.v1, vDir, keyDir, tint, capAo, emissive);
	}
}

// Emits a sleek diamond-section tapered bayonet blade for Muspell infantry.
void EmitBayonetBlade(CeWeaponVert *buf, int *count, int cap,
                      const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                      const FVector &vDir, const FVector &keyDir, float cx, float cz, float yBase, float yTip,
                      float halfThick, float halfHeight, const CeUvQuad &uv, DWORD tint)
{
	const FVector topB = origin + wr * cx + wf * yBase + wd * (cz - halfHeight);
	const FVector botB = origin + wr * cx + wf * yBase + wd * (cz + halfHeight);
	const FVector lftB = origin + wr * (cx - halfThick) + wf * yBase + wd * cz;
	const FVector rgtB = origin + wr * (cx + halfThick) + wf * yBase + wd * cz;
	const FVector tip  = origin + wr * cx + wf * yTip  + wd * (cz - halfHeight * 0.25f);
	const FVector nTL = (wr * -0.82f + wd * -0.57f);
	const FVector nBL = (wr * -0.82f + wd *  0.57f);
	const FVector nTR = (wr *  0.82f + wd * -0.57f);
	const FVector nBR = (wr *  0.82f + wd *  0.57f);
	const float vm = 0.5f * (uv.v0 + uv.v1);
	PushWeaponTri(buf, count, cap, topB, nTL, uv.u0, uv.v0, lftB, nTL, uv.u0, vm, tip, nTL, uv.u1, vm, vDir, keyDir, tint, 1.08f, false);
	PushWeaponTri(buf, count, cap, lftB, nBL, uv.u0, vm, botB, nBL, uv.u0, uv.v1, tip, nBL, uv.u1, vm, vDir, keyDir, tint, 0.92f, false);
	PushWeaponTri(buf, count, cap, topB, nTR, uv.u0, uv.v0, tip, nTR, uv.u1, vm, rgtB, nTR, uv.u0, vm, vDir, keyDir, tint, 1.05f, false);
	PushWeaponTri(buf, count, cap, rgtB, nBR, uv.u0, vm, tip, nBR, uv.u1, vm, botB, nBR, uv.u0, uv.v1, vDir, keyDir, tint, 0.88f, false);
}

// Emits a smooth UV-mapped spherical cap or orb band (phi in [phi0, phi1], 0 = top pole -wd, pi = bottom pole +wd).
void EmitSegmentedSphere(CeWeaponVert *buf, int *count, int cap,
                         const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                         const FVector &vDir, const FVector &keyDir,
                         float cx, float cy, float cz, float rx, float ry, float rz,
                         int rings, int segs, float phi0, float phi1,
                         const CeUvQuad &uv, DWORD tint, float ao, bool emissive = false)
{
	if (rings < 2) rings = 2;
	if (rings > 10) rings = 10;
	if (segs < 6) segs = 6;
	if (segs > 14) segs = 14;
	const float du = uv.u1 - uv.u0, dv = uv.v1 - uv.v0;
	const float invRx = rx > 1e-5f ? (1.f / rx) : 1.f;
	const float invRy = ry > 1e-5f ? (1.f / ry) : 1.f;
	const float invRz = rz > 1e-5f ? (1.f / rz) : 1.f;
	auto samplePt = [&](float phi, float th, FVector &posOut, FVector &nOut) {
		const float sp = sinf(phi), cp = cosf(phi);
		const float ct = cosf(th), st = sinf(th);
		const float lx = sp * ct, ly = sp * st, lz = -cp;
		posOut = origin + wr * (cx + lx * rx) + wf * (cy + ly * ry) + wd * (cz + lz * rz);
		FVector n = wr * (lx * invRx) + wf * (ly * invRy) + wd * (lz * invRz);
		const float nl = sqrtf(n.X * n.X + n.Y * n.Y + n.Z * n.Z);
		nOut = nl > 1e-5f ? (n * (1.f / nl)) : (wd * -1.f);
	};
	for (int r = 0; r < rings; ++r)
	{
		const float fr0 = float(r) / float(rings);
		const float fr1 = float(r + 1) / float(rings);
		const float pA = phi0 + (phi1 - phi0) * fr0;
		const float pB = phi0 + (phi1 - phi0) * fr1;
		const float vA = uv.v0 + dv * fr0;
		const float vB = uv.v0 + dv * fr1;
		for (int s = 0; s < segs; ++s)
		{
			const float fs0 = float(s) / float(segs);
			const float fs1 = float(s + 1) / float(segs);
			const float th0 = fs0 * 6.2831853f;
			const float th1 = fs1 * 6.2831853f;
			const float uA = uv.u0 + du * fs0;
			const float uB = uv.u0 + du * fs1;
			FVector q00, n00, q01, n01, q10, n10, q11, n11;
			samplePt(pA, th0, q00, n00);
			samplePt(pA, th1, q01, n01);
			samplePt(pB, th0, q10, n10);
			samplePt(pB, th1, q11, n11);
			PushWeaponTri(buf, count, cap, q00, n00, uA, vA, q10, n10, uA, vB, q11, n11, uB, vB, vDir, keyDir, tint, ao, emissive);
			PushWeaponTri(buf, count, cap, q00, n00, uA, vA, q11, n11, uB, vB, q01, n01, uB, vA, vDir, keyDir, tint, ao, emissive);
		}
	}
}

// Emits a forged-steel serrated melee blade with 3 crisp saw-tooth notches along the top edge and a swept tip.
void EmitSerratedBlade(CeWeaponVert *buf, int *count, int cap,
                       const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                       const FVector &vDir, const FVector &keyDir,
                       float cx, float cz, float yBase, float yTip,
                       float halfThick, float halfHeight, const CeUvQuad &uv, DWORD tint)
{
	const float len = yTip - yBase;
	if (!(len > 1e-4f)) return;
	const FVector nTL = (wr * -0.82f + wd * -0.57f);
	const FVector nBL = (wr * -0.82f + wd *  0.57f);
	const FVector nTR = (wr *  0.82f + wd * -0.57f);
	const FVector nBR = (wr *  0.82f + wd *  0.57f);
	const float vm = 0.5f * (uv.v0 + uv.v1);
	const float du = uv.u1 - uv.u0;

	// 7 axial profile stations along [0..1]: base -> 3 serrated teeth (crest + notch) -> swept tip
	static const float tFrac[7] = {0.00f, 0.19f, 0.27f, 0.46f, 0.54f, 0.72f, 0.80f};
	static const float topSc[7] = {1.00f, 1.08f, 0.52f, 1.00f, 0.46f, 0.88f, 0.42f};
	static const float botSc[7] = {1.00f, 0.94f, 0.90f, 0.84f, 0.78f, 0.64f, 0.52f};
	static const float thkSc[7] = {1.00f, 0.96f, 0.90f, 0.86f, 0.80f, 0.72f, 0.62f};

	auto station = [&](int idx, FVector &top, FVector &bot, FVector &lft, FVector &rgt) {
		const float y = yBase + len * tFrac[idx];
		const float ht = halfThick * thkSc[idx];
		top = origin + wr * cx + wf * y + wd * (cz - halfHeight * topSc[idx]);
		bot = origin + wr * cx + wf * y + wd * (cz + halfHeight * botSc[idx]);
		lft = origin + wr * (cx - ht) + wf * y + wd * cz;
		rgt = origin + wr * (cx + ht) + wf * y + wd * cz;
	};
	for (int i = 0; i < 6; ++i)
	{
		FVector t0, b0, l0, r0, t1, b1, l1, r1;
		station(i, t0, b0, l0, r0);
		station(i + 1, t1, b1, l1, r1);
		const float uA = uv.u0 + du * tFrac[i];
		const float uB = uv.u0 + du * tFrac[i + 1];
		// Upper-left & upper-right gleaming bevels
		PushWeaponTri(buf, count, cap, t0, nTL, uA, uv.v0, l0, nTL, uA, vm, l1, nTL, uB, vm, vDir, keyDir, tint, 1.12f, false);
		PushWeaponTri(buf, count, cap, t0, nTL, uA, uv.v0, l1, nTL, uB, vm, t1, nTL, uB, uv.v0, vDir, keyDir, tint, 1.12f, false);
		PushWeaponTri(buf, count, cap, t0, nTR, uA, uv.v0, t1, nTR, uB, uv.v0, r1, nTR, uB, vm, vDir, keyDir, tint, 1.08f, false);
		PushWeaponTri(buf, count, cap, t0, nTR, uA, uv.v0, r1, nTR, uB, vm, r0, nTR, uA, vm, vDir, keyDir, tint, 1.08f, false);
		// Lower-left & lower-right fuller bevels
		PushWeaponTri(buf, count, cap, l0, nBL, uA, vm, b0, nBL, uA, uv.v1, b1, nBL, uB, uv.v1, vDir, keyDir, tint, 0.92f, false);
		PushWeaponTri(buf, count, cap, l0, nBL, uA, vm, b1, nBL, uB, uv.v1, l1, nBL, uB, vm, vDir, keyDir, tint, 0.92f, false);
		PushWeaponTri(buf, count, cap, r0, nBR, uA, vm, r1, nBR, uB, vm, b1, nBR, uB, uv.v1, vDir, keyDir, tint, 0.88f, false);
		PushWeaponTri(buf, count, cap, r0, nBR, uA, vm, b1, nBR, uB, uv.v1, b0, nBR, uA, uv.v1, vDir, keyDir, tint, 0.88f, false);
	}
	// Razor swept forward tip
	FVector tE, bE, lE, rE;
	station(6, tE, bE, lE, rE);
	const FVector tip = origin + wr * cx + wf * yTip + wd * (cz - halfHeight * 0.22f);
	const float uE = uv.u0 + du * tFrac[6];
	PushWeaponTri(buf, count, cap, tE, nTL, uE, uv.v0, lE, nTL, uE, vm, tip, nTL, uv.u1, vm, vDir, keyDir, tint, 1.15f, false);
	PushWeaponTri(buf, count, cap, lE, nBL, uE, vm, bE, nBL, uE, uv.v1, tip, nBL, uv.u1, vm, vDir, keyDir, tint, 0.95f, false);
	PushWeaponTri(buf, count, cap, tE, nTR, uE, uv.v0, tip, nTR, uv.u1, vm, rE, nTR, uE, vm, vDir, keyDir, tint, 1.10f, false);
	PushWeaponTri(buf, count, cap, rE, nBR, uE, vm, tip, nBR, uv.u1, vm, bE, nBR, uE, uv.v1, vDir, keyDir, tint, 0.90f, false);
}

void BuildWeaponFrame(const FVector &right, const FVector &fwd, const FVector &down,
                      float convRight, float convDown, float rollRad,
                      FVector &wr, FVector &wf, FVector &wd)
{
	const FVector wFwd = fwd + right * convRight + down * convDown;
	const float fLen = sqrtf(wFwd.X * wFwd.X + wFwd.Y * wFwd.Y + wFwd.Z * wFwd.Z);
	wf = fLen > 1e-4f ? (wFwd * (1.f / fLen)) : fwd;
	const FVector wrRaw(down.Y * wf.Z - down.Z * wf.Y, down.Z * wf.X - down.X * wf.Z, down.X * wf.Y - down.Y * wf.X);
	const float rLen = sqrtf(wrRaw.X * wrRaw.X + wrRaw.Y * wrRaw.Y + wrRaw.Z * wrRaw.Z);
	const FVector wr0 = rLen > 1e-4f ? (wrRaw * (-1.f / rLen)) : right;
	const FVector wd0(wr0.Y * wf.Z - wr0.Z * wf.Y, wr0.Z * wf.X - wr0.X * wf.Z, wr0.X * wf.Y - wr0.Y * wf.X);
	if (fabsf(rollRad) > 1e-5f)
	{
		const float cr = cosf(rollRad), sr = sinf(rollRad);
		wr = wr0 * cr + wd0 * sr;
		wd = wd0 * cr - wr0 * sr;
	}
	else
	{
		wr = wr0;
		wd = wd0;
	}
}

void RestoreWorldDrawState(LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!dev) return;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, (const D3DMATRIX *)&ENGINE.mWorldMatrices[viewpoint]);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetTexture(2, NULL);
	dev->SetTexture(3, NULL);
	dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
	dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
	dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	LT.InvalidateAllStates();
	LT.SetModulate(0);
	RENDERINFO.Apply();
}

void DrawWeaponAdditiveTris(LPDIRECT3DDEVICE9 dev, int viewpoint, const CeWorldTriVert *fv, int nf)
{
	if (!dev || !fv || nf < 3) return;
	D3DVIEWPORT9 svp, wvp;
	dev->GetViewport(&svp);
	wvp = svp; wvp.MinZ = 0.0f; wvp.MaxZ = 0.06f;
	dev->SetViewport(&wvp);
	D3DMATRIX worldId = {};
	worldId._11 = worldId._22 = worldId._33 = worldId._44 = 1.f;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, &worldId);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
	dev->SetRenderState(D3DRS_ZENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, nf / 3, fv, sizeof(CeWorldTriVert));
	dev->SetViewport(&svp);
	RestoreWorldDrawState(dev, viewpoint);
}

void EmitMuzzleFlashCone(CeWorldTriVert *fv, int *nf, int cap,
                         const FVector &mPos, const FVector &wr, const FVector &wf, const FVector &wd,
                         float sc, float lenMult, DWORD coreCol, DWORD tipCol)
{
	if (!fv || !nf || *nf + 12 > cap) return;
	const FVector axes[2] = {wr, wd};
	for (int a = 0; a < 2; ++a)
	{
		const FVector side = axes[a] * sc;
		const FVector tip = mPos + wf * (sc * lenMult);
		const FVector tail = mPos - wf * (sc * 0.4f);
		fv[(*nf)++] = {tail.X, tail.Y, tail.Z, coreCol};
		fv[(*nf)++] = {mPos.X + side.X, mPos.Y + side.Y, mPos.Z + side.Z, coreCol};
		fv[(*nf)++] = {tip.X, tip.Y, tip.Z, tipCol};
		fv[(*nf)++] = {tail.X, tail.Y, tail.Z, coreCol};
		fv[(*nf)++] = {tip.X, tip.Y, tip.Z, tipCol};
		fv[(*nf)++] = {mPos.X - side.X, mPos.Y - side.Y, mPos.Z - side.Z, coreCol};
	}
}

void DrawWeaponMeshBuffer(LPDIRECT3DDEVICE9 dev, int viewpoint, IDirect3DTexture9 *tex,
                          const CeWeaponVert *verts, int nVerts, bool weaponDepthRange)
{
	if (!dev || !verts || nVerts < 3) return;

	D3DVIEWPORT9 savedVp;
	if (weaponDepthRange)
	{
		dev->GetViewport(&savedVp);
		D3DVIEWPORT9 weaponVp = savedVp;
		weaponVp.MinZ = 0.0f;
		weaponVp.MaxZ = 0.06f;
		dev->SetViewport(&weaponVp);
	}

	D3DMATRIX worldId = {};
	worldId._11 = worldId._22 = worldId._33 = worldId._44 = 1.f;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, &worldId);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetTexture(0, tex);
	dev->SetTexture(1, NULL);
	dev->SetTexture(2, NULL);
	dev->SetTexture(3, NULL);
	dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
	dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	if (tex)
	{
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	}
	else
	{
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	}
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, nVerts / 3, verts, sizeof(CeWeaponVert));

	if (weaponDepthRange)
		dev->SetViewport(&savedVp);
	RestoreWorldDrawState(dev, viewpoint);
}

struct CeInfantryWeaponAtlas
{
	CeUvQuad uvShroud, uvBody, uvBarrel, uvGlow;
	DWORD tShroud, tBody, tBarrel, tGlow;
};

// 1 & 3. Forseti Beam Rifle (pulse carbine + reflex optic) and Muspell Assault Rifle (hooded sights + steel bayonet).
void EmitStandardInfantryRifle(CeWeaponVert *verts, int *nVerts, int cap,
                               const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                               const FVector &vDir, const FVector &keyDir, float s,
                               bool muspell, const CeInfantryWeaponAtlas &at)
{
	// Rear shoulder stock + main lower receiver
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.026f * s, 0.058f * s, 0.072f * s, 0.38f, -1.18f * s,
	                 0.00f * s,  0.014f * s, 0.052f * s, 0.062f * s, 0.38f, -0.26f * s,
	                 at.uvBody, at.tBody, 0.92f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.014f * s, 0.052f * s, 0.062f * s, 0.38f, -0.26f * s,
	                 0.00f * s, -0.002f * s, 0.044f * s, 0.048f * s, 0.38f,  0.26f * s,
	                 at.uvBody, at.tBody, 0.96f);
	// Rear cheek-rest cowling + main swept armored upper cowling + fore-end heat shroud
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.038f * s, 0.066f * s, 0.040f * s, 0.46f, -1.18f * s,
	                 0.00f * s, -0.036f * s, 0.058f * s, 0.036f * s, 0.46f, -0.26f * s,
	                 at.uvShroud, at.tShroud, 1.02f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.036f * s, 0.058f * s, 0.036f * s, 0.46f, -0.26f * s,
	                 0.00f * s, -0.034f * s, 0.042f * s, 0.028f * s, 0.46f,  0.30f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.012f * s, 0.044f * s, 0.036f * s, 0.44f,  0.22f * s,
	                 0.00f * s, -0.014f * s, 0.030f * s, 0.024f * s, 0.46f,  0.42f * s,
	                 at.uvShroud, at.tShroud, 1.04f);
	// Turned cylindrical primary barrel + stepped muzzle brake crown
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.016f * s, 0.36f * s, 0.62f * s, 0.022f * s, 0.018f * s, 10,
	                 at.uvBarrel, at.tBarrel, 1.08f, false);
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.016f * s, 0.60f * s, 0.67f * s, 0.027f * s, 0.024f * s, 10,
	                 at.uvBody, at.tBody, 0.94f, true);
	if (muspell)
	{
		// Underbarrel gas/thermal tube + signature forged-steel bayonet blade
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.024f * s, 0.22f * s, 0.54f * s, 0.016f * s, 0.014f * s, 8,
		                 at.uvBody, at.tBody, 0.94f, true);
		EmitBayonetBlade(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.036f * s, 0.48f * s, 0.78f * s, 0.007f * s, 0.020f * s,
		                 at.uvBarrel, at.tBarrel);
		// Hooded iron-sight arch + glowing amber thermal vent
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, -0.076f * s, 0.030f * s, 0.018f * s, 0.38f, -0.20f * s,
		                 0.00f * s, -0.072f * s, 0.024f * s, 0.014f * s, 0.40f,  0.02f * s,
		                 at.uvBody, at.tBody, 0.96f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 -0.052f * s, -0.014f * s, 0.010f * s, 0.014f * s, 0.28f, -0.18f * s,
		                 -0.044f * s, -0.014f * s, 0.010f * s, 0.012f * s, 0.28f,  0.22f * s,
		                 at.uvGlow, at.tGlow, 1.0f, true);
	}
	else
	{
		// Underbarrel pulse capacitor + glowing cyan accelerator emitter ring
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.026f * s, 0.20f * s, 0.48f * s, 0.020f * s, 0.017f * s, 10,
		                 at.uvBarrel, at.tBarrel, 1.04f, false);
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.026f * s, 0.48f * s, 0.56f * s, 0.018f * s, 0.014f * s, 8,
		                 at.uvGlow, at.tGlow, 1.0f, false, true);
		// Tubular reflex optic + mounting bridge + glowing cyan pulse cell strip
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, -0.084f * s, -0.18f * s, 0.12f * s, 0.024f * s, 0.026f * s, 10,
		                 at.uvBody, at.tBody, 1.02f, true);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, -0.068f * s, 0.016f * s, 0.014f * s, 0.30f, -0.14f * s,
		                 0.00f * s, -0.068f * s, 0.015f * s, 0.013f * s, 0.30f,  0.08f * s,
		                 at.uvShroud, at.tShroud, 0.98f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 -0.054f * s, -0.020f * s, 0.010f * s, 0.013f * s, 0.28f, -0.18f * s,
		                 -0.044f * s, -0.018f * s, 0.010f * s, 0.011f * s, 0.28f,  0.24f * s,
		                 at.uvGlow, at.tGlow, 1.0f, true);
	}
	// Contoured lower handguard & grip
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.064f * s, 0.028f * s, 0.038f * s, 0.36f, -0.16f * s,
	                 0.00f * s, 0.052f * s, 0.024f * s, 0.026f * s, 0.38f,  0.10f * s,
	                 at.uvBody, at.tBody, 0.88f);
}

// 2. Forseti Plasma Grenade Thrown: sculpted Forseti armored forearm/gauntlet hand cradling a glowing
//    cyan-cored segmented Plasma Grenade ready to throw, with wind-up/throw animation.
void EmitForsetiPlasmaGrenade(CeWeaponVert *verts, int *nVerts, int cap,
                              const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                              const FVector &vDir, const FVector &keyDir, float s,
                              const CeInfantryWeaponAtlas &at, FVector &orbCenterOut)
{
	// Armored Forseti forearm vambrace entering smoothly off bottom-right edge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.06f * s,  0.22f * s, 0.088f * s, 0.072f * s, 0.44f, -1.16f * s,
	                 0.02f * s,  0.13f * s, 0.072f * s, 0.058f * s, 0.44f, -0.24f * s,
	                 at.uvShroud, at.tShroud, 1.02f);
	// Glowing cyan wrist seal collar & dark armored wrist joint
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.02f * s,  0.125f * s, 0.076f * s, 0.061f * s, 0.45f, -0.26f * s,
	                 0.015f * s, 0.118f * s, 0.074f * s, 0.058f * s, 0.45f, -0.20f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.015f * s, 0.118f * s, 0.064f * s, 0.052f * s, 0.42f, -0.20f * s,
	                 0.00f * s,  0.095f * s, 0.066f * s, 0.048f * s, 0.40f, -0.02f * s,
	                 at.uvBody, at.tBody, 0.94f);
	// Armored gloved palm cupping beneath the grenade
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.095f * s, 0.076f * s, 0.040f * s, 0.42f, -0.04f * s,
	                 0.00f * s,  0.082f * s, 0.086f * s, 0.032f * s, 0.42f,  0.18f * s,
	                 at.uvBody, at.tBody, 0.96f);
	// Opposing armored thumb curving up the left/camera-facing flank of the orb
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.072f * s, 0.065f * s, 0.024f * s, 0.024f * s, 0.42f, -0.02f * s,
	                 -0.118f * s, -0.015f * s, 0.020f * s, 0.020f * s, 0.42f,  0.14f * s,
	                 at.uvShroud, at.tShroud, 1.04f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.118f * s, -0.015f * s, 0.020f * s, 0.019f * s, 0.42f,  0.13f * s,
	                 -0.096f * s, -0.065f * s, 0.017f * s, 0.016f * s, 0.42f,  0.24f * s,
	                 at.uvBody, at.tBody, 0.98f);
	// Three sculpted armored fingers wrapping under & up the right/front of the orb
	for (int fi = 0; fi < 3; ++fi)
	{
		const float fy = (0.07f + float(fi) * 0.062f) * s;
		const float fx = (0.088f - float(fi) * 0.018f) * s;
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 fx,          0.065f * s, 0.020f * s, 0.020f * s, 0.42f, fy,
		                 fx * 1.18f, -0.025f * s, 0.018f * s, 0.018f * s, 0.42f, fy + 0.075f * s,
		                 at.uvShroud, at.tShroud, 1.02f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 fx * 1.18f, -0.025f * s, 0.017f * s, 0.017f * s, 0.42f, fy + 0.070f * s,
		                 fx * 0.88f, -0.078f * s, 0.014f * s, 0.014f * s, 0.42f, fy + 0.135f * s,
		                 at.uvBody, at.tBody, 0.96f);
	}

	// Segmented Glowing Plasma Grenade Orb nestled prominently in the palm
	const float gx = -0.008f * s, gy = 0.145f * s, gz = -0.048f * s;
	const float gr = 0.118f * s;
	orbCenterOut = base + wr * gx + wf * gy + wd * gz;
	// Inner glowing cyan plasma core sphere (visible across the wide equatorial containment band)
	EmitSegmentedSphere(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                    gx, gy, gz, gr, gr, gr, 6, 12, 0.0f, 3.14159265f,
	                    at.uvGlow, at.tGlow, 1.0f, true);
	// Upper & lower armored Forseti ceramic polar shells framing the glowing cyan equatorial core
	EmitSegmentedSphere(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                    gx, gy, gz, gr * 1.08f, gr * 1.08f, gr * 1.08f, 3, 12, 0.0f, 1.08f,
	                    at.uvShroud, at.tShroud, 1.08f, false);
	EmitSegmentedSphere(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                    gx, gy, gz, gr * 1.08f, gr * 1.08f, gr * 1.08f, 3, 12, 2.06f, 3.14159265f,
	                    at.uvShroud, at.tShroud, 0.96f, false);
	// Four vertical containment cage ribs arching across the glowing equator
	for (int rib = 0; rib < 4; ++rib)
	{
		const float th = float(rib) * 1.5707963f + 0.42f;
		const float ct = cosf(th), st = sinf(th);
		const float rRib = gr * 1.11f;
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 gx + ct * rRib, gz - gr * 0.56f, 0.013f * s, 0.048f * s, 0.36f, gy + st * rRib - 0.013f * s,
		                 gx + ct * rRib, gz + gr * 0.56f, 0.013f * s, 0.048f * s, 0.36f, gy + st * rRib + 0.013f * s,
		                 at.uvBody, at.tBody, 0.98f);
	}
	// Top armed primer cap + glowing cyan trigger ring (oriented upright along -wd)
	const FVector upAxis = wd * -1.f;
	EmitCylinderTube(verts, nVerts, cap, orbCenterOut, wr, upAxis, wf, vDir, keyDir,
	                 0.f, 0.f, gr * 0.92f, gr * 1.24f, 0.044f * s, 0.036f * s, 10,
	                 at.uvBarrel, at.tBarrel, 1.08f, false);
	EmitCylinderTube(verts, nVerts, cap, orbCenterOut, wr, upAxis, wf, vDir, keyDir,
	                 0.f, 0.f, gr * 1.22f, gr * 1.36f, 0.028f * s, 0.022f * s, 8,
	                 at.uvGlow, at.tGlow, 1.0f, false, true);
}

// 4. Muspell Wrist Blade: armored dark-iron Muspell gauntlet with twin serrated forged-steel wrist blades.
void EmitMuspellWristBlade(CeWeaponVert *verts, int *nVerts, int cap,
                           const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                           const FVector &vDir, const FVector &keyDir, float s,
                           const CeInfantryWeaponAtlas &at, FVector &bladeMidOut)
{
	// Heavy dark-iron armored forearm vambrace extending cleanly off bottom-right edge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.04f * s,  0.08f * s, 0.086f * s, 0.072f * s, 0.42f, -1.18f * s,
	                 0.01f * s,  0.04f * s, 0.074f * s, 0.062f * s, 0.42f, -0.16f * s,
	                 at.uvBody, at.tBody, 0.94f);
	// Burnished crimson-iron outer gauntlet armor plate + riveted dorsal guard
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.035f * s, 0.015f * s, 0.094f * s, 0.044f * s, 0.44f, -1.16f * s,
	                 0.010f * s, -0.005f * s, 0.082f * s, 0.038f * s, 0.44f, -0.08f * s,
	                 at.uvShroud, at.tShroud, 1.04f);
	// Clenched dark-iron gauntlet fist + crimson knuckle-guard ridge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.038f * s, 0.068f * s, 0.056f * s, 0.42f, -0.16f * s,
	                 -0.01f * s, 0.032f * s, 0.060f * s, 0.048f * s, 0.42f,  0.14f * s,
	                 at.uvBody, at.tBody, 0.96f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.01f * s, -0.012f * s, 0.064f * s, 0.022f * s, 0.36f, -0.02f * s,
	                 -0.01f * s, -0.016f * s, 0.056f * s, 0.018f * s, 0.38f,  0.18f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	// Twin-blade forged housing clamp + glowing molten-amber forge-vent slots
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.042f * s, 0.062f * s, 0.024f * s, 0.36f, -0.22f * s,
	                 0.00f * s, -0.040f * s, 0.054f * s, 0.022f * s, 0.36f,  0.26f * s,
	                 at.uvBody, at.tBody, 0.98f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.056f * s, 0.014f * s, 0.010f * s, 0.28f, -0.14f * s,
	                 0.00f * s, -0.054f * s, 0.012f * s, 0.009f * s, 0.28f,  0.22f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	// Twin parallel serrated forged-steel wrist blades (staggered twin fang tips!)
	const DWORD steelTint = ScaleRgb(at.tBarrel, 1.08f, 1.10f, 1.14f);
	EmitSerratedBlade(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                  -0.030f * s, -0.044f * s, 0.16f * s, 0.96f * s,
	                  0.010f * s, 0.036f * s, at.uvBarrel, steelTint);
	EmitSerratedBlade(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                  0.034f * s, -0.034f * s, 0.16f * s, 0.86f * s,
	                  0.010f * s, 0.032f * s, at.uvBarrel, steelTint);
	bladeMidOut = base + wf * (0.68f * s) + wd * (-0.040f * s);
}

// 5. Muspell Warrior Laser: heavy industrial twin-coil thermal/laser projector with wide armored
//    cowling, dual side-by-side cooling sleeves, and bright molten-amber emitter prongs.
void EmitMuspellWarriorLaser(CeWeaponVert *verts, int *nVerts, int cap,
                             const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                             const FVector &vDir, const FVector &keyDir, float s,
                             const CeInfantryWeaponAtlas &at, FVector &muzzleOut)
{
	// Heavy rear industrial power chassis extending off bottom-right edge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.032f * s, 0.082f * s, 0.080f * s, 0.34f, -1.20f * s,
	                 0.00f * s,  0.022f * s, 0.078f * s, 0.072f * s, 0.34f,  0.22f * s,
	                 at.uvBody, at.tBody, 0.92f);
	// Broad heavy armored crimson-iron twin-shoulder cowling (unmistakably wider than Assault Rifle)
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.036f * s, 0.098f * s, 0.046f * s, 0.42f, -1.18f * s,
	                 0.00f * s, -0.036f * s, 0.092f * s, 0.042f * s, 0.42f, -0.18f * s,
	                 at.uvShroud, at.tShroud, 1.02f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.036f * s, 0.092f * s, 0.042f * s, 0.42f, -0.18f * s,
	                 0.00f * s, -0.032f * s, 0.082f * s, 0.036f * s, 0.42f,  0.26f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	// Stepped dorsal heatsink bridge & top molten-amber charge core
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.078f * s, 0.046f * s, 0.018f * s, 0.36f, -0.24f * s,
	                 0.00f * s, -0.072f * s, 0.038f * s, 0.015f * s, 0.38f,  0.20f * s,
	                 at.uvBody, at.tBody, 0.98f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.092f * s, 0.020f * s, 0.010f * s, 0.30f, -0.16f * s,
	                 0.00f * s, -0.088f * s, 0.018f * s, 0.009f * s, 0.30f,  0.16f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	// Dual side-by-side ribbed cylindrical cooling sleeves + dark-iron cooling collars
	const float sideOff[2] = {-0.048f * s, 0.048f * s};
	for (int k = 0; k < 2; ++k)
	{
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 sideOff[k], -0.014f * s, 0.16f * s, 0.62f * s, 0.029f * s, 0.026f * s, 10,
		                 at.uvBarrel, at.tBarrel, 1.06f, true);
		// Ribbed heat collars around each sleeve
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 sideOff[k], -0.014f * s, 0.30f * s, 0.36f * s, 0.036f * s, 0.036f * s, 10,
		                 at.uvShroud, at.tShroud, 1.02f, false);
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 sideOff[k], -0.014f * s, 0.48f * s, 0.54f * s, 0.035f * s, 0.035f * s, 10,
		                 at.uvBody, at.tBody, 0.96f, false);
	}
	// Glowing molten-amber central thermal core rail + left & right exposed accelerator coils
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.014f * s, 0.14f * s, 0.58f * s, 0.019f * s, 0.016f * s, 8,
	                 at.uvGlow, at.tGlow, 1.0f, false, true);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.088f * s, -0.014f * s, 0.013f * s, 0.016f * s, 0.28f, -0.20f * s,
	                 -0.080f * s, -0.014f * s, 0.012f * s, 0.014f * s, 0.28f,  0.24f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	// Tri-prong bright molten-amber emitter prongs extending past the twin sleeves
	const float prongX[3] = {-0.048f * s, 0.048f * s, 0.00f * s};
	const float prongZ[3] = {-0.034f * s, -0.034f * s, 0.032f * s};
	for (int p = 0; p < 3; ++p)
	{
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 prongX[p],          prongZ[p],          0.016f * s, 0.014f * s, 0.34f, 0.54f * s,
		                 prongX[p] * 0.72f,  prongZ[p] * 0.72f,  0.011f * s, 0.010f * s, 0.34f, 0.74f * s,
		                 at.uvBody, at.tBody, 0.96f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 prongX[p] * 0.74f,  prongZ[p] * 0.74f,  0.012f * s, 0.011f * s, 0.34f, 0.70f * s,
		                 prongX[p] * 0.60f,  prongZ[p] * 0.60f,  0.009f * s, 0.008f * s, 0.34f, 0.80f * s,
		                 at.uvGlow, at.tGlow, 1.0f, true);
	}
	// Heavy underbarrel drum battery cell
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.068f * s, -0.10f * s, 0.36f * s, 0.036f * s, 0.034f * s, 10,
	                 at.uvBody, at.tBody, 0.90f, false);
	muzzleOut = base + wf * (0.76f * s) + wd * (-0.012f * s);
}

// 6. Muspell Commando Twin Assault Pistols: compact blaster helper emitted symmetrically in BOTH hands!
void EmitCompactMuspellPistol(CeWeaponVert *verts, int *nVerts, int cap,
                              const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                              const FVector &vDir, const FVector &keyDir, float s,
                              bool isLeft, const CeInfantryWeaponAtlas &at, FVector &muzzleOut)
{
	const float sideSign = isLeft ? 1.f : -1.f;	// +1 = inner flank facing camera
	// Armored Commando forearm gauntlet & gloved pistol grip entering cleanly off bottom corner
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -sideSign * 0.045f * s, 0.25f * s, 0.062f * s, 0.056f * s, 0.42f, -0.96f * s,
	                 -sideSign * 0.010f * s, 0.14f * s, 0.048f * s, 0.048f * s, 0.40f, -0.18f * s,
	                 at.uvBody, at.tBody, 0.92f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.115f * s, 0.032f * s, 0.058f * s, 0.36f, -0.20f * s,
	                 0.00f * s, 0.058f * s, 0.030f * s, 0.042f * s, 0.36f, -0.02f * s,
	                 at.uvBody, at.tBody, 0.90f);
	// Compact lower blaster frame & forward under-rail
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.018f * s, 0.034f * s, 0.036f * s, 0.38f, -0.22f * s,
	                 0.00f * s, 0.012f * s, 0.028f * s, 0.030f * s, 0.38f,  0.28f * s,
	                 at.uvBody, at.tBody, 0.96f);
	// Burnished crimson-iron beveled pistol slide
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.026f * s, 0.038f * s, 0.028f * s, 0.44f, -0.26f * s,
	                 0.00f * s, -0.024f * s, 0.032f * s, 0.024f * s, 0.44f,  0.34f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	// Rear & front iron sight blocks on top of slide
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.058f * s, 0.022f * s, 0.011f * s, 0.32f, -0.23f * s,
	                 0.00f * s, -0.056f * s, 0.018f * s, 0.010f * s, 0.32f, -0.15f * s,
	                 at.uvBody, at.tBody, 0.98f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.056f * s, 0.010f * s, 0.012f * s, 0.30f,  0.26f * s,
	                 0.00f * s, -0.055f * s, 0.009f * s, 0.011f * s, 0.30f,  0.32f * s,
	                 at.uvBody, at.tBody, 1.00f);
	// Stubby turned steel barrel + ported compensator muzzle crown
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.018f * s, 0.28f * s, 0.48f * s, 0.019f * s, 0.017f * s, 10,
	                 at.uvBarrel, at.tBarrel, 1.08f, false);
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.018f * s, 0.45f * s, 0.53f * s, 0.024f * s, 0.021f * s, 10,
	                 at.uvBody, at.tBody, 0.94f, true);
	// Glowing amber thermal slide-rail indicator on camera-facing inner flank
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 sideSign * 0.037f * s, -0.016f * s, 0.008f * s, 0.010f * s, 0.28f, -0.14f * s,
	                 sideSign * 0.033f * s, -0.016f * s, 0.008f * s, 0.009f * s, 0.28f,  0.24f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	muzzleOut = base + wf * (0.58f * s) + wd * (-0.018f * s);
}

void DrawFirstPersonInfantryWeapon(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev) return;
	// Advance walk-bob, recoil, and weapon-switch raise animation smoothly in rendered time.
	const unsigned long long now = ViewNs();
	const float dt = gWeaponViewNs && now > gWeaponViewNs ? float(double(now - gWeaponViewNs) * 1.0e-9) : 0.016f;
	gWeaponViewNs = now;
	const FVector vel = u->GetVelocity();
	const float speedUps = sqrtf(vel.X * vel.X + vel.Y * vel.Y) * 20.f;
	const float yawDelta = CePlayUnitWrap(gLookYaw - gLastWeaponViewYaw);
	gLastWeaponViewYaw = gLookYaw;
	CePlayUnitWeaponViewStep(&gWeaponView, GAME.IsPaused() ? 0.f : dt, speedUps, yawDelta, false);

	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector eye = cam->GetPos();
	const FMatrix ori = cam->GetOrientation();
	const FVector right = ori.GetColumnX();
	const FVector fwd = ori.GetColumnY();
	const FVector down = ori.GetColumnZ();
	const FVector vDir = fwd * -1.f;
	// Camera-relative overhead/left-shoulder sunlight so receiver bevels and barrels always read crisply at every heading.
	const FVector keyRaw = (right * -0.45f - fwd * 0.34f - down * 0.82f);
	const float kLen = sqrtf(keyRaw.X * keyRaw.X + keyRaw.Y * keyRaw.Y + keyRaw.Z * keyRaw.Z);
	const FVector keyDir = kLen > 1e-4f ? (keyRaw * (1.f / kLen)) : FVector(0.f, 0.f, -1.f);

	CWeapon *activeW = SelectInfantryWeapon(u, false);
	const char *weaponName = (activeW && activeW->mData && activeW->mData->mName) ? activeW->mData->mName : "";
	const char *unitName = (u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : "";
	const bool muspell = u->GetAllegiance() == 1;
	const CePlayUnitInfantryViewModel vm = CePlayUnitClassifyInfantryWeapon(muspell, weaponName, unitName);
	const bool useMuspellAtlas = (vm == CE_INF_VM_MUSPELL_ASSAULT_RIFLE ||
	                              vm == CE_INF_VM_MUSPELL_WRIST_BLADE ||
	                              vm == CE_INF_VM_MUSPELL_WARRIOR_LASER ||
	                              vm == CE_INF_VM_MUSPELL_TWIN_PISTOLS);
	IDirect3DTexture9 *tex = CePlayUnitTextures::Ensure(dev, useMuspellAtlas ? CE_PLAYUNIT_TEX_MUSPELL_RIFLE : CE_PLAYUNIT_TEX_FORSETI_RIFLE);

	// Atlas UV quadrants (inset 0.02 inside each quadrant to eliminate linear-filter border bleed)
	CeInfantryWeaponAtlas at;
	at.uvShroud = {0.02f, 0.02f, 0.48f, 0.48f};
	at.uvBody   = {0.52f, 0.02f, 0.98f, 0.48f};
	at.uvBarrel = {0.02f, 0.52f, 0.48f, 0.98f};
	at.uvGlow   = {0.52f, 0.52f, 0.98f, 0.98f};
	at.tShroud  = tex ? 0xfffafcff : (useMuspellAtlas ? 0xffa8422c : 0xff8eaad0);
	at.tBody    = tex ? 0xfff0f4f8 : (useMuspellAtlas ? 0xff4c3e3a : 0xff465a70);
	at.tBarrel  = tex ? 0xfffcfdff : (useMuspellAtlas ? 0xff9a928a : 0xffa6bcd2);
	at.tGlow    = tex ? 0xffffffff : (useMuspellAtlas ? 0xffff9a28 : 0xff54f0ff);

	// Compact ~48% scale tucked cleanly clear of center crosshair; smooth raise drop during weapon switch.
	const float s = 0.48f;
	const float switchDrop = gWeaponView.switchAnim * gWeaponView.switchAnim * 0.22f;
	const float bobX = (cosf(gWeaponView.bobPhase) * 0.012f * gWeaponView.bobAmp + gWeaponView.swayX) * s;
	const float bobZ = (gWeaponView.swayY) * s;

	static CeWeaponVert verts[4096];
	int nVerts = 0;
	CeWorldTriVert fv[48];
	int nf = 0;

	switch (vm)
	{
	case CE_INF_VM_FORSETI_PLASMA_GRENADE:
	{
		// Wind-up & forward throw recoil arc on fire
		const float r = gWeaponView.recoil;
		const float throwArc = sinf(r * 3.14159265f);
		const float pullBack = r > 0.55f ? -0.16f * ((r - 0.55f) / 0.45f) : (0.28f * throwArc);
		const float liftUp = -0.10f * throwArc;
		const FVector base = eye + right * (0.29f + bobX - 0.05f * throwArc)
		                         + fwd * (0.76f + pullBack * s)
		                         + down * (0.29f + bobZ + liftUp * s + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.14f, -0.04f + 0.18f * throwArc, -0.12f, wr, wf, wd);
		FVector orbCenter = base;
		EmitForsetiPlasmaGrenade(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, at, orbCenter);
		// Soft pulsing cyan plasma aura around the grenade core (brighter when throwing)
		const float pulse = 0.72f + 0.28f * sinf(gWeaponView.bobPhase * 2.2f) + 0.65f * gWeaponView.flash;
		const float auraSc = (0.048f + 0.022f * pulse) * s;
		const DWORD coreCol = gWeaponView.flash > 0.15f ? 0xffd0ffff : 0xff46c8e8;
		const DWORD tipCol  = 0x001090ff;
		EmitMuzzleFlashCone(fv, &nf, 48, orbCenter, wr, wf, wd, auraSc, 1.35f, coreCol, tipCol);
		EmitMuzzleFlashCone(fv, &nf, 48, orbCenter, wr, wf * -1.f, wd, auraSc, 1.35f, coreCol, tipCol);
		break;
	}
	case CE_INF_VM_MUSPELL_WRIST_BLADE:
	{
		// Crisp diagonal melee lunge & slash animation when firing
		const float slash = sinf(gWeaponView.recoil * 3.14159265f);
		const FVector base = eye + right * (0.29f + bobX - 0.22f * s * slash)
		                         + fwd * (0.77f + 0.34f * s * slash)
		                         + down * (0.27f + bobZ - 0.08f * s * slash + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.26f - 0.22f * slash, -0.05f + 0.10f * slash, -0.28f - 0.35f * slash, wr, wf, wd);
		FVector bladeMid = base;
		EmitMuspellWristBlade(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, at, bladeMid);
		if (gWeaponView.flash > 0.08f)
		{
			const float sc = (0.042f + 0.055f * gWeaponView.flash) * s;
			EmitMuzzleFlashCone(fv, &nf, 48, bladeMid, wr, wf, wd, sc, 3.2f, 0xffffe090, 0x00ff4408);
		}
		break;
	}
	case CE_INF_VM_MUSPELL_WARRIOR_LASER:
	{
		const float bobY = (-gWeaponView.recoil * 0.095f) * s;
		const float recZ = (gWeaponView.recoil * 0.018f) * s;
		const FVector base = eye + right * (0.32f + bobX)
		                         + fwd * (0.84f + bobY)
		                         + down * (0.30f + bobZ + recZ + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.12f, -0.065f - 0.04f * gWeaponView.recoil, 0.f, wr, wf, wd);
		FVector muzzle = base;
		EmitMuspellWarriorLaser(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, at, muzzle);
		if (gWeaponView.flash > 0.08f)
		{
			const float sc = (0.065f + 0.090f * gWeaponView.flash) * s;
			EmitMuzzleFlashCone(fv, &nf, 48, muzzle, wr, wf, wd, sc, 3.6f, 0xfffff6b4, 0x00ff6208);
		}
		break;
	}
	case CE_INF_VM_MUSPELL_TWIN_PISTOLS:
	{
		// Right-hand compact blaster (lower-right corner converging toward center)
		{
			const float rR = gWeaponView.recoilRight;
			const FVector baseR = eye + right * (0.31f + bobX)
			                          + fwd * (0.80f - rR * 0.11f * s)
			                          + down * (0.28f + bobZ - rR * 0.025f * s + switchDrop);
			FVector wrR, wfR, wdR;
			BuildWeaponFrame(right, fwd, down, -0.155f, -0.065f - rR * 0.14f, 0.06f, wrR, wfR, wdR);
			FVector muzzleR = baseR;
			EmitCompactMuspellPistol(verts, &nVerts, 4096, baseR, wrR, wfR, wdR, vDir, keyDir, s, false, at, muzzleR);
			if (gWeaponView.flashRight > 0.08f)
			{
				const float sc = (0.040f + 0.055f * gWeaponView.flashRight) * s;
				EmitMuzzleFlashCone(fv, &nf, 48, muzzleR, wrR, wfR, wdR, sc, 2.7f, 0xfffff0a0, 0x00ff5810);
			}
		}
		// Left-hand compact blaster (lower-left corner converging toward center, alternating recoil!)
		{
			const float rL = gWeaponView.recoilLeft;
			const FVector baseL = eye + right * (-0.31f + bobX)
			                          + fwd * (0.80f - rL * 0.11f * s)
			                          + down * (0.28f - bobZ * 0.6f - rL * 0.025f * s + switchDrop);
			FVector wrL, wfL, wdL;
			BuildWeaponFrame(right, fwd, down, 0.155f, -0.065f - rL * 0.14f, -0.06f, wrL, wfL, wdL);
			FVector muzzleL = baseL;
			EmitCompactMuspellPistol(verts, &nVerts, 4096, baseL, wrL, wfL, wdL, vDir, keyDir, s, true, at, muzzleL);
			if (gWeaponView.flashLeft > 0.08f)
			{
				const float sc = (0.040f + 0.055f * gWeaponView.flashLeft) * s;
				EmitMuzzleFlashCone(fv, &nf, 48, muzzleL, wrL, wfL, wdL, sc, 2.7f, 0xfffff0a0, 0x00ff5810);
			}
		}
		break;
	}
	case CE_INF_VM_MUSPELL_ASSAULT_RIFLE:
	case CE_INF_VM_FORSETI_BEAM_RIFLE:
	default:
	{
		const bool isMuspellRifle = (vm == CE_INF_VM_MUSPELL_ASSAULT_RIFLE);
		const float bobY = (-gWeaponView.recoil * 0.085f) * s;
		const float recZ = (gWeaponView.recoil * 0.014f) * s;
		const FVector base = eye + right * (0.31f + bobX)
		                         + fwd * (0.86f + bobY)
		                         + down * (0.29f + bobZ + recZ + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.115f, -0.065f, 0.f, wr, wf, wd);
		EmitStandardInfantryRifle(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, isMuspellRifle, at);
		if (gWeaponView.flash > 0.08f)
		{
			const float sc = (0.045f + 0.065f * gWeaponView.flash) * s;
			const FVector mPos = base + wf * (0.75f * s) + wd * (-0.018f * s);
			const DWORD coreCol = isMuspellRifle ? 0xfffff0a0 : 0xffd8ffff;
			const DWORD tipCol  = isMuspellRifle ? 0x00ff5810 : 0x0020b8ff;
			EmitMuzzleFlashCone(fv, &nf, 48, mPos, wr, wf, wd, sc, 2.8f, coreCol, tipCol);
		}
		break;
	}
	}

	DrawWeaponMeshBuffer(dev, viewpoint, tex, verts, nVerts, true);
	if (nf >= 3)
		DrawWeaponAdditiveTris(dev, viewpoint, fv, nf);
}

void DrawFirstPersonVehicleBarrel(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev) return;
	// First attempt: render the unit's REAL animated, textured turret barrel sub-meshes via patch 0356.
	CRenderThing *rtBase = u->GetRenderThing();
	gFirstPersonBarrelDrawn = 0;
	if (rtBase && rtBase->GetRTMesh())
	{
		CRTMesh *rtm = (CRTMesh *)rtBase;
		FVector offset = ZERO_FVECTOR;
		FMatrix ori = ID_FMATRIX;
		gFirstPersonBarrelPass = true;
		gFirstPersonBarrelThing = (const void *)(const IRenderableThing *)u;
		RENDERINFO.SetLightingEnabled(TRUE);
		RENDERINFO.Apply();
		CMeshRenderer::Render(&offset, &ori, rtm->mMesh, u, rtm, rtm->mUnknown24, false, 0);
		RENDERQUEUE.Render();
		RENDERINFO.SetLightingEnabled(FALSE);
		RENDERINFO.Apply();
		gFirstPersonBarrelPass = false;
		gFirstPersonBarrelThing = NULL;
		RestoreWorldDrawState(dev, viewpoint);
	}
	if (gFirstPersonBarrelDrawn > 0) return;

	// Textured beveled & cylindrical gun hood fallback only for vehicles whose mesh lacks separate named barrel parts.
	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector eye = cam->GetPos();
	const FMatrix ori = cam->GetOrientation();
	const FVector right = ori.GetColumnX(), fwd = ori.GetColumnY(), down = ori.GetColumnZ();
	const FVector vDir = fwd * -1.f;
	const FVector keyRaw = (right * -0.42f - fwd * 0.36f - down * 0.83f);
	const float kLen = sqrtf(keyRaw.X * keyRaw.X + keyRaw.Y * keyRaw.Y + keyRaw.Z * keyRaw.Z);
	const FVector keyDir = kLen > 1e-4f ? (keyRaw * (1.f / kLen)) : FVector(0.f, 0.f, -1.f);
	const bool muspell = u->GetAllegiance() == 1;
	IDirect3DTexture9 *tex = CePlayUnitTextures::Ensure(dev, muspell ? CE_PLAYUNIT_TEX_MUSPELL_RIFLE : CE_PLAYUNIT_TEX_FORSETI_RIFLE);
	const CeUvQuad uvShroud = {0.02f, 0.02f, 0.48f, 0.48f};
	const CeUvQuad uvBarrel = {0.02f, 0.52f, 0.48f, 0.98f};
	const CeUvQuad uvGlow   = {0.52f, 0.52f, 0.98f, 0.98f};
	const DWORD tShroud = tex ? 0xfffafcff : (muspell ? 0xffa8422c : 0xff8eaad0);
	const DWORD tBarrel = tex ? 0xfffcfdff : (muspell ? 0xff9a928a : 0xffa6bcd2);
	const DWORD tGlow   = tex ? 0xffffffff : (muspell ? 0xffff9a28 : 0xff54f0ff);
	const FVector base = eye + fwd * 1.80f + down * 0.44f;
	CeWeaponVert verts[640];
	int nVerts = 0;
	EmitSculptedHull(verts, &nVerts, 640, base, right, fwd, down, vDir, keyDir,
	                 0.0f, 0.00f, 0.16f, 0.09f, 0.40f, -0.50f,
	                 0.0f, 0.01f, 0.12f, 0.07f, 0.42f,  0.48f, uvShroud, tShroud, 0.96f);
	EmitCylinderTube(verts, &nVerts, 640, base, right, fwd, down, vDir, keyDir,
	                 0.0f, 0.01f, 0.42f, 1.38f, 0.072f, 0.058f, 10, uvBarrel, tBarrel, 1.04f, true);
	EmitSculptedHull(verts, &nVerts, 640, base, right, fwd, down, vDir, keyDir,
	                 0.0f, -0.095f, 0.045f, 0.016f, 0.30f, -0.08f,
	                 0.0f, -0.090f, 0.038f, 0.014f, 0.30f,  0.34f, uvGlow, tGlow, 1.0f, true);
	DrawWeaponMeshBuffer(dev, viewpoint, tex, verts, nVerts, false);
}

void DrawBallisticArcWorld(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev || !gBallisticArc.valid || gBallisticArc.count < 2) return;
	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector camPos = cam->GetPos();
	const CePlayUnitHudPalette pal = CePlayUnitHudPaletteFor((int)u->GetAllegiance());

	dev->SetTransform(D3DTS_WORLD, (const D3DMATRIX *)&ENGINE.mWorldMatrices[viewpoint]);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	dev->SetRenderState(D3DRS_ZENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);

	// 1. Glowing camera-facing 3D ballistic trajectory ribbon from muzzle to predicted impact.
	CeWorldTriVert ribbon[kCePlayUnitArcMaxPoints * 2];
	const int n = gBallisticArc.count;
	for (int i = 0; i < n; ++i)
	{
		const CePlayUnitBallisticPoint &pt = gBallisticArc.pts[i];
		const CePlayUnitBallisticPoint &p0 = gBallisticArc.pts[i > 0 ? i - 1 : 0];
		const CePlayUnitBallisticPoint &p1 = gBallisticArc.pts[i + 1 < n ? i + 1 : n - 1];
		const FVector tang(p1.x - p0.x, p1.y - p0.y, p1.z - p0.z);
		const FVector toCam(camPos.X - pt.x, camPos.Y - pt.y, camPos.Z - pt.z);
		// Side vector = tangent x toCam
		FVector side(tang.Y * toCam.Z - tang.Z * toCam.Y,
		             tang.Z * toCam.X - tang.X * toCam.Z,
		             tang.X * toCam.Y - tang.Y * toCam.X);
		const float sl = sqrtf(side.X * side.X + side.Y * side.Y + side.Z * side.Z);
		const float dist = sqrtf(toCam.X * toCam.X + toCam.Y * toCam.Y + toCam.Z * toCam.Z);
		const float frac = float(i) / float(n - 1);
		const float muzzleTaper = 0.38f + 0.62f * (frac < 0.25f ? (frac / 0.25f) : 1.0f);
		const float halfW = (0.19f + (dist > 22.f ? (dist - 22.f) * 0.0038f : 0.f)) * muzzleTaper;
		if (sl > 1e-4f) side = side * (halfW / sl);
		else side = FVector(halfW, 0.f, 0.f);
		const DWORD baseRgb = (frac > 0.80f) ? (pal.arcImpact & 0x00ffffffu) : (pal.arcMain & 0x00ffffffu);
		const DWORD alpha = (frac < 0.12f) ? 0x38u : (frac < 0.28f ? 0x7cu : (frac > 0.85f ? 0xdcu : 0xb4u));
		const DWORD col = (alpha << 24) | baseRgb;
		ribbon[i * 2 + 0] = {pt.x - side.X, pt.y - side.Y, pt.z - side.Z, col};
		ribbon[i * 2 + 1] = {pt.x + side.X, pt.y + side.Y, pt.z + side.Z, col};
	}
	dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, (n - 1) * 2, ribbon, sizeof(CeWorldTriVert));

	// 2. Terrain-hugging 3D impact target ring + cross ticks at predicted landing point.
	if (gBallisticArc.hitsGround)
	{
		const float ix = gBallisticArc.impact[0], iy = gBallisticArc.impact[1];
		const float waterZ = MAP.GetWaterLevel();
		const int segs = 28;
		const float radii[2] = {6.0f, 2.2f};
		const float widths[2] = {0.55f, 0.35f};
		const DWORD cols[2] = {(0xd8u << 24) | (pal.arcImpact & 0x00ffffffu), (0xe8u << 24) | (pal.arcMain & 0x00ffffffu)};
		for (int ring = 0; ring < 2; ++ring)
		{
			CeWorldTriVert rv[(28 + 1) * 2];
			const float rIn = radii[ring] - widths[ring];
			const float rOut = radii[ring] + widths[ring];
			for (int k = 0; k <= segs; ++k)
			{
				const float a = float(k) * (6.2831853f / float(segs));
				const float ca = cosf(a), sa = sinf(a);
				const float x0 = ix + ca * rIn,  y0 = iy + sa * rIn;
				const float x1 = ix + ca * rOut, y1 = iy + sa * rOut;
				float g0 = TerrainHeight(NULL, x0, y0); if (waterZ < g0) g0 = waterZ;
				float g1 = TerrainHeight(NULL, x1, y1); if (waterZ < g1) g1 = waterZ;
				rv[k * 2 + 0] = {x0, y0, g0 - 0.38f, cols[ring]};
				rv[k * 2 + 1] = {x1, y1, g1 - 0.38f, cols[ring]};
			}
			dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, segs * 2, rv, sizeof(CeWorldTriVert));
		}
	}

	RestoreWorldDrawState(dev, viewpoint);
}

void DrawFirstPersonAircraftCockpit(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev) return;
	const unsigned long long now = ViewNs();
	const float dt = gWeaponViewNs && now > gWeaponViewNs ? float(double(now - gWeaponViewNs) * 1.0e-9) : 0.016f;
	gWeaponViewNs = now;
	const float yawDelta = CePlayUnitWrap(gLookYaw - gLastWeaponViewYaw);
	gLastWeaponViewYaw = gLookYaw;
	CePlayUnitWeaponViewStep(&gWeaponView, GAME.IsPaused() ? 0.f : dt, 0.f, yawDelta, false);

	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector eye = cam->GetPos();
	const FMatrix ori = cam->GetOrientation();
	const FVector right = ori.GetColumnX();
	const FVector fwd = ori.GetColumnY();
	const FVector down = ori.GetColumnZ();
	const FVector vDir = fwd * -1.f;
	const FVector keyRaw = (right * -0.38f - fwd * 0.36f - down * 0.85f);
	const float kLen = sqrtf(keyRaw.X * keyRaw.X + keyRaw.Y * keyRaw.Y + keyRaw.Z * keyRaw.Z);
	const FVector keyDir = kLen > 1e-4f ? (keyRaw * (1.f / kLen)) : FVector(0.f, 0.f, -1.f);

	const bool muspell = u->GetAllegiance() == 1;
	IDirect3DTexture9 *tex = CePlayUnitTextures::Ensure(dev, muspell ? CE_PLAYUNIT_TEX_MUSPELL_RIFLE : CE_PLAYUNIT_TEX_FORSETI_RIFLE);
	const CeUvQuad uvShroud = {0.02f, 0.02f, 0.48f, 0.48f};
	const CeUvQuad uvBody   = {0.52f, 0.02f, 0.98f, 0.48f};
	const CeUvQuad uvBarrel = {0.02f, 0.52f, 0.48f, 0.98f};
	const CeUvQuad uvGlow   = {0.52f, 0.52f, 0.98f, 0.98f};
	const DWORD tShroud = tex ? 0xfffafcff : (muspell ? 0xffa8422c : 0xff8eaad0);
	const DWORD tBody   = tex ? 0xfff0f4f8 : (muspell ? 0xff4c3e3a : 0xff465a70);
	const DWORD tBarrel = tex ? 0xfffcfdff : (muspell ? 0xff9a928a : 0xffa6bcd2);
	const DWORD tGlow   = tex ? 0xffffffff : (muspell ? 0xffff9a28 : 0xff54f0ff);

	static CeWeaponVert verts[2048];
	int nVerts = 0;
	CeWorldTriVert fv[32];
	int nf = 0;

	const float swayX = gWeaponView.swayX * 0.45f;
	const FVector noseBase = eye + right * swayX + fwd * 1.32f + down * 0.42f;
	// Forward armored nose cowling & anti-glare instrument coaming below the open sightline.
	EmitSculptedHull(verts, &nVerts, 2048, noseBase, right, fwd, down, vDir, keyDir,
	                 0.0f,  0.05f, 0.46f, 0.11f, 0.42f, -0.46f,
	                 0.0f,  0.08f, 0.24f, 0.08f, 0.44f,  0.96f, uvBody, tBody, 0.94f);
	EmitSculptedHull(verts, &nVerts, 2048, noseBase, right, fwd, down, vDir, keyDir,
	                 0.0f, -0.02f, 0.34f, 0.045f, 0.44f, -0.36f,
	                 0.0f,  0.02f, 0.16f, 0.035f, 0.46f,  0.92f, uvShroud, tShroud, 1.04f);
	// Illuminated HUD collimator sight lip along top of coaming (well clear of centre crosshair).
	EmitSculptedHull(verts, &nVerts, 2048, noseBase, right, fwd, down, vDir, keyDir,
	                 0.0f, -0.062f, 0.13f, 0.012f, 0.32f, -0.18f,
	                 0.0f, -0.048f, 0.09f, 0.010f, 0.32f,  0.16f, uvGlow, tGlow, 1.0f, true);

	// Left and right swept canopy frame struts framing the peripheral cockpit glass.
	for (int side = 0; side < 2; ++side)
	{
		const float sgn = side == 0 ? -1.f : 1.f;
		EmitSculptedHull(verts, &nVerts, 2048, eye + right * swayX, right, fwd, down, vDir, keyDir,
		                 sgn * 0.72f, -0.46f, 0.026f, 0.032f, 0.36f, 0.78f,
		                 sgn * 0.44f,  0.38f, 0.032f, 0.036f, 0.38f, 1.24f, uvBody, tBody, 0.92f);
		EmitSculptedHull(verts, &nVerts, 2048, eye + right * swayX, right, fwd, down, vDir, keyDir,
		                 sgn * 0.695f, -0.44f, 0.008f, 0.012f, 0.30f, 0.80f,
		                 sgn * 0.425f,  0.36f, 0.009f, 0.014f, 0.30f, 1.22f, uvGlow, tGlow, 1.0f, true);
	}

	// Twin forward-converging nose/wing-root autocannons on armed aircraft (omitted on unarmed dropships).
	if (FireWeapon(u, false) != NULL)
	{
		const float rec = gWeaponView.recoil * 0.11f;
		for (int side = 0; side < 2; ++side)
		{
			const float sgn = side == 0 ? -1.f : 1.f;
			const FVector gunBase = eye + right * (sgn * 0.44f + swayX)
			                            + fwd * (1.24f - rec)
			                            + down * 0.33f;
			FVector wr, wf, wd;
			BuildWeaponFrame(right, fwd, down, -sgn * 0.045f, -0.025f, 0.f, wr, wf, wd);
			EmitSculptedHull(verts, &nVerts, 2048, gunBase, wr, wf, wd, vDir, keyDir,
			                 0.0f, 0.00f, 0.068f, 0.052f, 0.40f, -0.34f,
			                 0.0f, 0.00f, 0.054f, 0.044f, 0.42f,  0.32f, uvShroud, tShroud, 1.02f);
			EmitCylinderTube(verts, &nVerts, 2048, gunBase, wr, wf, wd, vDir, keyDir,
			                 0.0f, 0.00f, 0.26f, 0.94f, 0.032f, 0.026f, 10, uvBarrel, tBarrel, 1.08f, true);
			EmitSculptedHull(verts, &nVerts, 2048, gunBase, wr, wf, wd, vDir, keyDir,
			                 -sgn * 0.048f, -0.012f, 0.010f, 0.010f, 0.30f, -0.10f,
			                 -sgn * 0.042f, -0.010f, 0.009f, 0.009f, 0.30f,  0.26f, uvGlow, tGlow, 1.0f, true);
			if (gWeaponView.flash > 0.08f)
			{
				const float sc = 0.038f + 0.052f * gWeaponView.flash;
				const FVector mPos = gunBase + wf * 0.98f;
				const DWORD coreCol = muspell ? 0xfffff0a0 : 0xffd8ffff;
				const DWORD tipCol  = muspell ? 0x00ff5810 : 0x0020b8ff;
				EmitMuzzleFlashCone(fv, &nf, 32, mPos, wr, wf, wd, sc, 2.9f, coreCol, tipCol);
			}
		}
	}

	DrawWeaponMeshBuffer(dev, viewpoint, tex, verts, nVerts, true);
	if (nf >= 3)
		DrawWeaponAdditiveTris(dev, viewpoint, fv, nf);
}
}

extern "C" void PortCePlayUnitDrawWorld(int viewpoint)
{
	if (viewpoint != 0 || gMirrorPass || !gDriving || !gCamera || GAME.GetCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel || !Allowed(true))
		return;
	if (PortCePhotoOn() || GAME.GetGameState() != GAME_STATE_PLAYING)
		return;
	CUnit *u = Held();
	if (!u || u != gUnit || u->IsDying()) return;
	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	if (!dev) return;

	if (gBallisticArc.valid && gBallisticArc.count >= 2)
		DrawBallisticArcWorld(u, dev, viewpoint);

	const bool inFirstPerson = gFootFirstPerson || !gUnitViewMade || !gUnitViewRig.valid || gUnitViewState.rail > 1.f;
	if (UnitViewHidesBody() && inFirstPerson && !gSpotter.enabled)
	{
		if (gOnFoot)
			DrawFirstPersonInfantryWeapon(u, dev, viewpoint);
		else if (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
			DrawFirstPersonAircraftCockpit(u, dev, viewpoint);
		else
			DrawFirstPersonVehicleBarrel(u, dev, viewpoint);
	}
}

extern "C" int CePlayUnitFeelPose(float *out)
{
	if (!out || !gDriving || !gCamera) return 0;
	CUnit *unit = Held();
	if (!unit || unit != gUnit || unit->IsDying()) return 0;
	const FVector renderPos = unit->GetRenderPos(), simPos = unit->GetPos();
	const FVector renderHeading = unit->GetRenderOrientation().GetColumnY(), simHeading = unit->GetOrientation().GetColumnY();
	out[0] = renderPos.X; out[1] = renderPos.Y; out[2] = renderPos.Z;
	out[3] = simPos.X; out[4] = simPos.Y; out[5] = simPos.Z;
	out[6] = renderHeading.X; out[7] = renderHeading.Y; out[8] = renderHeading.Z;
	out[9] = simHeading.X; out[10] = simHeading.Y; out[11] = simHeading.Z;
	return 1;
}

uint64_t CePlayUnitSelectionWorld()
{
    return gSelectionWorld;
}

static CUnit* SelectionUnit(uint64_t world, CUnit* candidate, int expectedNumber)
{
    if (!candidate || !world || world != gSelectionWorld) return NULL;
    ListIterator<CThing> it(&WORLD.GetThingNB());
    for (CThing* thing = it.First(); thing; thing = it.Next()) {
        if (thing != candidate) continue;
        if (!(thing->GetThingType() & THING_TYPE_UNIT) ||
            thing->GetThingNumber() != expectedNumber) return NULL;
        return static_cast<CUnit*>(thing);
    }
    return NULL;
}

static bool SelectionReady(uint64_t world, CUnit* candidate, int expectedNumber,
    CPlayer** player, CBattleEngine** engine, CCONTROLLER** controller,
    CUnit** unit, int* kind, const char** reason)
{
    if (reason) *reason = "Unit control is unavailable in this mode";
    if (!gConfigured) ReadConfiguration();
    if (!gWanted || !Allowed(gWanted)) return false;
    if (CePlayUnitOwnsPilot()) {
        if (reason) *reason = "Return to your pilot first";
        return false;
    }
    *unit = SelectionUnit(world, candidate, expectedNumber);
    if (!*unit) {
        if (reason) *reason = "Unit is no longer available";
        return false;
    }
    if (!Ready(player, engine, controller)) {
        if (reason) *reason = NotReadySentence();
        return false;
    }
    *kind = CePlayUnitClassFor(Facts(*unit, *engine));
    if (*kind < 0) {
        if (reason) *reason = "This unit cannot be controlled";
        return false;
    }
    if (reason) *reason = NULL;
    return true;
}

bool CePlayUnitCanTakeSelection(uint64_t world, CUnit* candidate,
    int expectedNumber, const char** reason)
{
    CPlayer* player = NULL;
    CBattleEngine* engine = NULL;
    CCONTROLLER* controller = NULL;
    CUnit* unit = NULL;
    int kind = -1;
    return SelectionReady(world, candidate, expectedNumber, &player, &engine,
        &controller, &unit, &kind, reason);
}

bool CePlayUnitTakeSelection(uint64_t world, CUnit* candidate,
    int expectedNumber, const char** reason)
{
    if (PortCeCmdMapOpen()) {
        if (reason) *reason = "Return from Commander before taking control";
        return false;
    }
    CPlayer* player = NULL;
    CBattleEngine* engine = NULL;
    CCONTROLLER* controller = NULL;
    CUnit* unit = NULL;
    int kind = -1;
    if (!SelectionReady(world, candidate, expectedNumber, &player, &engine,
        &controller, &unit, &kind, reason)) return false;
    if (!Take(player, engine, controller, unit, kind)) {
        if (reason) *reason = "Unit control is no longer available";
        return false;
    }
    return true;
}

bool CePlayUnitCanTakeDelivery() {
    if (!gConfigured) ReadConfiguration();
    return gWanted && Allowed(true) && !CePlayUnitOwnsPilot() && CeCmdDeliveredSquad() >= 0;
}

bool CePlayUnitTakeDelivery() {
    // The calling button has surrendered the strategic camera and input trap.
    CPlayer *player = nullptr;
    CBattleEngine *engine = nullptr;
    CCONTROLLER *controller = nullptr;
    if (PortCeCmdMapOpen()) return false;
    if (!CePlayUnitCanTakeDelivery()) {
        CePlayUnitNotice("Tank unavailable.", "You still control your Battle Engine.");
        return false;
    }
    if (!Ready(&player, &engine, &controller)) {
        const char *why = NotReadySentence();
        CePlayUnitNotice(why ? why : "Your Battle Engine is not ready.", "You still control your Battle Engine.");
        return false;
    }
    CUnit *unit = CeFactoryLiveVehicle();
    if (unit && CePlayUnitClassFor(Facts(unit, engine)) == CE_PLAYUNIT_CLASS_TANK
        && Take(player, engine, controller, unit, CE_PLAYUNIT_CLASS_TANK)) return true;
    CePlayUnitNotice("Tank unavailable.", "You still control your Battle Engine.");
    return false;
}

// Compensates vertical parallax in CWeapon::CalculateDesiredPitch (which computes elevation from ground/root
// origin rather than the elevated gun barrel emitter) so straight-fire weapons (e.g. Broadsword MBT, Warspite
// Pulse Laser) pitch down from their actual muzzle height onto the exact aimed point. Azimuth is XY-only.
FVector CompensateStraightFireAim(const CUnit *unit, const FVector &aim)
{
	CUnit *u = const_cast<CUnit *>(unit);
	CWeapon *w = u ? (u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false)) : NULL;
	if (!w || !w->mMode || !w->mMode->mRound || w->mMode->mRound->IsBallistic())
		return aim;
	FVector pitchOrigin = u->GetPos();
	if (w->mUnknown98)
		u->Unknown113(&pitchOrigin);
	FVector muzzlePos;
	WeaponMuzzle(u, w, gLaw ? gLaw->muzzleLift : 1.5f, false, &muzzlePos, NULL);
	const float dxo = aim.X - pitchOrigin.X, dyo = aim.Y - pitchOrigin.Y;
	const float dxm = aim.X - muzzlePos.X,   dym = aim.Y - muzzlePos.Y;
	const float distO = sqrtf(dxo * dxo + dyo * dyo);
	const float distM = sqrtf(dxm * dxm + dym * dym);
	if (!isfinite(distO) || !isfinite(distM) || distO < 1.f || distM < 1.f)
		return aim;
	const float compZ = pitchOrigin.Z + (aim.Z - muzzlePos.Z) * (distO / distM);
	if (!isfinite(compZ) || fabsf(compZ - aim.Z) > 32.f)
		return aim;
	return FVector(aim.X, aim.Y, compZ);
}

// Native turret motion and weapon pitch share the possessed player's fire point.
// Keep the unit's own turn limits, interpolation and ballistic pitch calculation.
bool PortCePlayUnitAimPoint(const CUnit* unit, FVector& point) {
    CUnit *held = Held();
    if (!gDriving || gOnFoot || !gAimValid || !unit || !held || (unit != held && !IsOwnOrAttached(held, unit)) || !Allowed(true)) return false;
    point = CompensateStraightFireAim(unit, gAimPoint);
    return true;
}

// C-linkage hook for CInfantryUnit::Move() strafe guard: true while the local player drives this soldier.
extern "C" bool PortCePlayUnitOwnsInfantry(const CUnit *u)
{
	if (!gDriving || !gOnFoot || !u || u != gUnit) return false;
	return u == Held() && Allowed(true);
}

// C-linkage pointer hook for CWarspiteDome::UpdatePitch() and attached child turrets: true for Held() or its attached children.
extern "C" bool PortCePlayUnitAimPoint(const CUnit *u, FVector *out)
{
	if (!out || !gDriving || gOnFoot || !gAimValid || !u || !Allowed(true)) return false;
	CUnit *held = Held();
	if (!held || (u != held && !IsOwnOrAttached(held, u))) return false;
	*out = CompensateStraightFireAim(u, gAimPoint);
	return true;
}

bool CePlayUnitOwnsPilot()
{
	return gDriving || gCamera || gControllerPending || gSwitchWait;
}

extern "C" int PortCePlayUnitOwnsPilot(int player)
{
	return (player == 0 && CePlayUnitOwnsPilot()) ? 1 : 0;
}

void CePlayUnitMapBoundary()
{
	if (!gConfigured || !gWanted) return;
	gTakePressed = false;
	gTakeKey.wasDown = PortKeyHeldNow(TakeKey()) > 0;
	gViewTogglePressed = false;
	gViewToggleKey.wasDown = PortKeyHeldNow(DIK_V) > 0;
	gUnloadPressed = false;
	gUnloadKey.wasDown = PortKeyHeldNow(DIK_U) > 0;
	gSpotPressed = false;
	gSpotKey.wasDown = PortKeyHeldNow(DIK_C) > 0;
	gWeaponSwitchPressed = false;
	gWeaponSwitchKey.wasDown = PortKeyHeldNow(DIK_Q) > 0;
	gHelpHintKey.wasDown = PortKeyHeldNow(DIK_F1) > 0;
}

// Every frame (ce_notice.cpp's render hook, after the console; weakly, so a program without this module has none): the take key is read, and the reticle and the notice
// are drawn (ce_playunit_hud.cpp). Nothing at all while the option is not wanted: the keyboard is not read and nothing is drawn.
void CePlayUnitRenderState()
{
	if (!gConfigured || !gWanted) return;
	if (PortCeMuseumVisitActive && PortCeMuseumVisitActive())
	{
		gTakePressed = false;
		gViewTogglePressed = false;
		gUnloadPressed = false;
		gSpotPressed = false;
		gWeaponSwitchPressed = false;
		return;
	}
	// the take key: a press counts only while the level plays, unpaused, with no menu, console or map holding the keys, and the key is the module's (TakeKeyFree)
	const int held = PortKeyHeldNow(TakeKey());
	const bool mapOpen = PortCeCmdMapOpen();
	const bool mayCount = !mapOpen && GAME.GetGameState() == GAME_STATE_PLAYING && !GAME.IsPaused() && !LT.GetKeytrap() && !GAME.IsFreeCameraOn(0) && TakeKeyFree();
	if (CePlayUnitPressed(&gTakeKey, held > 0, mayCount)) gTakePressed = true;
	const bool viewMayCount = !LT.GetKeytrap() && !mapOpen && gDriving && gViewMode == kViewLook && GAME.GetGameState() == GAME_STATE_PLAYING && !GAME.IsPaused() && !GAME.IsFreeCameraOn(0) && ViewToggleKeyFree();
	if (CePlayUnitPressed(&gViewToggleKey, gDriving && gViewMode == kViewLook && PortKeyHeldNow(DIK_V) > 0, viewMayCount)) gViewTogglePressed = true;
	const bool classKeyMayCount = !LT.GetKeytrap() && !mapOpen && gDriving && GAME.GetGameState() == GAME_STATE_PLAYING && !GAME.IsPaused() && !GAME.IsFreeCameraOn(0);
	if (CePlayUnitPressed(&gUnloadKey, gDriving && PortKeyHeldNow(DIK_U) > 0, classKeyMayCount && ClassKeyFree(DIK_U))) gUnloadPressed = true;
	if (CePlayUnitPressed(&gSpotKey, gDriving && PortKeyHeldNow(DIK_C) > 0, classKeyMayCount && ClassKeyFree(DIK_C))) gSpotPressed = true;
	if (CePlayUnitPressed(&gWeaponSwitchKey, gDriving && gOnFoot && PortKeyHeldNow(DIK_Q) > 0, classKeyMayCount && ClassKeyFree(DIK_Q))) gWeaponSwitchPressed = true;
	if (mapOpen) { gTakePressed = false; gViewTogglePressed = false; gUnloadPressed = false; gSpotPressed = false; gWeaponSwitchPressed = false; return; }
	if (PortCePhotoOn() || GAME.IsPaused() || GAME.GetGameState() != GAME_STATE_PLAYING) return;
	CCamera *camera = GAME.GetCurrentCamera(0);
	const bool reticle = gDriving && gCamera && camera == gCamera;
	// with the Battle Engine's HUD up, or the radio over a driven unit's view (PortCePlayUnitShowsBattleline), the notice and the prompt sit at the top, clear of the radio
	CePlayUnitHudRender(reticle, reticle ? gFireState : CE_PLAYUNIT_FIRE_NONE, (camera && camera->GetShowHUD()) || (reticle && PortCePlayUnitShowsBattleline(0)));
}

namespace
{
// A refused press: the cancel cue and one sentence (and, where it helps, a second line saying what to do).
void Refuse(const char *sentence, const char *hint = NULL)
{
	Log("take key refused: %s", sentence);
	CePlayUnitNotice(sentence, hint);
	CFrontEnd::PlaySound(FES_BACK);
}

const char *SightSentence(int why, int family)
{
	return why == CE_PLAYUNIT_REFUSE_COUNT ? "No friendly unit in sight." : CePlayUnitRefusalSentence(why, family);
}

const char *SightHint(int why)
{
	if (why != CE_PLAYUNIT_REFUSE_COUNT || !TakeKeyFree()) return NULL;
	static char hint[80];
	snprintf(hint, sizeof(hint), "Aim at one and press %s.", PortCeActionName(CeControlAction::TakeUnit));
	return hint;
}

// A press of the take key while the Battle Engine is the player's: the unit in the middle of the view is taken, or the player is told why not.
void AnswerTake()
{
	if (PortCeMuseumVisitActive && PortCeMuseumVisitActive()) return;
	CBattleEngine *engine = NULL;
	CPlayer *player = NULL;
	CCONTROLLER *controller = NULL;
	if (!Ready(&player, &engine, &controller))
	{
		if (const char *sentence = NotReadySentence()) Refuse(sentence);
		return;
	}
	int why = 0, family = 0, kind = -1;
	float eye[3] = {0.f, 0.f, 0.f}, w = 0.f, h = 0.f;
	FrameSize(&w, &h);
	CUnit *u = RenderedEye(GAME.GetCurrentCamera(0), eye) ? Sight(engine, eye, w, h, NULL, &why, &family, &kind) : NULL;
#ifdef CE_PLAYUNIT_TEST
	Note("take key at tick %u: chosen %d why %s family %d", gTick, u ? (int)u->GetThingNumber() : -1, CePlayUnitRefusalName(why), family);
	NoteSight("take", eye, u, engine);
#endif
	if (!u || kind < 0) { Refuse(SightSentence(why, family), SightHint(why)); return; }
	Take(player, engine, controller, u, kind);
}

// A press of the take key while a unit is driven: the unit in the middle of its view is taken instead, or the player is told why not (and keeps the one they have).
void AnswerSwitch(CUnit *held, CBattleEngine *engine)
{
	int why = 0, family = 0, kind = -1;
	float eye[3] = {0.f, 0.f, 0.f}, w = 0.f, h = 0.f;
	FrameSize(&w, &h);
	CUnit *u = RenderedEye(gCamera, eye) ? Sight(engine, eye, w, h, held, &why, &family, &kind) : NULL;
#ifdef CE_PLAYUNIT_TEST
	Note("switch key at tick %u: chosen %d why %s family %d", gTick, u ? (int)u->GetThingNumber() : -1, CePlayUnitRefusalName(why), family);
	NoteSight("switch", eye, u, engine);
#endif
	if (!u || kind < 0)
	{
		// When piloting a Landing Craft or Dropship ready to unload with no unit under the reticle, E also triggers ramp/cargo deployment.
		if (why == CE_PLAYUNIT_REFUSE_COUNT && held && (gDrivenClass == CE_PLAYUNIT_CLASS_NAVAL || gIsDropship) && EvaluateUnloadFor(held) == CE_NAVAL_READY_UNLOAD)
		{
			HandleManualUnload(held, true);
			return;
		}
		Refuse(SightSentence(why, family), SightHint(why));
		return;
	}
	Release("switching to another unit");
	gSwitchUnit = u;
	gSwitchThing = u->GetThingNumber();
	gSwitchHandle = CeEntityHandleFor(u);
	gSwitchWait = kCePlayUnitSwitchWait;
}

// ---- the switch (begin): compiled with fake units by ce_playunit_sight_tests.py
// The unit switched to, once the Battle Engine's own view is back: taken if it is still there and still may be; the wait gives up after a few ticks and says so
// (CePlayUnitSwitchStep).
void FinishSwitch()
{
	if (!gSwitchWait) return;
	CUnit *u = NULL;
	ListIterator<CThing> it(&WORLD.GetThingNB());
	for (CThing *t = it.First(); t; t = it.Next())
		if ((void *)t == (void *)gSwitchUnit && t->GetThingNumber() == gSwitchThing
#ifdef CE_VERSION
		    && (gSwitchHandle == kCeEntityHandleInvalid || CeEntityHandleMatches(t, gSwitchHandle))
#endif
		    && (t->GetThingType() & THING_TYPE_UNIT)) u = (CUnit *)t;
	CBattleEngine *engine = NULL;
	CPlayer *player = NULL;
	CCONTROLLER *controller = NULL;
	const bool ready = u && Ready(&player, &engine, &controller);
	const int kind = ready ? CePlayUnitClassFor(Facts(u, engine)) : -1;
	switch (CePlayUnitSwitchStep(&gSwitchWait, u != NULL, ready, kind >= 0))
	{
	case CE_PLAYUNIT_SWITCH_TAKE:
		gSwitchUnit = NULL;
#ifdef CE_VERSION
		gSwitchHandle = kCeEntityHandleInvalid;
#endif
		Take(player, engine, controller, u, kind);
		break;
	case CE_PLAYUNIT_SWITCH_GIVE_UP:
		gSwitchUnit = NULL;
#ifdef CE_VERSION
		gSwitchHandle = kCeEntityHandleInvalid;
#endif
		Refuse("That unit cannot be taken now.", "Back in your Battle Engine.");
		break;
	default:
		break;
	}
}
// ---- the switch (end)
}

void CePlayUnitUpdate()
{
	if (!gConfigured) ReadConfiguration();
#ifdef CE_PLAYUNIT_TEST
	if (gOut && gLastPaused != (int)GAME.IsPaused())
	{
		gLastPaused = (int)GAME.IsPaused();
		Note("paused observed=%d", gLastPaused);
	}
	// A narrow ownership control: relinquish while the real pause menu owns the top controller, then let the real menu close normally.
	if (gReleasePaused && gDriving && GAME.IsPaused()) Release("paused ownership control");
#endif
	ReconcileController();
	ReconcileCamera();
#ifdef CE_PLAYUNIT_TEST
	const bool interested = gWanted || gObserve;
#else
	const bool interested = gWanted;
#endif
	if (!interested) return;
	const int state = GAME.GetGameState();
	const bool playing = state == GAME_STATE_PLAYING;
	if (state == GAME_STATE_NOT_RUNNING || state == GAME_STATE_PRE_RUNNING || (gLevel != -1 && gLevel != GAME.GetCurrentLevel()))
	{
		if (gDriving) Release("a new level");
		Reset();
		gLevel = state == GAME_STATE_NOT_RUNNING ? -1 : GAME.GetCurrentLevel();
		return;
	}
	gLevel = GAME.GetCurrentLevel();
	if (!playing)
	{
		if (gDriving) Release("the level is not playing");
		return;
	}
	if ((!gDriving && gWanted && PortCeCmdMapOpen()) || GAME.IsPaused()) { ClearInput(); gTakePressed = false; return; }
	++gTick;
	CeSandboxTelemetryMaybeLog(gTick);
#ifdef CE_PLAYUNIT_TEST
	ObserveSuccessorMotion();
	FollowReturned();
	if (!gOut && gProbePath)
	{
		gOut = fopen(gProbePath, "w");
		if (gOut) { fprintf(gOut, "# play unit probe 1\n"); fflush(gOut); }
	}
	if (gOut && gTick == 1) Note("level %d", gLevel);
	if (gOut && gLastFreeCamera != (int)GAME.IsFreeCameraOn(0))
	{
		gLastFreeCamera = (int)GAME.IsFreeCameraOn(0);
		Note("free camera observed=%d", gLastFreeCamera);
	}
#endif
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
#ifdef CE_PLAYUNIT_TEST
	if (gOut && gReturnedAt && gTick - gReturnedAt <= 12)
	{
		CCamera *view = GAME.GetCurrentCamera(0);
		Note("after return: tick %u radio_message %d hud %d present %u", gTick, GAME.GetMessageBox() && GAME.GetMessageBox()->mCurrent ? 1 : 0, view && view->GetShowHUD() ? 1 : 0, PortPresentCount());
	}
	TestBorrow(engine);
	ReconcileCamera();
	if (gOut && !gCensus && engine && gTick >= kFirstLook)
	{
		int friendlies = 0;
		Census(engine, &friendlies);
	}
#endif
	if (gDriving)
	{
		CUnit *u = Held();
#ifdef CE_PLAYUNIT_TEST
		TestHandback(u);
		u = Held();
		if (u && gKillAt && gTick == gKillAt) { u->mLife = 0.f; u->StartDieProcess(); }
		if (gCameraReplaceAt && gTick == gCameraReplaceAt && player) player->GotoControlView();
#endif
		if (!Allowed(true)) Release("the option is no longer allowed here", "Back in your Battle Engine.");
		else if (!u || u->IsDying() || u->GetLife() <= 0.f) Release("the unit is gone", "Your unit was destroyed.", "Back in your Battle Engine.");
		else if (!engine || engine->IsDying() || engine->GetLife() <= 0.f) Release("the Battle Engine is gone");
		else
		{
#ifdef CE_PLAYUNIT_TEST
			if (gTakeOnce) gTakePressed = false;
#endif
			// Return belongs to the current lease. A simultaneous Take must neither switch units nor stay pending for the Battle Engine.
			if (gIn.leave) gTakePressed = false;
			if (gTakePressed)
			{
				gTakePressed = false;
				AnswerSwitch(u, engine);
				if (!gDriving) { FinishSwitch(); return; }
			}
			Drive(u, player, engine);
#ifdef CE_PLAYUNIT_TEST
			if (gDriving) Probe(u, engine);
#endif
		}
		return;
	}
#ifdef CE_PLAYUNIT_TEST
	if (!gWanted || !Allowed(true))
	{
		// Observing: the unit the option would take, followed with the same probe, for a run that does not drive.
		if (gObserve && engine && !gObserveDone && !Held())
		{
			if (gTick >= gNextLook)
			{
				int friendlies = 0;
				CUnit *u = Census(engine, &friendlies);
				++gLooks;
				gNextLook = gTick + kLookEvery;
				if (u) { gUnit = u; gThing = u->GetThingNumber(); gUnitHandle = CeEntityHandleFor(u); Note("observing unit %d at tick %u (%d friendly units)", (int)gThing, gTick, friendlies); }
				else if (gLooks >= kMaxLooks) { gObserveDone = true; Note("no tank to observe"); }
			}
		}
		if (gObserve && gUnit) { if (CUnit *u = Held()) Probe(u, engine); }
		gTakePressed = false;
		return;
	}
#else
	if (!Allowed(true)) { gTakePressed = false; return; }
#endif
	// The Battle Engine is the player's: a return made while another view held the screen is said once the player's own view is back, a switch from one unit to the
	// next finishes, and a press of the take key is answered. Nothing is taken without one.
	if (gBackPending)
	{
		CCamera *view = GAME.GetCurrentCamera(0);
		if (view && view->GetShowHUD() && !GAME.IsFreeCameraOn(0)) { gBackPending = false; CePlayUnitNotice("Back in your Battle Engine.", NULL); }
	}
	// a press while a switch waits for the Battle Engine's view is let go: the switch already answers the press that asked for it
	if (gSwitchWait) { gTakePressed = false; FinishSwitch(); return; }
	if (!gTakePressed) return;
	gTakePressed = false;
	AnswerTake();
}

void UnwindLevelEndController()
{
	if (!gControllerPending) return;
	if (CCONTROLLER *controller = GAME.GetController(0))
	{
		IController *pilot = Pilot();
		SPtrSet<CActiveReader<IController> > &stack = controller->*PlayUnitControllerStackAccess::StackField();
		for (;;)
		{
			CActiveReader<IController> *found = NULL;
			ListIterator<CActiveReader<IController> > it(&stack);
			for (CActiveReader<IController> *r = it.First(); r; r = it.Next())
			{
				if (r->ToRead() == pilot) { found = r; break; }
			}
			if (!found) break;
			stack.Remove(found);
			stack.Add(found);
			controller->RelinquishControl();
		}
	}
	gControllerPending = false;
}

void CePlayUnitLevelEnd()
{
    SelectionWorldEnded();
#ifdef CE_PLAYUNIT_TEST
	FinishBorrow(true);
#endif
	if (gDriving) Release("the level is ending");
	CePlayUnitNoticeClear();
	ReconcileController();
	UnwindLevelEndController();
	ReconcileCamera();
	if (gCamera)
	{
		if (GAME.IsFreeCameraOn(0))
			GAME.ToggleFreeCameraOff(0);
		if (GAME.mOldRemoteCamera == gCamera)
			GAME.mOldRemoteCamera = NULL;
		if (GAME.mRemoteCamera == gCamera)
			GAME.mRemoteCamera = NULL;
		if (GAME.GetCurrentCamera(0) == gCamera)
			GAME.SetCurrentCamera(0, NULL, TRUE);
		else
		{
			CCamera *saved = GAME.GetCurrentCamera(0);
			GAME.SetCurrentCamera(0, gCamera, FALSE);
			GAME.SetCurrentCamera(0, saved, TRUE);
		}
	}
	CePlayUnitTextures::ReleaseAll();
	Reset();
	gLevel = -1;
#ifdef CE_PLAYUNIT_TEST
	if (gOut)
	{
		Note("level end: camera_made=%u camera_destroyed=%u camera_pending=%d controller_pending=%d", gCameraMade, gCameraDestroyed, gCamera != NULL, gControllerPending);
		fflush(gOut);
	}
#endif
}

bool CePlayUnitTestBenchTake(CUnit *unit, const char **outReason)
{
	if (!(PortCeTestBenchActive && PortCeTestBenchActive())) { if (outReason) *outReason = "bench inactive"; return false; }
	if (!unit) { if (outReason) *outReason = "null unit"; return false; }
	if (!gConfigured) ReadConfiguration();
	gWanted = true;
	return CePlayUnitTakeSelection(CePlayUnitSelectionWorld(), unit, unit->GetThingNumber(), outReason);
}

bool CePlayUnitTestBenchSetLook(float yawRad, float pitchRad)
{
	if (!(PortCeTestBenchActive && PortCeTestBenchActive())) return false;
	if (!gDriving || !gCamera || !isfinite(yawRad) || !isfinite(pitchRad)) return false;
	const CePlayUnitLookLaw law = UnitLookLaw();
	const bool clamped = pitchRad < law.pitchUp || pitchRad > law.pitchDown;
	gLookYaw = CePlayUnitLookWrap(yawRad);
	gLookPitch = CePlayUnitClamp(pitchRad, law.pitchUp, law.pitchDown);
	gMouseQuiet = 0;
	gHudTelValid = false;
	return !clamped;
}

bool CePlayUnitTestBenchAimAnchor(float outAnchor[3])
{
	if (!outAnchor || !(PortCeTestBenchActive && PortCeTestBenchActive())) return false;
	CUnit *u = gDriving ? Held() : NULL;
	if (!u || !gCamera) return false;
	CePlayUnitCameraPose pose;
	if (UnitViewPose(u->GetPos(), pose) && pose.valid)
	{
		outAnchor[0] = pose.anchor[0];
		outAnchor[1] = pose.anchor[1];
		outAnchor[2] = pose.anchor[2];
		return true;
	}
	return false;
}

void CePlayUnitTestBenchSetForceFire(bool hold)
{
	if (!(PortCeTestBenchActive && PortCeTestBenchActive())) { gBenchForceFire = false; return; }
	gBenchForceFire = hold;
}

bool CePlayUnitTestBenchSnapshot(CePlayUnitBenchSnapshot *out)
{
	if (!out) return false;
	memset(out, 0, sizeof(*out));
	CUnit *u = gDriving ? Held() : NULL;
	out->driving = gDriving && u != NULL;
	out->aimValid = gDriving && gAimValid;
	out->fireState = gFireState;
	if (!u) return false;
	const char *uname = (u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : u->_GetClassName();
	snprintf(out->unitName, sizeof(out->unitName), "%s", uname ? uname : "-");
	CWeapon *w = u->mCurrentWeapon ? u->mCurrentWeapon : FireWeapon(u, false);
	if (!w && u->mChildren.First())
		w = PickBestChildWeapon(u, NULL);
	const char *wname = (w && w->mData && w->mData->mName) ? w->mData->mName : "-";
	snprintf(out->weaponName, sizeof(out->weaponName), "%s", wname);
	out->reticlePt[0] = gAimPoint.X; out->reticlePt[1] = gAimPoint.Y; out->reticlePt[2] = gAimPoint.Z;
	out->muzzlePt[0] = gLastMuzzlePos.X; out->muzzlePt[1] = gLastMuzzlePos.Y; out->muzzlePt[2] = gLastMuzzlePos.Z;
	if (gLastBarrelValid)
	{
		out->barrelPt[0] = gLastBarrelWorldPt.X; out->barrelPt[1] = gLastBarrelWorldPt.Y; out->barrelPt[2] = gLastBarrelWorldPt.Z;
	}
	else
	{
		out->barrelPt[0] = NAN; out->barrelPt[1] = NAN; out->barrelPt[2] = NAN;
	}
	return true;
}

int CePlayUnitTestBenchUnitVerdict(CUnit *unit, char *outClass, unsigned classCap, char *outReason, unsigned reasonCap)
{
	if (outClass && classCap) outClass[0] = 0;
	if (outReason && reasonCap) outReason[0] = 0;
	CPlayer *player = GAME.GetPlayer(0);
	CBattleEngine *engine = player ? player->GetBattleEngine() : NULL;
	if (!unit || !engine)
	{
		if (outClass && classCap) snprintf(outClass, classCap, "-");
		if (outReason && reasonCap) snprintf(outReason, reasonCap, "no_engine");
		return 0;
	}
	const CePlayUnitFacts f = Facts(unit, engine);
	const int refusal = CePlayUnitRefusalFor(f);
	const int kind = CePlayUnitClassFor(f);
	if (outClass && classCap)
		snprintf(outClass, classCap, "%s", kind >= 0 ? CePlayUnitClasses()[kind].name : "-");
	if (outReason && reasonCap)
		snprintf(outReason, reasonCap, "%s", CePlayUnitRefusalName(refusal));
	return kind >= 0 ? 1 : 0;
}

#endif
