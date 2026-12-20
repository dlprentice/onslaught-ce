// SPDX-License-Identifier: GPL-3.0-only
// Internal shared declarations across the Play Any Unit translation units:
//   ce_playunit.cpp          core lifecycle, controller stack, sight/switch, take/release, update, test harness
//   ce_playunit_camera.cpp   CeTankCamera, CeLookCamera, chase/1P view, HUD telemetry & overlay, mouse hook
//   ce_playunit_drive.cpp    CeDriveGuide, all-class locomotion, transport unload, prompts, Drive()
//   ce_playunit_weapons.cpp  ballistics, spotter, infantry weapon switch, aim ray, homing lock, FireTick()
//   ce_playunit_render.cpp   3D first-person infantry weapons, vehicle barrel, ballistic arc, aircraft cockpit
#ifndef PORT_CE_PLAYUNIT_INTERNAL_H
#define PORT_CE_PLAYUNIT_INTERNAL_H

#ifdef CE_VERSION

#define GROUNDATTACK_FULL

#include "common.h"
#include "game.h"
#include "world.h"
#include "Line.h"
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
#define DXCOMPASS_CPP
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

#include <d3dx9.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" bool PortCeMuseumVisitActive(void) __attribute__((weak));
extern "C" bool PortCeSandboxSquadCommandable(const void *squad) __attribute__((weak));
extern "C" bool PortCeSanctuaryFire(bool release, float value) __attribute__((weak));
extern "C" bool PortCeTestBenchActive(void) __attribute__((weak));
bool CePlayUnitSlotsIsLeased(const CUnit *u) __attribute__((weak));
void CePlayUnitSlotsReleaseUnit(CUnit *u) __attribute__((weak));
extern "C" int PortCeRecordFeaturesAllowed(void) __attribute__((weak));
extern "C" int CE_SettingIs(const char *key, const char *value);
extern float gMouseSensitivity;
bool PortCeExperimental(const char *mode);
extern "C" int CE_BootRequested(void) __attribute__((weak));
extern "C" int CE_LockstepRequested(void) __attribute__((weak));
extern "C" int CE_SessionActive(void) __attribute__((weak));
bool PortCeNetActive() __attribute__((weak));
extern "C" unsigned PortPresentCount(void);
bool PortCeLayer();
bool PortRecording();
bool PortCeOneScreenMatch();
bool CeCmdMatch();
bool PortCePhotoOn();
bool PortCePhotoSavedNext();
extern "C" int PortKeyHeldNow(unsigned dik);
int PortCeGamepadEdge(int pad, int button, bool release);
int PortCeGamepadOn(int pad, int button);
bool PortCeGamepadIsStick(int pad);
int PortCeGamepadInputs(int id, int pad, SControlInput *out);
bool PortClockVirtual();
unsigned long long PortClockRawNs();
extern "C" int PortCePlayUnitShowsBattleline(int viewpoint);

