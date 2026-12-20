#ifndef BEA_SEALED /* ce: 0061 */
#include "../platform/common/portlog.h"
#endif /* ce */
// PCMusicStream.cpp: the PC's streamed music (not in Stuart's release; rebuilt from the retail object
// 00527e60..00528680; the file name is not known). CPCMusic (PCMusic.cpp) plays each .ogg track through a
// looping 512 KB DirectSound buffer that a worker thread refills half by half from a COggFileRead: the buffer's
// two position notifications ask for the half just played, a fourth event asks for a new track and a fifth
// stops the thread. Tracks must be 44.1 kHz stereo.

#define PCMUSICSTREAM_CPP
#define _MBCS
#include "common.h"
#include <tchar.h>
#include <dsound.h>
#include "SoundManager.h"
#include "OggFileRead.h"
#include "mathsconst.h"
#include "debuglog.h"

// FUNCTION: 0x00527e60 init:ZERO_FVECTOR
// FUNCTION: 0x00527e80 init:ID_FMATRIX

#define STREAM_BUFFER_SIZE	0x80000
#define STREAM_HALF			(STREAM_BUFFER_SIZE / 2)

static DWORD				sWaitResult;			// 0089bea8: the event the thread last woke for
#ifndef BEA_SEALED /* ce: 0314 */
#include "ce_hooks.h"	// Port: the CE hook points (port/game/ce_hooks.h)
#endif /* ce */
bool						MUSIC_STREAM_FINISHED;	// 0089beac: the track ran out (CPCMusic::DeviceGetTrackFinished)
#ifndef BEA_SEALED /* ce: 0062 0314 */

// Port: publish worker completion to the main-thread playlist poll without changing the matching source layout.
// Every port write and poll, including faithful/private paths, uses the same atomic access.
static void SetMusicStreamFinished(bool finished)
{
	__atomic_store_n(&MUSIC_STREAM_FINISHED, finished, __ATOMIC_RELEASE);
}
bool GetMusicStreamFinished()
{
	ce_hook_audio_clock(CE_AUDIO_FINISHED_POLL, 0);	// CE hook point (port/game/ce_hooks.h)
	return __atomic_load_n(&MUSIC_STREAM_FINISHED, __ATOMIC_ACQUIRE);
}
#endif /* ce */
static BOOL					sThreadAwake;			// 0089beb0
static HANDLE				sThread;				// 0089beb4
static HANDLE				sPlayEvent;				// 0089beb8: a new track
static HANDLE				sQuitEvent;				// 0089bebc
static HANDLE				sSecondHalfEvent;		// 0089bec0: the play position reached the end (refill the second half)
static HANDLE				sFirstHalfEvent;		// 0089bec4: the play position reached the middle (refill the first half)
static IDirectSoundBuffer	*sBuffer;				// 0089bec8
static DWORD				sBytesStreamed;			// 0089becc
static int					sSilentHalves;			// 0089bed0: halves padded with silence since the track ended
static char					sTrackName[256];		// 0089bed4
static CBaseWaveFileRead	*sReader;				// 0089bfd4

void	PlayMusicStream(char *filename);
void	StopMusicStream();
#ifndef BEA_SEALED /* ce: 0113 */
void	ShutdownMusicStream();			// Port (patch 0113): InitMusicStream shuts an earlier stream down first
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0035 0058 0131 0397 */
bool	PortClockVirtual();				// Port (patch 0035): port/platform/common/clock.cpp
static int	MusicStreamHandle(DWORD result);
#ifdef CE_VERSION
bool PortCeLayer();
static unsigned sCeConsecutiveOpenFailures;
static bool sCeStreamAdmission, sCeStreamLockReady;
static bool sCeStreamPending, sCeStreamStopped;
static CRITICAL_SECTION sCeStreamLock;

// Ordinary CE alone uses staged refills. Forced CE drawing in a replay/recording must retain the original path.
static bool sPortSafeMusicRefill;
static BYTE sPortMusicRefill[STREAM_HALF];
void PortAudioPublishMusicHalf(void *, const void *, DWORD);
static bool PortSafeMusicRefill()
{
	if (!PortCeLayer() || PortClockVirtual()) return false;
	const char *names[] = {"BEA_PORT_CLOCK", "BEA_PORT_TAPE", "BEA_PORT_PROBES", "BEA_PORT_RECORD"};
	for (const char *name : names)
	{
		const char *value = getenv(name);
		if (value && *value) return false;
	}
	return true;
}

