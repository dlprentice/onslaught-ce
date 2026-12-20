// SPDX-License-Identifier: GPL-3.0-only
// port/dsound/dsound.cpp: DirectSound 8 for the port, on both targets, mixed through SDL3 audio. It replaces
// port/platform/common/dsound.cpp (the platform's silent form, whose COM shape and QueryInterface rules this keeps).
//
// What the game reads back sets the exactness bar (pcsoundmanager.cpp, PCMusicStream.cpp): GetStatus tells it when a
// one-shot sample has finished, and the music thread refills its 512 KB looping buffer when position notifications
// fire. Both follow the mixing clock here: a buffer's play cursor moves only as the mixer consumes its data, so a
// sample stops, and a notification fires, when that part of the buffer has actually been mixed. The mix itself aims to
// be audibly right, not sample-identical to any Windows driver: windowed-sinc resampling for frequency, DirectSound's volume
// and pan in hundredths of a decibel, and DirectSound 3D's "no virtualization" rendering (the game's method 2):
// distance rolloff between the minimum and maximum distance, muting beyond it for DSBCAPS_MUTE3DATMAXDISTANCE, stereo
// pan from the listener's frame and Doppler from the velocities, with DS3D_DEFERRED settings held until
// CommitDeferredSettings.
//
// Environment: BEA_AUDIO_RECORD=file.wav writes the final mix (44.1 kHz 16-bit stereo); BEA_AUDIO_TRACE=file.txt logs
// every Play (mix time, buffer, format, rate, volume, 3D state, the data's peak and RMS); BEA_AUDIO_CLOCK=timer mixes on
// a 10 ms timer without opening a device (cursors and notifications still advance in real time), which is also the
// fallback when no audio device opens. BEA_AUDIO_MONITOR=1 (record mode, set by the launcher) plays the virtual clock's
// mix on SDL's default device as a write-only monitor: the mix is pushed into a device stream that has no callback and
// is never read back, so nothing the game sees (cursors, GetStatus, notifications, the Bink clock) depends on it.
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>

#include <SDL3/SDL.h>
#include <limits.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include "../platform/common/portlog.h"

#ifndef DSOUND_OBJECT_MALLOC
#define DSOUND_OBJECT_MALLOC malloc
#endif
#ifndef DSOUND_BACKING_CALLOC
#define DSOUND_BACKING_CALLOC calloc
#endif
#ifndef DSOUND_SCRATCH_MALLOC
#define DSOUND_SCRATCH_MALLOC malloc
#endif

unsigned long long PortClockFrames();		// port/platform/common/clock.cpp
bool PortClockVirtual();
unsigned long long PortClockPeekNs();
void PortAudioGuardCheck();			// port/platform/common/audioguard.cpp
bool PortCeLayer() __attribute__((weak));

static int gAudioFocused = 1;

extern "C" void PortAudioSetFocused(int focused)
{
	__atomic_store_n(&gAudioFocused, focused ? 1 : 0, __ATOMIC_RELEASE);
}

