// SPDX-License-Identifier: GPL-3.0-only
// Deterministic 48-voice burst-explosion + DC-bias + -30 dB music stress test against the real port/dsound/dsound.cpp.
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "port/platform/common/portlog.h"

static bool gCeLayerOn = true;
static bool gDiagEnabled = true;
static unsigned gObsValues[PORT_SESSION_OBSERVATIONS];
static unsigned gMallocCount = 0;
static unsigned gFreeCount = 0;
static std::vector<Sint16> gSubmitted;

bool PortCeLayer() { return gCeLayerOn; }
bool PortSessionEnabled() { return gDiagEnabled; }
void PortSessionLog(PortSessionCategory, bool, const char *, ...) {}
void PortSessionAsset(PortSessionCategory, const char *, const char *, long) {}
void PortSessionMediaActive(PortSessionCategory, const void *, bool) {}
void PortSessionSetFinalMedia(const PortSessionFinalMedia *) {}
void PortSessionSummary() {}
void PortSessionCount(PortSessionCounter) {}
void PortSessionAudioError(const char *) {}
void PortSessionObserve(PortSessionObservation which, unsigned amount)
{
	if (!gDiagEnabled || which < 0 || which >= PORT_SESSION_OBSERVATIONS) return;
	unsigned long long s = (unsigned long long)gObsValues[which] + amount;
	gObsValues[which] = s > 0xffffffffull ? 0xffffffffu : (unsigned)s;
}
void PortSessionObserveMax(PortSessionObservation which, unsigned value)
{
	if (!gDiagEnabled || which < 0 || which >= PORT_SESSION_OBSERVATIONS) return;
	if (value > gObsValues[which]) gObsValues[which] = value;
}

bool PortClockVirtual() { return false; }
unsigned long long PortClockPeekNs() { return 0; }
unsigned long long PortClockFrames() { return 0; }
void PortAudioGuardCheck() {}
void PortCeBugClipPushAudio(const Sint16 *, int) {}

struct SDL_Mutex { int dummy; };
struct SDL_AudioStream { int dummy; };
static SDL_AudioStream gFakeStream;

extern "C" {
SDL_Mutex *SDLCALL SDL_CreateMutex(void) { return new SDL_Mutex{0}; }
void SDLCALL SDL_DestroyMutex(SDL_Mutex *m) { delete m; }
void SDLCALL SDL_LockMutex(SDL_Mutex *) {}
void SDLCALL SDL_UnlockMutex(SDL_Mutex *) {}
bool SDLCALL SDL_InitSubSystem(SDL_InitFlags) { return true; }
void SDLCALL SDL_QuitSubSystem(SDL_InitFlags) {}
SDL_AudioStream *SDLCALL SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec *, SDL_AudioStreamCallback, void *) { return &gFakeStream; }
void SDLCALL SDL_DestroyAudioStream(SDL_AudioStream *) {}
bool SDLCALL SDL_ResumeAudioStreamDevice(SDL_AudioStream *) { return true; }
bool SDLCALL SDL_PutAudioStreamData(SDL_AudioStream *, const void *buf, int len)
{
	const Sint16 *p = static_cast<const Sint16 *>(buf);
	gSubmitted.assign(p, p + len / 2);
	return true;
}
int SDLCALL SDL_GetAudioStreamQueued(SDL_AudioStream *) { return 0; }
bool SDLCALL SDL_ClearAudioStream(SDL_AudioStream *) { return true; }
SDL_AudioDeviceID SDLCALL SDL_GetAudioStreamDevice(SDL_AudioStream *) { return 1; }
const char *SDLCALL SDL_GetAudioDeviceName(SDL_AudioDeviceID) { return "test-device"; }
bool SDLCALL SDL_GetAudioDeviceFormat(SDL_AudioDeviceID, SDL_AudioSpec *spec, int *frames)
{
	if (spec) { spec->format = SDL_AUDIO_F32LE; spec->channels = 8; spec->freq = 44100; }
	if (frames) *frames = 441;
	return true;
}
const char *SDLCALL SDL_GetCurrentAudioDriver(void) { return "test"; }
const char *SDLCALL SDL_GetError(void) { return ""; }
Uint64 SDLCALL SDL_GetTicksNS(void) { return 1000000000ull; }
SDL_TimerID SDLCALL SDL_AddTimer(Uint32, SDL_TimerCallback, void *) { return 1; }
bool SDLCALL SDL_RemoveTimer(SDL_TimerID) { return true; }
const char *SDLCALL SDL_getenv(const char *name) { return std::getenv(name); }
int SDLCALL SDL_strcmp(const char *a, const char *b) { return std::strcmp(a, b); }
void *SDLCALL SDL_malloc(size_t n) { ++gMallocCount; return std::malloc(n); }
void SDLCALL SDL_free(void *p) { if (p) ++gFreeCount; std::free(p); }
}

