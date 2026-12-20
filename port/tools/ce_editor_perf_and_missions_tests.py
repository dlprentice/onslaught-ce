#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Host tests for Map Editor skyward perf, all-levels catalog, camera takeover, and My Missions API.

Exercises:
  1. O(1) PortCeEditorDrawPosition & LiveActor lookup at 2000-actor scale with zero render-time world walks,
     plus dangling-pointer/removal/identity-change safety and O(S+W) AfterLoad matching.
  2. Skyward performance hooks (PortCeEditorSkipHeavyPasses, PortCeEditorForceLod) across authoring, zoom,
     playtest, and standalone mission states.
  3. Camera takeover & rollback in PortCeEditorAfterLoad.
  4. Batched marker LOD selection, skyward screen-space density culling (selected marker never culled),
     standalonePlay HUD layout, and D3D9 untextured batch state restoration invariants.
  5. Full single-player level catalog enumeration (Episodes 1-8 + Bonus) with case-insensitive .aya detection.
  6. "My Missions" saved-project enumeration (PortCeProjectListSaved / PortCeProjectInspectSaved) and direct
     career-fenced live play (PortCeProjectPlaySaved / PortCeProjectTakeSavedReturn) using real ce_editor_storage.cpp.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import sys
import tempfile

from ce_editor_lifecycle_tests import definition

ROOT = Path(__file__).resolve().parents[2]