namespace
{
template <class T, class... A> T *Make(A... a)
{
	void *mem = DSOUND_OBJECT_MALLOC(sizeof(T));
	return mem ? new (mem) T(a...) : NULL;
}
template <class T> void Destroy(T *p)
{
	if (!p)
		return;
	p->~T();
	free(p);
}

bool Finite3D(float x) { return isfinite(x); }
bool FiniteVec3D(const D3DVECTOR &v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }

bool ValidPcmFormat(const WAVEFORMATEX *w)
{
	if (!w || w->wFormatTag != WAVE_FORMAT_PCM)
		return false;
	if ((w->nChannels != 1 && w->nChannels != 2) || (w->wBitsPerSample != 8 && w->wBitsPerSample != 16))
		return false;
	if (w->nSamplesPerSec == 0)
		return false;
	WORD frameBytes = (WORD)(w->nChannels * (w->wBitsPerSample / 8));
	return w->nBlockAlign == frameBytes;
}

bool SameGuid(REFIID a, const GUID &b) { return memcmp(&a, &b, sizeof(GUID)) == 0; }

const int kRate = 44100;			// the mix's rate; voices are resampled to it
const int kMaxVoices = 256;

struct Buffer;
struct Buffer3D;
struct Listener;
void MediaSnapshot(const Buffer *buffer, const char *operation);

// ---- the mixer: one per process, shared by every IDirectSound8

struct Vec
{
	float x, y, z;
};
Vec Sub(const Vec &a, const Vec &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float Dot(const Vec &a, const Vec &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Cross(const Vec &a, const Vec &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec ToVec(const D3DVECTOR &v) { return {v.x, v.y, v.z}; }

#ifdef CE_VERSION
extern "C" void PortCeBugClipPushAudio(const short *stereoPcm44100, int frames) __attribute__((weak));
#endif

struct Mixer
{
	SDL_Mutex *lock = NULL;
	SDL_AudioStream *stream = NULL;
	SDL_TimerID timer = 0;
	Uint64 timerLast = 0;
	double timerFrac = 0;
	int users = 0;
	Buffer *voices[kMaxVoices];
	int numVoices = 0;
	// Ordinary-session metadata only; the existing mixer mutex protects these fixed counters and list links.
	Buffer *mediaBuffers = NULL;
	unsigned mediaSerial = 0;
	Uint64 musicFrames = 0, filmFrames = 0, bothRoleFrames = 0;
	Uint64 callbackFrames = 0, queueSamples = 0, queueFailures = 0, queueAtMixed = 0;
	unsigned callbackMaxFrames = 0;
	Uint64 streamGeneration = 0, queueGeneration = 0, retiredQueueObservations = 0;
	bool generationExhausted = false;
	bool mediaStreamActive = false; // protected by lock; snapshots never read stream during teardown
	Uint64 feedLastNs = 0;			// patch 0187: when the previous device callback of this stream ran; protected by lock
	unsigned feedLastFrames = 0;
	int queueLastBytes = -1, queueMaxBytes = -1;
	Buffer3D *all3D[1024];			// every live 3D buffer, for CommitDeferredSettings
	int num3D = 0;
	Listener *listener = NULL;
	FILE *wav = NULL;
	bool wavStarted = false;
	Uint32 wavBytes = 0;
	Uint32 wavHeaderAt = 0;
	float *scratch = NULL;
	int scratchFrames = 0;
	Uint64 mixed = 0;				// frames mixed since the first device opened
	bool virt = false;				// BEA_PORT_CLOCK: the mix follows the port's virtual clock (CatchUp)
	Uint64 virtBase = 0;			// the virtual time the mix started at
	Uint64 virtMixedBase = 0;		// cumulative frames already mixed when this device lifetime began
	FILE *trace = NULL;				// BEA_AUDIO_TRACE: one line per Play, for diagnosing a mix
	bool traceStarted = false;
	SDL_AudioStream *monitor = NULL;	// BEA_AUDIO_MONITOR with the virtual clock: the mix, written only, to the device
	bool monitorAudioInit = false;
	bool monitorPlaying = false;
	int ceSoftClip = 0;				// cached PortCeLayer() set on main thread in Start(), read atomically in Mix()
	Sint16 *feedBuf = NULL;			// reusable Feed() output buffer, grown under lock, freed in Stop()
	int feedBufFrames = 0;
	float dcPrevIn[2] = {0.0f, 0.0f};	// CE master bus per-channel ~15 Hz DC-blocking HPF state
	float dcPrevOut[2] = {0.0f, 0.0f};
	float limGain = 1.0f;			// CE master bus stereo-linked peak limiter gain envelope

	void Start();
	void Monitor(const Sint16 *pcm, int frames);
	void Stop();
	void Mix(Sint16 *out, int frames);		// called with lock held
	void CatchUp();
	void CatchUpLocked();		// lock held; sample the clock after acquiring it
	void Record(const Sint16 *pcm, int frames);
	void FinishWav();
};
Mixer gMixer;
bool gSessionAudio;

// ---- BEA_AUDIO_CALLLOG: every call in the retail replay shim's DirectSound log format (the shim's log:
// "D <frame> <seconds> <Call> ..." with 8-hex pointers and 3D values in thousandths), so the port's log and retail's
// diff after both pass through C's dsnorm.py. Frames are the port's Presents (PortClockFrames, 1/30 s each under the
// virtual clock).
FILE *gCallLog;
bool gCallLogChecked;
SDL_Mutex *gCallLock;

void CallLog(const char *fmt, ...)
{
	if (!gCallLogChecked)
	{
		gCallLogChecked = true;
		const char *path = SDL_getenv("BEA_AUDIO_CALLLOG");
		if (path && path[0])
		{
			gCallLog = fopen(path, "w");
			gCallLock = SDL_CreateMutex();
		}
	}
	if (!gCallLog)
		return;
	SDL_LockMutex(gCallLock);
	unsigned long long frames = PortClockFrames();
	double t = frames / 30.0;
	// once per Present: the virtual time the mix follows (on the shim clock, peek / dt - Presents = spin escapes)
	static unsigned long long lastClockFrame = ~0ull;
	if (frames != lastClockFrame)
	{
		lastClockFrame = frames;
		unsigned long long ns = PortClockPeekNs();
		fprintf(gCallLog, "D %llu %d.%03d port.Clock peek_us=%llu\n", frames, (int)t, (int)((t - (int)t) * 1000.0), ns / 1000);
	}
	fprintf(gCallLog, "D %llu %d.%03d ", frames, (int)t, (int)((t - (int)t) * 1000.0));
	va_list a;
	va_start(a, fmt);
	vfprintf(gCallLog, fmt, a);
	va_end(a);
	fputc('\n', gCallLog);
	fflush(gCallLog);
	SDL_UnlockMutex(gCallLock);
}
inline unsigned long P(const void *p) { return (unsigned long)(uintptr_t)p; }
inline int F(float f)
{
	if (!isfinite(f))
		return 0;
	double scaled = (double)f * 1000.0 + (f < 0 ? -0.5 : 0.5);
	return scaled <= (double)INT_MIN ? INT_MIN : scaled >= (double)INT_MAX ? INT_MAX : (int)scaled;
}

// ---- buffers

// A buffer's sample memory, shared by DuplicateSoundBuffer and freed with its last user.
struct Data
{
	LONG refs;
	DWORD bytes;
	unsigned char *bytesPtr;
};

struct Params3D
{
	DS3DBUFFER now, pending;
	bool dirty = false;
};

struct NotifyIface final : public IDirectSoundNotify
{
	Buffer *owner;
	explicit NotifyIface(Buffer *b) : owner(b) {}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, LPVOID *o) override;
	ULONG STDMETHODCALLTYPE AddRef() override;
	ULONG STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE SetNotificationPositions(DWORD n, LPCDSBPOSITIONNOTIFY p) override;
};

struct Buffer final : public IDirectSoundBuffer8
{
	LONG refs = 1;
	DWORD flags;
	Data *data;
	WAVEFORMATEX format;
	LONG volume = 0;
	LONG pan = 0;
	DWORD frequency;
	bool playing = false, looping = false;
	Buffer *mediaNext = NULL;
	bool mediaRegistered = false;
	unsigned mediaSerial = 0;
	int mediaKind = -1; // set by the actual music/Bink owner, never inferred from format or buffer size
	double cursor = 0;			// play position in frames of the buffer's format
	// Patch 0187, ordinary-session observation of a music-tagged looping buffer only: whether each of its two halves holds data
	// written since the cursor last entered it (0 consumed, 1 fresh, 2 unknown: since the buffer stopped, or not entered yet since
	// it started), and the mixer's frame count (plus one, 0 = none) at the latest position notification. The cursor entering a half
	// that was not refilled replays old data; refilling a half that still holds data not yet entered overwrites it. Atomic bytes:
	// the music worker unlocks while the mixer notifies. Counts only; nothing here reads a clock or changes what the game sees.
	unsigned char halfFresh[2] = {2, 2};
	unsigned cursorBytes = 0;		// the cursor as the mixer last left it, for the worker's writes to see which half is being played
	Uint64 lastNotifyMixed = 0;
	DSBPOSITIONNOTIFY notes[32];
	DWORD numNotes = 0;
	Buffer3D *b3d = NULL;
	Listener *listener = NULL;
	NotifyIface notify;
	float lastGain[2] = {0, 0};	// the previous mix's gains, ramped to avoid clicks

	Buffer(LPCDSBUFFERDESC d, Data *shared, bool adopt = false) : notify(this)
	{
		flags = d->dwFlags;
		memset(&format, 0, sizeof(format));
		if (d->lpwfxFormat)
			memcpy(&format, d->lpwfxFormat, sizeof(PCMWAVEFORMAT));
		else
		{
			format.wFormatTag = WAVE_FORMAT_PCM;
			format.nChannels = 2;
			format.nSamplesPerSec = 22050;
			format.wBitsPerSample = 16;
			format.nBlockAlign = 4;
			format.nAvgBytesPerSec = 88200;
		}
		if (!format.nBlockAlign)
			format.nBlockAlign = (WORD)(format.nChannels * format.wBitsPerSample / 8);
		frequency = format.nSamplesPerSec;
		if (shared)
		{
			data = shared;
			if (!adopt)
				__atomic_add_fetch(&data->refs, 1, __ATOMIC_ACQ_REL);
		}
		else
		{
			data = (Data *)DSOUND_OBJECT_MALLOC(sizeof(Data));
			if (data)
			{
				data->refs = 1;
				// rounded up to whole frames, as Wine's DirectSound does (retail's log: a 242,509-byte voice locks as 242,510)
				DWORD align = Align();
				DWORD rounded = (flags & DSBCAPS_PRIMARYBUFFER) ? 0 : (d->dwBufferBytes + align - 1) / align * align;
				data->bytesPtr = rounded ? (unsigned char *)DSOUND_BACKING_CALLOC(1, rounded) : NULL;
				data->bytes = (rounded && !data->bytesPtr) ? 0 : rounded;
			}
		}
		if (gSessionAudio)
		{
			SDL_LockMutex(gMixer.lock);
			if (gMixer.mediaSerial != ~0u) mediaSerial = ++gMixer.mediaSerial; // zero means serial exhausted
			mediaNext = gMixer.mediaBuffers;
			gMixer.mediaBuffers = this;
			mediaRegistered = true;
			SDL_UnlockMutex(gMixer.lock);
		}
	}
	static HRESULT CreateTransactional(LPCDSBUFFERDESC d, Data *shared, Buffer **out)
	{
		*out = NULL;
		Data *useData = shared;
		bool adopt = false;
		if (!shared)
		{
			DWORD align = 4;
			if (d->lpwfxFormat && d->lpwfxFormat->nBlockAlign)
				align = d->lpwfxFormat->nBlockAlign;
			DWORD bytes = (d->dwFlags & DSBCAPS_PRIMARYBUFFER) ? 0
						  : (d->dwBufferBytes + align - 1) / align * align;
			unsigned char *backing = bytes ? (unsigned char *)DSOUND_BACKING_CALLOC(1, bytes) : NULL;
			if (bytes && !backing)
				return DSERR_OUTOFMEMORY;
			useData = (Data *)DSOUND_OBJECT_MALLOC(sizeof(Data));
			if (!useData)
			{
				free(backing);
				return DSERR_OUTOFMEMORY;
			}
			useData->refs = 1;
			useData->bytes = bytes;
			useData->bytesPtr = backing;
			adopt = true;
		}
		void *mem = DSOUND_OBJECT_MALLOC(sizeof(Buffer));
		if (!mem)
		{
			if (adopt)
			{
				free(useData->bytesPtr);
				free(useData);
			}
			return DSERR_OUTOFMEMORY;
		}
		*out = new (mem) Buffer(d, useData, adopt);
		return DS_OK;
	}
	~Buffer();

	DWORD Bytes() const { return (data && (!data->bytes || data->bytesPtr)) ? data->bytes : 0; }
	DWORD Align() const { return format.nBlockAlign ? format.nBlockAlign : 1; }
	DWORD Frames() const { return format.nBlockAlign ? Bytes() / format.nBlockAlign : 0; }

	// Sample c of frame f, as a float in [-1, 1).
	float Sample(DWORD f, int c) const
	{
		const unsigned char *p = data->bytesPtr + (size_t)f * (size_t)format.nBlockAlign;
		if (format.wBitsPerSample == 8)
			return ((int)p[c] - 128) * (1.0f / 128.0f);
		return (Sint16)(p[2 * c] | p[2 * c + 1] << 8) * (1.0f / 32768.0f);
	}

	// Patch 0187, lock held: the cursor went from byte `from` to byte `to` (wrapped: past the end of the buffer). Passing the middle enters
	// the second half and wrapping enters the first. A half that is entered is consumed; one that was already consumed was not refilled
	// since it was last entered. (The game's notifications are at the end of each half, so they are not the entries.)
	void ObserveCrossing(double from, double to, bool wrapped)
	{
		double half = (double)(Bytes() / 2);
		if (half <= 0) return;
		bool second = wrapped ? (half >= from || half < to) : (half >= from && half < to);
		for (int h = 1; h >= 0; --h)
		{
			if (h == 1 ? !second : !wrapped) continue;
			if (__atomic_exchange_n(&halfFresh[h], (unsigned char)0, __ATOMIC_RELAXED) == 0)
				PortSessionObserve(PORT_OBS_MUSIC_STALE_HALVES);
		}
	}

	// Patch 0187, called by the music worker after it wrote [p1, p1+n1) and [p2, p2+n2): each half that was written whole is fresh
	// for the next time the cursor enters it; one that already was fresh was never entered, so its data is lost. A half the cursor is
	// in now is being played, so what is written into it reaches this lap and is consumed, not fresh.
	void ObserveWrite(const void *p1, DWORD n1, const void *p2, DWORD n2)
	{
		DWORD bytes = Bytes(), half = bytes / 2;
		const unsigned char *base = data->bytesPtr;
		if (!half || !base) return;
		const int playingHalf = __atomic_load_n(&cursorBytes, __ATOMIC_RELAXED) >= half ? 1 : 0;
		auto mark = [&](const void *p, DWORD n) {
			const unsigned char *q = (const unsigned char *)p;
			if (!q || q < base || q >= base + bytes) return;
			DWORD begin = (DWORD)(q - base), end = begin + n;
			for (int h = 0; h < 2; ++h)
				if (begin <= h * half && end >= (h + 1) * half)
					if (__atomic_exchange_n(&halfFresh[h], (unsigned char)(h == playingHalf ? 0 : 1), __ATOMIC_RELAXED) == 1)
						PortSessionObserve(PORT_OBS_MUSIC_OVERWRITTEN_HALVES);
		};
		mark(p1, n1);
		mark(p2, n2);
	}

	// Fires the notifications whose offsets the cursor passed from one frame position to another. Lock held.
	void Notify(double fromFrame, double toFrame, bool wrapped)
	{
		double from = fromFrame * format.nBlockAlign, to = toFrame * format.nBlockAlign;
		if (gSessionAudio && mediaKind == PORT_SESSION_MUSIC)
		{
			__atomic_store_n(&cursorBytes, (unsigned)to, __ATOMIC_RELAXED);
			ObserveCrossing(from, to, wrapped);
		}
		for (DWORD i = 0; i < numNotes; i++)
		{
			DWORD off = notes[i].dwOffset;
			if (off == (DWORD)DSBPN_OFFSETSTOP || !notes[i].hEventNotify)
				continue;
			double o = off;
			bool passed = wrapped ? (o >= from || o < to) : (o >= from && o < to);
			if (passed)
			{
				if (gSessionAudio && mediaKind == PORT_SESSION_MUSIC)
					lastNotifyMixed = gMixer.mixed + 1;		// patch 0187: when, in mixed frames, for the refill's age
				SetEvent(notes[i].hEventNotify);
			}
		}
	}

	void Halt()		// lock held
	{
		playing = false;
		if (gSessionAudio && mediaKind == PORT_SESSION_MUSIC)
			halfFresh[0] = halfFresh[1] = 2;		// patch 0187: what is written while it is stopped is not an overwrite
		for (int i = 0; i < gMixer.numVoices; i++)
			if (gMixer.voices[i] == this)
			{
				gMixer.voices[i] = gMixer.voices[--gMixer.numVoices];
				break;
			}
		for (DWORD i = 0; i < numNotes; i++)
			if (notes[i].dwOffset == (DWORD)DSBPN_OFFSETSTOP && notes[i].hEventNotify)
				SetEvent(notes[i].hEventNotify);
	}

	void Gains(float out[2], double *step);		// lock held
	void TracePlay();							// lock held

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID *out) override;
	ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)__atomic_add_fetch(&refs, 1, __ATOMIC_ACQ_REL); }
	ULONG ReleaseQuiet()			// a 3D, listener or notify interface's release (retail's log does not see those)
	{
		gMixer.CatchUp();
		LONG r = __atomic_sub_fetch(&refs, 1, __ATOMIC_ACQ_REL);
		if (!r)
			Destroy(this);
		return (ULONG)r;
	}
	ULONG STDMETHODCALLTYPE Release() override
	{
		CallLog("Release obj=%08lX refs=%u", P(this), (unsigned)(refs - 1));
		return ReleaseQuiet();
	}
	HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS c) override
	{
		c->dwFlags = flags;
		c->dwBufferBytes = Bytes();
		c->dwUnlockTransferRate = 0;
		c->dwPlayCpuOverhead = 0;
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD play, LPDWORD write) override
	{
		gMixer.CatchUp();
		SDL_LockMutex(gMixer.lock);
		DWORD p = (DWORD)cursor * format.nBlockAlign;
		SDL_UnlockMutex(gMixer.lock);
		if (play)
			*play = p;
		if (write)	// DirectSound keeps the write cursor a little ahead of the play cursor: here one 10 ms mix
			*write = Bytes() ? (p + format.nAvgBytesPerSec / 100 / format.nBlockAlign * format.nBlockAlign) % Bytes() : 0;
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX f, DWORD size, LPDWORD written) override
	{
		DWORD n = size < sizeof(format) ? size : sizeof(format);
		if (f)
			memcpy(f, &format, n);
		if (written)
			*written = sizeof(format);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetVolume(LPLONG v) override { *v = volume; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetPan(LPLONG p) override { *p = pan; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD f) override { *f = frequency; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD s) override
	{
		gMixer.CatchUp();
		SDL_LockMutex(gMixer.lock);
		*s = (playing ? DSBSTATUS_PLAYING : 0) | (playing && looping ? DSBSTATUS_LOOPING : 0);
		SDL_UnlockMutex(gMixer.lock);
		CallLog("GetStatus obj=%08lX status=%lx hr=0", P(this), (unsigned long)*s);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND, LPCDSBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
	HRESULT STDMETHODCALLTYPE Lock(DWORD off, DWORD n, LPVOID *p1, LPDWORD n1, LPVOID *p2, LPDWORD n2, DWORD lockFlags) override
	{
		gMixer.CatchUp();
		if (p1)
			*p1 = NULL;
		if (n1)
			*n1 = 0;
		if (p2)
			*p2 = NULL;
		if (n2)
			*n2 = 0;
		if (!p1 || !n1)
			return DSERR_INVALIDPARAM;
		DWORD bytes = Bytes();
		if (!bytes || !data || !data->bytesPtr)
		{
			CallLog("Lock obj=%08lX offset=%lu bytes=%lu flags=%lx got=0/0 hr=%lx", P(this), (unsigned long)off, (unsigned long)n,
					(unsigned long)lockFlags, (unsigned long)DSERR_INVALIDCALL);
			return DSERR_INVALIDCALL;
		}
		DWORD reqOff = off, reqN = n;
		if (lockFlags & DSBLOCK_ENTIREBUFFER)
		{
			off = 0;
			n = bytes;
		}
		if (lockFlags & DSBLOCK_FROMWRITECURSOR)
			GetCurrentPosition(NULL, &off);
		off %= bytes;
		if (n > bytes)
			n = bytes;
		DWORD first = bytes - off < n ? bytes - off : n;
		*p1 = data->bytesPtr + off;
		*n1 = first;
		if (p2)
			*p2 = first < n ? data->bytesPtr : NULL;
		if (n2)
			*n2 = n - first;
		CallLog("Lock obj=%08lX offset=%lu bytes=%lu flags=%lx got=%lu/%lu hr=0", P(this), (unsigned long)reqOff, (unsigned long)reqN,
				(unsigned long)lockFlags, (unsigned long)first, (unsigned long)(n - first));
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Play(DWORD, DWORD priority, DWORD playFlags) override
	{
		gMixer.CatchUp();
		if (gCallLog || !gCallLogChecked)
		{
			// as retail's log: FNV-1a over the whole buffer, the peak sample, and the cursors before playing
			unsigned h = 2166136261u;
			int peak = 0;
			DWORD bytes = Bytes();
			for (DWORD i = 0; i < bytes; i++)
				h = (h ^ data->bytesPtr[i]) * 16777619u;
			if (format.wBitsPerSample == 16)
				for (DWORD i = 0; i + 1 < bytes; i += 2)
				{
					int v = (short)(data->bytesPtr[i] | data->bytesPtr[i + 1] << 8);
					peak = v < 0 && -v > peak ? -v : v > peak ? v : peak;
				}
			DWORD cp = 0, cw = 0;
			GetCurrentPosition(&cp, &cw);
			CallLog("Play obj=%08lX priority=%lu flags=%lx fnv32=%08x peak=%d hashed=%d bytes=%lu cursor=%lu/%lu hr=0", P(this),
					(unsigned long)priority, (unsigned long)playFlags, h, peak, bytes ? 1 : 0, (unsigned long)bytes,
					(unsigned long)cp, (unsigned long)cw);
		}
		bool secondMusicVoice = false;
		SDL_LockMutex(gMixer.lock);
		looping = (playFlags & DSBPLAY_LOOPING) != 0;
		if (!playing && Bytes() && !(flags & DSBCAPS_PRIMARYBUFFER) && gMixer.numVoices < kMaxVoices)
		{
			if (gMixer.trace)
				TracePlay();
			playing = true;
			lastGain[0] = lastGain[1] = -1;		// start at the target gain, without a ramp
			gMixer.voices[gMixer.numVoices++] = this;
			if (gSessionAudio && mediaKind == PORT_SESSION_MUSIC)
			{
				// Patch 0187: a new play begins a new epoch of the half observation, and counts the music voices.
				int current = Bytes() && (DWORD)cursor * format.nBlockAlign >= Bytes() / 2 ? 1 : 0;
				halfFresh[current] = 0;
				halfFresh[1 - current] = 2;
				cursorBytes = (unsigned)cursor * format.nBlockAlign;
				lastNotifyMixed = 0;
				unsigned music = 0;
				for (int i = 0; i < gMixer.numVoices; i++)
					if (gMixer.voices[i]->mediaKind == PORT_SESSION_MUSIC) ++music;
				PortSessionObserve(PORT_OBS_MUSIC_VOICE_STARTS);
				PortSessionObserveMax(PORT_OBS_MUSIC_VOICES_MAX, music);
				secondMusicVoice = music > 1;
			}
		}
		else if (!playing && Bytes() && !(flags & DSBCAPS_PRIMARYBUFFER) && gMixer.numVoices >= kMaxVoices && gSessionAudio)
			PortSessionObserve(PORT_OBS_DSOUND_PLAY_DROPPED);
		SDL_UnlockMutex(gMixer.lock);
		MediaSnapshot(this, "play");
		if (secondMusicVoice)
		{
			// Once per process: a second music voice while one plays is the double start (the 0.1.10 defect). Outside the lock.
			static unsigned char sLogged;
			if (!__atomic_test_and_set(&sLogged, __ATOMIC_RELAXED))
				PortSessionLog(PORT_SESSION_MUSIC, true, "a second music-tagged buffer started while another plays "
					"(see music_voices_max; not audible-content proof)");
		}
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD p) override
	{
		gMixer.CatchUp();
		CallLog("SetCurrentPosition obj=%08lX position=%lu hr=0", P(this), (unsigned long)p);
		SDL_LockMutex(gMixer.lock);
		cursor = Bytes() ? (double)((p % Bytes()) / format.nBlockAlign) : 0;
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX f) override
	{
		// The primary buffer's format: the mix stays at 44.1 kHz stereo and SDL converts for the device.
		if (!(flags & DSBCAPS_PRIMARYBUFFER))
			return DSERR_INVALIDCALL;
		if (!ValidPcmFormat(f))
			return DSERR_INVALIDPARAM;
		SDL_LockMutex(gMixer.lock);
		memcpy(&format, f, sizeof(PCMWAVEFORMAT));
		frequency = format.nSamplesPerSec;
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetVolume(LONG v) override
	{
		gMixer.CatchUp();
		bool bad = v < DSBVOLUME_MIN || v > DSBVOLUME_MAX;
		CallLog("SetVolume obj=%08lX volume=%ld hr=%lx", P(this), (long)v, bad ? (unsigned long)DSERR_INVALIDPARAM : 0UL);
		if (bad)
			return DSERR_INVALIDPARAM;
		SDL_LockMutex(gMixer.lock);
		volume = v;
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetPan(LONG p) override
	{
		gMixer.CatchUp();
		bool bad = p < DSBPAN_LEFT || p > DSBPAN_RIGHT;
		CallLog("SetPan obj=%08lX pan=%ld hr=%lx", P(this), (long)p, bad ? (unsigned long)DSERR_INVALIDPARAM : 0UL);
		if (bad)
			return DSERR_INVALIDPARAM;
		SDL_LockMutex(gMixer.lock);
		pan = p;
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetFrequency(DWORD f) override
	{
		gMixer.CatchUp();
		bool bad = f != DSBFREQUENCY_ORIGINAL && (f < DSBFREQUENCY_MIN || f > DSBFREQUENCY_MAX);
		CallLog("SetFrequency obj=%08lX frequency=%lu hr=%lx", P(this), (unsigned long)f, bad ? (unsigned long)DSERR_INVALIDPARAM : 0UL);
		if (bad)
			return DSERR_INVALIDPARAM;
		SDL_LockMutex(gMixer.lock);
		frequency = f ? f : format.nSamplesPerSec;
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Stop() override
	{
		gMixer.CatchUp();
		CallLog("Stop obj=%08lX hr=0", P(this));
		SDL_LockMutex(gMixer.lock);
		if (playing)
			Halt();
		SDL_UnlockMutex(gMixer.lock);
		MediaSnapshot(this, "stop");
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Unlock(LPVOID p1, DWORD n1, LPVOID p2, DWORD n2) override
	{
		gMixer.CatchUp();
		if (gSessionAudio && mediaKind == PORT_SESSION_MUSIC)
			ObserveWrite(p1, n1, p2, n2);
		// DirectSound rejects an unlock larger than the buffer (the game unlocks its samples with twice their size and
		// gets this error in retail too; the data is written either way)
		HRESULT hr = (n1 > Bytes() || n2 > Bytes()) ? DSERR_INVALIDPARAM : DS_OK;
		CallLog("Unlock obj=%08lX n1=%lu n2=%lu hr=%lx", P(this), (unsigned long)n1, (unsigned long)n2, (unsigned long)hr);
		return hr;
	}
	HRESULT STDMETHODCALLTYPE Restore() override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE SetFX(DWORD, LPDSEFFECTDESC, LPDWORD) override { return DSERR_CONTROLUNAVAIL; }
	HRESULT STDMETHODCALLTYPE AcquireResources(DWORD, DWORD, LPDWORD) override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetObjectInPath(REFGUID, DWORD, REFGUID, LPVOID *) override { return DSERR_CONTROLUNAVAIL; }
};

// A 3D buffer, listener or notify interface lives as long as its buffer and forwards its references to it.
struct Buffer3D final : public IDirectSound3DBuffer
{
	Buffer *owner;
	Params3D p;
	explicit Buffer3D(Buffer *b) : owner(b)
	{
		DS3DBUFFER &d = p.now;
		memset(&d, 0, sizeof(d));
		d.dwSize = sizeof(d);
		d.dwInsideConeAngle = d.dwOutsideConeAngle = DS3D_DEFAULTCONEANGLE;
		d.flMinDistance = DS3D_DEFAULTMINDISTANCE;
		d.flMaxDistance = DS3D_DEFAULTMAXDISTANCE;
		d.dwMode = DS3DMODE_NORMAL;
		p.pending = d;
		SDL_LockMutex(gMixer.lock);
		if (gMixer.num3D < 1024)
			gMixer.all3D[gMixer.num3D++] = this;
		SDL_UnlockMutex(gMixer.lock);
	}
	~Buffer3D()
	{
		SDL_LockMutex(gMixer.lock);
		for (int i = 0; i < gMixer.num3D; i++)
			if (gMixer.all3D[i] == this)
			{
				gMixer.all3D[i] = gMixer.all3D[--gMixer.num3D];
				break;
			}
		SDL_UnlockMutex(gMixer.lock);
	}
	// Applies a change now or keeps it for CommitDeferredSettings.
	template <class F> HRESULT Change(DWORD apply, F f)
	{
		gMixer.CatchUp();
		SDL_LockMutex(gMixer.lock);
		f(p.pending);
		if (apply == DS3D_DEFERRED)
			p.dirty = true;
		else
		{
			f(p.now);
		}
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, LPVOID *o) override { return owner->QueryInterface(r, o); }
	ULONG STDMETHODCALLTYPE AddRef() override { return owner->AddRef(); }
	ULONG STDMETHODCALLTYPE Release() override { return owner->ReleaseQuiet(); }
	HRESULT STDMETHODCALLTYPE GetAllParameters(LPDS3DBUFFER o) override { if (!o) return DSERR_INVALIDPARAM; *o = p.pending; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetConeAngles(LPDWORD a, LPDWORD b) override { if (!a || !b) return DSERR_INVALIDPARAM; *a = p.pending.dwInsideConeAngle; *b = p.pending.dwOutsideConeAngle; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetConeOrientation(D3DVECTOR *v) override { if (!v) return DSERR_INVALIDPARAM; *v = p.pending.vConeOrientation; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetConeOutsideVolume(LPLONG v) override { if (!v) return DSERR_INVALIDPARAM; *v = p.pending.lConeOutsideVolume; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetMaxDistance(D3DVALUE *v) override { if (!v) return DSERR_INVALIDPARAM; *v = p.pending.flMaxDistance; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetMinDistance(D3DVALUE *v) override { if (!v) return DSERR_INVALIDPARAM; *v = p.pending.flMinDistance; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetMode(LPDWORD m) override { if (!m) return DSERR_INVALIDPARAM; *m = p.pending.dwMode; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetPosition(D3DVECTOR *v) override { if (!v) return DSERR_INVALIDPARAM; *v = p.pending.vPosition; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetVelocity(D3DVECTOR *v) override { if (!v) return DSERR_INVALIDPARAM; *v = p.pending.vVelocity; return DS_OK; }
	HRESULT STDMETHODCALLTYPE SetAllParameters(LPCDS3DBUFFER n, DWORD a) override
	{
		gMixer.CatchUp();
		if (!n || !FiniteVec3D(n->vPosition) || !FiniteVec3D(n->vVelocity) || !FiniteVec3D(n->vConeOrientation) ||
			!Finite3D(n->flMinDistance) || !Finite3D(n->flMaxDistance) || n->flMinDistance <= 0.0f ||
			n->flMaxDistance <= 0.0f || n->flMaxDistance < n->flMinDistance ||
			n->dwInsideConeAngle > 360 || n->dwOutsideConeAngle > 360 || n->dwInsideConeAngle > n->dwOutsideConeAngle ||
			n->lConeOutsideVolume < DSBVOLUME_MIN || n->lConeOutsideVolume > DSBVOLUME_MAX ||
			(n->dwMode != DS3DMODE_NORMAL && n->dwMode != DS3DMODE_HEADRELATIVE && n->dwMode != DS3DMODE_DISABLE))
			return DSERR_INVALIDPARAM;
		CallLog("port.3D.SetAllParameters obj=%08lX pos=%d,%d,%d vel=%d,%d,%d cone=%lu,%lu orient=%d,%d,%d outvol=%ld min=%d max=%d mode=%lu "
				"apply=%lu hr=0", P(this), F(n->vPosition.x), F(n->vPosition.y), F(n->vPosition.z), F(n->vVelocity.x),
				F(n->vVelocity.y), F(n->vVelocity.z), (unsigned long)n->dwInsideConeAngle, (unsigned long)n->dwOutsideConeAngle,
				F(n->vConeOrientation.x), F(n->vConeOrientation.y), F(n->vConeOrientation.z), (long)n->lConeOutsideVolume,
				F(n->flMinDistance), F(n->flMaxDistance), (unsigned long)n->dwMode, (unsigned long)a);
		DS3DBUFFER v = *n;
		v.dwSize = sizeof(v);
		return Change(a, [&](DS3DBUFFER &d) { d = v; });
	}
	HRESULT STDMETHODCALLTYPE SetConeAngles(DWORD i, DWORD o, DWORD a) override
	{
		if (i > 360 || o > 360 || i > o)
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DBUFFER &d) { d.dwInsideConeAngle = i; d.dwOutsideConeAngle = o; });
	}
	HRESULT STDMETHODCALLTYPE SetConeOrientation(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) override
	{
		if (!Finite3D(x) || !Finite3D(y) || !Finite3D(z))
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DBUFFER &d) { d.vConeOrientation.x = x; d.vConeOrientation.y = y; d.vConeOrientation.z = z; });
	}
	HRESULT STDMETHODCALLTYPE SetConeOutsideVolume(LONG v, DWORD a) override
	{
		if (v < DSBVOLUME_MIN || v > DSBVOLUME_MAX)
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DBUFFER &d) { d.lConeOutsideVolume = v; });
	}
	HRESULT STDMETHODCALLTYPE SetMaxDistance(D3DVALUE v, DWORD a) override
	{
		if (!Finite3D(v) || v <= 0.0f)
			return DSERR_INVALIDPARAM;
		CallLog("3D.SetMaxDistance obj=%08lX d=%d apply=%lu hr=0", P(this), F(v), (unsigned long)a);
		return Change(a, [&](DS3DBUFFER &d) { d.flMaxDistance = v; });
	}
	HRESULT STDMETHODCALLTYPE SetMinDistance(D3DVALUE v, DWORD a) override
	{
		if (!Finite3D(v) || v <= 0.0f)
			return DSERR_INVALIDPARAM;
		CallLog("3D.SetMinDistance obj=%08lX d=%d apply=%lu hr=0", P(this), F(v), (unsigned long)a);
		return Change(a, [&](DS3DBUFFER &d) { d.flMinDistance = v; });
	}
	HRESULT STDMETHODCALLTYPE SetMode(DWORD m, DWORD a) override
	{
		if (m != DS3DMODE_NORMAL && m != DS3DMODE_HEADRELATIVE && m != DS3DMODE_DISABLE)
			return DSERR_INVALIDPARAM;
		CallLog("port.3D.SetMode obj=%08lX mode=%lu apply=%lu hr=0", P(this), (unsigned long)m, (unsigned long)a);
		return Change(a, [&](DS3DBUFFER &d) { d.dwMode = m; });
	}
	HRESULT STDMETHODCALLTYPE SetPosition(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) override
	{
		if (!Finite3D(x) || !Finite3D(y) || !Finite3D(z))
			return DSERR_INVALIDPARAM;
		CallLog("3D.SetPosition obj=%08lX x=%d y=%d z=%d apply=%lu hr=0", P(this), F(x), F(y), F(z), (unsigned long)a);
		return Change(a, [&](DS3DBUFFER &d) { d.vPosition.x = x; d.vPosition.y = y; d.vPosition.z = z; });
	}
	HRESULT STDMETHODCALLTYPE SetVelocity(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) override
	{
		if (!Finite3D(x) || !Finite3D(y) || !Finite3D(z))
			return DSERR_INVALIDPARAM;
		CallLog("3D.SetVelocity obj=%08lX x=%d y=%d z=%d apply=%lu hr=0", P(this), F(x), F(y), F(z), (unsigned long)a);
		return Change(a, [&](DS3DBUFFER &d) { d.vVelocity.x = x; d.vVelocity.y = y; d.vVelocity.z = z; });
	}
};

struct Listener final : public IDirectSound3DListener
{
	Buffer *owner;
	DS3DLISTENER now, pending;
	bool dirty = false;
	explicit Listener(Buffer *b) : owner(b)
	{
		memset(&now, 0, sizeof(now));
		now.dwSize = sizeof(now);
		now.vOrientFront.z = 1;
		now.vOrientTop.y = 1;
		now.flDistanceFactor = DS3D_DEFAULTDISTANCEFACTOR;
		now.flRolloffFactor = DS3D_DEFAULTROLLOFFFACTOR;
		now.flDopplerFactor = DS3D_DEFAULTDOPPLERFACTOR;
		pending = now;
		SDL_LockMutex(gMixer.lock);
		gMixer.listener = this;
		SDL_UnlockMutex(gMixer.lock);
	}
	~Listener()
	{
		SDL_LockMutex(gMixer.lock);
		if (gMixer.listener == this)
			gMixer.listener = NULL;
		SDL_UnlockMutex(gMixer.lock);
	}
	template <class F> HRESULT Change(DWORD apply, F f)
	{
		gMixer.CatchUp();
		SDL_LockMutex(gMixer.lock);
		f(pending);
		if (apply == DS3D_DEFERRED)
			dirty = true;
		else
			f(now);
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, LPVOID *o) override { return owner->QueryInterface(r, o); }
	ULONG STDMETHODCALLTYPE AddRef() override { return owner->AddRef(); }
	ULONG STDMETHODCALLTYPE Release() override { return owner->ReleaseQuiet(); }
	HRESULT STDMETHODCALLTYPE GetAllParameters(LPDS3DLISTENER o) override { if (!o) return DSERR_INVALIDPARAM; *o = pending; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetDistanceFactor(D3DVALUE *v) override { if (!v) return DSERR_INVALIDPARAM; *v = pending.flDistanceFactor; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetDopplerFactor(D3DVALUE *v) override { if (!v) return DSERR_INVALIDPARAM; *v = pending.flDopplerFactor; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetOrientation(D3DVECTOR *f, D3DVECTOR *t) override { if (!f || !t) return DSERR_INVALIDPARAM; *f = pending.vOrientFront; *t = pending.vOrientTop; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetPosition(D3DVECTOR *v) override { if (!v) return DSERR_INVALIDPARAM; *v = pending.vPosition; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetRolloffFactor(D3DVALUE *v) override { if (!v) return DSERR_INVALIDPARAM; *v = pending.flRolloffFactor; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetVelocity(D3DVECTOR *v) override { if (!v) return DSERR_INVALIDPARAM; *v = pending.vVelocity; return DS_OK; }
	HRESULT STDMETHODCALLTYPE SetAllParameters(LPCDS3DLISTENER n, DWORD a) override
	{
		gMixer.CatchUp();
		if (!n || !FiniteVec3D(n->vPosition) || !FiniteVec3D(n->vVelocity) ||
			!FiniteVec3D(n->vOrientFront) || !FiniteVec3D(n->vOrientTop) ||
			!Finite3D(n->flDistanceFactor) || !Finite3D(n->flRolloffFactor) || !Finite3D(n->flDopplerFactor) ||
			n->flDistanceFactor < 0.0f || n->flRolloffFactor < 0.0f || n->flDopplerFactor < 0.0f)
			return DSERR_INVALIDPARAM;
		CallLog("port.Listener.SetAllParameters pos=%d,%d,%d vel=%d,%d,%d front=%d,%d,%d top=%d,%d,%d distance=%d doppler=%d rolloff=%d "
				"apply=%lu hr=0", F(n->vPosition.x), F(n->vPosition.y), F(n->vPosition.z), F(n->vVelocity.x), F(n->vVelocity.y),
				F(n->vVelocity.z), F(n->vOrientFront.x), F(n->vOrientFront.y), F(n->vOrientFront.z), F(n->vOrientTop.x),
				F(n->vOrientTop.y), F(n->vOrientTop.z), F(n->flDistanceFactor), F(n->flDopplerFactor), F(n->flRolloffFactor),
				(unsigned long)a);
		DS3DLISTENER v = *n;
		v.dwSize = sizeof(v);
		return Change(a, [&](DS3DLISTENER &d) { d = v; });
	}
	HRESULT STDMETHODCALLTYPE SetDistanceFactor(D3DVALUE v, DWORD a) override
	{
		if (!Finite3D(v) || v <= 0.0f)
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DLISTENER &d) { d.flDistanceFactor = v; });
	}
	HRESULT STDMETHODCALLTYPE SetDopplerFactor(D3DVALUE v, DWORD a) override
	{
		if (!Finite3D(v) || v < 0.0f)
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DLISTENER &d) { d.flDopplerFactor = v; });
	}
	HRESULT STDMETHODCALLTYPE SetOrientation(D3DVALUE fx, D3DVALUE fy, D3DVALUE fz, D3DVALUE tx, D3DVALUE ty, D3DVALUE tz, DWORD a) override
	{
		if (!Finite3D(fx) || !Finite3D(fy) || !Finite3D(fz) || !Finite3D(tx) || !Finite3D(ty) || !Finite3D(tz))
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DLISTENER &d) {
			d.vOrientFront.x = fx; d.vOrientFront.y = fy; d.vOrientFront.z = fz;
			d.vOrientTop.x = tx; d.vOrientTop.y = ty; d.vOrientTop.z = tz;
		});
	}
	HRESULT STDMETHODCALLTYPE SetPosition(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) override
	{
		if (!Finite3D(x) || !Finite3D(y) || !Finite3D(z))
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DLISTENER &d) { d.vPosition.x = x; d.vPosition.y = y; d.vPosition.z = z; });
	}
	HRESULT STDMETHODCALLTYPE SetRolloffFactor(D3DVALUE v, DWORD a) override
	{
		if (!Finite3D(v) || v < 0.0f)
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DLISTENER &d) { d.flRolloffFactor = v; });
	}
	HRESULT STDMETHODCALLTYPE SetVelocity(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) override
	{
		if (!Finite3D(x) || !Finite3D(y) || !Finite3D(z))
			return DSERR_INVALIDPARAM;
		return Change(a, [&](DS3DLISTENER &d) { d.vVelocity.x = x; d.vVelocity.y = y; d.vVelocity.z = z; });
	}
	HRESULT STDMETHODCALLTYPE CommitDeferredSettings() override
	{
		gMixer.CatchUp();
		CallLog("port.Listener.CommitDeferredSettings hr=0");
		SDL_LockMutex(gMixer.lock);
		if (dirty)
		{
			now = pending;
			dirty = false;
		}
		for (int i = 0; i < gMixer.num3D; i++)
			if (gMixer.all3D[i]->p.dirty)
			{
				gMixer.all3D[i]->p.now = gMixer.all3D[i]->p.pending;
				gMixer.all3D[i]->p.dirty = false;
			}
		SDL_UnlockMutex(gMixer.lock);
		return DS_OK;
	}
};

HRESULT STDMETHODCALLTYPE NotifyIface::QueryInterface(REFIID r, LPVOID *o) { return owner->QueryInterface(r, o); }
ULONG STDMETHODCALLTYPE NotifyIface::AddRef() { return owner->AddRef(); }
ULONG STDMETHODCALLTYPE NotifyIface::Release() { return owner->ReleaseQuiet(); }
HRESULT STDMETHODCALLTYPE NotifyIface::SetNotificationPositions(DWORD n, LPCDSBPOSITIONNOTIFY p)
{
	gMixer.CatchUp();
	CallLog("Notify.SetNotificationPositions obj=%08lX count=%lu hr=0", P(this), (unsigned long)n);
	for (DWORD i = 0; i < n; i++)
		CallLog("  notify[%lu] offset=%lu event=%08lX", (unsigned long)i, (unsigned long)p[i].dwOffset, P(p[i].hEventNotify));
	SDL_LockMutex(gMixer.lock);
	owner->numNotes = n < 32 ? n : 32;
	memcpy(owner->notes, p, owner->numNotes * sizeof(DSBPOSITIONNOTIFY));
	SDL_UnlockMutex(gMixer.lock);
	return DS_OK;
}

void Buffer::TracePlay()
{
	double peak = 0, sum = 0;
	DWORD n = Frames() * format.nChannels;
	for (DWORD i = 0; i < Frames(); i++)
		for (int c = 0; c < format.nChannels; c++)
		{
			double v = fabs(Sample(i, c));
			peak = v > peak ? v : peak;
			sum += v * v;
		}
	fprintf(gMixer.trace, "%.3f play buf=%p data=%p bytes=%lu rate=%lu ch=%d bits=%d freq=%lu vol=%ld loop=%d cursor=%.0f "
			"peak=%.3f rms=%.4f", gMixer.mixed / (double)kRate, (void *)this, (void *)data, (unsigned long)Bytes(),
			(unsigned long)format.nSamplesPerSec, format.nChannels, format.wBitsPerSample, (unsigned long)frequency,
			(long)volume, looping ? 1 : 0, cursor, peak, n ? sqrt(sum / n) : 0.0);
	if (b3d)
		fprintf(gMixer.trace, " pos=%.1f,%.1f,%.1f min=%.1f max=%.1f", b3d->p.now.vPosition.x, b3d->p.now.vPosition.y,
				b3d->p.now.vPosition.z, b3d->p.now.flMinDistance, b3d->p.now.flMaxDistance);
	fprintf(gMixer.trace, "\n");
	fflush(gMixer.trace);
	// BEA_AUDIO_DUMP=dir: each played buffer's data once, as a WAV named by its data block
	const char *dir = SDL_getenv("BEA_AUDIO_DUMP");
	if (dir && dir[0])
	{
		char name[512];
		snprintf(name, sizeof(name), "%s/%p.wav", dir, (void *)data);
		FILE *f = fopen(name, "rb");
		if (f)
			fclose(f);
		else if ((f = fopen(name, "wb")) != NULL)
		{
			Uint32 bytes = Bytes();
			Uint32 hdr[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16,
							  (Uint32)WAVE_FORMAT_PCM | (Uint32)format.nChannels << 16, format.nSamplesPerSec,
							  format.nSamplesPerSec * format.nBlockAlign,
							  (Uint32)format.nBlockAlign | (Uint32)format.wBitsPerSample << 16, 0x61746164, bytes};
			fwrite(hdr, 4, 11, f);
			fwrite(data->bytesPtr, 1, bytes, f);
			fclose(f);
		}
	}
			}

Buffer::~Buffer()
{
	SDL_LockMutex(gMixer.lock);
	if (mediaRegistered)
	{
		Buffer **link = &gMixer.mediaBuffers;
		while (*link && *link != this) link = &(*link)->mediaNext;
		if (*link == this) *link = mediaNext;
		mediaRegistered = false;
	}
	if (playing)
		Halt();
	SDL_UnlockMutex(gMixer.lock);
	if (b3d)
		Destroy(b3d);
	if (listener)
		Destroy(listener);
	if (data && __atomic_sub_fetch(&data->refs, 1, __ATOMIC_ACQ_REL) == 0)
	{
		free(data->bytesPtr);
		free(data);
	}
}

HRESULT STDMETHODCALLTYPE Buffer::QueryInterface(REFIID riid, LPVOID *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (SameGuid(riid, IID_IDirectSound3DBuffer) && (flags & DSBCAPS_CTRL3D) && !(flags & DSBCAPS_PRIMARYBUFFER))
	{
		if (!b3d)
			b3d = Make<Buffer3D>(this);
		if (!b3d)
			return E_OUTOFMEMORY;
		*out = static_cast<IDirectSound3DBuffer *>(b3d);
	}
	else if (SameGuid(riid, IID_IDirectSound3DListener) && (flags & DSBCAPS_PRIMARYBUFFER))
	{
		if (!listener)
			listener = Make<Listener>(this);
		if (!listener)
			return E_OUTOFMEMORY;
		*out = static_cast<IDirectSound3DListener *>(listener);
	}
	else if (SameGuid(riid, IID_IDirectSoundNotify) && (flags & DSBCAPS_CTRLPOSITIONNOTIFY))
	{
		*out = static_cast<IDirectSoundNotify *>(&notify);
	}
	else if (SameGuid(riid, IID_IDirectSoundBuffer) || SameGuid(riid, IID_IDirectSoundBuffer8) || SameGuid(riid, IID_IUnknown))
		*out = static_cast<IDirectSoundBuffer8 *>(this);
	else
	{
		CallLog("QueryInterface obj=%08lX iid=other out=00000000 hr=%lx", P(this), (unsigned long)E_NOINTERFACE);
		return E_NOINTERFACE;
	}
	AddRef();
	const char *nm = SameGuid(riid, IID_IDirectSound3DBuffer) ? "3DBuffer" : SameGuid(riid, IID_IDirectSound3DListener) ? "3DListener"
					 : SameGuid(riid, IID_IDirectSoundNotify) ? "Notify" : "Buffer";
	CallLog("QueryInterface obj=%08lX iid=%s out=%08lX hr=0", P(this), nm, P(*out));
	return S_OK;
}

// ---- mixing

// The resampler: a 32-tap windowed sinc (Blackman) in 256 phases, cut off at 0.90 of the source's Nyquist frequency, so
// upsampling the game's 22.05 kHz samples leaves little above it (linear interpolation mirrored the speech band up to
// 22 kHz). Measured response for a 22.05 kHz source: flat to 8 kHz, -0.65 dB at 9 kHz, -6.9 dB at 10 kHz; images
// -28 dB at 11.0-12 kHz, -75 dB from 12 kHz up. A voice whose step is exactly 1 (its frequency equals the mix rate) is
// copied without filtering. Steps above 1 (pitched up past the mix rate) get no extra low-pass, so they can alias; the
// game's pitch variance is small.
const int kTaps = 32, kPhases = 256;
float gKernel[kPhases + 1][kTaps];

void BuildKernel()
{
	const double cutoff = 0.90;		// of the source's Nyquist frequency
	for (int ph = 0; ph <= kPhases; ph++)
	{
		double frac = (double)ph / kPhases, sum = 0;
		for (int t = 0; t < kTaps; t++)
		{
			double x = (t - (kTaps / 2 - 1)) - frac;	// taps at -15..+16 around the position
			double s = x == 0 ? cutoff : sin(M_PI * cutoff * x) / (M_PI * x);
			double w = (x + kTaps / 2.0) / kTaps;		// 0..1 across the window
			double win = w <= 0 || w >= 1 ? 0 : 0.42 - 0.5 * cos(2 * M_PI * w) + 0.08 * cos(4 * M_PI * w);
			gKernel[ph][t] = (float)(s * win);
			sum += s * win;
		}
		for (int t = 0; t < kTaps; t++)	// unity gain at DC in every phase
			gKernel[ph][t] = (float)(gKernel[ph][t] / sum);
	}
}

float DbToGain(LONG hundredths) { return hundredths <= DSBVOLUME_MIN ? 0.0f : powf(10.0f, hundredths / 2000.0f); }

// The voice's left and right gains and its source step per output frame, from volume, pan, 3D and frequency.
void Buffer::Gains(float out[2], double *step)
{
	float g = DbToGain(volume);
	float left = g, right = g;
	double baseFreq = frequency ? (double)frequency : (format.nSamplesPerSec ? (double)format.nSamplesPerSec : (double)kRate);
	double freq = baseFreq;
	if (b3d && b3d->p.now.dwMode != DS3DMODE_DISABLE && gMixer.listener)
	{
		const DS3DBUFFER &s = b3d->p.now;
		const DS3DLISTENER &l = gMixer.listener->now;
		Vec rel = s.dwMode == DS3DMODE_HEADRELATIVE ? ToVec(s.vPosition) : Sub(ToVec(s.vPosition), ToVec(l.vPosition));
		float dist = sqrtf(Dot(rel, rel));
		float minD = (Finite3D(s.flMinDistance) && s.flMinDistance > 0.0f) ? s.flMinDistance : 1.0f;
		float maxD = Finite3D(s.flMaxDistance) ? s.flMaxDistance : minD;
		if (maxD < minD)
			maxD = minD;
		float rolloff = (Finite3D(l.flRolloffFactor) && l.flRolloffFactor >= 0.0f) ? l.flRolloffFactor : 0.0f;
		float att = 1.0f;
		if (Finite3D(dist) && dist > minD)
		{
			if (dist > maxD)
			{
				if (flags & DSBCAPS_MUTE3DATMAXDISTANCE)
					att = 0.0f;
				dist = maxD;
			}
			if (att > 0.0f)	// DirectSound's rolloff: 6 dB per doubling of distance at a rolloff factor of 1
			{
				float denom = minD + rolloff * (dist - minD);
				att = (Finite3D(denom) && denom > 0.0f) ? (minD / denom) : 0.0f;
			}
		}
		float pan3d = 0.0f;
		Vec front = ToVec(l.vOrientFront), top = ToVec(l.vOrientTop);
		Vec rightAxis = Cross(top, front);
		float rlen = sqrtf(Dot(rightAxis, rightAxis));
		float rd = sqrtf(Dot(rel, rel));
		if (Finite3D(rlen) && rlen > 0 && Finite3D(rd) && rd > 1e-6f)
		{
			pan3d = Dot(rel, rightAxis) / (rlen * rd);
			pan3d = !Finite3D(pan3d) ? 0.0f : pan3d < -1.0f ? -1.0f : pan3d > 1.0f ? 1.0f : pan3d;
		}
		// equal power across the stereo field, centre at unity
		float a = (pan3d + 1.0f) * 0.78539816f;
		float pl = cosf(a) * 1.41421356f, pr = sinf(a) * 1.41421356f;
		left *= att * (pl > 1.0f ? 1.0f : pl < 0.0f ? 0.0f : pl);
		right *= att * (pr > 1.0f ? 1.0f : pr < 0.0f ? 0.0f : pr);
		// Doppler: the velocity components along the line from the listener to the source
		if (Finite3D(l.flDopplerFactor) && l.flDopplerFactor > 0 && Finite3D(rd) && rd > 1e-6f)
		{
			float df = (Finite3D(l.flDistanceFactor) && l.flDistanceFactor > 0) ? l.flDistanceFactor : 1.0f;
			float c = 343.0f / df;
			if (Finite3D(c) && c > 0.0f)
			{
				float vs = Dot(ToVec(s.vVelocity), rel) / rd, vl = Dot(ToVec(l.vVelocity), rel) / rd;
				vs *= l.flDopplerFactor;
				vl *= l.flDopplerFactor;
				if (Finite3D(vs) && Finite3D(vl))
				{
					if (vs > 0.9f * c) vs = 0.9f * c;
					if (vs < -0.9f * c) vs = -0.9f * c;
					if (vl > 0.9f * c) vl = 0.9f * c;
					if (vl < -0.9f * c) vl = -0.9f * c;
					freq *= (double)(c + vl) / (double)(c + vs);
				}
			}
		}
	}
	else if (pan)
	{
		if (pan > 0)
			left *= DbToGain(-pan);
		else
			right *= DbToGain(pan);
	}
	out[0] = (Finite3D(left) && left >= 0.0f) ? left : 0.0f;
	out[1] = (Finite3D(right) && right >= 0.0f) ? right : 0.0f;
	double st = freq / kRate;
	if (!isfinite(st) || st <= 0.0)
		st = baseFreq / kRate;
	if (!isfinite(st) || st <= 0.0)
		st = 1.0;
	*step = st;
}

void Mixer::Mix(Sint16 *out, int frames)
{
	if (frames <= 0)
		return;
	if (scratchFrames < frames || !scratch)
	{
		size_t wantFloats = (size_t)frames <= SIZE_MAX / (2 * sizeof(float)) ? (size_t)frames * 2 : 0;
		float *grown = wantFloats ? (float *)DSOUND_SCRATCH_MALLOC(wantFloats * sizeof(float)) : NULL;
		if (!grown)
		{
			if (gSessionAudio)
				PortSessionCount(PORT_COUNT_AUDIO_ALLOC_FAILED);
			if (out)
			{
				memset(out, 0, (size_t)frames * 4);
				Record(out, frames);
#ifdef CE_VERSION
				if (PortCeBugClipPushAudio) PortCeBugClipPushAudio(out, frames);
#endif
				Monitor(out, frames);
			}
			mixed += (Uint64)frames;
			return;
		}
		free(scratch);
		scratch = grown;
		scratchFrames = frames;
	}
	memset(scratch, 0, sizeof(float) * 2 * (size_t)frames);
	const bool focused = __atomic_load_n(&gAudioFocused, __ATOMIC_ACQUIRE) != 0;
	const int activeVoices = numVoices;
	if (gSessionAudio)
	{
		if (activeVoices > 0)
			PortSessionObserveMax(PORT_OBS_MIXER_VOICES_MAX, (unsigned)activeVoices);
		if (!focused)
			PortSessionObserve(PORT_OBS_MIXER_UNFOCUSED_BLOCKS);
	}
	int musicSpan = 0, filmSpan = 0;
	for (int v = numVoices - 1; v >= 0; v--)
	{
		Buffer *b = voices[v];
		DWORD total = b->Frames();
		if (!total)
		{
			b->Halt();
			continue;
		}
		float gain[2];
		double step;
		b->Gains(gain, &step);
		if (!focused && !(b->flags & DSBCAPS_GLOBALFOCUS))
		{
			gain[0] = 0.0f;
			gain[1] = 0.0f;
		}
		float g0[2] = {b->lastGain[0] < 0 ? gain[0] : b->lastGain[0], b->lastGain[1] < 0 ? gain[1] : b->lastGain[1]};
		b->lastGain[0] = gain[0];
		b->lastGain[1] = gain[1];
		const bool silentBlock = (g0[0] == 0.0f && g0[1] == 0.0f && gain[0] == 0.0f && gain[1] == 0.0f);
		int ch = b->format.nChannels;
		double pos = b->cursor;
		if (!isfinite(pos) || pos < 0.0)
			pos = 0.0;
		double start = pos;
		bool wrapped = false, ended = false;
		int i;
		for (i = 0; i < frames; i++)
		{
			if (!isfinite(pos) || pos < 0.0)
				pos = 0.0;
			if (pos >= (double)total)
			{
				if (b->looping)
				{
					pos -= (double)total;
					wrapped = true;
					if (pos >= (double)total || pos < 0.0)
					{
						pos = fmod(pos, (double)total);
						if (!isfinite(pos) || pos < 0.0 || pos >= (double)total)
							pos = 0.0;
					}
				}
				else
				{
					ended = true;
					break;
				}
			}
			if (!silentBlock)
			{
				DWORD f0 = (DWORD)pos;
				float ramp = (float)i / frames;
				float gl = g0[0] + (gain[0] - g0[0]) * ramp, gr = g0[1] + (gain[1] - g0[1]) * ramp;
				float sl, sr;
				double frac = pos - (double)f0;
				if (step == 1.0 && frac == 0.0)
				{
					sl = b->Sample(f0, 0);
					sr = ch > 1 ? b->Sample(f0, 1) : sl;
				}
				else
				{
					int phase = isfinite(frac) ? (int)(frac * kPhases + 0.5) : 0;
					if (phase < 0)
						phase = 0;
					else if (phase > kPhases)
						phase = kPhases;
					const float *k = gKernel[phase];
					sl = sr = 0;
					for (int t = 0; t < kTaps; t++)
					{
						long f = (long)f0 + t - (kTaps / 2 - 1);
						if (f < 0 || f >= (long)total)
						{
							if (!b->looping)
								continue;
							f = ((f % (long)total) + (long)total) % (long)total;
						}
						float l = b->Sample((DWORD)f, 0);
						sl += k[t] * l;
						sr += k[t] * (ch > 1 ? b->Sample((DWORD)f, 1) : l);
					}
				}
				scratch[2 * i] += sl * gl;
				scratch[2 * i + 1] += sr * gr;
			}
			pos += step;
		}
		// Every voice starts at this block's frame zero; only its end can shorten that prefix. Max per-role
		// prefix and min of those prefixes count mixed active-role frames without storage or sample arithmetic.
		// Silent samples and muted buffers still count: these counters do not prove audible content.
		if (gSessionAudio)
		{
			if (b->mediaKind == PORT_SESSION_MUSIC && i > musicSpan) musicSpan = i;
			if (b->mediaKind == PORT_SESSION_FILM && i > filmSpan) filmSpan = i;
		}
		if (!b->looping && pos >= (double)total)
		{
			// The replay clock polls for the end before reading each sample. At a block boundary
			// the next block observes the stop. Hold the elapsed cursor at the end until then.
			if (virt)
				pos = total;
			else
				ended = true;
		}
		if (pos >= total && b->looping)
		{
			pos = fmod(pos, (double)total);
			wrapped = true;
		}
		b->Notify(start, ended ? (double)total : pos, wrapped);
		if (ended)
		{
			b->cursor = 0;
			b->Halt();
		}
		else
			b->cursor = pos;
	}
	const bool ceSoftClipOn = __atomic_load_n(&ceSoftClip, __ATOMIC_ACQUIRE) != 0;
	float prePeak = 0.0f, postPeak = 0.0f;
	double dcSumL = 0.0, dcSumR = 0.0;
	bool limitedBlock = false, anyNonZeroOut = false;
	if (ceSoftClipOn)
	{
		const float kDcR = 0.9978f;				// ~15 Hz 1st-order DC-blocking HPF at 44100 Hz
		const float kLimTarget = 0.891f;		// -1.0 dBFS (~29195)
		const float kLimCeiling = 0.944f;		// -0.5 dBFS (~30932), safely below WASAPI CAudioLimiter (-0.14 dBFS)
		const float kLimSpan = kLimCeiling - kLimTarget;
		const float kReleaseCoeff = expf(-1.0f / (0.150f * (float)kRate));
		for (int f = 0; f < frames; f++)
		{
			float xl = scratch[2 * f];
			float xr = scratch[2 * f + 1];
			if (gSessionAudio)
			{
				float preAbs = fabsf(xl) > fabsf(xr) ? fabsf(xl) : fabsf(xr);
				if (preAbs > prePeak) prePeak = preAbs;
			}
			float yl = xl - dcPrevIn[0] + kDcR * dcPrevOut[0];
			float yr = xr - dcPrevIn[1] + kDcR * dcPrevOut[1];
			if (fabsf(yl) < 1e-20f) yl = 0.0f;
			if (fabsf(yr) < 1e-20f) yr = 0.0f;
			dcPrevIn[0] = xl;
			dcPrevIn[1] = xr;
			dcPrevOut[0] = yl;
			dcPrevOut[1] = yr;

			float peak = fabsf(yl) > fabsf(yr) ? fabsf(yl) : fabsf(yr);
			float targetGain = peak > kLimTarget ? (kLimTarget / peak) : 1.0f;
			if (targetGain < limGain)
				limGain = targetGain;
			else
				limGain = targetGain + (limGain - targetGain) * kReleaseCoeff;
			if (peak > kLimTarget || limGain < 0.9995f)
				limitedBlock = true;

			float ol = yl * limGain;
			float or_ = yr * limGain;
			if (ol > kLimTarget)
				ol = kLimTarget + kLimSpan * tanhf((ol - kLimTarget) / kLimSpan);
			else if (ol < -kLimTarget)
				ol = -kLimTarget + kLimSpan * tanhf((ol + kLimTarget) / kLimSpan);
			if (or_ > kLimTarget)
				or_ = kLimTarget + kLimSpan * tanhf((or_ - kLimTarget) / kLimSpan);
			else if (or_ < -kLimTarget)
				or_ = -kLimTarget + kLimSpan * tanhf((or_ + kLimTarget) / kLimSpan);
			if (ol > kLimCeiling) ol = kLimCeiling;
			else if (ol < -kLimCeiling) ol = -kLimCeiling;
			if (or_ > kLimCeiling) or_ = kLimCeiling;
			else if (or_ < -kLimCeiling) or_ = -kLimCeiling;

			Sint16 slOut = (Sint16)lrintf(ol * 32767.0f);
			Sint16 srOut = (Sint16)lrintf(or_ * 32767.0f);
			out[2 * f] = slOut;
			out[2 * f + 1] = srOut;
			if (gSessionAudio)
			{
				float postAbs = fabsf(ol) > fabsf(or_) ? fabsf(ol) : fabsf(or_);
				if (postAbs > postPeak) postPeak = postAbs;
				dcSumL += (double)ol;
				dcSumR += (double)or_;
				if (slOut != 0 || srOut != 0) anyNonZeroOut = true;
			}
		}
	}
	else
	{
		for (int i = 0; i < 2 * frames; i++)
		{
			float raw = scratch[i];
			float s = raw > 1.0f ? 1.0f : raw < -1.0f ? -1.0f : raw;
			Sint16 sampleOut = (Sint16)lrintf(s * 32767.0f);
			out[i] = sampleOut;
			if (gSessionAudio)
			{
				float preAbs = fabsf(raw);
				if (preAbs > prePeak) prePeak = preAbs;
				float postAbs = fabsf(s);
				if (postAbs > postPeak) postPeak = postAbs;
				if ((i & 1) == 0) dcSumL += (double)s; else dcSumR += (double)s;
				if (sampleOut != 0) anyNonZeroOut = true;
			}
		}
	}
	if (gSessionAudio)
	{
		auto toMilli = [](float v) -> unsigned {
			if (!isfinite(v) || v <= 0.0f) return 0u;
			double m = (double)v * 1000.0 + 0.5;
			return m >= 4294967295.0 ? 0xffffffffu : (unsigned)m;
		};
		PortSessionObserveMax(PORT_OBS_MIXER_PEAK_MILLI, toMilli(prePeak));
		PortSessionObserveMax(PORT_OBS_MIXER_POST_PEAK_MILLI, toMilli(postPeak));
		if (limitedBlock)
			PortSessionObserve(PORT_OBS_MIXER_LIMITED_BLOCKS);
		float dcMeanL = fabsf((float)(dcSumL / (double)frames));
		float dcMeanR = fabsf((float)(dcSumR / (double)frames));
		float dcMean = dcMeanL > dcMeanR ? dcMeanL : dcMeanR;
		PortSessionObserveMax(PORT_OBS_MIXER_DC_MILLI_MAX, toMilli(dcMean));
		if (focused && activeVoices > 0 && !anyNonZeroOut)
			PortSessionObserve(PORT_OBS_MIXER_SILENT_BLOCKS);
	}
	Record(out, frames);
#ifdef CE_VERSION
	if (PortCeBugClipPushAudio) PortCeBugClipPushAudio(out, frames);
#endif
	Monitor(out, frames);
	if (gSessionAudio)
	{
		auto add = [](Uint64 &c, Uint64 n) { c = ~Uint64(0) - c < n ? ~Uint64(0) : c + n; };
		add(musicFrames, (unsigned)musicSpan);
		add(filmFrames, (unsigned)filmSpan);
		add(bothRoleFrames, (unsigned)(musicSpan < filmSpan ? musicSpan : filmSpan));
	}
	mixed += frames;
}

// The monitor: what was mixed goes to the device, one way. The device starts once about 60 ms is queued; a queue over
// about 200 ms (the virtual clock catching up after a stall, or a replay running faster than real time) is dropped first,
// and a queue that runs dry plays silence. Return values are ignored: the game's state never depends on the monitor.
void Mixer::Monitor(const Sint16 *pcm, int frames)
{
	if (!monitor)
		return;
	const int bytesPerMs = kRate * 4 / 1000;
	if (SDL_GetAudioStreamQueued(monitor) > 200 * bytesPerMs)
	{
		if (gSessionAudio) PortSessionCount(PORT_COUNT_MONITOR_DROPS);
		SDL_ClearAudioStream(monitor);
	}
	if (!SDL_PutAudioStreamData(monitor, pcm, frames * 4) && gSessionAudio)
		PortSessionCount(PORT_COUNT_MONITOR_PUT_FAILED);
	if (!monitorPlaying && SDL_GetAudioStreamQueued(monitor) >= 60 * bytesPerMs)
	{
		SDL_ResumeAudioStreamDevice(monitor);
		monitorPlaying = true;
	}
}

void Mixer::Record(const Sint16 *pcm, int frames)
{
	if (!wav)
		return;
	fwrite(pcm, 4, frames, wav);
	wavBytes += 4 * frames;
	// keep the header valid as the file grows (about once a second), so an interrupted run leaves a playable file
	if (wavBytes - wavHeaderAt >= kRate * 4)
	{
		wavHeaderAt = wavBytes;
		long here = ftell(wav);
		Uint32 riff = 36 + wavBytes;
		fseek(wav, 4, SEEK_SET);
		fwrite(&riff, 4, 1, wav);
		fseek(wav, 40, SEEK_SET);
		fwrite(&wavBytes, 4, 1, wav);
		fseek(wav, here, SEEK_SET);
		fflush(wav);
	}
}

void Mixer::FinishWav()
{
	if (!wav)
		return;
	Uint32 riff = 36 + wavBytes;
	fseek(wav, 4, SEEK_SET);
	fwrite(&riff, 4, 1, wav);
	fseek(wav, 40, SEEK_SET);
	fwrite(&wavBytes, 4, 1, wav);
	fclose(wav);
	wav = NULL;
}

void SDLCALL Feed(void *, SDL_AudioStream *stream, int additional, int)
{
	int frames = additional / 4;
	if (frames <= 0)
		return;
	if (gSessionAudio) PortSessionCount(PORT_COUNT_AUDIO_CALLBACKS);
	SDL_LockMutex(gMixer.lock);
	if (gMixer.feedBufFrames < frames || !gMixer.feedBuf)
	{
		size_t wantBytes = (size_t)frames <= SIZE_MAX / 4u ? (size_t)frames * 4u : 0;
		Sint16 *grown = wantBytes ? (Sint16 *)SDL_malloc(wantBytes) : NULL;
		if (!grown)
		{
			SDL_UnlockMutex(gMixer.lock);
			if (gSessionAudio) PortSessionCount(PORT_COUNT_AUDIO_ALLOC_FAILED);
			return;
		}
		if (gMixer.feedBuf) SDL_free(gMixer.feedBuf);
		gMixer.feedBuf = grown;
		gMixer.feedBufFrames = frames;
	}
	Sint16 *buf = gMixer.feedBuf;
	gMixer.Mix(buf, frames);
	Uint64 observedMixed = gMixer.mixed, generation = gMixer.streamGeneration;
	bool observe = gSessionAudio && gMixer.mediaStreamActive && stream == gMixer.stream && !gMixer.generationExhausted;
	if (observe)
	{
		Uint64 n = (unsigned)frames;
		gMixer.callbackFrames = ~Uint64(0) - gMixer.callbackFrames < n ? ~Uint64(0) : gMixer.callbackFrames + n;
		if ((unsigned)frames > gMixer.callbackMaxFrames) gMixer.callbackMaxFrames = (unsigned)frames;
		// Patch 0187: the time since the previous callback of this stream, and one count when it is over three chunks. The
		// counters are lock-free; nothing is formatted or logged here.
		Uint64 nowNs = SDL_GetTicksNS();
		if (gMixer.feedLastNs && nowNs >= gMixer.feedLastNs)
		{
			Uint64 gap = nowNs - gMixer.feedLastNs;
			PortSessionObserveMax(PORT_OBS_AUDIO_GAP_US_MAX, gap / 1000 > 0xffffffffull ? 0xffffffffu : (unsigned)(gap / 1000));
			if (gap > (Uint64)gMixer.feedLastFrames * 3 * 1000000000ull / kRate)
				PortSessionObserve(PORT_OBS_AUDIO_CALLBACKS_LATE);
		}
		gMixer.feedLastNs = nowNs;
		gMixer.feedLastFrames = (unsigned)frames;
	}
	SDL_UnlockMutex(gMixer.lock);
	if (!SDL_PutAudioStreamData(stream, buf, frames * 4) && gSessionAudio)
	{
		PortSessionCount(PORT_COUNT_AUDIO_PUT_FAILED);
		PortSessionAudioError(SDL_GetError());
	}
	if (observe)
	{
		// Only this callback's live stream, outside the mixer lock; no SDL-stream/mixer lock inversion.
		// This is SDL input data only, not converted/OS/device buffers. A failed query remains unknown.
		int queued = SDL_GetAudioStreamQueued(stream);
		SDL_LockMutex(gMixer.lock);
		if (!gMixer.mediaStreamActive || stream != gMixer.stream || generation != gMixer.streamGeneration || gMixer.generationExhausted)
		{
			if (gMixer.retiredQueueObservations != ~Uint64(0)) ++gMixer.retiredQueueObservations;
			SDL_UnlockMutex(gMixer.lock);
			return;
		}
		gMixer.queueGeneration = generation;
		gMixer.queueLastBytes = queued < 0 ? -1 : queued;
		gMixer.queueAtMixed = observedMixed;
		if (queued < 0) { if (gMixer.queueFailures != ~Uint64(0)) ++gMixer.queueFailures; }
		else
		{
			if (gMixer.queueSamples != ~Uint64(0)) ++gMixer.queueSamples;
			if (queued > gMixer.queueMaxBytes) gMixer.queueMaxBytes = queued;
		}
		SDL_UnlockMutex(gMixer.lock);
	}
}

// Under the port's virtual clock (BEA_PORT_CLOCK) no device plays and the mix runs on demand: every call that reads or
// changes playback first mixes whole 10 ms blocks up to the virtual time now, so cursors, GetStatus and the state the
// game changes all fall on the same block in every run. The timer only keeps notifications coming while nothing calls.
const int kVirtualBlock = kRate / 100;

void Mixer::CatchUp()
{
	if (!virt)
		return;
	SDL_LockMutex(lock);
	CatchUpLocked();
	SDL_UnlockMutex(lock);
}

void Mixer::CatchUpLocked()
{
	Uint64 now = PortClockPeekNs();
	if (!now)
		return;
	if (!virtBase)
		virtBase = now;
	if (now < virtBase)
		return;
	Uint64 target = virtMixedBase + (now - virtBase) * kRate / 1000000000ull;
	Sint16 block[kVirtualBlock * 2];
	while (mixed + kVirtualBlock <= target)
		Mix(block, kVirtualBlock);
}

Uint32 SDLCALL TimerTick(void *, SDL_TimerID timerId, Uint32 interval)
{
	// SDL_RemoveTimer cancels future dispatch; it does not join an already-dispatched callback. The timer's immutable
	// SDL ID is its generation. This permanent mutex and the process-lifetime mixer outlive every callback: no callback
	// userdata is allocated or freed. A retired callback must not read a reopened device's clock or other state.
	SDL_LockMutex(gMixer.lock);
	if (timerId != gMixer.timer || !timerId)
	{
		SDL_UnlockMutex(gMixer.lock);
		return 0;
	}
	if (gMixer.virt)
	{
		gMixer.CatchUpLocked();
		SDL_UnlockMutex(gMixer.lock);
		return interval;
	}
	Uint64 now = SDL_GetTicksNS();
	if (now <= gMixer.timerLast)
	{
		if (now < gMixer.timerLast)
			gMixer.timerLast = now;
		SDL_UnlockMutex(gMixer.lock);
		return interval;
	}
	Uint64 elapsedNs = now - gMixer.timerLast;
	gMixer.timerLast = now;
	// Bound real-time suspend/resume backlog so multi-hour delays neither overflow int/byte counts nor stall mixing.
	const int kMaxTimerBacklog = kRate * 2;
	double exact = gMixer.timerFrac + (double)elapsedNs * ((double)kRate / 1e9);
	int remaining = 0;
	if (!isfinite(exact) || exact <= 0.0)
		gMixer.timerFrac = 0.0;
	else if (exact > (double)kMaxTimerBacklog)
	{
		remaining = kMaxTimerBacklog;
		gMixer.timerFrac = 0.0;
	}
	else
	{
		remaining = (int)exact;
		gMixer.timerFrac = exact - (double)remaining;
	}
	while (remaining > 0)
	{
		int chunk = remaining > kRate ? kRate : remaining;
		remaining -= chunk;
		if ((size_t)chunk > SIZE_MAX / 4u)
			break;
		Sint16 *buf = (Sint16 *)SDL_malloc((size_t)chunk * 4u);
		if (buf)
		{
			gMixer.Mix(buf, chunk);
			SDL_free(buf);
		}
		else
		{
			if (gSessionAudio)
				PortSessionCount(PORT_COUNT_AUDIO_ALLOC_FAILED);
			break;
		}
	}
	SDL_UnlockMutex(gMixer.lock);
	return interval;
}

void Mixer::Start()
{
	if (users++)
		return;
	gSessionAudio = PortSessionEnabled();
	auto envSet = [](const char *name) -> bool { const char *v = SDL_getenv(name); return v && v[0]; };
	const bool ceMasterOn = (PortCeLayer && PortCeLayer()) &&
		!envSet("BEA_PORT_TAPE") && !envSet("BEA_PORT_RECORD") && !envSet("BEA_PORT_PROBES") && !envSet("BEA_PORT_CLOCK");
	__atomic_store_n(&ceSoftClip, ceMasterOn ? 1 : 0, __ATOMIC_RELEASE);
	PortAudioGuardCheck();		// a run that requires SDL's dummy driver gets it before any device can open
	if (!lock)
	{
		lock = SDL_CreateMutex();
		BuildKernel();
	}
	SDL_LockMutex(lock);
	dcPrevIn[0] = dcPrevIn[1] = 0.0f;
	dcPrevOut[0] = dcPrevOut[1] = 0.0f;
	limGain = 1.0f;
	SDL_UnlockMutex(lock);
	const char *rec = SDL_getenv("BEA_AUDIO_RECORD");
	if (rec && rec[0])
	{
		if (wavStarted)
		{
			wav = fopen(rec, "r+b");
			if (wav && fseek(wav, 0, SEEK_END) != 0)
			{
				fclose(wav);
				wav = NULL;
			}
		}
		if (!wav && (wav = fopen(rec, "wb")) != NULL)
		{
			Uint32 hdr[11] = {0x46464952, 36, 0x45564157, 0x20746d66, 16, 0x00020001, kRate, kRate * 4, 0x00100004,
							  0x61746164, 0};
			fwrite(hdr, 4, 11, wav);
			wavBytes = wavHeaderAt = 0;
			wavStarted = true;
		}
	}
	const char *tr = SDL_getenv("BEA_AUDIO_TRACE");
	if (tr && tr[0])
	{
		trace = fopen(tr, traceStarted ? "a" : "w");
		if (trace)
			traceStarted = true;
	}
	const char *clock = SDL_getenv("BEA_AUDIO_CLOCK");
	virt = PortClockVirtual();
	if (virt)
	{
		virtBase = PortClockPeekNs();
		virtMixedBase = mixed;
	}
	bool timerOnly = virt || (clock && SDL_strcmp(clock, "timer") == 0);
	if (!timerOnly)
	{
		if (SDL_InitSubSystem(SDL_INIT_AUDIO))
		{
			SDL_AudioSpec spec = {SDL_AUDIO_S16LE, 2, kRate};
			stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, Feed, NULL);
			if (stream)
			{
				if (gSessionAudio)
				{
					SDL_LockMutex(lock);
					if (streamGeneration == ~Uint64(0)) generationExhausted = true; else ++streamGeneration;
					mediaStreamActive = !generationExhausted;
					feedLastNs = 0;
					SDL_UnlockMutex(lock);
					// Patch 0187: what the device granted, as numbers (never its name): rate, channels and buffer size in frames.
					SDL_AudioSpec granted;
					int periodFrames = 0;
					if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &granted, &periodFrames))
					{
						PortSessionObserveMax(PORT_OBS_DEVICE_RATE, granted.freq > 0 ? (unsigned)granted.freq : 0);
						PortSessionObserveMax(PORT_OBS_DEVICE_CHANNELS, granted.channels > 0 ? (unsigned)granted.channels : 0);
						PortSessionObserveMax(PORT_OBS_DEVICE_PERIOD_FRAMES, periodFrames > 0 ? (unsigned)periodFrames : 0);
					}
				}
				if (!SDL_ResumeAudioStreamDevice(stream))
				{
					PortSessionLog(PORT_SESSION_AUDIO, true, "device resume failed; timer fallback: %.200s", SDL_GetError());
					if (gSessionAudio)
					{
						SDL_LockMutex(lock);
						mediaStreamActive = false;
						SDL_UnlockMutex(lock);
					}
					SDL_DestroyAudioStream(stream);
					stream = NULL;
					SDL_QuitSubSystem(SDL_INIT_AUDIO);
				}
			}
			else
			{
				PortSessionLog(PORT_SESSION_AUDIO, true, "device stream open failed; timer fallback: %.200s", SDL_GetError());
				SDL_QuitSubSystem(SDL_INIT_AUDIO);
			}
		}
		else
			PortSessionLog(PORT_SESSION_AUDIO, true, "audio subsystem init failed; timer fallback: %.200s", SDL_GetError());
	}
	const char *mon = SDL_getenv("BEA_AUDIO_MONITOR");
	if (virt && mon && mon[0] && mon[0] != '0' && !monitor)
	{
		// no callback: the device can never pull a mix, it only plays what Mix pushed
		monitorAudioInit = SDL_InitSubSystem(SDL_INIT_AUDIO);
		SDL_AudioSpec spec = {SDL_AUDIO_S16LE, 2, kRate};
		if (monitorAudioInit)
			monitor = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
		monitorPlaying = false;
		if (!monitor)
		{
			fprintf(stderr, PORT_LOG_PREFIX "audio monitor not opened: %s\n", SDL_GetError());
			if (monitorAudioInit)
				SDL_QuitSubSystem(SDL_INIT_AUDIO);
			monitorAudioInit = false;
		}
	}
	if (!stream)
	{
		// Publish the ID while holding the same lock the callback takes. Even dispatch during SDL_AddTimer cannot see
		// an unpublished generation and accidentally cancel the newly created timer.
		SDL_LockMutex(lock);
		timerLast = SDL_GetTicksNS();
		timerFrac = 0;
		timer = SDL_AddTimer(10, TimerTick, NULL);
		SDL_UnlockMutex(lock);
		if (!timer) PortSessionLog(PORT_SESSION_AUDIO, true, "audio timer start failed: %.200s", SDL_GetError());
	}
	// so a run's log shows where the sound went (SDL's "dummy" driver and the timer clock are silent)
	static const char *sLogged;
	static char sMonitor[96];
	const char *where = stream ? SDL_GetCurrentAudioDriver() : virt ? "virtual clock, no device" : "timer clock, no device";
	if (monitor)
	{
		snprintf(sMonitor, sizeof(sMonitor), "virtual clock, monitor %s", SDL_GetCurrentAudioDriver());
		where = sMonitor;
	}
	if (!sLogged || strcmp(sLogged, where))
		fprintf(stderr, PORT_LOG_PREFIX "audio %s\n", sLogged = where);
	if (gSessionAudio)
	{
		PortSessionLog(PORT_SESSION_AUDIO, false, "mode=%s driver=%s mix_rate=%d mix_channels=2 mix_format=S16LE "
			"monitor=%d", stream ? "device_callback" : virt ? "virtual" : timerOnly ? "requested_timer" : "timer_fallback",
			SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none", kRate, monitor ? 1 : 0);
		SDL_AudioStream *output = stream ? stream : monitor;
		if (output)
		{
			SDL_AudioDeviceID id = SDL_GetAudioStreamDevice(output);
			const char *name = SDL_GetAudioDeviceName(id);
			PortSessionLog(PORT_SESSION_AUDIO, false, "playback_device=%u name=%.160s", (unsigned)id,
				name ? name : "unavailable");
			SDL_AudioSpec actual{};
			int quantum = 0;
			if (SDL_GetAudioDeviceFormat(id, &actual, &quantum))
				PortSessionLog(PORT_SESSION_AUDIO, false, "playback_device=%u output_rate=%d output_channels=%d "
					"output_format=%04x quantum_frames=%d", (unsigned)id,
					actual.freq, actual.channels, (unsigned)actual.format, quantum);
			else PortSessionLog(PORT_SESSION_AUDIO, true, "playback device format unavailable: %.200s", SDL_GetError());
		}
	}
}

void Mixer::Stop()
{
	if (--users)
		return;
	// Retire before cancellation and teardown. An in-flight callback either completed while holding this mutex, or
	// will observe its old ID and return without touching device-lifetime state. Never wait for it with the mutex held.
	SDL_LockMutex(lock);
	SDL_TimerID retiredTimer = timer;
	timer = 0;
	SDL_UnlockMutex(lock);
	if (retiredTimer)
		SDL_RemoveTimer(retiredTimer);
	if (stream)
	{
		if (gSessionAudio)
		{
			SDL_LockMutex(lock);
			mediaStreamActive = false;
			if (streamGeneration == ~Uint64(0)) generationExhausted = true; else ++streamGeneration;
			SDL_UnlockMutex(lock);
		}
		SDL_DestroyAudioStream(stream);
		stream = NULL;
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	}
	SDL_LockMutex(lock);
	dcPrevIn[0] = dcPrevIn[1] = 0.0f;
	dcPrevOut[0] = dcPrevOut[1] = 0.0f;
	limGain = 1.0f;
	SDL_free(feedBuf);
	feedBuf = NULL;
	feedBufFrames = 0;
	if (monitor)
	{
		SDL_DestroyAudioStream(monitor);
		monitor = NULL;
		if (monitorAudioInit)
			SDL_QuitSubSystem(SDL_INIT_AUDIO);
		monitorAudioInit = false;
	}
	FinishWav();
	if (trace)
	{
		fclose(trace);
		trace = NULL;
	}
	SDL_UnlockMutex(lock);
	MediaSnapshot(NULL, "device-stop");
	PortSessionSummary();
}

// ---- the device

struct Sound final : public IDirectSound8
{
	LONG refs = 1;
	Sound() { gMixer.Start(); }
	~Sound() { gMixer.Stop(); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID *out) override
	{
		*out = this;
		AddRef();
		return S_OK;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)__atomic_add_fetch(&refs, 1, __ATOMIC_ACQ_REL); }
	ULONG STDMETHODCALLTYPE Release() override
	{
		LONG r = __atomic_sub_fetch(&refs, 1, __ATOMIC_ACQ_REL);
		if (!r)
			Destroy(this);
		return (ULONG)r;
	}
	HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER *out, IUnknown *unk) override
	{
		if (out)
			*out = NULL;
		if (unk)
			return DSERR_NOAGGREGATION;
		if (!d || !out)
			return DSERR_INVALIDPARAM;
		const WAVEFORMATEX *w = d->lpwfxFormat;
		bool primary = (d->dwFlags & DSBCAPS_PRIMARYBUFFER) != 0;
		bool invalid = primary ? (d->dwBufferBytes != 0 || w != NULL)
							   : (d->dwBufferBytes < 4 || d->dwBufferBytes > 0x0FFFFFFF || (w && !ValidPcmFormat(w)));
		if (invalid)
		{
			CallLog("CreateSoundBuffer ds=%08lX flags=%lx bytes=%lu tag=%u ch=%u rate=%lu bits=%u alg3d=%08lx out=00000000 hr=%lx",
					P(this), (unsigned long)d->dwFlags, (unsigned long)d->dwBufferBytes, w ? w->wFormatTag : 0, w ? w->nChannels : 0,
					w ? (unsigned long)w->nSamplesPerSec : 0UL, w ? w->wBitsPerSample : 0,
					d->dwSize >= sizeof(DSBUFFERDESC) ? (unsigned long)d->guid3DAlgorithm.Data1 : 0UL, (unsigned long)DSERR_INVALIDPARAM);
			return DSERR_INVALIDPARAM;
		}
		Buffer *created = NULL;
		HRESULT hr = Buffer::CreateTransactional(d, NULL, &created);
		if (FAILED(hr) || !created)
		{
			CallLog("CreateSoundBuffer ds=%08lX flags=%lx bytes=%lu tag=%u ch=%u rate=%lu bits=%u alg3d=%08lx out=00000000 hr=%lx",
					P(this), (unsigned long)d->dwFlags, (unsigned long)d->dwBufferBytes, w ? w->wFormatTag : 0, w ? w->nChannels : 0,
					w ? (unsigned long)w->nSamplesPerSec : 0UL, w ? w->wBitsPerSample : 0,
					d->dwSize >= sizeof(DSBUFFERDESC) ? (unsigned long)d->guid3DAlgorithm.Data1 : 0UL, (unsigned long)DSERR_OUTOFMEMORY);
			return DSERR_OUTOFMEMORY;
		}
		*out = reinterpret_cast<IDirectSoundBuffer *>(static_cast<IDirectSoundBuffer8 *>(created));
		CallLog("CreateSoundBuffer ds=%08lX flags=%lx bytes=%lu tag=%u ch=%u rate=%lu bits=%u alg3d=%08lx out=%08lX hr=0", P(this),
				(unsigned long)d->dwFlags, (unsigned long)d->dwBufferBytes, w ? w->wFormatTag : 0, w ? w->nChannels : 0,
				w ? (unsigned long)w->nSamplesPerSec : 0UL, w ? w->wBitsPerSample : 0,
				d->dwSize >= sizeof(DSBUFFERDESC) ? (unsigned long)d->guid3DAlgorithm.Data1 : 0UL, P(*out));
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS c) override
	{
		if (!c || c->dwSize < sizeof(DSCAPS))
			return DSERR_INVALIDPARAM;
		DWORD size = c->dwSize;
		memset(c, 0, size);
		c->dwSize = size;
		c->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT | DSCAPS_CONTINUOUSRATE |
					 DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;
		c->dwMinSecondarySampleRate = DSBFREQUENCY_MIN;
		c->dwMaxSecondarySampleRate = DSBFREQUENCY_MAX;
		c->dwPrimaryBuffers = 1;
		if (PortCeLayer && PortCeLayer())
		{
			c->dwMaxHwMixingAllBuffers = 64;
			c->dwMaxHwMixingStaticBuffers = 64;
			c->dwFreeHwMixingAllBuffers = 64;
			c->dwFreeHwMixingStaticBuffers = 64;
			c->dwMaxHw3DAllBuffers = 64;
			c->dwMaxHw3DStaticBuffers = 64;
			c->dwFreeHw3DAllBuffers = 64;
			c->dwFreeHw3DStaticBuffers = 64;
		}
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER src, LPDIRECTSOUNDBUFFER *out) override
	{
		if (out)
			*out = NULL;
		if (!src || !out)
			return DSERR_INVALIDPARAM;
		Buffer *s = static_cast<Buffer *>(reinterpret_cast<IDirectSoundBuffer8 *>(src));
		if ((s->flags & DSBCAPS_PRIMARYBUFFER) || !s->data || (s->data->bytes && !s->data->bytesPtr))
			return DSERR_INVALIDPARAM;
		DSBUFFERDESC d;
		memset(&d, 0, sizeof(d));
		d.dwSize = sizeof(d);
		d.dwFlags = s->flags;
		d.dwBufferBytes = s->Bytes();
		d.lpwfxFormat = &s->format;
		// a duplicate shares its source's memory (DirectSound's rule) and starts stopped at position 0
		Buffer *dup = NULL;
		HRESULT hr = Buffer::CreateTransactional(&d, s->data, &dup);
		if (FAILED(hr) || !dup)
			return DSERR_OUTOFMEMORY;
		*out = reinterpret_cast<IDirectSoundBuffer *>(static_cast<IDirectSoundBuffer8 *>(dup));
		CallLog("DuplicateSoundBuffer ds=%08lX src=%08lX new=%08lX hr=0", P(this), P(src), P(*out));
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD level) override
	{
		CallLog("SetCooperativeLevel ds=%08lX level=%lu hr=0", P(this), (unsigned long)level);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Compact() override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD c) override { *c = 4; return DS_OK; }	// DSSPEAKER_STEREO
	HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD) override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE Initialize(const GUID *) override { return DSERR_ALREADYINITIALIZED; }
	HRESULT STDMETHODCALLTYPE VerifyCertification(LPDWORD c) override { *c = 0; return DS_OK; }
};
void MediaSnapshot(const Buffer *target, const char *operation)
{
	if (!gSessionAudio) return;
	int savedError = errno;
#ifdef _WIN32
	DWORD savedLastError = GetLastError();
#endif
	unsigned serial = 0, music = 0, film = 0, other = 0;
	int kind = -1;
	Uint64 m, f, both, callbacks, samples, failures, queueFrame, retired;
	bool currentGeneration;
	unsigned demand;
	int last, high;
	SDL_LockMutex(gMixer.lock);
	if (target) { serial = target->mediaSerial; kind = target->mediaKind; }
	if (target && kind != PORT_SESSION_MUSIC && kind != PORT_SESSION_FILM)
	{
		SDL_UnlockMutex(gMixer.lock);
		errno = savedError;
#ifdef _WIN32
		SetLastError(savedLastError);
#endif
		return;
	}
	for (int i = 0; i < gMixer.numVoices; ++i)
	{
		int role = gMixer.voices[i]->mediaKind;
		if (role == PORT_SESSION_MUSIC) ++music;
		else if (role == PORT_SESSION_FILM) ++film;
		else ++other;
	}
	m = gMixer.musicFrames; f = gMixer.filmFrames; both = gMixer.bothRoleFrames;
	callbacks = gMixer.callbackFrames; demand = gMixer.callbackMaxFrames;
	last = gMixer.queueLastBytes; high = gMixer.queueMaxBytes;
	samples = gMixer.queueSamples; failures = gMixer.queueFailures; queueFrame = gMixer.queueAtMixed;
	retired = gMixer.retiredQueueObservations;
	currentGeneration = gMixer.mediaStreamActive && !gMixer.generationExhausted && gMixer.queueGeneration == gMixer.streamGeneration;
	SDL_UnlockMutex(gMixer.lock);
	if (!target)
	{
		// Stage the bounded stop snapshot for the existing final summary even if the ordinary event budget is full.
		// The mixer mutex is released first; this adds no callback formatting, allocation or output.
		PortSessionFinalMedia finalMedia = {m, f, both, callbacks, samples, failures, queueFrame, retired,
			demand, last, high, currentGeneration ? 1u : 0u};
		PortSessionSetFinalMedia(&finalMedia);
	}
	PortSessionLog(PORT_SESSION_AUDIO, false, "media operation=%s buffer=%u role=%s music_voices=%u film_voices=%u other_voices=%u "
		"mixed_music_frames=%llu mixed_film_frames=%llu mixed_both_role_frames=%llu",
		operation, serial, kind == PORT_SESSION_MUSIC ? "music" : kind == PORT_SESSION_FILM ? "film" : "summary", music, film, other,
		(unsigned long long)m, (unsigned long long)f, (unsigned long long)both);
	PortSessionLog(PORT_SESSION_AUDIO, false, "media callback_frames=%llu demand_max_frames=%u queued_input_last_bytes=%d "
		"queued_input_max_bytes=%d queue_samples=%llu queue_failures=%llu queue_mix_frame=%llu "
		"queue_current_generation=%d retired_queue_observations=%llu input=44100Hz/S16LE/stereo",
		(unsigned long long)callbacks, demand, last, high, (unsigned long long)samples, (unsigned long long)failures,
		(unsigned long long)queueFrame, currentGeneration ? 1 : 0, (unsigned long long)retired);
	errno = savedError;
#ifdef _WIN32
	SetLastError(savedLastError);
#endif
}

} // namespace