// Port (patch 0058): requests and the whole worker operation share one recursive lock. Stop waits for an in-flight
// open/fill, then returns with no start left to run. The worker itself calls Stop on EOF/error, hence recursion.
class CPortMusicStreamGuard
{
	bool mLocked;
public:
	CPortMusicStreamGuard() : mLocked(sCeStreamLockReady)
	{ if (mLocked) EnterCriticalSection(&sCeStreamLock); }
	~CPortMusicStreamGuard()
	{ if (mLocked) LeaveCriticalSection(&sCeStreamLock); }
};
#endif
void	PumpMusicStream();
#endif /* ce */

#ifndef BEA_SEALED /* ce: 0073 0132 0187 */
#ifdef CE_VERSION
// A bounded read-only witness of refill timing. Admission is cached before starting the worker; excluded routes
// never read the observation clock, cursor, voice list or diagnostic sequence. This is underrun risk, not audibility.
bool PortAudioStreamSnapshot(IDirectSoundBuffer *, unsigned long long *, unsigned long long *, unsigned *, unsigned *);
unsigned long long PortAudioStreamNotifyMixed(IDirectSoundBuffer *);	// patch 0187: the mixer's frame count (plus one) at the latest position notification, 0 if unknown
static bool sPortRefillDiagnostics;
static bool sPortRefillOrderKnown, sPortRefillOrderPending;
static unsigned sPortRefillExpectedHalf, sPortRefillOrderLines;
static unsigned sPortRefillSequence, sPortRefillNormalLines, sPortRefillRiskLines, sPortRefillLastHalf;
static unsigned long long sPortRefillLastNs;
struct CPortRefillObservation
{
    unsigned long long ns=0, mixed=0, notifyMixed=0;
    unsigned voices=0, play=0;
    bool playing=false;
};
static CPortRefillObservation PortRefillObservation()
{
    CPortRefillObservation out;
    if (sPortRefillDiagnostics)
        out.playing=PortAudioStreamSnapshot(sBuffer,&out.ns,&out.mixed,&out.voices,&out.play);
    if (out.playing) out.notifyMixed=PortAudioStreamNotifyMixed(sBuffer);
    return out;
}
static void PortRefillForget()
{
    if (!sPortRefillDiagnostics) return;
    sPortRefillOrderKnown = false;
    sPortRefillOrderPending = false;
}
// Worker-only observation of accepted refill wakes. An anomaly says nothing about audible output; event coalescing
// and bounded logs mean absence cannot rule out missed wakes. The CE stream guard owns this state.
static void PortRefillOrder(DWORD offset)
{
    if (!sPortRefillDiagnostics || !sPortRefillOrderKnown) return;
    unsigned half = offset / STREAM_HALF;
    if (half == sPortRefillExpectedHalf) { sPortRefillExpectedHalf ^= 1u; return; }
    sPortRefillOrderKnown = false;
    PortSessionObserve(PORT_OBS_MUSIC_ORDER_ANOMALIES); // patch 0187: counted before the line cap
    if (sPortRefillOrderLines >= 8u) { PortSessionObserve(PORT_OBS_MUSIC_LINES_DROPPED); return; } // bounded for the process as well as once per playback epoch
    ++sPortRefillOrderLines;
    PortSessionLog(PORT_SESSION_MUSIC, false,
        "refill order anomaly expected_half=%u handled_half=%u (handled wakes only; audible output unknown)",
        sPortRefillExpectedHalf, half);
}
static void PortRefillReport(DWORD offset,const CPortRefillObservation &before)
{
    if (!sPortRefillDiagnostics) return;
    CPortRefillObservation after=PortRefillObservation();
    unsigned long long since=sPortRefillLastNs&&before.ns>=sPortRefillLastNs?before.ns-sPortRefillLastNs:0;
    unsigned long long elapsed=after.ns>=before.ns?after.ns-before.ns:0;
    unsigned long long consumed=after.mixed>=before.mixed?after.mixed-before.mixed:0;
    unsigned requested=offset/STREAM_HALF;
    bool risk=(before.playing&&before.play/STREAM_HALF==requested)||
              (after.playing&&after.play/STREAM_HALF==requested)||consumed>=STREAM_HALF/4;
    // Patch 0187: the summary's observations are counted here, before the line budgets below can hide an event. A pair is a
    // refill of the same half within half a second of the previous one: two refill sources servicing one buffer. The age is the
    // audio mixed since the buffer's latest position notification, in microseconds of 44.1 kHz frames; no clock is read.
    const unsigned long long ageFrames=before.notifyMixed&&before.mixed+1>=before.notifyMixed?before.mixed+1-before.notifyMixed:0;
    const unsigned long long ageUs=ageFrames*1000000ull/44100;
    const bool pair=sPortRefillLastNs&&since<500000000ull&&requested==sPortRefillLastHalf;
    PortSessionObserveMax(PORT_OBS_MUSIC_REFILL_US_MAX,elapsed/1000>0xffffffffull?0xffffffffu:(unsigned)(elapsed/1000));
    PortSessionObserveMax(PORT_OBS_MUSIC_NOTIFY_AGE_US_MAX,ageUs>0xffffffffull?0xffffffffu:(unsigned)ageUs);
    if (risk) PortSessionObserve(PORT_OBS_MUSIC_RISK_REFILLS);
    if (pair) PortSessionObserve(PORT_OBS_MUSIC_PAIR_REFILLS);
    sPortRefillLastHalf=requested;
    ++sPortRefillSequence; sPortRefillLastNs=after.ns;
    unsigned &lines=risk?sPortRefillRiskLines:sPortRefillNormalLines;
    if (lines>=(risk?16u:128u)) { PortSessionObserve(PORT_OBS_MUSIC_LINES_DROPPED); return; }
    ++lines;
    PortSessionLog(PORT_SESSION_MUSIC,risk,
        "refill seq=%u requested_half=%u begin_play_half=%u end_play_half=%u playing=%u/%u "
        "since_previous_ns=%llu refill_ns=%llu mixer_frames=%llu/%llu total_active_voices=%u/%u "
        "underrun_risk=%u (own process mixer; not audible-output or second-process proof)",
        sPortRefillSequence,requested,before.play/STREAM_HALF,after.play/STREAM_HALF,
        (unsigned)before.playing,(unsigned)after.playing,since,elapsed,before.mixed,after.mixed,
        before.voices,after.voices,(unsigned)risk);
}
#endif