PERF_DRIVER_CPP = r'''
#include "ce_editor.h"
#include "ce_modes.h"
#include "ce_editor_ui.h"
#include "ce_editor_storage.h"
#include "ce_project.h"
#include "ce_world_view.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <new>
#include <string>
#include <vector>

using BOOL = int;
using WORD = unsigned short;
const BOOL TRUE = 1, FALSE = 0;
enum EGameState { GAME_STATE_STARTING, GAME_STATE_PLAYING };
enum EControlType { CONTROL_GAME_MENU };
enum { MEMTYPE_CAMERA = 1, QT_USER_QUIT_TO_FRONTEND = 1, QT_RESTART_LEVEL, QT_QUIT_TO_FRONTEND,
       QT_USER_QUIT_TO_TITLE_SCREEN, QT_QUIT_TIMEOUT, QT_QUIT_TO_SYSTEM };
enum { DIK_F5 = 63, DIK_F6 = 64 };

static unsigned gChecks = 0, gFailures = 0;
static void Check(bool cond, const char *msg) {
    ++gChecks;
    if (!cond) {
        ++gFailures;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

void *operator new(std::size_t bytes, int) { return ::operator new(bytes); }
void operator delete(void *p, int) noexcept { ::operator delete(p); }

class FVector {
  public:
    float X, Y, Z;
    FVector(float x = 0, float y = 0, float z = 0) : X(x), Y(y), Z(z) {}
};
struct FMatrix {
    float m[3][3];
    void MakeRotationYawF(float a) {
        const float c = std::cos(a), s = std::sin(a);
        *this = FMatrix{{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}};
    }
    FVector operator*(const FVector &v) const {
        return FVector(m[0][0] * v.X + m[0][1] * v.Y + m[0][2] * v.Z,
                       m[1][0] * v.X + m[1][1] * v.Y + m[1][2] * v.Z,
                       m[2][0] * v.X + m[2][1] * v.Y + m[2][2] * v.Z);
    }
};
static unsigned gDestroyedCameras = 0;
class CCamera {
  public:
    float mZoom = 1.f;
    FVector position;
    FMatrix orientation{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    virtual ~CCamera() { ++gDestroyedCameras; }
    float GetZoom() { return mZoom; }
    FVector GetPos() { return position; }
    FMatrix GetOrientation() { return orientation; }
};
struct CGenericCamera : CCamera {};
struct { int mGridWidth = 512, mGridHeight = 512; float GetWaterLevel() { return 10.f; } } MAP;
class CController;
struct IController {
    virtual ~IController() = default;
    virtual void ReceiveButtonAction(CController *, int, float) = 0;
    virtual BOOL CanBeControlledWhenInPause() = 0;
    virtual EControlType GetControlType() = 0;
};
class CController {
  public:
    IController *target = nullptr;
    void SetToControl(IController *v) { target = v; }
    IController *GetToControl() { return target; }
    void RelinquishControl() { target = nullptr; }
};
using CCONTROLLER = CController;
enum KeyEventType { KEY_EVENT_DOWN, KEY_EVENT_UP, KEY_EVENT_CHAR, KEY_EVENT_MOUSE, KEY_EVENT_UNKNOWN4 };
using pKeyTrapper = bool (*)(WORD, KeyEventType);
struct { pKeyTrapper trap = nullptr; pKeyTrapper GetKeytrap() { return trap; } void SetKeytrap(pKeyTrapper p) { trap = p; } } LT;
class CCareer {
  public:
    unsigned progress[32] = {};
    float musicVolume = 0.5f, soundVolume = 0.5f;
    int invertYAxis[2] = {}, invertJetYAxis[2] = {}, isGod[2] = {}, vibration[2] = {}, controllerConfig[2] = {};
    int screenPosX = 0, screenPosY = 0;
    float GetMusicVolume() { return musicVolume; }
    float GetSoundVolume() { return soundVolume; }
    void SetMusicVolume(float v) { musicVolume = v; }
    void SetSoundVolume(float v) { soundVolume = v; }
    int GetInvertYAxis(int p) { return invertYAxis[p]; }
    int GetInvertJetYAxis(int p) { return invertJetYAxis[p]; }
    int GetIsGod(int p) { return isGod[p]; }
    int GetVibration(int p) { return vibration[p]; }
    int GetControllerConfigurationNum(int p) { return controllerConfig[p]; }
    void SetInvertYAxis(int p, int v) { invertYAxis[p] = v; }
    void SetInvertJetYAxis(int p, int v) { invertJetYAxis[p] = v; }
    void SetIsGod(int p, int v) { isGod[p] = v; }
    void SetVibration(int p, int v) { vibration[p] = v; }
    void SetControllerConfigurationNum(int p, int v) { controllerConfig[p] = v; }
    int GetScreenPosX() { return screenPosX; }
    int GetScreenPosY() { return screenPosY; }
    void SetScreenPosX(int v) { screenPosX = v; }
    void SetScreenPosY(int v) { screenPosY = v; }
} CAREER;

struct IAudibleThing { virtual ~IAudibleThing() = default; int pad[3] = {}; };
class IRenderableThing {
  public:
    virtual ~IRenderableThing() = default;
    virtual FVector GetRenderPos() = 0;
    virtual FMatrix GetRenderOrientation() = 0;
};
struct CThing : IAudibleThing, IRenderableThing {
    std::string name;
    unsigned identity = 0;
    FVector position, renderPosition;
    bool unit = true;
    int allegiance = 0;
    CThing(const char *n, unsigned id, FVector p) : name(n), identity(id), position(p), renderPosition(p) {}
    bool IsA(int) const { return unit; }
    int GetAllegiance() const { return allegiance; }
    const char *GetName() { return name.c_str(); }
    unsigned GetThingNumber() { return identity; }
    FVector GetPos() { return position; }
    void MoveTo(FVector v) { position = v; }
    FVector GetRenderPos() override { return renderPosition; }
    FMatrix GetRenderOrientation() override { return FMatrix{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}; }
};
using CUnit = CThing;
const int THING_TYPE_UNIT = 1;

static unsigned gWorldFullWalks = 0;
template <class T> struct ListIterator {
    std::vector<T *> *list;
    size_t index = 0;
    explicit ListIterator(std::vector<T *> *p) : list(p) {}
    T *First() {
        index = 0;
        return list->empty() ? nullptr : (*list)[0];
    }
    T *Next() {
        if (index == 0) ++gWorldFullWalks;
        return ++index < list->size() ? (*list)[index] : nullptr;
    }
};
static void EditorRefreshCollision(CThing *) {}
enum { kCollideNothing, kCollideGround, kCollideThing };
struct CLine { FVector start, end; CLine(FVector a, FVector b) : start(a), end(b) {} };
struct CWorldLineColReport { CThing *mHitThing = nullptr; int mHitType = kCollideNothing; float mDistToImpact = 0; };
static bool gSupportExists = true;
static float gSupportZ = 0.f;
struct {
    std::vector<CThing *> things;
    std::vector<CThing *> &GetThingNB() { return things; }
    void FindFirstThingToHitLine(CLine line, void *, CWorldLineColReport *report, bool, bool, int, int, bool) {
        if (gSupportExists && gSupportZ >= line.start.Z && gSupportZ <= line.end.Z) {
            report->mHitType = kCollideGround;
            report->mDistToImpact = gSupportZ - line.start.Z;
        }
    }
} WORLD;

struct TestPilot {
    float COfGHeight() { return 1.f; }
    FVector pos{0, 0, 0}, old{0, 0, 0};
    FMatrix orient{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    bool dead = false;
    FVector GetOldPos() { return old; }
    FVector GetPos() { return pos; }
    FMatrix GetOrientation() { return orient; }
    bool IsDying() { return dead; }
};
class CPlayer {
  public:
    TestPilot engine;
    TestPilot *GetBattleEngine() { return &engine; }
};
struct CGame {
    CPlayer pilot;
    CPlayer *GetPlayer(int) { return &pilot; }
    BOOL mPause = FALSE;
    EGameState mGameState = GAME_STATE_STARTING;
    int level = 777, players = 1, quit = 0;
    bool multiplayer = false, freeCamera = false, controllerAvailable = true;
    CCamera *camera = nullptr;
    CCamera *overrideCamera = nullptr;
    bool stickyOverride = false;
    CCONTROLLER controller;
    int GetCurrentLevel() { return level; }
    bool IsMultiplayer() { return multiplayer; }
    int GetNPlayers() { return players; }
    CCONTROLLER *GetController(int) { return controllerAvailable ? &controller : nullptr; }
    CCamera *GetCamera(int) { return overrideCamera ? overrideCamera : camera; }
    CCamera *GetCurrentCamera(int) { return camera; }
    bool IsFreeCameraOn(int) { return freeCamera; }
    BOOL IsPaused() { return mPause; }
    EGameState GetGameState() { return mGameState; }
    void SetCurrentCamera(int, CCamera *v, bool dispose) {
        CCamera *old = camera;
        camera = v;
        if (!stickyOverride) overrideCamera = nullptr;
        if (dispose) delete old;
    }
    void SetQuit(int v) { quit = v; }
} GAME;
struct { bool menuUp = false, mShowJoypad = false; bool IsMenuUp() { return menuUp; } } GAMEINTERFACE;
struct { float simTime = 0.f; const float &GetTime() { return simTime; } } EVENT_MANAGER;
struct {
    bool running = true;
    int mSelectedLevel = 0, quit = 0, mQuit = 0;
    unsigned starts = 0;
    bool IsRunning() { return running; }
    void SetQuit(int lvl) { quit = mQuit = lvl; ++starts; }
} FRONTEND;
struct { bool mRecordDemo = false, mPlaybackDemo = false, mStressTest = false, mAttractMode = false; } CLIPARAMS;
struct CDXBitmapFont {};
struct CDXTexture {};

static std::string gTestGameDir, gTestUserDir;
const char *PortGameDir() { return gTestGameDir.c_str(); }
const char *PortUserDir() { return gTestUserDir.c_str(); }
bool PortCeMenus() { return true; }
bool PortRecording() { return false; }
extern "C" int __attribute__((weak)) PortCeRecordFeaturesAllowed(void) { return 0; }
extern "C" int CE_BootRequested() { return 0; }
extern "C" int CE_SessionActive() { return 0; }
extern "C" int CE_LockstepRequested() { return 0; }
bool PortCeNetActive() { return false; }
int PortModsActive() { return 0; }
extern "C" bool PortCeMuseumVisitActive(void) __attribute__((weak));
extern "C" bool PortCeMuseumActive(void) __attribute__((weak));
extern "C" bool PortCeMuseumVisitActive(void) { return false; }
extern "C" bool PortCeMuseumActive(void) { return false; }
bool PortCePhotoOn() { return false; }
bool PortCeCmdSuppressFlightHud() { return false; }
void PortCeDrawHooks(bool) {}
unsigned long long PortClockRawNs() { return 1000000000ull; }
unsigned long long PortClockPeekNs() { return 0; }
void CeWorldViewInvalidate(CeWorldViewOwner) {}
float MOUSE_X = 0, MOUSE_Y = 0;
void ShutdownMouse() {}

#include "editor-declarations.private.inc"
static bool EditorFit(bool) { return true; }
void EditorCue(int) {}
EditorHitResult EditorHit(float, float) { return EditorHitResult{-1, -1, -1, false, 0}; }
void EditorStartView() {}
void ProjectLabel(const char *file, char *out, size_t cap) { std::snprintf(out, cap, "%s", file ? file : ""); }
static void EditorCameraUpdate(float) {}
static bool EditorRay(float, float, float, CeEditorPoint *) { return false; }
bool EditorTrap(WORD, KeyEventType) { return true; }
#include "editor-lifecycle.private.inc"

static void ResetAll() {
    PortCeEditorCancel();
    GAME.stickyOverride = false;
    GAME.overrideCamera = nullptr;
    GAME.SetCurrentCamera(0, new CGenericCamera(), true);
    GAME.level = 777;
    GAME.players = 1;
    GAME.multiplayer = false;
    GAME.freeCamera = false;
    GAME.controllerAvailable = true;
    GAME.controller.target = nullptr;
    GAME.mPause = FALSE;
    GAME.quit = 0;
    GAME.mGameState = GAME_STATE_STARTING;
    LT.trap = nullptr;
    FRONTEND.running = true;
    FRONTEND.mSelectedLevel = 0;
    FRONTEND.quit = FRONTEND.mQuit = 0;
    FRONTEND.starts = 0;
    gSupportExists = true;
    gSupportZ = 0.f;
    EVENT_MANAGER.simTime = 0.f;
    for (unsigned i = 0; i < 32; ++i) CAREER.progress[i] = 100u + i;
}

static void TestO1LookupAndHooks() {
    ResetAll();
    const int N = 2000;
    std::vector<CThing> pool;
    pool.reserve(N + 2);
    WORLD.things.clear();
    for (int i = 0; i < N; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "Unit_%04d", i);
        pool.emplace_back(buf, unsigned(100 + i), FVector(float(i), float(i * 2), -5.f));
    }
    pool.emplace_back("DuplicateName", 9001, FVector(1, 2, 3));
    pool.emplace_back("DuplicateName", 9002, FVector(4, 5, 6));
    for (auto &t : pool) WORLD.things.push_back(&t);

    Check(!PortCeEditorSkipHeavyPasses() && !PortCeEditorForceLod(), "skyward hooks off when editor inactive");
    Check(PortCeEditorBegin(777), "begin editor for 2000-actor perf test");
    Check(PortCeProjectBeginWorld(777, false), "begin world");
    for (int i = 0; i < N; ++i) {
        float x = float(i), y = float(i * 2), z = -5.f;
        Check(PortCeProjectApplyPlacement(pool[i].GetName(), pool[i].name.size() + 1, false, &x, &y, &z), "observe actor");
    }
    {
        float x = 1, y = 2, z = 3;
        PortCeProjectApplyPlacement("DuplicateName", 14, false, &x, &y, &z);
    }
    Check(PortCeProjectEndWorld(false) && PortCeEditorAfterLoad(), "2000-actor load parks cleanly");
    PortCeEditorFrame();

    // Verify skyward performance hooks across zoom distances
    gEditorDistance = 90.f;
    Check(PortCeEditorSkipHeavyPasses(), "SkipHeavyPasses true while paused in authoring");
    Check(!PortCeEditorForceLod(), "ForceLod false at close zoom (90m)");
    gEditorDistance = 140.f;
    Check(!PortCeEditorForceLod(), "ForceLod false at exact 140m threshold");
    gEditorDistance = 140.5f;
    Check(PortCeEditorForceLod(), "ForceLod true above 140m (skyward)");
    gEditorDistance = 300.f;
    Check(PortCeEditorForceLod(), "ForceLod true at high altitude (300m)");
    GAME.mPause = FALSE;
    Check(!PortCeEditorSkipHeavyPasses() && !PortCeEditorForceLod(), "skyward hooks false when unpaused");
    GAME.mPause = TRUE;

    // Move one actor and verify O(1) lookup with ZERO world list walks across 20,000 queries
    Check(gEditorState.Select(1234) && gEditorState.BeginMove() && gEditorState.Move({999.f, 888.f, -12.f}) &&
          gEditorState.FinishMove(true) && ApplyOne(1234), "move actor 1234");
    gWorldFullWalks = 0;
    CThing stranger("UnboundStranger", 77777, FVector(50, 60, 70));
    for (int iter = 0; iter < 10; ++iter) {
        for (int i = 0; i < N; ++i) {
            FVector pos;
            const IRenderableThing *rt = static_cast<const IRenderableThing *>(&pool[i]);
            bool ok = PortCeEditorDrawPosition(rt, &pos);
            if (!ok || std::fabs(pos.X - pool[i].position.X) > 1e-4f) {
                Check(false, "O(1) PortCeEditorDrawPosition returned wrong position");
                break;
            }
        }
        FVector dummy(-1, -2, -3);
        Check(!PortCeEditorDrawPosition(static_cast<const IRenderableThing *>(&stranger), &dummy), "stranger refused in O(1)");
    }
    Check(gWorldFullWalks == 0, "20,000 PortCeEditorDrawPosition calls performed ZERO world linked-list walks");

    // Verify liveness safety when an actor disappears from WORLD.things without calling Frame()
    WORLD.things.erase(WORLD.things.begin() + 1234);
    FVector removedPos(-9, -9, -9);
    Check(!PortCeEditorDrawPosition(static_cast<const IRenderableThing *>(&pool[1234]), &removedPos),
          "removed actor immediately refused after world size change");
    Check(removedPos.X == -9.f, "refused query leaves output untouched");
    Check(gWorldFullWalks == 1, "world change triggers exactly one O(W) map rebuild");
    // Subsequent queries on remaining actors stay O(1)
    FVector otherPos;
    Check(PortCeEditorDrawPosition(static_cast<const IRenderableThing *>(&pool[10]), &otherPos), "remaining actor still found");
    Check(gWorldFullWalks == 1, "subsequent query after rebuild performs zero extra walks");

    // Identity change check
    pool[10].identity = 999999;
    Check(!PortCeEditorDrawPosition(static_cast<const IRenderableThing *>(&pool[10]), &removedPos),
          "changed actor identity refused immediately");
    pool[10].identity = 110;

    // Duplicate-named objects remain unavailable
    Check(!PortCeEditorDrawPosition(static_cast<const IRenderableThing *>(&pool[N]), &removedPos),
          "ambiguous duplicate-named actor stays unavailable");

    PortCeEditorLevelEnd();
    Check(!PortCeEditorSkipHeavyPasses() && !PortCeEditorForceLod(), "skyward hooks off after LevelEnd");
    PortCeEditorTakeReturn();
}

static void TestCameraTakeover() {
    // Case 1: Intro override camera initially differs from GetCurrentCamera(0), but SetCurrentCamera takes over cleanly.
    ResetAll();
    CThing anchor("CamAnchor", 55, FVector(10, 20, 0));
    WORLD.things = {&anchor};
    CCamera *prior = GAME.camera;
    prior->mZoom = 0.f; // also verify non-positive zoom falls back cleanly to 1.0f
    CGenericCamera introCam;
    GAME.overrideCamera = &introCam;
    GAME.stickyOverride = false;
    Check(PortCeEditorBegin(777) && PortCeProjectBeginWorld(777, false), "camera takeover begin");
    float x = 10, y = 20, z = 0;
    Check(PortCeProjectApplyPlacement("CamAnchor", 10, false, &x, &y, &z) &&
          PortCeProjectEndWorld(false) && PortCeEditorAfterLoad(), "camera takeover opens cleanly");
    Check(gEditorReady && GAME.GetCamera(0) == gEditorCamera && gEditorCamera->mZoom == 1.f,
          "editor took over camera and sanitized non-positive zoom");
    PortCeEditorLevelEnd();
    Check(GAME.GetCurrentCamera(0) == prior, "previous camera restored cleanly on exit");
    PortCeEditorTakeReturn();

    // Case 2: Stubborn camera override that refuses SetCurrentCamera rolls back cleanly and refuses.
    ResetAll();
    WORLD.things = {&anchor};
    prior = GAME.camera;
    GAME.overrideCamera = &introCam;
    GAME.stickyOverride = true;
    Check(PortCeEditorBegin(777) && PortCeProjectBeginWorld(777, false), "sticky camera begin");
    Check(PortCeProjectApplyPlacement("CamAnchor", 10, false, &x, &y, &z) &&
          PortCeProjectEndWorld(false) && PortCeEditorAfterLoad(), "sticky camera load does not fail engine");
    Check(!gEditorReady && gEditorPhase == Refused && GAME.GetCurrentCamera(0) == prior && !gEditorCamera,
          "sticky camera rolled back cleanly and parked as refusal");
    Check(!std::strcmp(PortCeEditorMessage(), "This map starts with a camera of its own, so the editor cannot open it yet."),
          "sticky camera refusal keeps clear message");
    PortCeEditorLevelEnd();
    PortCeEditorTakeReturn();
    GAME.stickyOverride = false;
    GAME.overrideCamera = nullptr;
}

static void TestAllLevelsCatalog() {
    CeEditorLevelEntry entries[CeEditorLevelCatalogMax];
    const int count = CeEditorListLevelsInDir(gTestGameDir.c_str(), entries, CeEditorLevelCatalogMax);
    Check(count == 49, "all 49 single-player levels (43 campaign + 6 bonus) enumerated on disk");
    Check(CeEditorListLevelsInDir(gTestGameDir.c_str(), nullptr, 0) == 49, "null output queries total installed count");
    Check(entries[0].level == 100 && entries[0].group == 1 && !std::strcmp(entries[0].code, "1.00"), "first entry is 1.00 Episode 1");
    Check(entries[42].level == 800 && entries[42].group == 8, "43rd entry is 8.00 Episode 8");
    Check(entries[43].level == 201 && entries[43].group == CeEditorLevelGroupBonus, "44th entry is 2.01 Bonus");
    Check(entries[48].level == 905 && entries[48].group == CeEditorLevelGroupBonus &&
          !std::strcmp(entries[48].name, "Race Challenge 5"), "49th entry is 9.05 Race Challenge 5");
    Check(CeEditorIsKnownSinglePlayerLevel(221) && CeEditorIsKnownSinglePlayerLevel(800) &&
          CeEditorIsKnownSinglePlayerLevel(901) && !CeEditorIsKnownSinglePlayerLevel(856),
          "2P multiplayer 856 is excluded from 1P catalog");
    Check(CeEditorLevelInstalledInDir(gTestGameDir.c_str(), 221) &&
          !CeEditorLevelInstalledInDir(gTestGameDir.c_str(), 555),
          "disk presence check distinguishes installed vs missing maps");
    Check(CeEditorListLevelsInDir("/nonexistent-dir-worker-e", entries, CeEditorLevelCatalogMax) == 0,
          "nonexistent game dir returns 0 cleanly");
}

static void TestMyMissionsApi() {
    // 1. Absent projects folder returns 0 without creating it
    CeSavedMissionEntry list[16];
    char err[192] = "";
    Check(PortCeProjectListSaved(list, 16, err, sizeof(err)) == 0, "empty user dir returns 0 missions");

    // 2. Save a v7 project (object placement + side override + 2 stops including Hold Area + custom player start)
    CeProjectDocument *doc = PortCeProjectDocumentNew(777, "Harbor Raid", err, sizeof(err));
    Check(doc != nullptr && !std::strcmp(PortCeProjectDocumentName(doc), "Harbor Raid"), "document stores project name");
    const CeProjectPosition pos = {"HeroUnit", 42.5f, 88.25f, -3.f, 1};
    CeProjectReach stops[2] = {{true, 10.f, 20.f, 0.f, {0, 0}}, {true, 50.f, 60.f, 0.f, {2, 18}}};
    const CeProjectPlayerStart pstart = {true, 15.f, 25.f, -1.f};
    Check(PortCeProjectDocumentUpdate(doc, &pos, 1, err, sizeof(err), stops, 2, &pstart), "update v7 mission document");
    size_t sz = PortCeProjectDocumentWrite(doc, nullptr, 0, err, sizeof(err));
    std::vector<char> bytes(sz);
    Check(sz > 0 && PortCeProjectDocumentWrite(doc, bytes.data(), sz, err, sizeof(err)) == sz, "serialize v7 mission");
    PortCeProjectDocumentDelete(doc);

    char savedName[128] = "";
    Check(PortCeEditorSave(777, bytes.data(), sz - 1, savedName, sizeof(savedName), err, sizeof(err)), "save v7 mission to projects/");

    // Also save an uninstalled-level project (level 555)
    CeProjectDocument *doc555 = PortCeProjectDocumentNew(555, "Missing Map Mission", err, sizeof(err));
    const CeProjectPosition pos555 = {"HeroUnit", 1.f, 2.f, 3.f, -1};
    Check(doc555 && PortCeProjectDocumentUpdate(doc555, &pos555, 1, err, sizeof(err)), "update level 555 document");
    size_t sz555 = PortCeProjectDocumentWrite(doc555, nullptr, 0, err, sizeof(err));
    std::vector<char> bytes555(sz555);
    Check(PortCeProjectDocumentWrite(doc555, bytes555.data(), sz555, err, sizeof(err)) == sz555, "serialize 555");
    PortCeProjectDocumentDelete(doc555);
    char saved555[128] = "";
    Check(PortCeEditorSave(555, bytes555.data(), sz555 - 1, saved555, sizeof(saved555), err, sizeof(err)), "save 555 mission");

    // Drop a corrupt .ceproject file alongside the two valid ones and verify graceful skipping
    {
        const std::string corruptPath = gTestUserDir + "/projects/corrupt-mission.ceproject";
        if (FILE *cf = std::fopen(corruptPath.c_str(), "wb")) {
            std::fputs("{not valid json", cf);
            std::fclose(cf);
        }
    }
    // Enumerate saved missions
    const int n = PortCeProjectListSaved(list, 16, err, sizeof(err));
    Check(n == 2, "PortCeProjectListSaved returns both valid missions and skips corrupt files");
    int idx777 = -1, idx555 = -1;
    for (int i = 0; i < n; ++i) {
        if (list[i].level == 777) idx777 = i;
        if (list[i].level == 555) idx555 = i;
    }
    Check(idx777 >= 0 && idx555 >= 0, "both saved missions present in listing");
    if (idx777 >= 0) {
        Check(!std::strcmp(list[idx777].fileName, savedName), "fileName matches saved leaf");
        Check(!std::strcmp(list[idx777].title, "Harbor Raid"), "title matches JSON name");
        Check(list[idx777].objectCount == 1 && list[idx777].stopCount == 2 &&
              list[idx777].hasHoldArea && list[idx777].hasPlayerStart && list[idx777].levelInstalled,
              "v7 metadata (counts, hold, player start, installed) populated accurately");
    }
    if (idx555 >= 0) {
        Check(!list[idx555].levelInstalled, "uninstalled level 555 marked levelInstalled=false");
    }

    // Refusals before CeModeBegin (verify isolated message buffer and zero mutation of live editor state)
    ResetAll();
    EditorNote("Existing editor notice.");
    gEditorStartRejected = true;
    Check(!PortCeProjectPlaySaved("../escape.ceproject") && !PortCeEditorActive() && PortCeProjectCareerAllowed(),
          "path traversal refused without touching career fence");
    Check(!std::strcmp(PortCeEditorMessage(), "Existing editor notice.") && gEditorStartRejected,
          "refused PortCeProjectPlaySaved does not clobber editor notice or flags");
    Check(!PortCeProjectPlaySaved(saved555) && !PortCeEditorActive() && PortCeProjectCareerAllowed(),
          "uninstalled base map refused before CeModeBegin");
    Check(!std::strcmp(PortCeProjectSavedMessage(), "This mission's map is not installed."),
          "uninstalled base map refusal gives clear isolated saved message");
    Check(!std::strcmp(PortCeEditorMessage(), "Existing editor notice."),
          "uninstalled base map refusal still leaves editor message untouched");
    gEditorStartRejected = false;

    // Launch valid v7 saved mission straight into live play (NO BEA_CE_PROJECT env var!)
    ResetAll();
    const CCareer entryCareer = CAREER;
    CThing hero("HeroUnit", 42, FVector(0, 0, 0));
    WORLD.things = {&hero};
    Check(PortCeProjectPlaySaved(savedName), "PortCeProjectPlaySaved launches saved v7 project");
    Check(PortCeEditorActive() && PortCeProjectStandaloneActive() && !PortCeProjectCareerAllowed(),
          "standalone play activates career fence");
    Check(FRONTEND.mSelectedLevel == 777 && FRONTEND.quit == 777, "frontend requested level 777");
    Check(!PortCeEditorKey(DIK_F5, false) && !PortCeEditorKey(DIK_F6, false),
          "F5 and F6 are not stolen during standalone mission loading");

    // Simulate world load applying placements, side, and player start
    float x = 0, y = 0, z = 0;
    int side = 0;
    Check(PortCeProjectBeginWorld(777, false), "standalone begin world");
    Check(PortCeProjectApplyPlacement("HeroUnit", 9, false, &x, &y, &z, &side), "standalone apply placement");
    Check(x == 42.5f && y == 88.25f && z == -3.f && side == 1, "saved coordinates and Muspell side applied");
    Check(PortCeProjectEndWorld(false), "standalone end world");
    float psx = 1, psy = 2, psz = -1;
    Check(PortCeProjectApplyPlayerStart(1, false, psx, psy, psz, false), "standalone custom player start applied");
    Check(psx == 15.f && psy == 25.f && psz == -1.f, "saved v7 player start coordinates applied");
    Check(PortCeEditorAfterLoad() && PortCeEditorPlaying() && !GAME.IsPaused(),
          "standalone mission enters unpaused live play");
    Check(!PortCeEditorSkipHeavyPasses() && !PortCeEditorForceLod(),
          "skyward editor perf hooks stay off during standalone play");
    Check(!PortCeEditorKey(DIK_F5, false) && !PortCeEditorKey(DIK_F6, false),
          "F5 and F6 pass through to game during standalone play");

    // Career isolation during play + live save filter
    CAREER.progress[7] = 99999;
    CAREER.SetMusicVolume(0.9f);
    CCareer filtered = CAREER;
    PortCeEditorFilterSave(&CAREER, &filtered);
    Check(filtered.progress[7] == entryCareer.progress[7] && filtered.GetMusicVolume() == 0.9f,
          "live career save filtered during standalone play while keeping options");

    // Complete Stop 1 (Reach Point) + Stop 2 (2s Hold Area)
    GAME.mGameState = GAME_STATE_PLAYING;
    GAME.pilot.engine.old = GAME.pilot.engine.pos = FVector(10.f, 20.f, 0.f);
    PortCeEditorFrame();
    Check(gEditorReachStage == 1 && !gEditorReached, "Stop 1 reached in standalone play");
    GAME.pilot.engine.old = GAME.pilot.engine.pos = FVector(50.f, 60.f, 0.f);
    EVENT_MANAGER.simTime = 1.0f; PortCeEditorFrame();
    EVENT_MANAGER.simTime = 3.5f; PortCeEditorFrame();
    Check(gEditorReached, "Hold Area Stop 2 completes standalone mission");
    Check(!std::strcmp(PortCeProjectSavedMessage(), "Mission objective complete. Leave from Pause."),
          "standalone completion sets player notice");

    // Retry reloads the mission cleanly with career restored
    Check(PortCeEditorResolveQuit(QT_RESTART_LEVEL) == QT_RESTART_LEVEL && gEditorPhase == LoadPlaytest &&
          gEditorStandalonePlay && CAREER.progress[7] == entryCareer.progress[7],
          "Retry reloads standalone mission and restores career progress");
    PortCeEditorLevelEnd();
    Check(PortCeProjectBeginWorld(777, false) &&
          PortCeProjectApplyPlacement("HeroUnit", 9, false, &x, &y, &z, &side) &&
          PortCeProjectEndWorld(false) && PortCeProjectApplyPlayerStart(1, false, psx, psy, psz, false) &&
          PortCeEditorAfterLoad() && PortCeEditorPlaying(),
          "Retried standalone mission loads cleanly");

    // Quit returns to CE menu (NOT ReturnToAuthoring!) and restores career
    Check(PortCeEditorResolveQuit(QT_USER_QUIT_TO_FRONTEND) == QT_USER_QUIT_TO_FRONTEND,
          "Quit in standalone mission goes to frontend instead of ReturnToAuthoring");
    PortCeEditorLevelEnd();
    Check(PortCeEditorTakeReturn(), "CFrontEnd::Init consumes standalone return via PortCeEditorTakeReturn");
    Check(!PortCeEditorActive() && !PortCeProjectStandaloneActive() && PortCeProjectCareerAllowed(),
          "standalone return releases career fence");
    Check(CAREER.progress[7] == entryCareer.progress[7] && CAREER.GetMusicVolume() == 0.9f,
          "standalone return restores entry career progress and keeps option change");
    Check(PortCeEditorMenuReturn() == 0, "standalone return does not redirect to CEP_EDITOR");
    char returnedFile[128] = "";
    Check(PortCeProjectTakeSavedReturn(returnedFile, sizeof(returnedFile)) && !std::strcmp(returnedFile, savedName),
          "PortCeProjectTakeSavedReturn reports played leaf filename once");
    Check(!PortCeProjectTakeSavedReturn(returnedFile, sizeof(returnedFile)),
          "PortCeProjectTakeSavedReturn consumes its return flag once");

    // Unsafe custom player start in standalone play refuses cleanly (never drops into Map Editor!)
    ResetAll();
    gSupportExists = false;
    Check(PortCeProjectPlaySaved(savedName), "launch standalone mission for unsafe-start test");
    Check(PortCeProjectBeginWorld(777, false) &&
          PortCeProjectApplyPlacement("HeroUnit", 9, false, &x, &y, &z, &side) &&
          PortCeProjectEndWorld(false) && PortCeProjectApplyPlayerStart(1, false, psx, psy, psz, false) &&
          PortCeEditorAfterLoad(), "unsafe start does not fail engine load");
    Check(gEditorPhase == Refused && !PortCeEditorPlaying() && !gEditorReady,
          "unsafe start in standalone play parks as refusal instead of entering Map Editor");
    PortCeEditorLevelEnd();
    Check(PortCeEditorTakeReturn() && PortCeProjectTakeSavedReturn(returnedFile, sizeof(returnedFile)),
          "refused standalone mission returns cleanly to My Missions");
    Check(!PortCeEditorMessage()[0] && PortCeProjectSavedMessage()[0] != 0,
          "refused standalone return leaves editor message empty and keeps isolated saved message");
}

static void TestMarkerLodAndStandaloneUi() {
    auto standIn = [](void *, int face, const char *text) -> float {
        if (!text) return face == CeEditorUiLarge ? 22.f : 16.f;
        return float(std::strlen(text)) * (face == CeEditorUiLarge ? 12.f : 9.f);
    };
    const CeEditorUiMarkerLod lodLow = CeEditorUiChooseMarkerLod(40, 1.f);
    const CeEditorUiMarkerLod lodMid = CeEditorUiChooseMarkerLod(140, 1.f);
    const CeEditorUiMarkerLod lodHigh = CeEditorUiChooseMarkerLod(500, 1.5f);
    Check(lodLow.segments == 16 && lodLow.cullCellPx == 0.f, "low marker count keeps 16-seg full rings");
    Check(lodMid.segments == 12 && lodMid.cullCellPx == 0.f, "medium marker count uses 12-seg rings");
    Check(lodHigh.segments == 8 && lodHigh.cullCellPx > 10.f, "skyward high marker count simplifies to 8-seg + cell cull");

    // 600 markers clustered in a small skyward patch + 1 selected marker buried under them
    CeEditorUiModel m{};
    m.width = 1920.f;
    m.height = 1080.f;
    std::vector<CeEditorUiMarker> markers;
    for (int i = 0; i < 600; ++i) {
        markers.push_back(CeEditorUiMarker{960.f + float(i % 10), 540.f + float((i / 10) % 10), false});
    }
    markers[599] = CeEditorUiMarker{960.f, 540.f, true}; // selected at exact same pixel as marker 0!
    m.markers = markers.data();
    m.markerCount = int(markers.size());
    CeEditorUiLayout l{};
    CeEditorUiLay(m, standIn, nullptr, &l);
    std::vector<unsigned char> keep(markers.size(), 0);
    const int kept = CeEditorUiCullMarkers(l, m, keep.data(), int(keep.size()));
    Check(kept > 0 && kept < 50, "skyward density culling drops redundant overlapping unselected rings");
    Check(keep[599] == 1, "selected marker is NEVER culled even when overlapped");

    // Standalone play UI hides Playtest banner, keeps objective & notice, hides on gameScreen
    CeEditorUiModel sp{};
    sp.width = 1280.f; sp.height = 720.f;
    sp.playing = true; sp.standalonePlay = true; sp.gameScreen = false;
    std::snprintf(sp.objective, sizeof(sp.objective), "Hold Area: Holding  1.5 / 3 s  (18 m)");
    sp.notice = "Your careers are not changed.";
    sp.noticeAlpha = 1.f;
    CeEditorUiLayout spl{};
    CeEditorUiLay(sp, standIn, nullptr, &spl);
    CeEditorUiShown sps = CeEditorUiWhatShows(sp);
    Check(!sps.banner && sps.notice && spl.banner.w == 0.f, "standalonePlay hides Playtest banner and keeps notice");
    Check(spl.objective.y == spl.margin && spl.notice.y >= spl.objective.y + spl.objective.h + 12.f * spl.scale - 0.01f,
          "standalonePlay places objective at top margin and notice cleanly below it");
    sp.objective[0] = 0;
    CeEditorUiLay(sp, standIn, nullptr, &spl);
    Check(spl.notice.y == spl.margin, "standalonePlay without objective places notice at top margin");
    sp.gameScreen = true;
    sps = CeEditorUiWhatShows(sp);
    Check(!sps.banner && !sps.notice, "standalonePlay hides everything over pause menu or debrief");
}

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <gameDir> <userDir>\n", argv[0]);
        return 2;
    }
    gTestGameDir = argv[1];
    gTestUserDir = argv[2];

    TestO1LookupAndHooks();
    TestCameraTakeover();
    TestAllLevelsCatalog();
    TestMyMissionsApi();
    TestMarkerLodAndStandaloneUi();

    ResetAll();
    GAME.SetCurrentCamera(0, nullptr, true);
    Check(gDestroyedCameras > 0, "editor cameras destroyed cleanly without leaks");
    std::free(gEditorCareer);
    gEditorCareer = nullptr;
    std::printf("editor perf & missions: %u checks, %u failures\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
'''


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path)
    args = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parent = ROOT / 'local-data/ce-editor-perf-missions-tests'
    parent.mkdir(parents=True, exist_ok=True)
    out = args.out or Path(tempfile.mkdtemp(prefix='run-', dir=parent))
    out.mkdir(parents=True, exist_ok=True)

    editor_src = ROOT / 'port/game/ce_editor.cpp'
    ui_src = ROOT / 'port/game/ce_editor_ui.cpp'
    project_src = ROOT / 'port/game/ce_project.cpp'
    storage_src = ROOT / 'port/platform/common/ce_editor_storage.cpp'
    modes_src = ROOT / 'port/game/ce_modes.cpp'

    # Source-level D3D9 batching & state restoration invariants in ce_editor_ui.cpp
    ui_text = ui_src.read_text()
    for needle in (
        'struct CeEditorUiTriBatch',
        'DrawPrimitiveUP(D3DPT_TRIANGLELIST',
        'BeginUntextured2D()',
        'EndUntextured2D()',
        'LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);',
        'LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);',
        'LT.ForceFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);',
        'gMarkerBatch.Flush(dev);',
        'CeEditorUiChooseMarkerLod(',
        'CeEditorUiCullMarkers(',
    ):
        if needle not in ui_text:
            raise ValueError('Missing batched marker rendering invariant in ce_editor_ui.cpp: ' + needle)

    # Extract production editor declarations and lifecycle/missions functions
    source = editor_src.read_text()
    # Guard against Windows FindFirstFileW / FindClose macro hijacking (common.h maps FindClose -> PortFindClose).
    code_only = '\n'.join(l for l in source.splitlines() if not l.lstrip().startswith('//'))
    for banned in ('FindFirstFileW(', 'FindNextFileW(', 'FindClose('):
        if banned in code_only:
            raise ValueError(f'ce_editor.cpp must not call Win32 {banned} directly (use CeEditorLevelInstalledInDir)')
    start = source.index('struct EditorGameAccess : CGame')
    end = source.index(';', source.index('bool EditorTrap(', start)) + 1
    (out / 'editor-declarations.private.inc').write_text(source[start:end] + '\n')

    names = (
        'SamePoint', 'SourceName', 'EditorNote', 'EditorNoticeSettle', 'EditorRefuse', 'Point', 'Vector',
        'EditorBounds', 'EditorStandAbove', 'EditorStartClearance', 'EditorPlayerStartFit', 'EditorPlayerStartSupported',
        'EditorStartRefusal', 'NativePosition', 'EditorPtrHash', 'EditorNameHash', 'EditorInvalidateActorMap',
        'EditorRebuildActorMap', 'EditorSyncActorMap', 'EditorLookupRenderable', 'LiveActor', 'ApplyOne',
        'EditorExit', 'EditorLeave', 'EditorCopyCareerOptions', 'EditorRestoreCareer', 'EditorPrepareReload',
        'EditorReturnToAuthoring', 'EditorApplyDocument', 'PortCeEditorPlaying', 'PortCeEditorResolveQuit',
        'PortCeEditorActive', 'PortCeEditorFilterSave', 'PortCeEditorWorldViewToken', 'PortCeEditorMessage',
        'PortCeEditorMousePixels', 'PortCeEditorSuppressFlightHud', 'PortCeEditorSkipHeavyPasses',
        'PortCeEditorForceLod', 'PortCeEditorLevelInstalled', 'PortCeEditorDrawPosition',
        'EditorEntryFencesOpen', 'EditorAcquireSession', 'PortCeEditorBegin',
        'EditorParseSavedFileSortKey', 'PortCeProjectInspectSaved',
        'PortCeProjectListSaved', 'PortCeProjectPlaySaved', 'PortCeProjectTakeSavedReturn',
        'PortCeProjectSavedMessage', 'PortCeProjectStandaloneActive',
        'PortCeEditorBeginWorld', 'PortCeEditorApplyPlayerStart', 'PortCeEditorObserveWorldObject',
        'PortCeEditorApplyWorldObject', 'PortCeEditorEndWorld', 'EditorParkRefusal', 'PortCeEditorAfterLoad', 'EditorToolEnabled',
        'EditorReachEntry', 'EditorUpdateReach', 'PortCeEditorFrame', 'PortCeEditorKey',
        'PortCeEditorLevelEnd', 'PortCeEditorCancel', 'PortCeEditorTakeReturn', 'PortCeEditorMenuReturn',
    )
    funcs = [definition(source, name) for name in names]
    funcs.sort(key=source.index)
    (out / 'editor-lifecycle.private.inc').write_text('\n'.join(funcs) + '\n')

    driver = out / 'perf_missions_driver.cpp'
    driver.write_text(PERF_DRIVER_CPP)

    compiler = shutil.which('clang++') or shutil.which('g++')
    if not compiler:
        raise SystemExit('A C++ compiler is required.')

    binary = out / 'perf-missions-check'
    cmd = [
        compiler, '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
        '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-variable', '-Wno-unused-function',
        '-I' + str(out), '-I' + str(ROOT / 'port/game'),
        str(driver), str(editor_src), str(ui_src), str(project_src), str(storage_src), str(modes_src),
        '-o', str(binary),
    ]
    built = subprocess.run(cmd, capture_output=True, timeout=90, check=False)
    (out / 'compile.stdout').write_bytes(built.stdout)
    (out / 'compile.stderr').write_bytes(built.stderr)
    if built.returncode != 0:
        sys.stderr.write(built.stderr.decode(errors='replace'))
        print('editor perf & missions: FAIL (compile) |', out)
        return 1

    # Prepare synthetic gameDir with mixed-case Data/Resources containing all 49 1P levels + 777 + 2P 856 + empty 000
    game_dir = out / 'game'
    res_dir = game_dir / 'Data' / 'Resources'
    res_dir.mkdir(parents=True)
    sp_levels = [
        100, 110,
        200, 211, 212, 221, 222, 231, 232,
        300, 311, 312, 321, 322, 331, 332,
        400, 411, 412, 421, 422, 431, 432,
        500, 511, 512, 521, 522, 523, 524,
        600, 611, 612, 621, 622,
        700, 710, 720, 731, 732, 741, 742,
        800,
        201, 901, 902, 903, 904, 905,
        777, 856,
    ]
    for lvl in sp_levels:
        (res_dir / f'{lvl:03d}_res_PC.aya').write_bytes(b'AYA!')
    (res_dir / '000_res_PC.aya').write_bytes(b'')  # empty archive must be ignored

    user_dir = out / 'user'
    user_dir.mkdir(mode=0o700)

    # Run driver: tests empty projects dir (no creation), saves v7 projects, drops corrupt file & skips it, launches My Missions
    env = {k: v for k, v in os.environ.items() if not k.startswith(('BEA_', 'ONSLAUGHT_'))}
    ran = subprocess.run([str(binary), str(game_dir), str(user_dir)], env=env, capture_output=True, timeout=30, check=False)
    (out / 'run.stdout').write_bytes(ran.stdout)
    (out / 'run.stderr').write_bytes(ran.stderr)
    passed = ran.returncode == 0 and (user_dir / 'projects' / 'corrupt-mission.ceproject').is_file()
    if not passed:
        sys.stderr.write(ran.stderr.decode(errors='replace'))
    (out / 'RESULT.private.json').write_text(json.dumps({
        'passed': passed,
        'exit': ran.returncode,
        'stdout': ran.stdout.decode(errors='replace').strip(),
    }, indent=2) + '\n')
    print('editor perf & missions:', 'PASS' if passed else 'FAIL', '|', ran.stdout.decode(errors='replace').strip(), '|', out)
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