#ifdef CE_VERSION
// The music worker owns the locked destination and keeps its buffer alive until this returns. Decode happens before
// this call; the mixer lock protects only the bounded in-memory publication, never the file/decoder read.
void PortAudioPublishMusicHalf(void *destination, const void *decoded, DWORD bytes)
{
	SDL_LockMutex(gMixer.lock);
	memcpy(destination, decoded, bytes);
	SDL_UnlockMutex(gMixer.lock);
}
#endif

// Opaque caller values are compared with registered replacement buffers, never blindly dereferenced.
bool PortAudioMediaRole(const void *target, PortSessionCategory category)
{
	if (!gSessionAudio || !target || (category != PORT_SESSION_MUSIC && category != PORT_SESSION_FILM)) return false;
	int savedError = errno;
#ifdef _WIN32
	DWORD savedLastError = GetLastError();
#endif
	bool found = false;
	SDL_LockMutex(gMixer.lock);
	for (Buffer *b = gMixer.mediaBuffers; b; b = b->mediaNext)
		if (reinterpret_cast<const void *>(static_cast<const IDirectSoundBuffer8 *>(b)) == target)
		{
			if (b->mediaKind == -1 || b->mediaKind == category)
			{
				b->mediaKind = category;
				found = true;
			}
			break;
		}
	SDL_UnlockMutex(gMixer.lock);
	errno = savedError;
#ifdef _WIN32
	SetLastError(savedLastError);
#endif
	return found;
}