#endif /* ce */
// Tests HasFormat's result as a bool (test al,al, 00528007) though both readers return BOOL: this file saw a bool
// declaration (the PCMUSICSTREAM_CPP views in WavRead.h and OggFileRead.h).
DWORD	MusicStreamThread(LPVOID)	// FUNCTION: 0x00527f50
{
	HANDLE	events[4] = { sPlayEvent, sFirstHalfEvent, sSecondHalfEvent, sQuitEvent };
#ifndef BEA_SEALED /* ce: 0035 */
#else
	DWORD	offset;
	void	*data1, *data2;
	DWORD	size1, size2;
	UINT	got;
#endif /* ce */

	while (1)
	{
		sThreadAwake = FALSE;
		DWORD result = WaitForMultipleObjects(4, events, FALSE, INFINITE);
		if (result == WAIT_FAILED)
		{
#ifndef BEA_SEALED /* ce: 0061 0132 */
#ifdef CE_VERSION
			DWORD portError = GetLastError();
			if (sPortRefillDiagnostics) { CPortMusicStreamGuard guard; PortRefillForget(); }
			PortSessionCount(PORT_COUNT_MUSIC_WAIT_FAILED);
			PortSessionLog(PORT_SESSION_MUSIC, true, "worker wait failed error=%lu", (unsigned long)portError);
#endif
#endif /* ce */
			GetLastError();
			Sleep(100);
			continue;
		}

		sWaitResult = result;
		sThreadAwake = TRUE;
#ifndef BEA_SEALED /* ce: 0035 0058 0132 */
		if (MusicStreamHandle(result))
			return 0;
	}
}

