// SPDX-License-Identifier: GPL-3.0-only
// Internal shared declarations across the Commander map translation units:
//   ce_cmdmap.cpp          core state, gate, squad refresh, strategic camera/presentation, open/close/trap, hooks
//   ce_cmdmap_terrain.cpp  layout, view/zoom/pan, 2D primitives, terrain texture, paused map draw, strategic minimap
//   ce_cmdmap_orders.cpp   selection, groups, world picking, unit selection/requests, RTS orders, strategic pointer
//   ce_cmdmap_ui.cpp       strategic UI frame, RTS HUD model/cards, card actions, panels, hints
#ifndef PORT_CE_CMDMAP_INTERNAL_H
#define PORT_CE_CMDMAP_INTERNAL_H

#ifdef CE_VERSION

#include <algorithm>
#include <cmath>
#include <limits>
#include "ce_dodge_binding.h"
#include "ce_world_view.h"
#include "ce_cmdproduction.h"
#include "ce_cmd_hud.h"
#include "ce_cmd_voice.h"

#include "common.h"
#include "game.h"
#include "frontend.h"
#include "GameInterface.h"
#include "PauseMenu.h"
#include "CLIParams.h"
#include "Controller.h"
#include "ltshell.h"
#include "mouse.h"
#include "map.h"
#include "world.h"
#include "unit.h"
#include "Hud.h"
#include "SpriteRenderer.h"
#include "FastVB.h"
#include "renderinfo.h"
#include "Texture.h"
#include "ce_entity_handles.h"
#include "ce_sandbox_telemetry.h"
#include "ce_commander.h"
#include "ce_cmdorders.h"
#include "ce_command_selection.h"
#include "ce_cmdpointer.h"
#include "ce_commander_camera.h"
#include "ce_cmdview.h"
#include "ce_hud_reservation.h"
#include "ce_commander_transition.h"
#include "ce_cmdmatch.h"
#include "ce_cmdsel.h"
#include "ce_cmdgroup.h"
#include "ce_cmdoutcome.h"
#include "ce_cmdrules.h"
#include "ce_playunit.h"
#include "Camera.h"
#include "DXEngine.h"
#include "ce_render_fence.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" int PortCeRecordFeaturesAllowed(void) __attribute__((weak));
extern "C" int CE_BootRequested(void) __attribute__((weak));
extern "C" int CE_SessionActive(void) __attribute__((weak));
extern "C" bool PortCeMuseumVisitActive(void) __attribute__((weak));
extern "C" bool PortCeEditorActive(void) __attribute__((weak));
extern "C" unsigned PortPresentCount(void);
bool PortClockVirtual();
extern "C" int PortMouseHeldNow(unsigned button);
extern "C" int PortKeyHeldNow(unsigned dik);
unsigned long long PortClockRawNs();
bool PortCeLayer();
bool PortRecording();
extern "C" int CE_SettingGetBool(const char *key, int def);
extern "C" int PortPointerNow(int *x, int *y);
extern "C" int PortDispatchedPointer(int *x, int *y) __attribute__((weak));
extern "C" bool PortCeLivingSandboxNodeInfo(int idx, float *x, float *y, float *control, int *owner, const char **name) __attribute__((weak));