namespace ce_playunit
{

enum { kViewSmooth, kViewRigid, kViewStock, kViewLook };

class CeDriveGuide;

// The look camera constants shared between camera and drive modules.
const float kLookClearance = 1.f;
const float kLookStartPitch = 0.12f;
const unsigned kLookStickQuiet = 15;
const float kLookTickSeconds = 0.05f;

void TestOnCameraMade();
void TestOnCameraDestroyed();

class CeTankCamera;
extern CeTankCamera *gCamera;

// The game can delete a camera when another view replaces it. A virtual destructor notification records that ownership transfer without dereferencing a stale pointer.
class CeTankCamera : public CThing3rdPersonCamera
{
public:
	explicit CeTankCamera(CUnit *unit) : CThing3rdPersonCamera(unit)
	{
		TestOnCameraMade();
	}
	virtual ~CeTankCamera()
	{
		if (gCamera == this) gCamera = NULL;
		TestOnCameraDestroyed();
	}
};

// ---- shared state (defined in ce_playunit.cpp unless noted) ----
extern const CePlayUnitLaw *gLaw;
extern int gFireState;
extern FVector gAimPoint;
extern bool gAimValid;

extern bool gConfigured, gWanted, gProof;
extern bool gBackPending;
extern bool gDriving;
extern bool gControllerPending;
extern int gLevel;
extern unsigned gTick;

extern CePlayUnitKey gTakeKey;
extern bool gTakePressed;
extern CePlayUnitKey gViewToggleKey;
extern bool gViewTogglePressed;
extern CePlayUnitKey gUnloadKey;
extern bool gUnloadPressed;
extern CePlayUnitKey gSpotKey;
extern bool gSpotPressed;
extern CePlayUnitKey gWeaponSwitchKey;
extern bool gWeaponSwitchPressed;
extern CePlayUnitWeaponSlotState gInfantryWeaponSlot;
extern CePlayUnitKey gHelpHintKey;
extern CePlayUnitHintState gHintState;
extern int gDrivenClass;
extern bool gIsDropship;
extern bool gIsBomber;
extern bool gIsCarrier;
extern bool gIsSubmarine;
extern bool gBoostHeld;
extern bool gSubAscendHeld;
extern bool gSubDescendHeld;
extern bool gFootNormalSquad;
extern FVector gLastMuzzlePos;
extern FVector gLastBarrelWorldPt;
extern bool gLastBarrelValid;
extern bool gAimTooNear;
extern float gAimMinRange;
extern bool gDriveFireKeepWeapon;
extern unsigned gHudTelFrame;
extern bool gHudTelValid;
extern CePlayUnitHudTelemetry gHudTelCache;
extern bool gBenchForceFire;
extern float gChildMissileNextFireTime;
extern bool gUnloadPending;
extern unsigned gUnloadWaitTicks;
extern CePlayUnitFlightState gFlightState;
extern CePlayUnitBallisticArc gBallisticArc;
extern CePlayUnitSpotterState gSpotter;
extern CePlayUnitWeaponViewState gWeaponView;
extern float gLastWeaponViewYaw;
extern unsigned long long gWeaponViewNs;
extern CThing *gSpotShellThing;
extern int gSpotShellNumber;
extern CeEntityHandle gSpotShellHandle;
extern bool gFirstPersonBarrelPass;
extern const void *gFirstPersonBarrelThing;
extern int gFirstPersonBarrelDrawn;
extern bool gUsedGamepad;
extern CUnit *gSwitchUnit;
extern int gSwitchThing;
extern CeEntityHandle gSwitchHandle;
extern unsigned gSwitchWait;

extern CUnit *gUnit;
extern int gThing;
extern CeEntityHandle gUnitHandle;
extern EAIState gPrevAI;
extern CSquad *gPreviousSquad;
extern int gPreviousSquadNumber;
extern CeEntityHandle gPreviousSquadHandle;
extern bool gDeliveryAssigned;
extern bool gRelaxedAssigned;
extern bool gOnFoot;
extern bool gFootFirstPerson;
extern const CCamera *gFootRenderedView;
extern bool gFootZoomIn, gFootZoomOut, gFootWeaponSwitch;
extern int gPossessedAllegiance;
extern CBattleEngine *gParkedEngine;
extern int gParkedEngineNumber;
extern CeEntityHandle gParkedEngineHandle;
extern bool gEngineDeactivated;
extern CeTankCamera *gCamera;

extern int gViewMode;
extern CeUnitViewSmoother gSmoother;
extern unsigned gShownFrame;
extern bool gShownMade;
extern FVector gShownPos;
extern FMatrix gShownOri;
extern unsigned long long gShownNs;

extern float gLookYaw, gLookPitch;
extern unsigned gMouseQuiet;

extern CePlayUnitDrive gIn;
extern bool gPathDrive;
extern CePlayUnitDrive gApplied;
extern bool gMoving;
extern float gDesired, gLastAngle;
extern float gLastTime;
extern bool gHaveTime;
extern FVector gLastPoint;
extern unsigned gLastIssue;
extern unsigned gFired, gReasserts;
extern int gLastNotedState;

// Camera rig state (defined in ce_playunit_camera.cpp)
extern CePlayUnitCameraRig gUnitViewRig;
extern CePlayUnitCameraState gUnitViewState;
extern bool gUnitViewMade, gUnitViewHideBody;
extern bool gUnitViewModeChanged;
extern float gUnitViewAimStart;
extern CePlayUnitCameraPose gUnitViewLastPose;
extern int gUnitViewThird;
extern unsigned long long gUnitViewFrame, gUnitViewNs;

// Drive guide state (defined in ce_playunit_drive.cpp)
extern CeDriveGuide *gDriveGuide;
extern void (*gClassDriveFn)(CUnit *);
extern unsigned gOrdersSetAside;
extern CePlayUnitTankMotion gMotion;
extern float gFootWalkX, gFootWalkY;

// ---- core helpers (ce_playunit.cpp) ----
unsigned TakeKey();
bool Present(const char *name);
bool FencedEnv();
void Log(const char *fmt, ...);
bool IsNormal(CSquad *squad);
bool IsRelaxed(CSquad *squad);
bool IsOrdinaryFoot(CUnit *unit, CSquad *squad);
bool FootKeepsAssignment(CUnit *unit);
CUnit *Held();
int FamilyOf(unsigned long type, bool armed);
int TransportCargoCount(CUnit *u);
bool HasArmedChildren(const CUnit *u);
bool NetworkOrLockstepActive();
CePlayUnitGate FillGate(bool optionOn);
bool Allowed(bool optionOn);
void ClearInput();
FVector Ground(float x, float y);
void Release(const char *why, const char *notice = NULL, const char *hint = NULL);
void ReconcileController();

// Internal test-build hooks (implemented in ce_playunit.cpp; no-ops in non-test builds)
void TestOnCameraMade();
void TestOnCameraDestroyed();
void TestOnCameraRestored();
void TestNoteHideOwnMesh(const CThing *thing);
void TestPollZoomEnv(bool *zoomIn, bool *zoomOut);
bool TestKeepAi();
bool TestForceFireActive();
void TestRecordReticle(const float hit[3], bool surfaceHit);
unsigned TestRoundsBefore();
bool TestStockFireOnly();
void TestRecordFreeFire(CUnit *u, unsigned before, bool held, bool haveAim, const FVector &eye, const FVector &aim);
void TestRecordStockFire(CUnit *u, unsigned before);

// ---- camera helpers (ce_playunit_camera.cpp) ----
FMatrix LookOrientation();
void ResetUnitView();
bool MakeUnitView(CUnit *unit);
bool UnitViewPose(const FVector &place, CePlayUnitCameraPose &pose);
bool UnitViewHidesBody();
CePlayUnitLookLaw UnitLookLaw();
float *CeUnitLookExtraPitch();
const char *UnitViewName(int view);
FVector FootAimEye(const FVector &place);
FVector LookEye(const FVector &place);
FVector AdjustedFirstPersonEye(const FVector &eye);
void LookShown(CUnit *unit, CGenericCamera *view);
void PutCameraOn(CUnit *u);
void ReconcileCamera();
unsigned long long ViewNs();
void ViewReset();
void SmoothView(CUnit *unit, FVector *pos, FMatrix *ori);

// ---- drive helpers (ce_playunit_drive.cpp) ----
void FootCadenceTake(CUnit *u);
void FootCadenceRelease(CUnit *u);
bool AnotherUnitOwner(CUnit *unit);
bool InstallDriveGuide(CUnit *u);
void RemoveDriveGuide();
void DriveTurret(CUnit *u);
CePlayUnitFlightParams FlightParamsFor(CUnit *u);
void DriveAircraft(CUnit *u);
void DriveNaval(CUnit *u);
void DriveArtillery(CUnit *u);
void DriveMech(CUnit *u);
int EvaluateUnloadFor(CUnit *u);
bool HandleManualUnload(CUnit *u, bool pressed);
void UnitKeyName(char *out, int n, int action, const char *fallback);
void MorphKeyName(char *out, int n);
bool TakeKeyFree();
void UnitViewHelp(char *out, int n);
bool ClassKeyFree(int dik);
bool ViewToggleKeyFree();
bool GamepadDefaultActive();
bool GamepadViewToggleEdge();
bool GamepadActionActive(int actionId);
bool GamepadDrivingActive();
void UnitPromptLine(char *out, int n, const char *name);
void RefreshUnitPrompt(CUnit *u);
void Drive(CUnit *u, CPlayer *player, CBattleEngine *engine);

// ---- weapons helpers (ce_playunit_weapons.cpp) ----
void WeaponMuzzle(CUnit *u, CWeapon *w, float fallbackLift, bool renderPos, FVector *outPos, FMatrix *outOri);
bool WeaponBallisticBounds(CWeapon *w, float speed, float *outMinPitch, float *outMaxPitch);
bool UnitHasBallisticWeapon(CUnit *u, CWeapon **outWeapon = NULL);
void UpdateBallisticAndSpotter(CUnit *u);
CWeapon *SelectInfantryPrimaryWeapon(CUnit *u, bool assign);
CWeapon *SelectInfantryWeapon(CUnit *u, bool assign);
CWeapon *CycleInfantryWeapon(CUnit *u, bool *changedOut = NULL);
float TerrainHeight(void *, float x, float y);
int &LockedWeaponSlot();
bool IsOwnOrAttached(const CUnit *root, const CThing *candidate);
void ResolveFireMuzzle(CUnit *u, CWeapon *w, float fallbackLift, FVector *outPos);
bool IsUtilityRepairWeapon(const CWeapon *w);
CWeapon *PickBestChildWeapon(CUnit *u, CUnit **outOwner = NULL);
const char *DisplayUnitName(CUnit *u, const char *fallback);
CWeapon *FireWeapon(CUnit *u, bool assign = false);
void FireTick(CUnit *u, bool held);

}  // namespace ce_playunit

#endif
#endif