// Port (patch 0035): the thread's handling of one wake, unchanged; returns 1 on the quit event. Under the virtual clocks
// no thread runs it: PumpMusicStream does, on the main thread, so the track's end is seen at the same Present every
// run (with a thread it depended on when the thread ran: level 221's music changed track at Present 9098 or 9099).
static int	MusicStreamHandle(DWORD result)
{
#ifdef CE_VERSION
	CPortMusicStreamGuard guard;
	if (sCeStreamLockReady)
	{
		if (result == 0)
		{
			// A wake may have consumed its auto-reset event before Stop acquired the lock. Only a pending request
			// authorizes a start; a later request may be served by this wake, and its event must then be cleared too.
			if (!sCeStreamPending) return 0;
			sCeStreamPending = false;
			sCeStreamStopped = false;
			ResetEvent(sPlayEvent);
		}
		else if ((result == 1 || result == 2) && (sCeStreamStopped || sCeStreamPending))
		{
			PortRefillForget(); // this consumed wake is not handled, so subsequent order is unknown
			return 0; // a consumed refill from the stopped/replaced track cannot cancel the new request
		}
	}
#endif
	DWORD	offset;
	void	*data1, *data2;
	DWORD	size1, size2;
	UINT	got;

	{
#endif /* ce */
		switch (result)
		{
		case 0:		// a new track
			sReader->Close();
#ifndef BEA_SEALED /* ce: 0073 */
#ifdef CE_VERSION
			if (sPortRefillDiagnostics) { sPortRefillSequence=0; sPortRefillLastNs=0; }
#endif
#endif /* ce */
			sSilentHalves = 0;
			sBytesStreamed = 0;
			sReader->Open(sTrackName);
#ifndef BEA_SEALED /* ce: 0061 */
#ifdef CE_VERSION
			PortSessionAsset(PORT_SESSION_MUSIC, "worker open attempted", sTrackName);
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0062 */
			SetMusicStreamFinished(false);
#else
			MUSIC_STREAM_FINISHED = false;
#endif /* ce */
			if (sReader->HasFormat() && (sReader->GetChannels() == 2) && (sReader->GetSampleRate() == 44100))
			{
				if (sBuffer)
				{
					DWORD	status;
					sBuffer->GetStatus(&status);
					if (status & (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING))
						break;
				}
				sBuffer->Lock(0, 0, &data1, &size1, &data2, &size2, DSBLOCK_ENTIREBUFFER);
#ifndef BEA_SEALED /* ce: 0061 */
				HRESULT portRead = sReader->Read(size1, (BYTE *)data1, &got);
#ifdef CE_VERSION
				if (FAILED(portRead)) { PortSessionCount(PORT_COUNT_MUSIC_READ_FAILED); PortSessionAsset(PORT_SESSION_MUSIC, "initial read failed", sTrackName, portRead); }
#endif
#else
				sReader->Read(size1, (BYTE *)data1, &got);
#endif /* ce */
				if (got == 0)
				{
#ifndef BEA_SEALED /* ce: 0061 0062 0397 */
#ifdef CE_VERSION
					PortSessionAsset(PORT_SESSION_MUSIC, "empty initial read", sTrackName);
					if (sCeStreamAdmission)
					{
						++sCeConsecutiveOpenFailures;
						if (sCeConsecutiveOpenFailures <= 16u)
							SetMusicStreamFinished(true);
						else
							PortSessionLog(PORT_SESSION_MUSIC, true, "stopping after %u consecutive music open failures", sCeConsecutiveOpenFailures);
					}
					else
					{
						SetMusicStreamFinished(true);
					}
#else
					SetMusicStreamFinished(true);
#endif
#else
					MUSIC_STREAM_FINISHED = true;
#endif /* ce */
					StopMusicStream();
					sBuffer->Unlock(data1, size1, data2, size2);
					break;
				}
				if (got < size1)
				{
					memset((BYTE *)data1 + got, 0, size1 - got);
					sSilentHalves++;
				}
				sBuffer->Unlock(data1, size1, data2, size2);
#ifndef BEA_SEALED /* ce: 0397 */
#ifdef CE_VERSION
				sCeConsecutiveOpenFailures = 0;
#endif
#endif /* ce */
				sBuffer->SetCurrentPosition(0);
#ifndef BEA_SEALED /* ce: 0061 0132 */
				HRESULT portPlay = sBuffer->Play(0, 0, DSBPLAY_LOOPING);
#ifdef CE_VERSION
				PortSessionAsset(PORT_SESSION_MUSIC, "buffer start", sTrackName, portPlay);
				if (SUCCEEDED(portPlay)) PortSessionMediaActive(PORT_SESSION_MUSIC, sBuffer, true);
				if (sPortRefillDiagnostics)
				{
					// Play may report success without a voice. The existing first-refill snapshot will decide whether
					// the new voice actually plays; until then its handled-wake order stays unknown.
					sPortRefillOrderKnown = false;
					sPortRefillOrderPending = SUCCEEDED(portPlay);
				}
#endif
#else
				sBuffer->Play(0, 0, DSBPLAY_LOOPING);
#endif /* ce */
				sBytesStreamed += size1;
			}
			else
#ifndef BEA_SEALED /* ce: 0061 0397 */
			{
#ifdef CE_VERSION
				PortSessionAsset(PORT_SESSION_MUSIC, "missing or unsupported format", sTrackName, -1);
				if (sCeStreamAdmission)
				{
					++sCeConsecutiveOpenFailures;
					if (sCeConsecutiveOpenFailures <= 16u)
						SetMusicStreamFinished(true);
					else
						PortSessionLog(PORT_SESSION_MUSIC, true, "stopping after %u consecutive music open failures", sCeConsecutiveOpenFailures);
				}
#endif
#endif /* ce */
				StopMusicStream();
#ifndef BEA_SEALED /* ce: 0061 */
			}
#endif /* ce */
			break;

		case 1:		// a half has played: refill it
		case 2:
#ifndef BEA_SEALED /* ce: 0061 */
		{
#endif /* ce */
			if (sSilentHalves > 2)
			{
#ifndef BEA_SEALED /* ce: 0061 */
#ifdef CE_VERSION
				PortSessionAsset(PORT_SESSION_MUSIC, "EOF drained", sTrackName);
#endif
#endif /* ce */
				StopMusicStream();
				sReader->Close();
				sSilentHalves = 0;
				sBytesStreamed = 0;
#ifndef BEA_SEALED /* ce: 0062 */
				SetMusicStreamFinished(true);
#else
				MUSIC_STREAM_FINISHED = true;
#endif /* ce */
				break;
			}
			switch (result)
			{
			case 1:	offset = 0;				break;
			case 2:	offset = STREAM_HALF;	break;
			}
#ifndef BEA_SEALED /* ce: 0073 */
#ifdef CE_VERSION
			CPortRefillObservation portRefillBefore=PortRefillObservation();
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0061 0131 */
			HRESULT portLock = sBuffer->Lock(offset, STREAM_HALF, &data1, &size1, &data2, &size2, 0);
#ifdef CE_VERSION
			// This music buffer has two fixed, non-wrapping halves. Refuse an unexpected lock rather than writing
			// directly into live mixer memory or overflowing the staging area.
			if (sPortSafeMusicRefill && (FAILED(portLock) || size1 != STREAM_HALF || size2 != 0 || !data1))
			{
				if (SUCCEEDED(portLock)) sBuffer->Unlock(data1, size1, data2, size2);
				PortSessionLog(PORT_SESSION_MUSIC, true, "music refill lock failed or had unexpected size");
				StopMusicStream();
				sReader->Close();
				sSilentHalves = 0;
				sBytesStreamed = 0;
				SetMusicStreamFinished(true);
				break;
			}
			BYTE *portData = sPortSafeMusicRefill ? sPortMusicRefill : (BYTE *)data1;
#else
			BYTE *portData = (BYTE *)data1;
#endif
			HRESULT portRead = sReader->Read(size1, portData, &got);
#ifdef CE_VERSION
			PortSessionCount(PORT_COUNT_MUSIC_REFILLS);
			if (got < size1) PortSessionCount(PORT_COUNT_MUSIC_SHORT_READS);
			if (FAILED(portRead)) { PortSessionCount(PORT_COUNT_MUSIC_READ_FAILED); PortSessionAsset(PORT_SESSION_MUSIC, "refill read failed", sTrackName, portRead); }
#endif
#else
			sBuffer->Lock(offset, STREAM_HALF, &data1, &size1, &data2, &size2, 0);
			sReader->Read(size1, (BYTE *)data1, &got);
#endif /* ce */
			if (got < size1)
			{
#ifndef BEA_SEALED /* ce: 0131 */
				memset(portData + got, 0, size1 - got);
#else
				memset((BYTE *)data1 + got, 0, size1 - got);
#endif /* ce */
				sSilentHalves++;
			}
#ifndef BEA_SEALED /* ce: 0131 */
#ifdef CE_VERSION
			if (sPortSafeMusicRefill) PortAudioPublishMusicHalf(data1, portData, size1);
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0073 0132 */
#ifdef CE_VERSION
			HRESULT portUnlock = sBuffer->Unlock(data1, size1, data2, size2);
			if (sPortRefillDiagnostics)
			{
				// A failed read/unlock or missing voice leaves wake history uncertain. Reuse the existing
				// pre-refill snapshot; do not add a callback, mixer or clock observation.
				if (FAILED(portRead) || FAILED(portUnlock) || !portRefillBefore.playing)
					PortRefillForget();
				else
				{
					if (sPortRefillOrderPending)
					{
						sPortRefillOrderPending = false;
						sPortRefillOrderKnown = true;
						sPortRefillExpectedHalf = 0;
					}
					PortRefillOrder(offset);
				}
			}
			PortRefillReport(offset,portRefillBefore);
#else
			sBuffer->Unlock(data1, size1, data2, size2);
#endif
#else
			sBuffer->Unlock(data1, size1, data2, size2);
#endif /* ce */
			sBytesStreamed += size1;
#ifndef BEA_SEALED /* ce: 0314 */
			ce_hook_audio_clock(CE_AUDIO_REFILL, size1);	// CE hook point (port/game/ce_hooks.h): inside the stream guard, any thread
#endif /* ce */
			break;

#ifndef BEA_SEALED /* ce: 0061 */
		}
#endif /* ce */
		case 3:		// shut down
#ifndef BEA_SEALED /* ce: 0132 */
#ifdef CE_VERSION
			PortRefillForget(); // quit also retires the guarded observation
#endif
#endif /* ce */
			sThreadAwake = FALSE;
#ifndef BEA_SEALED /* ce: 0035 */
			return 1;
#else
			return 0;
#endif /* ce */
		}
	}
#ifndef BEA_SEALED /* ce: 0035 */
	return 0;
#endif /* ce */
}