namespace ce_cmdmap
{

namespace UnitPanel = ce_command_panel;
namespace UnitControl = ce_command_selection;

const int kMouseUp = 3, kMouseDown = 4;
const int kMaxSquads = 512, kGrid = 128;
const unsigned kNoteLength = 240;
const float kLivePitch = 0.85f, kLiveOpenSpan = 30.f, kLiveWideSpan = 120.f, kMaxDrySnapDist = 250.f;
const float kBoxSlack = 6.f;
constexpr int kUnitFocus = 0x3ffffffe;
static constexpr int kMaxHostiles = 256;
const float kCardW = 440.f, kCardH = 46.f, kRowH = 20.f;
const float kButtonW[4] = {60.f, 82.f, 60.f, 98.f};
const float kButtonGap = 18.f;
constexpr int kFactoryFocus = 0x3fffffff;
constexpr int kStructureFocus = 0x3ffffffd;

const DWORD kCapsuleBody = 0xb0040a14, kCapsuleCap = 0xff38c8e8, kCapsuleLit = 0x8038c8e8;
const DWORD kFriend = 0xff62d862, kFriendDim = 0xff3f7a3f, kEnemy = 0xffe45656, kPilot = 0xff70e0ff, kPick = 0xffffffff, kFocus = 0xffffff00, kText = 0xffeef2f6,
			kQuiet = 0xffa8a8a8, kOrderLine = 0x99ffffff, kMoveColour = kOrderLine, kAdvanceColour = kOrderLine, kFallbackColour = kOrderLine;
const DWORD kPanel = 0xaf000000, kEdge = 0xff7f7f7f;
const DWORD kRingPicked = 0xffffffff, kRingSquad = 0xc0ffffff, kGoalDim = 0x60ffffff;

struct StrategicBoxPoint { float x, y; };
struct UnitTakeContext { const char* reason; };

struct Layout
{
	float w, h, s;
	float mapX, mapY, mapSide;
	float k;
	float panelX, panelW;
};

struct StrategicZoomTrip { bool on = false; float from = 0, to = 0; std::uint64_t start = 0; };
struct StrategicFocusTrip {
	int squad = -1;
	CeEntityHandle squadHandle = kCeEntityHandleInvalid;
	float fromX = 0, fromY = 0, fromZ = 0;
	std::uint64_t start = 0;
};
struct StrategicUiFrame {
	bool valid = false;
	bool hasDialogue = false;
	unsigned present = 0;
	std::uint64_t session = 0;
	int width = 0, height = 0;
	float bottom = 0;
	CeHudReservation dialogue{};
};
struct StrategicHudRect { float x0, y0, x1, y1; };

// ---- shared state (defined in ce_cmdmap.cpp unless noted) ----
extern unsigned gCloseKey;
extern bool gOpen;
extern bool gOpening;
extern bool gArmed;
extern bool gShift;
extern bool gDown[256];
extern bool gEscClosed;
extern int gSelected;
extern CeEntityHandle gSelectedHandle;
extern CeCmdSel gSel;
extern CeEntityHandle gSelHandles[kCeSelMax];
extern CeCmdGroups gGroups;
extern CeEntityHandle gGroupHandles[kCeSelGroups][kCeSelMax];
extern bool gSinkOnPad1;
extern int gLevelEndQuit;
extern CeCmdMatchState gMatch;
extern bool gReopen;
extern bool gPlayerClosed;
extern bool gToldInFight;
extern bool gLiveShown;
extern bool gLooseBounds;
extern CeCmdAlertState gAlert;
extern int gHover;
extern CeCmdSquad gSquads[kMaxSquads];
extern int gCount;
extern char gNote[112];
extern unsigned gNoteUntil;
extern unsigned gNoteAtUntil;
extern float gNoteAtX, gNoteAtY;
extern bool gNoteNotYet;
extern bool gLayoutLogged;
extern int gUntracked;

extern float gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1;
extern float gViewX, gViewY, gViewSpan;
extern std::uint64_t gMapLastNs;
extern bool gTerrainDirty;
extern int gKeptLevel;
extern float gKeptCentreX, gKeptCentreY, gKeptSpan;
extern DWORD gTerrain[kGrid * kGrid];
extern CDXTexture *gTerrainTexture;
extern bool gTerrainTextureFailed;
extern bool gTerrainTexDirty;
extern Layout L;
extern CDXBitmapFont *gFont;
extern CDXTexture *gWhite;

extern int gLiveX, gLiveY;
extern int gLiveMapped;
extern bool gLiveForced;

extern bool gStrategic;
extern bool gStrategicRender;
extern CGenericCamera gStrategicCamera;
extern CGenericCamera gStrategicPresentedCamera;
extern CeCommanderPresentedPose gNativeEntryFrom, gNativeLastPose, gNativeReturnFrom;
extern CeCommanderCameraBinding gNativeReturnBinding;
extern CCamera* gNativeReturnOriginal;
extern std::uint64_t gNativeEntryStartNs, gNativeReturnStartNs;
extern bool gNativeEntrySeeded, gNativeEntering;
extern bool gNativePresented, gNativeReturning;

extern CCamera* gStrategicOriginal;
extern CPlayer* gObservedPlayer;
extern CBattleEngine* gObservedPilot;
extern CeEntityHandle gObservedPilotHandle;
extern CCamera* gObservedCamera;
extern std::uint64_t gMissionLifetime, gPilotLifetime, gCameraLifetime;
extern CeCommanderCameraBinding gStrategicBinding;
extern int gKeptMapLevel;
extern float gKeptMapCentreX, gKeptMapCentreY, gKeptMapSpan;
extern std::uint64_t gKeptMission, gKeptMapMission;
extern float gKeptYaw;
extern bool gHasKeptYaw;
extern float gStrategicInitialYaw;
extern bool gHasStrategicInitialYaw;
extern std::uint64_t gMapPulseStartNs;
extern StrategicZoomTrip gZoomTrip;
extern float gZoomBack;
extern float gStrategicYaw, gStrategicPitch, gStrategicFocusZ;
extern std::uint64_t gStrategicLastNs;
extern StrategicFocusTrip gFocusTrip;
extern std::uint64_t gStrategicViewSession;
extern bool gStrategicDragging;
extern float gStrategicDragX, gStrategicDragY;
extern bool gBoxing;
extern float gBoxX, gBoxY;

extern int gStrategicWheel;
extern int gStrategicClickOrder;
extern bool gPatrolArmed;
extern bool gRallyArmed;
extern CeCmdHostile gHostiles[kMaxHostiles];
extern int gHostileCount;
extern CeEntityHandle gHoverHostile;

extern std::uint64_t gOrderNs;
extern int gHudFollowSquad;
extern bool gMinimapVisible;
extern bool gMinimapDragging;
extern CeCmdMinimapLayout gMinimapLayout;
extern uint32_t gMinimapTerrain[kCeMinimapGrid * kCeMinimapGrid];
extern int gMinimapTerrainLevel;
extern std::uint64_t gMinimapTerrainHash;
extern float gMinimapBoundsX0, gMinimapBoundsY0, gMinimapBoundsX1, gMinimapBoundsY1;

extern CeWorldViewSample gStrategicSample;
extern bool gStrategicSampleValid;
extern std::uint64_t gStrategicSampleSession;
extern float gStrategicSampleWidth, gStrategicSampleHeight;
extern StrategicUiFrame gStrategicUi;

// Unit selection state (defined in ce_cmdmap_orders.cpp)
extern UnitControl::SelectionController gUnitUi;
extern bool gUnitGroupSaved[UnitPanel::kMaxSavedSets];
extern CeCmdUnitSnapshot gUnitNative[UnitControl::kMaxUnits];
extern UnitControl::UnitSnapshot gUnitRows[UnitControl::kMaxUnits];
extern int gUnitNativeCount;
extern int gUnitHiddenCount;
extern bool gUnitSnapshotComplete;
extern uint32_t gUnitSnapshotGeneration, gUnitContextGeneration;
extern CeCommandLifetimeKey gUnitFocusKeys[UnitControl::kMaxRequestKeys];
extern unsigned gUnitFocusCount;
extern CeCmdPointerFence gUnitPointerFence;
extern bool gUnitPointerAvailable;

// RTS HUD state (defined in ce_cmdmap_ui.cpp)
extern CeCmdPlacard gHudPlacards[kCeHudMaxPlacards];
extern int gHudPlacardCount;
extern int gHudPage;
extern CeCmdHudLayout gHudLayout;
extern CeCmdCardModel gHudCard;
extern CeCmdClickTracker gHudClick;
extern std::uint64_t gHudBtnFlashNs[kCeHudCardButtons];
extern CeEntityHandle gStructFocusHandle;
extern StrategicHudRect gActiveNoticeRect;
extern bool gActiveNoticeRectValid;
extern StrategicHudRect gActiveHelpRect;
extern bool gActiveHelpRectValid;

// ---- core helpers (ce_cmdmap.cpp) ----
unsigned OpenKey();
std::uint64_t Ns();
double SecondsBetween(std::uint64_t from, std::uint64_t to);
bool TacticalMapAllowed();
bool Eligible();
bool DrawingReady();
bool Allowed();
bool NotYet();
bool NoteMay();
void Note(const char *text);
const CeCmdSquad *ByOrdinal(int ordinal);
CeEntityHandle SquadHandleOf(int ordinal);
const char *WhyText(int why);
const char *OrderName(const CeCmdSquad &s);
DWORD Faded(DWORD colour, float alpha);
bool SquadHandleMatches(const CeCmdSquad *s, CeEntityHandle expected);
void Refresh();
int CommandableCount();
void Cycle(int step);
std::uint64_t MapPulseStartNs();
bool CameraKeyDown(WORD key);
void StrategicFrame();
void StrategicAdvance();
bool StrategicCanAct();
void StrategicSquadAction(WORD key);
void ResetStrategicGesture();
void SwitchView(bool strategic);
bool StrategicTrap(WORD key, KeyEventType event);
bool StrategicLive();
void StrategicEntered();
void StrategicLeft();
int PilotAllegiance(const void** pilot);
void Close();
void Open(bool strategic = false);
bool Trap(WORD key, KeyEventType event);

// ---- terrain & 2D drawing helpers (ce_cmdmap_terrain.cpp) ----
float Px(float wx);
float Py(float wy);
void Lay();
void World();
float FullSpan();
void SetView(float centreX, float centreY, float span);
bool MatchBase(float *x0, float *y0, float *x1, float *y1);
void FitView();
void Pan(float dx, float dy);
void Reveal(int ordinal);
void ZoomAt(float factor, float px, float py);
void BuildTerrain();
void Box(float x, float y, float w, float h, DWORD colour);
void Outline(float x, float y, float w, float h, float t, DWORD colour);
bool HasHudCapsuleArt();
void DrawTintedHudCap(float x, float y, CDXTexture *tex, float turn, DWORD colour, float scaleX, float scaleY);
void DrawBeaCurvedPanel(float x, float y, float w, float h, float capMax, DWORD fill, DWORD capTint, bool nativeCyan, float alpha, bool withOuterCaps = true);
void CapsuleBar(float x, float y, float w, float h, float alpha = 1.f, bool lit = false, int allegiance = 0);
void Seg(float x0, float y0, float x1, float y1, float t, DWORD colour);
void Dots(float x0, float y0, float x1, float y1, float t, DWORD colour);
float TextWidth(const char *text, float scale);
void Text(float x, float y, DWORD colour, const char *text, float maxWidth = 0.f, bool centred = false, float baseScale = 0.f);
float LineHeight();
void BeginDraw();
void EndDraw();
float BoxHalf(const CeCmdSquad &s);
bool OnMap(float px, float py);
bool ClipToMap(float &x0, float &y0, float &x1, float &y1);
bool DrawTerrainFromTexture();
void FreeTerrainTexture();
void DrawTerrain();
void DrawGrid();
void DrawSquads();
void DrawPanel();
void DrawLegend();
void DrawHints();
void DrawNote();
void DrawCursor();
void BuildMinimapTerrain();
void ComputeMinimapFrustum(const CeWorldViewSample& view, bool haveView, CeCmdMinimapData& data);
void DrawStrategicMinimap(const CeWorldViewSample& view, bool haveView, int hudAllegiance);
bool StrategicMinimapPointerDown(WORD key, float px, float py, bool shift, bool ctrl);

// ---- selection, picking & orders helpers (ce_cmdmap_orders.cpp) ----
float WorldX(float px);
float WorldY(float py);
int PickAt(float px, float py);
bool SpreadRound(int n, const float *sx, const float *sy, float wx, float wy, float *tx, float *ty);
bool Order(int verb, float wx, float wy, CeCmdVoiceCue voiceOverride = CE_VOICE_NONE);
void SelectOnly(int ordinal);
void SelectToggle(int ordinal);
void SelectAll();
void GroupKey(int number, bool keep, bool add);
bool UnitHasArmedTarget();
void ClearUnitGroupSlot(int number);
int ProjectUnitGroupToSquads(int number, CeCmdSel *outSel, CeEntityHandle *outHandles);
bool StrategicWorldArea(float x, float y);
bool StrategicHeight(float x, float y, float* height);
bool IsDryGroundPoint(float x, float y);
bool ComputeStrategicInitialYaw(float fx, float fy, float* outYaw);
void StartStrategicFocus(const CeCmdSquad &squad);
void StepStrategicFocus(const CeCommanderCameraInput &input, float &centreX, float &centreY);
bool StrategicPixel(const CeWorldViewSample& view, float x, float y, CeViewPoint* pixel);
bool StrategicRouteBearing(const CeWorldViewSample &view, const CeCmdSquad &squad, const CeViewPoint &from, float t, CeViewPoint &tip);
void DrawRouteArrow(const CeViewPoint &from, const CeViewPoint &tip, float t);
bool StrategicGround(const CeWorldViewSample& view, float px, float py, CeViewPoint* hit);
bool UnitRequestHas(const UnitControl::Request* request, const CeCommandLifetimeKey& key);
bool UnitWholeSquad(int ordinal, const UnitControl::Request* request = NULL);
bool UnitCanTake(CUnit* unit, int number, void* user);
bool UnitTake(CUnit* unit, int number, void* user);
void RefreshUnitFrame();
bool UnitPanelAt(float x, float y);
bool UnitFocusPosition(float* x, float* y);
void NoteHere(const char* text, float x, float y);
bool DispatchUnitRequest(const UnitControl::Request& request);
bool DrainUnitRequest();
bool UnitTargetAt(float x, float y, uint64_t targetToken);
bool UnitAction(UnitPanel::Action action);
void GroundRing(const CeWorldViewSample& view, float x, float y, float z, float r, float t, DWORD colour);
float GoalHeight(float x, float y, float fallback);
void DrawUnitSelection();
int StrategicPick(const CeWorldViewSample& view, float px, float py);
void StrategicBoxMembers(const CeWorldViewSample& view, float x0, float y0, float x1, float y1, CeCmdSel& result, StrategicBoxPoint* hits = nullptr);
void StrategicBox(const CeWorldViewSample& view, float x0, float y0, float x1, float y1, bool add);
void StrategicArm(int verb);
void StrategicArmPatrol();
void RefreshHostiles();
bool StrategicPickHostile(const CeWorldViewSample& view, float px, float py, CeCmdHostile* out);
bool RtsIssueFocusFire(const CeCmdHostile& target);
bool RtsIssuePointOrder(int verb, float wx, float wy, bool shiftQueue);
bool RtsIssuePatrol(float wx, float wy);
bool RtsIssueUnitFallback();
void UnitPointerSeed();
void UnitPointerObserve();
void StrategicPointer(WORD key, int event);
std::uint64_t MinimapTerrainSampleHash();

// ---- RTS HUD & strategic UI helpers (ce_cmdmap_ui.cpp) ----
void StrategicUiPrepare();
bool StrategicUiReady();
bool StrategicDialogueAt(float x, float y);
float StrategicUiBottom();
void StrategicViewInvalidate();
void StrategicViewSet(const CeWorldViewSample& view);
bool StrategicViewRead(CeWorldViewSample* out);
bool CmdAsciiContainsNoCase(const char* haystack, const char* needle);
void FormatSquadCardShortName(const char* rawName, bool plural, int allegiance, char* out, int room);
void RtsHudBox(float x, float y, float w, float h, uint32_t c);
void RtsHudOutline(float x, float y, float w, float h, float t, uint32_t c);
void RtsHudText(float x, float y, uint32_t c, const char* s, float maxW, bool centred, float sc);
float RtsHudTextWidth(const char* s, float sc);
float RtsHudLineHeight(float sc);
void RtsHudCurvedPanel(float x, float y, float w, float h, float capMax, uint32_t fill, uint32_t capTint, bool nativeCyan, float alpha, bool withOuterCaps);
int SquadGroupTag(int ordinal);
int UnitGroupTag(const CeCommandLifetimeKey& nativeKey);
bool CanTakeSelectedSquadUnit(CeCommandLifetimeKey* outKey);
void BuildRtsHudModel(char* summaryOut, unsigned summaryRoom);
void StrategicTitle(char* out, unsigned room);
void StrategicTitleDisplay(char* out, unsigned room);
void StrategicPrompt(char* out, unsigned room);
void StrategicCardLines(char* first, char* second, unsigned room);
float StrategicCardWidth();
int FactoryCardAt(float x, float y);
bool StrategicPanelAt(float x, float y);
bool StrategicRectsOverlap(float ax0, float ay0, float ax1, float ay1, float bx0, float by0, float bx1, float by1);
bool StrategicRectClearsHud(float x0, float y0, float x1, float y1);
void RtsHudResetState();
bool RtsHudFindBattleEngineRally(float* outX, float* outY);
void RtsHudOrderFollowBe();
void RtsHudTakeControl();
void RtsHudReturnAi();
void RtsHudExecuteCardAction(int btnIdx);
void RtsHudFocusStructure(int thingNumber);
bool RtsHudPointerDown(float px, float py, bool shift);
bool RtsHudPickStructureWorld(float px, float py);
int StrategicButtonAt(float x, float y);
void StrategicPanel(float x, float y, float w, float h, float t, float alpha);
float NoteAlpha();
void DrawStrategicHints();

}  // namespace ce_cmdmap

#endif
#endif