#include <windows.h>
BOOL SetEvent(HANDLE) { return TRUE; }
#include MIXER_SOURCE

static void Check(bool cond, const char *msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL %s\n", msg);
		std::exit(2);
	}
}

static double GoertzelMag(const std::vector<Sint16> &stereo, size_t startFrame, size_t numFrames, double freqHz, double sampleRate)
{
	const double k = std::round((double)numFrames * freqHz / sampleRate);
	const double w = 2.0 * 3.14159265358979323846 * k / (double)numFrames;
	const double coeff = 2.0 * std::cos(w);
	double s1 = 0.0, s2 = 0.0;
	for (size_t i = 0; i < numFrames; ++i)
	{
		double x = (double)stereo[(startFrame + i) * 2];
		double s0 = x + coeff * s1 - s2;
		s2 = s1;
		s1 = s0;
	}
	double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
	if (power < 0.0) power = 0.0;
	return 2.0 * std::sqrt(power) / (double)numFrames;
}

static IDirectSoundBuffer *CreatePcmBuffer(IDirectSound8 *ds, const std::vector<Sint16> &pcm, DWORD channels, DWORD rate)
{
	WAVEFORMATEX wf{};
	wf.wFormatTag = WAVE_FORMAT_PCM;
	wf.nChannels = (WORD)channels;
	wf.nSamplesPerSec = rate;
	wf.wBitsPerSample = 16;
	wf.nBlockAlign = (WORD)(channels * 2);
	wf.nAvgBytesPerSec = rate * wf.nBlockAlign;
	DSBUFFERDESC d{};
	d.dwSize = sizeof(d);
	d.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_GLOBALFOCUS;
	d.dwBufferBytes = (DWORD)(pcm.size() * sizeof(Sint16));
	d.lpwfxFormat = &wf;
	IDirectSoundBuffer *sb = nullptr;
	Check(SUCCEEDED(ds->CreateSoundBuffer(&d, &sb, nullptr)) && sb != nullptr, "CreateSoundBuffer");
	void *p1 = nullptr, *p2 = nullptr;
	DWORD n1 = 0, n2 = 0;
	Check(SUCCEEDED(sb->Lock(0, d.dwBufferBytes, &p1, &n1, &p2, &n2, 0)), "Lock");
	std::memcpy(p1, pcm.data(), n1);
	Check(SUCCEEDED(sb->Unlock(p1, n1, p2, n2)), "Unlock");
	return sb;
}