//******************************************************************************************
// Near miss: statement and local-layout order of the buffer description not yet reproduced.
void	InitMusicStream()	// FUNCTION: 0x005282b0
{
#ifndef BEA_SEALED /* ce: 0113 */
	// Port (patch 0113): a second initialisation shuts the first stream down. Saved options that differ from the
	// defaults in a sound setting make WinMain's options load re-initialise the sound before the window exists
	// (ReinitialiseSound, which also starts the front end's track), and CSystem::Init then initialises the music again.
	// This function used to replace the buffer, events, worker and reader without stopping the first stream, which
	// went on looping while its worker refilled the new buffer. Whether Windows' DirectSound lets that window-less
	// first initialisation succeed is not measured; the port's does.
	if (sBuffer)
	{
#ifdef CE_VERSION
		PortSessionLog(PORT_SESSION_MUSIC, false, "stream re-initialised: the earlier stream is shut down first");
#endif
		ShutdownMusicStream();
	}
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0058 0073 0131 0132 */
#ifdef CE_VERSION
	// Cache admission on the main thread before creating a worker. Faithful/private paths retain their behavior.
	sCeStreamAdmission = PortCeLayer();
	sPortRefillDiagnostics = PortSessionEnabled();
	sPortRefillOrderKnown = false;
	sPortRefillOrderPending = false;
	sPortSafeMusicRefill = PortSafeMusicRefill();
#endif
#endif /* ce */
	WAVEFORMATEX		wfx;
	DSBUFFERDESC		desc;
	IDirectSoundNotify	*notify;

	ZeroMemory(&wfx, sizeof(wfx));
	ZeroMemory(&desc, sizeof(desc));
#ifndef BEA_SEALED /* ce: 0397 */
#ifdef CE_VERSION
	sCeConsecutiveOpenFailures = 0;
#endif
#endif /* ce */
	wfx.wFormatTag = WAVE_FORMAT_PCM;
	wfx.nChannels = 2;
	wfx.nSamplesPerSec = 44100;
	wfx.wBitsPerSample = 16;
	wfx.nBlockAlign = 4;
	wfx.nAvgBytesPerSec = 44100 * 4;
	wfx.cbSize = 0;
	desc.dwSize = sizeof(desc);
	desc.dwBufferBytes = STREAM_BUFFER_SIZE;
	desc.dwFlags = DSBCAPS_LOCSOFTWARE | DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_CTRLVOLUME;	// 0x188 (00528336)
	desc.lpwfxFormat = &wfx;

	if (SOUND.GetDirectSound())
	{
		DWORD	id;

#ifndef BEA_SEALED /* ce: 0061 0087 */
		HRESULT portCreate = SOUND.GetDirectSound()->CreateSoundBuffer(&desc, &sBuffer, NULL);
#ifdef CE_VERSION
		if (sBuffer && PortSessionEnabled() && !PortAudioMediaRole(sBuffer, PORT_SESSION_MUSIC))
			PortSessionLog(PORT_SESSION_MUSIC, true, "stream media role assignment refused");
		PortSessionLog(PORT_SESSION_MUSIC, FAILED(portCreate) || !sBuffer, "stream buffer init result=%08lx available=%d bytes=%u", (unsigned long)portCreate, sBuffer ? 1 : 0, STREAM_BUFFER_SIZE);
#endif
#else
		SOUND.GetDirectSound()->CreateSoundBuffer(&desc, &sBuffer, NULL);
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0058 */
#ifdef CE_VERSION
		if (sCeStreamAdmission)
		{
			if (!sBuffer) return;
			InitializeCriticalSection(&sCeStreamLock);
			sCeStreamPending = false;
			sCeStreamStopped = true;
			sCeStreamLockReady = true;
		}
#endif
#endif /* ce */
		sFirstHalfEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
		sSecondHalfEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
		sQuitEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
		sPlayEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
#ifndef BEA_SEALED /* ce: 0035 */
		if (!PortClockVirtual())		// Port (patch 0035): the pump handles the stream instead
			sThread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)MusicStreamThread, NULL, 0, &id);