// Ordinary-session observation only. This never advances the mixer or calls a buffer method: the music worker
// already owns its buffer lifetime, while the mixer mutex protects the cursor and voice list. No addresses or PCM.
bool PortAudioStreamSnapshot(IDirectSoundBuffer *target, unsigned long long *ns, unsigned long long *mixed,
							 unsigned *voices, unsigned *playBytes)
{
	if (!gSessionAudio) return false;
	int savedError = errno;
#ifdef _WIN32
	DWORD savedLastError = GetLastError();
#endif
	bool found = false;
	SDL_LockMutex(gMixer.lock);
	*ns = SDL_GetTicksNS();
	*mixed = gMixer.mixed;
	*voices = (unsigned)gMixer.numVoices;
	for (int i = 0; i < gMixer.numVoices; ++i)
	{
		Buffer *b = gMixer.voices[i];
		if (reinterpret_cast<IDirectSoundBuffer *>(static_cast<IDirectSoundBuffer8 *>(b)) == target)
		{
			*playBytes = (unsigned)b->cursor * b->format.nBlockAlign;
			found = true;
			break;
		}
	}
	SDL_UnlockMutex(gMixer.lock);
	errno = savedError;
#ifdef _WIN32
	SetLastError(savedLastError);
#endif
	return found;
}