int main()
{
	const int kSampleRate = 44100;
	const int kBlock = 441;
	const int kVoices = 48;

	// ---- Part 1: CE Master Bus 48-voice explosion burst + +0.15 DC bias + -30 dB 1 kHz music ----
	gCeLayerOn = true;
	gDiagEnabled = true;
	std::memset(gObsValues, 0, sizeof(gObsValues));
	gMallocCount = 0;
	gFreeCount = 0;

	IDirectSound8 *ds = nullptr;
	Check(SUCCEEDED(DirectSoundCreate8(nullptr, &ds, nullptr)) && ds != nullptr, "DirectSoundCreate8 CE");
	Check(gMixer.ceSoftClip == 1, "CE master bus enabled");

	// 1 kHz music sine at -30 dB (amp = 0.031623 -> ~1036 LSB)
	const int kBufFrames = kSampleRate;
	std::vector<Sint16> musicPcm(kBufFrames * 2);
	for (int i = 0; i < kBufFrames; ++i)
	{
		double s = 0.0316227766 * std::sin(2.0 * 3.14159265358979323846 * 1000.0 * i / kSampleRate);
		Sint16 v = (Sint16)std::lrint(s * 32767.0);
		musicPcm[2 * i] = v;
		musicPcm[2 * i + 1] = v;
	}
	IDirectSoundBuffer *musicBuf = CreatePcmBuffer(ds, musicPcm, 2, kSampleRate);
	Check(SUCCEEDED(musicBuf->Play(0, 0, DSBPLAY_LOOPING)), "play music");

	// 48 concurrent 0 dB low-frequency explosion/weapon voices carrying +0.15 DC bias
	std::vector<IDirectSoundBuffer *> sfxBufs;
	sfxBufs.reserve(kVoices);
	for (int v = 0; v < kVoices; ++v)
	{
		std::vector<Sint16> sfxPcm(kBufFrames);
		double freq = 55.0 + v * 3.17; // 55..204 Hz non-cancelling low-frequency rumble/explosion
		double phase = (v * 0.13);
		for (int i = 0; i < kBufFrames; ++i)
		{
			double s = 0.15 + 0.80 * std::sin(2.0 * 3.14159265358979323846 * freq * i / kSampleRate + phase);
			if (s > 1.0) s = 1.0;
			if (s < -1.0) s = -1.0;
			sfxPcm[i] = (Sint16)std::lrint(s * 32767.0);
		}
		sfxBufs.push_back(CreatePcmBuffer(ds, sfxPcm, 1, kSampleRate));
	}

	std::vector<Sint16> phaseA, phaseB, phaseC;
	// Phase A: 0.2 s music alone (20 blocks of 441 frames = 8820 frames)
	for (int b = 0; b < 20; ++b)
	{
		Feed(nullptr, gMixer.stream, kBlock * 4, kBlock * 4);
		phaseA.insert(phaseA.end(), gSubmitted.begin(), gSubmitted.end());
	}
	// Verify reusable Feed() buffer: 20 callbacks of 441 frames -> exactly 1 SDL_malloc, 0 SDL_free!
	Check(gMallocCount == 1 && gFreeCount == 0, "Feed() reuses feedBuf with zero per-callback heap churn");

	double baseMusic1k = GoertzelMag(phaseA, 2205, 4410, 1000.0, kSampleRate);
	Check(baseMusic1k > 950.0 && baseMusic1k < 1100.0, "baseline -30 dB 1 kHz music amplitude intact");

	// Phase B: start all 48 explosion voices + music for 0.6 s (60 blocks = 26460 frames)
	for (auto *sb : sfxBufs)
		Check(SUCCEEDED(sb->Play(0, 0, DSBPLAY_LOOPING)), "play explosion voice");
	int maxAbsBurst = 0;
	for (int b = 0; b < 60; ++b)
	{
		Feed(nullptr, gMixer.stream, kBlock * 4, kBlock * 4);
		for (Sint16 s : gSubmitted)
		{
			int a = s == -32768 ? 32768 : std::abs((int)s);
			if (a > maxAbsBurst) maxAbsBurst = a;
		}
		phaseB.insert(phaseB.end(), gSubmitted.begin(), gSubmitted.end());
	}
	Check(gMallocCount == 1 && gFreeCount == 0, "still zero per-callback heap churn during 48-voice burst");

	// Steady-state burst window (0.20s..0.60s = frames 8820..26460, after DC-blocker settles)
	double dcSumL = 0.0, dcSumR = 0.0;
	const size_t steadyStart = 8820, steadyLen = 17640;
	for (size_t i = steadyStart; i < steadyStart + steadyLen; ++i)
	{
		dcSumL += (double)phaseB[2 * i] / 32767.0;
		dcSumR += (double)phaseB[2 * i + 1] / 32767.0;
	}
	double dcMean = std::max(std::fabs(dcSumL / (double)steadyLen), std::fabs(dcSumR / (double)steadyLen));
	double burstMusic1k = GoertzelMag(phaseB, steadyStart, steadyLen, 1000.0, kSampleRate);
	double burstNoise900 = GoertzelMag(phaseB, steadyStart, steadyLen, 900.0, kSampleRate);
	double burstNoise1100 = GoertzelMag(phaseB, steadyStart, steadyLen, 1100.0, kSampleRate);
	double burstNoiseFloor = std::max(burstNoise900, burstNoise1100);
	double burstSnrDb = 20.0 * std::log10((burstMusic1k + 1e-6) / (burstNoiseFloor + 1e-6));

	// Phase C: stop all 48 explosion voices, run 0.6 s recovery (60 blocks = 26460 frames)
	for (auto *sb : sfxBufs)
	{
		sb->Stop();
		sb->Release();
	}
	sfxBufs.clear();
	for (int b = 0; b < 60; ++b)
	{
		Feed(nullptr, gMixer.stream, kBlock * 4, kBlock * 4);
		phaseC.insert(phaseC.end(), gSubmitted.begin(), gSubmitted.end());
	}
	// Check recovery in [0.40s..0.50s] (< 0.5 s after burst ends!)
	double recoveredMusic1k = GoertzelMag(phaseC, 17640, 4410, 1000.0, kSampleRate);
	double recoveryRatio = recoveredMusic1k / baseMusic1k;

	Check(maxAbsBurst <= 30950, "post-limiter peak <= 30950 (< -0.5 dBFS, never hits +-32767)");
	Check(dcMean < 0.02, "post-mix steady-state DC offset < 0.02");
	Check(burstMusic1k > 10.0 && burstSnrDb > 15.0, "music 1 kHz tone preserved during 48-voice burst");
	Check(recoveryRatio >= 0.85 && recoveryRatio <= 1.05, "music amplitude recovers < 0.5 s after burst");
	Check(gObsValues[PORT_OBS_MIXER_VOICES_MAX] >= 48, "mixer_voices_max >= 48");
	Check(gObsValues[PORT_OBS_MIXER_PEAK_MILLI] > 1000, "mixer_peak_milli > 1000");
	Check(gObsValues[PORT_OBS_MIXER_POST_PEAK_MILLI] <= 945, "mixer_post_peak_milli <= 945");
	Check(gObsValues[PORT_OBS_MIXER_LIMITED_BLOCKS] > 0, "mixer_limited_blocks > 0");
	Check(gObsValues[PORT_OBS_MIXER_SILENT_BLOCKS] == 0, "mixer_silent_blocks == 0");

	unsigned ceVoicesMax = gObsValues[PORT_OBS_MIXER_VOICES_MAX];
	unsigned cePrePeakMilli = gObsValues[PORT_OBS_MIXER_PEAK_MILLI];
	unsigned cePostPeakMilli = gObsValues[PORT_OBS_MIXER_POST_PEAK_MILLI];
	unsigned ceLimitedBlocks = gObsValues[PORT_OBS_MIXER_LIMITED_BLOCKS];
	unsigned ceDcMilliMax = gObsValues[PORT_OBS_MIXER_DC_MILLI_MAX];
	unsigned ceFeedMallocs = gMallocCount;

	musicBuf->Stop();
	musicBuf->Release();
	ds->Release();
	Check(gMixer.feedBuf == nullptr && gMixer.feedBufFrames == 0, "Mixer::Stop frees feedBuf");

	// ---- Part 2: Non-CE (PortCeLayer() == false) bit-identical verification ----
	gCeLayerOn = false;
	gDiagEnabled = false;
	IDirectSound8 *dsFaithful = nullptr;
	Check(SUCCEEDED(DirectSoundCreate8(nullptr, &dsFaithful, nullptr)) && dsFaithful != nullptr, "DirectSoundCreate8 faithful");
	Check(gMixer.ceSoftClip == 0, "CE master bus disabled when PortCeLayer()==false");

	std::vector<Sint16> testPcm(kBlock * 2);
	for (int i = 0; i < kBlock; ++i)
	{
		// Include DC offset + clipping > 1.0 when summed across 2 voices
		Sint16 v = (Sint16)(22000 + (i % 100) * 50);
		testPcm[2 * i] = v;
		testPcm[2 * i + 1] = (Sint16)(-v);
	}
	IDirectSoundBuffer *f1 = CreatePcmBuffer(dsFaithful, testPcm, 2, kSampleRate);
	IDirectSoundBuffer *f2 = CreatePcmBuffer(dsFaithful, testPcm, 2, kSampleRate);
	Check(SUCCEEDED(f1->Play(0, 0, DSBPLAY_LOOPING)), "play faithful 1");
	Check(SUCCEEDED(f2->Play(0, 0, DSBPLAY_LOOPING)), "play faithful 2");
	Feed(nullptr, gMixer.stream, kBlock * 4, kBlock * 4);
	for (int i = 0; i < kBlock; ++i)
	{
		float sl = ((float)testPcm[2 * i] / 32768.0f) * 2.0f;
		float sr = ((float)testPcm[2 * i + 1] / 32768.0f) * 2.0f;
		sl = sl > 1.0f ? 1.0f : sl < -1.0f ? -1.0f : sl;
		sr = sr > 1.0f ? 1.0f : sr < -1.0f ? -1.0f : sr;
		Sint16 wantL = (Sint16)lrintf(sl * 32767.0f);
		Sint16 wantR = (Sint16)lrintf(sr * 32767.0f);
		Check(gSubmitted[2 * i] == wantL && gSubmitted[2 * i + 1] == wantR, "non-CE path is bit-identical to retail clamp");
	}
	f1->Stop(); f1->Release();
	f2->Stop(); f2->Release();
	dsFaithful->Release();

	std::printf(
		"{\"pass\":true,\"voices_max\":%u,\"pre_peak_milli\":%u,\"post_peak_milli\":%u,"
		"\"max_abs_pcm\":%d,\"limited_blocks\":%u,\"dc_milli_max\":%u,\"steady_dc_mean\":%.6f,"
		"\"music_1k_base\":%.2f,\"music_1k_burst\":%.2f,\"music_1k_burst_snr_db\":%.2f,"
		"\"music_1k_recovered\":%.2f,\"recovery_ratio\":%.4f,\"feed_mallocs\":%u,\"faithful_bit_identical\":true}\n",
		ceVoicesMax, cePrePeakMilli, cePostPeakMilli, maxAbsBurst, ceLimitedBlocks, ceDcMilliMax,
		dcMean, baseMusic1k, burstMusic1k, burstSnrDb, recoveredMusic1k, recoveryRatio, ceFeedMallocs);
	return 0;
}