#else
		sThread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)MusicStreamThread, NULL, 0, &id);
#endif /* ce */

		notify = NULL;
		HRESULT	hr = sBuffer->QueryInterface(IID_IDirectSoundNotify, (void **)&notify);
		if (SUCCEEDED(hr))
		{
			DSBPOSITIONNOTIFY	pos[2];
			pos[0].dwOffset = STREAM_HALF;
			pos[0].hEventNotify = sFirstHalfEvent;
			pos[1].dwOffset = STREAM_BUFFER_SIZE - 2;
			pos[1].hEventNotify = sSecondHalfEvent;
			notify->SetNotificationPositions(2, pos);
		}
		notify->Release();

		sReader = new COggFileRead;
		memset(sTrackName, 0, sizeof(sTrackName));
		sSilentHalves = 0;
	}
}

//******************************************************************************************
void	ShutdownMusicStream()	// FUNCTION: 0x00528460
{
	if (sBuffer)
	{
		DWORD	code;

#ifndef BEA_SEALED /* ce: 0058 */
#ifdef CE_VERSION
		if (sCeStreamLockReady) StopMusicStream(); // releases its guard before the worker is joined below
#endif
#endif /* ce */
		SetEvent(sQuitEvent);
#ifndef BEA_SEALED /* ce: 0035 0183 */
		if (sThread)			// Port (patch 0035): no thread ran under the virtual clocks
		{
			do
			{
				Sleep(10);
				GetExitCodeThread(sThread, &code);
			}
			while (code == STILL_ACTIVE);
#else
		do
		{
			Sleep(10);
			GetExitCodeThread(sThread, &code);
		}
		while (code == STILL_ACTIVE);
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0183 */
			CloseHandle(sThread);	// Port (patch 0183): release the completed worker's handle
		}
#endif /* ce */
		sThread = NULL;

#ifndef BEA_SEALED /* ce: 0061 */
		HRESULT portStop = sBuffer->Stop();
#ifdef CE_VERSION
		PortSessionAsset(PORT_SESSION_MUSIC, "stop complete", sTrackName, portStop);
		if (SUCCEEDED(portStop)) PortSessionMediaActive(PORT_SESSION_MUSIC, sBuffer, false);
#endif
#else
		sBuffer->Stop();
#endif /* ce */
		sBuffer->Release();
		sBuffer = NULL;
		CloseHandle(sFirstHalfEvent);
		CloseHandle(sSecondHalfEvent);
		CloseHandle(sQuitEvent);
		CloseHandle(sPlayEvent);
		sFirstHalfEvent = NULL;
		sSecondHalfEvent = NULL;
		sQuitEvent = NULL;
		sPlayEvent = NULL;
		delete sReader;
		sReader = NULL;
		memset(sTrackName, 0, sizeof(sTrackName));
		sSilentHalves = 0;
	}
#ifndef BEA_SEALED /* ce: 0058 0397 */
#ifdef CE_VERSION
	sCeConsecutiveOpenFailures = 0;
	if (sCeStreamLockReady)
	{
		sCeStreamLockReady = false;
		DeleteCriticalSection(&sCeStreamLock);
	}
#endif
#endif /* ce */
}