// Patch 0187: the mixer's frame count (plus one) when the buffer's latest position notification fired, comparable with the
// frame count PortAudioStreamSnapshot returns, or 0 if it is unknown (not an ordinary session, not a playing music buffer, or
// no notification since it started). Read-only like the snapshot above; no clock is read.
unsigned long long PortAudioStreamNotifyMixed(IDirectSoundBuffer *target)
{
	if (!gSessionAudio) return 0;
	int savedError = errno;
#ifdef _WIN32
	DWORD savedLastError = GetLastError();
#endif
	unsigned long long mixedPlusOne = 0;
	SDL_LockMutex(gMixer.lock);
	for (int i = 0; i < gMixer.numVoices; ++i)
	{
		Buffer *b = gMixer.voices[i];
		if (reinterpret_cast<IDirectSoundBuffer *>(static_cast<IDirectSoundBuffer8 *>(b)) == target)
		{
			mixedPlusOne = b->lastNotifyMixed;
			break;
		}
	}
	SDL_UnlockMutex(gMixer.lock);
	errno = savedError;
#ifdef _WIN32
	SetLastError(savedLastError);
#endif
	return mixedPlusOne;
}

extern "C" HRESULT WINAPI DirectSoundEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx)
{
	cb(NULL, "Primary Sound Driver", "", ctx);
	return DS_OK;
}

extern "C" HRESULT WINAPI DirectSoundCreate8(const GUID *g, LPDIRECTSOUND8 *out, IUnknown *unk)
{
	if (out)
		*out = NULL;
	if (unk)
		return DSERR_NOAGGREGATION;
	if (!out)
		return DSERR_INVALIDPARAM;
	Sound *s = Make<Sound>();
	if (!s)
		return DSERR_OUTOFMEMORY;
	*out = s;
	CallLog("DirectSoundCreate8 guid=%08lx out=%08lX hr=0", g ? (unsigned long)g->Data1 : 0UL, P(*out));
	return DS_OK;
}

extern "C" HRESULT WINAPI DirectSoundCreate(const GUID *g, LPDIRECTSOUND *out, IUnknown *u)
{
	return DirectSoundCreate8(g, (LPDIRECTSOUND8 *)out, u);
}
