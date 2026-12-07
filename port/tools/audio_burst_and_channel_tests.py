#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Deterministic 48-voice CE mixer burst/DC/limiter stress test and patch 0403 zombie-channel/burst-sort regression test."""
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
COMMON = Path(subprocess.check_output(
    ["git", "rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=ROOT, text=True
).strip()).parent
DEPS = Path(os.environ["BEA_PORT_DATA"]) if os.environ.get("BEA_PORT_DATA") else COMMON / "local-data/port"


def extract_function(text: str, signature_substr: str) -> str:
    idx = text.index(signature_substr)
    start = text.rfind("\n", 0, idx) + 1
    brace = text.index("{", idx)
    depth = 0
    i = brace
    while i < len(text):
        ch = text[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1] + "\n"
        i += 1
    raise ValueError(f"Unbalanced braces for {signature_substr}")


def apply_patches_for_file(src_rel: str, workdir: Path) -> str:
    target = workdir / Path(src_rel).name
    targets = [build.MIRROR_ROOT / f.relative_to(ROOT) for f in build.tracked_sources()]
    idx = build.CaseIndex(targets)
    raw = (ROOT / src_rel).read_bytes().decode("latin1").replace("\r\n", "\n")
    norm = build.normalise(raw, build.MIRROR / Path(src_rel).name, idx, [build.MIRROR])
    target.write_text(norm, encoding="latin1")
    fname = Path(src_rel).name
    for patch in sorted((ROOT / "port/patches").glob("*.patch")):
        ptext = patch.read_bytes().decode("latin1").replace("\r\n", "\n")
        if f"--- a/{fname}\n" not in ptext:
            continue
        out_chunks = []
        keep = False
        for line in ptext.splitlines(True):
            if line.startswith("--- a/"):
                keep = (line == f"--- a/{fname}\n")
            if keep:
                out_chunks.append(line)
        single = workdir / (patch.stem + ".patch")
        single.write_text("".join(out_chunks), encoding="latin1")
        r = subprocess.run(["patch", "-p1", "--fuzz=0", "-s", "-i", str(single)], cwd=workdir, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"patch {patch.name} failed on {fname}: {r.stdout}{r.stderr}")
    return target.read_text(encoding="latin1")


CHANNEL_DRIVER_TEMPLATE = r"""// SPDX-License-Identifier: GPL-3.0-only
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define CE_VERSION "test"
#define TARGET 1
#define PS2 2
#define XBOX 3
#define PROFILE_FN(x) (void)0
#define TRACE(...) (void)0
#define SAFE_RELEASE(p) do { if (p) { (p)->Release(); (p) = nullptr; } } while (0)
#define DSBVOLUME_MAX 0
#define DSBPLAY_LOOPING 1
#define DSBSTATUS_PLAYING 1
#define DS3D_IMMEDIATE 0
#define DS3D_DEFERRED 1
#define IID_IDirectSound3DBuffer 0
#define ST_NOTRACKING 0
#define ST_FOLLOWANDDIE 1
#define ST_FOLLOWDONTDIE 2
#define ST_SETINITIALPOSITION 3
#define TRUE 1
#define FALSE 0

typedef int BOOL;
typedef int SINT;
typedef unsigned DWORD;
typedef long HRESULT;
static inline bool SUCCEEDED(HRESULT hr) { return hr >= 0; }

#include "port/platform/common/portlog.h"

static bool gCeOn = true;
static bool gRecOn = false;
static unsigned gObs[PORT_SESSION_OBSERVATIONS];
static unsigned gLevelSummaries = 0;

bool PortCeLayer() { return gCeOn; }
bool PortRecording() { return gRecOn; }
bool PortCeRecordFeaturesAllowed() { return false; }
void PortSessionObserve(PortSessionObservation which, unsigned amount)
{
	if (which >= 0 && which < PORT_SESSION_OBSERVATIONS) gObs[which] += amount;
}
void PortSessionObserveMax(PortSessionObservation which, unsigned value)
{
	if (which >= 0 && which < PORT_SESSION_OBSERVATIONS && value > gObs[which]) gObs[which] = value;
}
void PortSessionAudioLevelSummary() { ++gLevelSummaries; }

struct CCLIParams { int mSoundRate = 0; } CLIPARAMS;
static bool sPitchVarianceEnabled = false;
static bool sContinuousRate = false;
static bool gFailDuplicate = false;

struct FakeBuf {
	int refs = 1;
	bool playing = false;
	DWORD pos = 0;
	DWORD playCalls = 0;
	void Release() { if (--refs <= 0) delete this; }
	void SetVolume(int) {}
	void SetFrequency(DWORD) {}
	void SetCurrentPosition(DWORD p) { pos = p; }
	void Play(DWORD, DWORD, DWORD) { playing = true; ++playCalls; }
	void Stop() { playing = false; }
	void GetStatus(DWORD *st) { *st = playing ? DSBSTATUS_PLAYING : 0; }
	void QueryInterface(int, void **out) { *out = nullptr; }
};

struct Fake3DBuf {
	int refs = 1;
	void Release() { if (--refs <= 0) delete this; }
	void SetMaxDistance(float, DWORD) {}
	void SetMinDistance(float, DWORD) {}
	void SetPosition(float, float, float, DWORD) {}
	void SetVelocity(float, float, float, DWORD) {}
};

struct FakeDS {
	HRESULT DuplicateSoundBuffer(FakeBuf *, FakeBuf **out)
	{
		if (gFailDuplicate) { *out = nullptr; return -1; }
		*out = new FakeBuf();
		return 0;
	}
};

struct FVector { float X = 0, Y = 0, Z = 0; };
struct CSample { const char *mName = "sfx"; };
struct CPCSample : CSample {
	FakeBuf *mDSBuffer = nullptr;
	int mWavSize = 0;
};
struct OwnerRef { void *ptr = nullptr; void *ToRead() const { return ptr; } };

struct CSoundEvent {
	CSample *mSample = nullptr;
	int mChannel = -1;
	BOOL mPlaying = FALSE;
	BOOL mPaused = FALSE;
	BOOL mLooping = FALSE;
	float mStartPoint = 0.0f;
	float mTime = 0.0f;
	float mEndPoint = -1.0f;
	float mPitchMultiplier = 1.0f;
	int mCurrentVolume = 0;
	int mCurrentAttenuatedVolume = 0;
	int mTrack = ST_NOTRACKING;
	BOOL mIgnoreOwnerPos = FALSE;
	FVector mPos{}, mVelocity{};
	OwnerRef mOwner{};
	CSoundEvent *mNextEvent = nullptr;
	CSoundEvent *mPrevEvent = nullptr;
};

struct CPCSoundManager {
	static constexpr int kMaxCh = 64;
	FakeDS *mDS = nullptr;
	FakeBuf *mDSBuffer[kMaxCh] = {};
	Fake3DBuf *mDS3DBuffer[kMaxCh] = {};
	int mNumChannels = kMaxCh;

	int GetAvailableChannels() const { return mNumChannels; }
	int GetSampleRate() const { return CLIPARAMS.mSoundRate == 1 ? 22050 : (CLIPARAMS.mSoundRate == 2 ? 11025 : 44100); }
	int GetSampleBits() const { return CLIPARAMS.mSoundRate == 2 ? 8 : 16; }
	float GetSampleLength(CSample *s) const { return (float)((CPCSample *)s)->mWavSize / (44100.0f * 2.0f); }
	void UpdateSoundPosition(CSoundEvent *, BOOL) {}
	void StopSound(CSoundEvent *e)
	{
		if (e->mChannel >= 0 && e->mChannel < kMaxCh && mDSBuffer[e->mChannel])
		{
			mDSBuffer[e->mChannel]->Stop();
			SAFE_RELEASE(mDSBuffer[e->mChannel]);
			SAFE_RELEASE(mDS3DBuffer[e->mChannel]);
		}
	}
	void StopSoundEvent(CSoundEvent *e);
	int FindFreeChannel();
	void PlaySound(CSoundEvent *event);
	void UpdateSound(CSoundEvent *event, BOOL first_time = FALSE);
} SOUND;

struct CSoundManager {
	CSoundEvent *mFirstSoundEvent = nullptr;
	CSoundEvent *mSoundEventPool = nullptr;
	BOOL mSoundsFrozen = FALSE;
	int mSoundEvents = 0;

	void StopSoundEvent(CSoundEvent *se)
	{
		if (se->mChannel >= 0)
		{
			SOUND.StopSound(se);
			se->mChannel = -1;
		}
		se->mPlaying = FALSE;
	}
	void DeleteSoundEvent(CSoundEvent *se)
	{
		if (se->mPrevEvent) se->mPrevEvent->mNextEvent = se->mNextEvent;
		else mFirstSoundEvent = se->mNextEvent;
		if (se->mNextEvent) se->mNextEvent->mPrevEvent = se->mPrevEvent;
		se->mPrevEvent = nullptr;
		se->mNextEvent = mSoundEventPool;
		if (mSoundEventPool) mSoundEventPool->mPrevEvent = se;
		mSoundEventPool = se;
	}
	CSoundEvent *GetSoundEvent(BOOL insertattop);
	void SortEventList();
	void KillAllSamples();
} SM;

void CPCSoundManager::StopSoundEvent(CSoundEvent *e) { SM.StopSoundEvent(e); }

int CPCSoundManager::FindFreeChannel()
{
	for (int i = 0; i < mNumChannels; ++i)
	{
		bool used = false;
		for (CSoundEvent *e = SM.mFirstSoundEvent; e; e = e->mNextEvent)
			if (e->mChannel == i) { used = true; break; }
		if (!used) return i;
	}
	return -1;
}

// --- Real patched functions extracted from pcsoundmanager.cpp & SoundManager.cpp ---
__PATCHED_FUNCTIONS__

static void Check(bool cond, const char *msg)
{
	if (!cond) { std::fprintf(stderr, "FAIL %s\n", msg); std::exit(2); }
}

int main()
{
	FakeDS ds;
	SOUND.mDS = &ds;

	std::vector<CSoundEvent> storage(256);
	auto resetPool = [&]() {
		SM.mFirstSoundEvent = nullptr;
		SM.mSoundEventPool = nullptr;
		for (int i = 0; i < 256; ++i)
		{
			storage[i] = CSoundEvent{};
			storage[i].mNextEvent = SM.mSoundEventPool;
			if (SM.mSoundEventPool) SM.mSoundEventPool->mPrevEvent = &storage[i];
			SM.mSoundEventPool = &storage[i];
		}
		for (int i = 0; i < SOUND.kMaxCh; ++i)
		{
			SAFE_RELEASE(SOUND.mDSBuffer[i]);
			SAFE_RELEASE(SOUND.mDS3DBuffer[i]);
		}
		std::memset(gObs, 0, sizeof(gObs));
		gLevelSummaries = 0;
	};

	// 1. mSoundRate == 1 odd mWavSize (6 -> bufBytes = 4 matching patch 0400, NOT 3!)
	resetPool();
	gCeOn = true; gRecOn = false;
	CLIPARAMS.mSoundRate = 1;
	FakeBuf baseBuf; baseBuf.refs = 100;
	CPCSample oddSample; oddSample.mDSBuffer = &baseBuf; oddSample.mWavSize = 6;
	CSoundEvent *ev = SM.GetSoundEvent(FALSE);
	ev->mSample = &oddSample; ev->mChannel = 0; ev->mPlaying = TRUE; ev->mStartPoint = 0.0f; ev->mTime = 0.0f; ev->mEndPoint = -1.0f;
	SOUND.PlaySound(ev);
	Check(ev->mChannel == 0 && ev->mPlaying == TRUE && SOUND.mDSBuffer[0] != nullptr, "odd mWavSize=6 at mSoundRate=1 plays cleanly");
	CLIPARAMS.mSoundRate = 0;

	// 2. PlaySound early exit fromsample >= tosample clears mChannel = -1 and mPlaying = FALSE (no zombie leak!)
	resetPool();
	CPCSample oneSec; oneSec.mDSBuffer = &baseBuf; oneSec.mWavSize = 44100 * 2;
	ev = SM.GetSoundEvent(FALSE);
	ev->mSample = &oneSec; ev->mChannel = 3; ev->mPlaying = TRUE; ev->mStartPoint = 0.5f; ev->mTime = 0.5f;
	SOUND.PlaySound(ev);
	Check(ev->mChannel == -1 && ev->mPlaying == FALSE, "PlaySound fromsample>=tosample clears mChannel and mPlaying");

	// 3. PlaySound empty/null sample clears mChannel = -1 and mPlaying = FALSE
	CPCSample emptySample; emptySample.mDSBuffer = nullptr; emptySample.mWavSize = 0;
	ev->mSample = &emptySample; ev->mChannel = 4; ev->mPlaying = TRUE; ev->mStartPoint = 0.0f; ev->mTime = 0.0f;
	SOUND.PlaySound(ev);
	Check(ev->mChannel == -1 && ev->mPlaying == FALSE, "PlaySound empty sample clears mChannel and mPlaying");

	// 4. PlaySound DuplicateSoundBuffer failure clears mChannel = -1
	gFailDuplicate = true;
	ev->mSample = &oneSec; ev->mChannel = 5; ev->mPlaying = TRUE; ev->mStartPoint = 0.0f; ev->mTime = 0.0f;
	SOUND.PlaySound(ev);
	gFailDuplicate = false;
	Check(ev->mChannel == -1 && SOUND.mDSBuffer[5] == nullptr, "PlaySound DuplicateSoundBuffer failure clears mChannel");

	// 5. PlaySound !mDS clears mChannel = -1
	SOUND.mDS = nullptr;
	ev->mSample = &oneSec; ev->mChannel = 6; ev->mPlaying = TRUE;
	SOUND.PlaySound(ev);
	SOUND.mDS = &ds;
	Check(ev->mChannel == -1, "PlaySound !mDS clears mChannel");

	// 6. UpdateSound with null mDSBuffer[ch] clears mChannel = -1
	ev->mChannel = 7; ev->mPlaying = TRUE;
	SOUND.UpdateSound(ev, FALSE);
	Check(ev->mChannel == -1, "UpdateSound null mDSBuffer clears mChannel");

	// 7. SortEventList >48-voice burst (100 overlapping events) + loud new explosion at tail
	resetPool();
	std::vector<CSoundEvent *> burst;
	for (int i = 0; i < 99; ++i)
	{
		CSoundEvent *e = SM.GetSoundEvent(FALSE);
		e->mSample = &oneSec;
		e->mPlaying = TRUE;
		e->mCurrentAttenuatedVolume = 10 + (i % 40);
		if (i < 48) { e->mChannel = i; SOUND.PlaySound(e); }
		burst.push_back(e);
	}
	CSoundEvent *loud = SM.GetSoundEvent(FALSE);
	loud->mSample = &oneSec;
	loud->mPlaying = TRUE;
	loud->mCurrentAttenuatedVolume = 127;
	loud->mChannel = 48;
	SOUND.PlaySound(loud);
	burst.push_back(loud);

	SM.SortEventList();
	Check(SM.mFirstSoundEvent == loud, "CE SortEventList promotes loud tail explosion to head in 1 tick");
	Check(loud->mChannel >= 0, "loud explosion is NOT evicted on frame 1");
	Check(gObs[PORT_OBS_SOUND_EVENTS_MAX] >= 100, "sound_events_max >= 100 observed");

	SM.KillAllSamples();
	Check(gLevelSummaries == 0, "KillAllSamples does not emit level_exit (avoid cutscene hold spam)");
	for (int i = 0; i < SOUND.kMaxCh; ++i)
		Check(SOUND.mDSBuffer[i] == nullptr, "all 64 channels free after KillAllSamples");
	for (CSoundEvent *e = SM.mFirstSoundEvent; e; )
	{
		CSoundEvent *next = e->mNextEvent;
		if (!e->mPlaying) SM.DeleteSoundEvent(e);
		e = next;
	}
	Check(SM.mFirstSoundEvent == nullptr, "0 leaked CSoundEvents post-burst");

	// 8. Pool exhaustion counter (257th event triggers PORT_OBS_SOUND_POOL_EMPTY)
	resetPool();
	for (int i = 0; i < 256; ++i)
		Check(SM.GetSoundEvent(FALSE) != nullptr, "pool has 256 slots");
	Check(SM.GetSoundEvent(FALSE) == nullptr, "257th event returns NULL");
	Check(gObs[PORT_OBS_SOUND_POOL_EMPTY] == 1, "sound_pool_empty observed");

	// 9. Faithful / PortRecording() parity: SortEventList does single pass
	resetPool();
	gCeOn = false;
	for (int i = 0; i < 60; ++i)
	{
		CSoundEvent *e = SM.GetSoundEvent(FALSE);
		e->mSample = &oneSec; e->mPlaying = TRUE; e->mCurrentAttenuatedVolume = 10;
		if (i < 48) { e->mChannel = i; SOUND.PlaySound(e); }
	}
	CSoundEvent *tailLoud = SM.GetSoundEvent(FALSE);
	tailLoud->mSample = &oneSec; tailLoud->mPlaying = TRUE; tailLoud->mCurrentAttenuatedVolume = 127;
	SM.SortEventList();
	Check(SM.mFirstSoundEvent != tailLoud, "faithful SortEventList keeps retail 1-pass behavior");

	// 10. SortEventList N=6 skip-swap counterexample [-9427,-6977,-3402,-8444,-4498,-3369]
	resetPool();
	gCeOn = true; gRecOn = false;
	SOUND.mNumChannels = 4; // ceTotChannels = 3 < 6 -> triggers ceFullSort
	const int counter6[6] = {-9427, -6977, -3402, -8444, -4498, -3369};
	for (int i = 0; i < 6; ++i)
	{
		CSoundEvent *e = SM.GetSoundEvent(FALSE);
		e->mSample = &oneSec; e->mPlaying = TRUE; e->mCurrentAttenuatedVolume = counter6[i];
	}
	SM.SortEventList();
	{
		const int expect6[6] = {-3369, -3402, -4498, -6977, -8444, -9427};
		CSoundEvent *prev = nullptr;
		int idx = 0;
		for (CSoundEvent *e = SM.mFirstSoundEvent; e; e = e->mNextEvent, ++idx)
		{
			Check(e->mPrevEvent == prev, "N=6 list prev link valid");
			Check(idx < 6 && e->mCurrentAttenuatedVolume == expect6[idx], "N=6 counterexample fully sorted descending");
			prev = e;
		}
		Check(idx == 6, "N=6 list length preserved");
	}
	SOUND.mNumChannels = 64;

	// 11. SortEventList worst-case ascending N=256 [0..255]
	resetPool();
	gCeOn = true; gRecOn = false;
	for (int i = 0; i < 256; ++i)
	{
		CSoundEvent *e = SM.GetSoundEvent(FALSE);
		e->mSample = &oneSec; e->mPlaying = TRUE; e->mCurrentAttenuatedVolume = i;
		if (i < 48) { e->mChannel = i; SOUND.PlaySound(e); }
	}
	SM.SortEventList();
	{
		CSoundEvent *prev = nullptr;
		int idx = 0;
		for (CSoundEvent *e = SM.mFirstSoundEvent; e; e = e->mNextEvent, ++idx)
		{
			Check(e->mPrevEvent == prev, "N=256 list prev link valid");
			Check(idx < 256 && e->mCurrentAttenuatedVolume == 255 - idx, "N=256 ascending fully sorted descending");
			if (idx < 48) Check(e->mChannel >= 0, "N=256 top-48 loudest retain channels");
			else Check(e->mChannel < 0, "N=256 quietest 208 evicted from channels");
			prev = e;
		}
		Check(idx == 256, "N=256 list length preserved");
	}

	std::printf("{\"pass\":true,\"channel_tests\":11}\n");
	return 0;
}
"""


class AudioBurstAndChannelTests(unittest.TestCase):
    def test_48_voice_burst_dc_blocker_limiter_and_faithful_parity(self):
        with tempfile.TemporaryDirectory(prefix="audio-burst-") as td:
            out = Path(td)
            binary = out / "audio_burst_driver"
            cmd = [
                "clang++", "-std=c++17", "-O1", "-g", "-pthread",
                "-DNOMINMAX", "-DINITGUID", "-fms-extensions", "-fno-autolink", "-w",
                '-DCE_VERSION="test"',
                "-I" + str(ROOT),
                "-I" + str(ROOT / "port/d3dx/include"),
                "-I" + str(ROOT / "port/include"),
                "-I" + str(ROOT / "port/include/linux"),
                "-I" + str(DEPS / "dxvk-native/usr/include/dxvk"),
                "-I" + str(DEPS / "prefix-sniper/include"),
                '-DMIXER_SOURCE="' + str(ROOT / "port/dsound/dsound.cpp") + '"',
                str(ROOT / "port/tools/tests/audio_burst_driver.cpp"),
                "-o", str(binary),
            ]
            b = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
            self.assertEqual(b.returncode, 0, f"burst driver build failed:\n{b.stdout}\n{b.stderr}")
            env = {k: v for k, v in os.environ.items() if not k.startswith(("BEA_", "SDL_AUDIO"))}
            r = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30, env=env)
            self.assertEqual(r.returncode, 0, f"burst driver failed:\n{r.stdout}\n{r.stderr}")
            data = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertTrue(data["pass"])
            self.assertGreaterEqual(data["voices_max"], 48)
            self.assertGreater(data["pre_peak_milli"], 1000)
            self.assertLessEqual(data["post_peak_milli"], 945)
            self.assertLessEqual(data["max_abs_pcm"], 30950)
            self.assertLess(data["steady_dc_mean"], 0.02)
            self.assertGreater(data["music_1k_burst"], 10.0)
            self.assertGreater(data["music_1k_burst_snr_db"], 15.0)
            self.assertGreaterEqual(data["recovery_ratio"], 0.85)
            self.assertEqual(data["feed_mallocs"], 1)
            self.assertTrue(data["faithful_bit_identical"])
            print("BURST_METRICS:", json.dumps(data), flush=True)

    def test_patch_0403_zombie_channel_and_burst_sort(self):
        with tempfile.TemporaryDirectory(prefix="audio-chan-") as td:
            out = Path(td)
            pc_text = apply_patches_for_file("src/pcsoundmanager.cpp", out)
            sm_text = apply_patches_for_file("src/SoundManager.cpp", out)
            game_text = apply_patches_for_file("src/game.cpp", out)

            self.assertIn("se->mStartPoint + se->mTime >= stoptime", sm_text)
            self.assertIn("(((s->mWavSize + 3) / 4) * 2)", pc_text)
            self.assertNotIn("PortSessionAudioLevelSummary()", extract_function(sm_text, "void CSoundManager::KillAllSamples()"))
            self.assertIn("PortSessionAudioLevelSummary()", extract_function(game_text, "CGame::RestartLoopRunLevel(SINT aLevel)"))

            funcs = "\n".join([
                extract_function(pc_text, "void CPCSoundManager::PlaySound(CSoundEvent *event)"),
                extract_function(pc_text, "void CPCSoundManager::UpdateSound(CSoundEvent *event, BOOL first_time)"),
                extract_function(sm_text, "CSoundEvent* CSoundManager::GetSoundEvent(BOOL insertattop)"),
                extract_function(sm_text, "void CSoundManager::SortEventList()"),
                extract_function(sm_text, "void CSoundManager::KillAllSamples()"),
            ])
            driver_src = out / "channel_driver.cpp"
            driver_src.write_text(CHANNEL_DRIVER_TEMPLATE.replace("__PATCHED_FUNCTIONS__", funcs))
            binary = out / "channel_driver"
            cmd = [
                "clang++", "-std=c++17", "-O1", "-g", "-pthread", "-w",
                "-I" + str(ROOT), str(driver_src), "-o", str(binary),
            ]
            b = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
            self.assertEqual(b.returncode, 0, f"channel driver build failed:\n{b.stdout}\n{b.stderr}")
            r = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
            self.assertEqual(r.returncode, 0, f"channel driver failed:\n{r.stdout}\n{r.stderr}")
            data = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertTrue(data["pass"])


if __name__ == "__main__":
    unittest.main()