//******************************************************************************************
// TCHAR code built with _MBCS: the name is compared and copied by the multibyte CRT (_mbsicmp 0055f8a1,
// _mbsnbcpy 0055f807).
void	PlayMusicStream(char *filename)	// FUNCTION: 0x00528540
{
#ifndef BEA_SEALED /* ce: 0058 0061 */
#ifdef CE_VERSION
	CPortMusicStreamGuard guard;
	PortSessionAsset(PORT_SESSION_MUSIC, sBuffer ? "play requested" : "play refused: no buffer", filename, sBuffer ? 0 : -1);
#endif
#endif /* ce */
	if (sBuffer)
	{
		DWORD	status;
		sBuffer->GetStatus(&status);
#ifndef BEA_SEALED /* ce: 0058 */
#ifdef CE_VERSION
		// A stale consumed wake can leave sThreadAwake set after Stop. It must not suppress a legitimate restart.
		bool requested = sCeStreamLockReady ? sCeStreamPending : (sThreadAwake && (sWaitResult == 0));
		if ((status & (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING)) || requested)
#else
		if ((status & (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING)) || (sThreadAwake && (sWaitResult == 0)))
#endif
#else
		if ((status & (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING)) || (sThreadAwake && (sWaitResult == 0)))
#endif /* ce */
		{
			if (!_tcsicmp(filename, sTrackName))
				return;
		}
		_tcsncpy(sTrackName, filename, 255);
#ifndef BEA_SEALED /* ce: 0062 */
		SetMusicStreamFinished(false);
#else
		MUSIC_STREAM_FINISHED = false;
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0058 */
#ifdef CE_VERSION
		if (sCeStreamLockReady) sCeStreamPending = true;
#endif
#endif /* ce */
		SetEvent(sPlayEvent);
#ifndef BEA_SEALED /* ce: 0035 */
		PumpMusicStream();		// Port (patch 0035): under the virtual clocks, start it now
	}
}

//******************************************************************************************
// Port (patch 0035): under the virtual clocks, handle every wake the stream thread would have had by now, on the calling
// (main) thread. GetStatus first brings the mix to the virtual time now, so the position notifications due by then are
// set whichever thread mixed; each event is then taken without waiting and handled as the thread would. Real time:
// nothing (the thread runs).
void	PumpMusicStream()
{
	if (!sBuffer || !PortClockVirtual())
		return;
	DWORD	status;
	sBuffer->GetStatus(&status);
	HANDLE	events[4] = { sPlayEvent, sFirstHalfEvent, sSecondHalfEvent, sQuitEvent };
	for (;;)
	{
		DWORD	result = WaitForMultipleObjects(4, events, FALSE, 0);
		if (result > 3)
			break;
		sWaitResult = result;
		sThreadAwake = TRUE;
		int	quit = MusicStreamHandle(result);
		sThreadAwake = FALSE;
		if (quit)
			break;
#endif /* ce */
	}
}

//******************************************************************************************
void	StopMusicStream()	// FUNCTION: 0x005285b0
{
#ifndef BEA_SEALED /* ce: 0058 0132 */
#ifdef CE_VERSION
	CPortMusicStreamGuard guard;
	PortRefillForget(); // stop invalidates this observation while the stream guard is held
	if (sCeStreamLockReady)
	{
		sCeStreamPending = false;
		sCeStreamStopped = true;
	}
#endif
#endif /* ce */
	if (sBuffer)
	{
#ifndef BEA_SEALED /* ce: 0061 */
		HRESULT portStop = sBuffer->Stop();
#ifdef CE_VERSION
		PortSessionAsset(PORT_SESSION_MUSIC, "stop complete", sTrackName, portStop);
		if (SUCCEEDED(portStop)) PortSessionMediaActive(PORT_SESSION_MUSIC, sBuffer, false);
#endif
#else
		sBuffer->Stop();
#endif /* ce */
		ResetEvent(sFirstHalfEvent);
		ResetEvent(sSecondHalfEvent);
#ifndef BEA_SEALED /* ce: 0058 */
#ifdef CE_VERSION
		if (sCeStreamLockReady) ResetEvent(sPlayEvent);
		else
#endif
#endif /* ce */
		ResetEvent((HANDLE)PlayMusicStream);		// sic: retail resets the function's address (005285d7)
	}
}

//******************************************************************************************
#ifndef BEA_SEALED /* ce: 0258 */
#ifdef CE_VERSION
// Port (patch 0258): the Museum cinema lowers the music under a film (port/game/ce_museum_music_duck.h): an extra gain in
// hundredths of a decibel, 0 whenever no Museum visit is active. Weak, so a build or test without the Museum links.
extern "C" long PortCeMuseumMusicDuck(void) __attribute__((weak));
#endif

#endif /* ce */
void	SetMusicStreamVolume(float volume)	// FUNCTION: 0x005285e0
{
#ifndef BEA_SEALED /* ce: 0058 */
#ifdef CE_VERSION
	CPortMusicStreamGuard guard;
#endif
#endif /* ce */
	if (sBuffer)
	{
		if (volume < 0.f)
			volume = 0.f;
		else if (volume > 1.f)
			volume = 1.f;

		float v = (float)pow(volume, 0.3f);
		if (v < 0.f)
			v = 0.f;
		else if (v > 1.f)
			v = 1.f;
#ifndef BEA_SEALED /* ce: 0258 */
#ifdef CE_VERSION
		long portVolume = int(v * 10000.f - 10000.f);
		if (PortCeMuseumMusicDuck)
			portVolume += PortCeMuseumMusicDuck();
		sBuffer->SetVolume(portVolume < -10000 ? -10000 : portVolume);
#else
		sBuffer->SetVolume(int(v * 10000.f - 10000.f));
#endif
#else
		sBuffer->SetVolume(int(v * 10000.f - 10000.f));
#endif /* ce */
	}
}
