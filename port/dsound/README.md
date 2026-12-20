<!-- SPDX-License-Identifier: GPL-3.0-only -->

# port/dsound: DirectSound 8 over SDL3 audio

Status: active (mixing, notifications, DirectSound 3D, DC blocker, and peak limiter in place; verified by burst/channel stress tests and gameplay runs)
Last updated: 2026-11-06
Summary: what the game's sound code needs from DirectSound, how this module provides it, and how it is checked.

Some files and commands named on this page (`tests/`, `probe/`, `run.py`, `check_tape.sh`, `replay_session.py`, `PLAN.md`, `PARITY.md`, `tools/decomp.py`, `docs/release.md`, `tools/release_rc.py`) live only in the private working repository and are not in this public tree; they are named so that the description is complete. The decompilation's public export is [onslaught-decomp](https://github.com/dlprentice/onslaught-decomp).

Replaces port/platform/common/dsound.cpp (the platform's silent form; `build.py` drops it when this directory
has sources) and keeps its COM shape: the same exports (`DirectSoundCreate8`, `DirectSoundCreate`,
`DirectSoundEnumerateA`), primary buffer to `IDirectSound3DListener`, `DSBCAPS_CTRL3D` buffers to
`IDirectSound3DBuffer`, `DSBCAPS_CTRLPOSITIONNOTIFY` buffers to `IDirectSoundNotify`, duplicates sharing memory.

## What the game uses

`pcsoundmanager.cpp` decodes its ADPCM sample bank into mono buffers (16-bit at 44.1 kHz by default, or the options'
lower rate or 8 bits), plays each event on a `DuplicateSoundBuffer` copy with volume, frequency (pitch variance) and
DirectSound 3D position, velocity and distances, sets the listener once per frame with `DS3D_DEFERRED` and commits it,
and polls `GetStatus` to end events whose sample has finished. `PCMusicStream.cpp` streams Ogg tracks through a
512 KB looping 44.1 kHz stereo buffer from a worker thread that waits on the buffer's two position notifications.
It never reads a play cursor.

## How it works

One mixer per process, fed by SDL3's audio callback (44.1 kHz, 16-bit stereo; SDL converts for the device). A
buffer's play cursor moves only as the mixer consumes it, so `GetStatus` reports a sample stopped, and a notification
fires (`SetEvent`, from the audio thread), when that part of the buffer has been mixed. Each voice is resampled at
its frequency by a 32-tap windowed sinc (Blackman, 256 phases, cut off at 0.90 of the source's Nyquist frequency:
for a 22.05 kHz sample flat to 8 kHz, -0.65 dB at 9 kHz, -6.9 dB at 10 kHz, images -28 dB just above 11 kHz and
-75 dB from 12 kHz up). The sinc runs whenever a voice's step differs from 1, so also for a 44.1 kHz buffer whose
`SetFrequency` changed; only a voice at exactly the mix rate is copied unfiltered. A step above 1 (a buffer played
faster than 44.1 kHz) gets no extra low-pass, so it can alias, which the game's small pitch variance keeps negligible.
Voices are scaled by DirectSound's volume (hundredths of a decibel). DirectSound 3D renders as the
game's "no virtualization" method: rolloff `min / (min + rolloff * (d - min))` beyond the minimum distance, silence
beyond the maximum for `DSBCAPS_MUTE3DATMAXDISTANCE`, an equal-power stereo pan from the listener's frame, and Doppler
from the velocities along the line of sight; `DS3D_DEFERRED` settings wait for `CommitDeferredSettings`. Gains ramp
over each mix to avoid clicks.

`BEA_AUDIO_CALLLOG=file` logs every DirectSound call in the log format of a maintainer's retail replay shim (frames are the port's Presents), so
the port's calls and retail's can be compared after both logs pass through the same normaliser (a maintainer tool, not in this tree). `BEA_AUDIO_RECORD=file.wav` writes the final mix (the header is kept valid about once a second, so an interrupted run
leaves a playable file). `BEA_AUDIO_CLOCK=timer` mixes on a 10 ms timer without opening a device, which is also the
fallback when no device opens; offscreen and test runs use it so nothing plays through the desktop's speakers.

## Ordinary session observations

Ordinary CE sessions write these lines to the session log. Each counter below says what it counts and what it does
not show.

- `media operation=play` and `media operation=stop`, one each per Play and Stop of a music or film buffer, and
  `media operation=device-stop` at device teardown. `buffer=` is the buffer's process-local serial, numbered when the
  buffer is created in an ordinary session. `role=` is music, film, or summary (teardown). `music_voices`, `film_voices`
  and `other_voices` count the mixer's voices by role at that instant only. `mixed_music_frames` and `mixed_film_frames`
  total the frames in which a music or a film buffer was mixing (the active-role frames); two music buffers playing at
  once count once. `mixed_both_role_frames` totals the frames in which a music and a film buffer were both mixing. Silent
  and muted buffers are counted (the line says so), so no total shows audible content.
- `media callback_frames=`, on the same occasions. `callback_frames` totals the frames the SDL callback has requested for
  the mixer's stream, and `demand_max_frames` is the largest single request. `queued_input_last_bytes` is the SDL input
  queue after the last callback (-1 when the query failed), and `queued_input_max_bytes` its largest value.
  `queue_samples` and `queue_failures` count the successful and failed queries. `queue_mix_frame` is the mixed-frame
  count at the last query, and `queue_current_generation` is 1 when that query belongs to the current, still active
  stream. `retired_queue_observations` counts queries discarded because their stream had stopped, been replaced or
  reached the generation limit. These are SDL's input queue numbers only: converted audio, OS and device buffering, and
  physical playback are not observed.
- The `summary` line's `media_final=1` field, at device teardown: the totals from the device-teardown snapshot, printed
  whatever the event budget.

A stopped or naturally ended film no longer contributes active-role frames even if its handle
has not closed. These counters include silent or muted buffers: they do not establish audible two-track content.
The both-role count is the overlap of the music and film counts, not their sum; it does not count two music voices separately or observe other
processes. A voice-count snapshot describes only the instant at which it was taken.
Each buffer has a process-local serial; no audio payload, media name, microphone input or user identifier is added.

The callback updates fixed counters for requested mix frames and samples its own SDL input queue outside the mixer
mutex. A stream-lifetime join (the stream and its generation are checked again, under the mixer lock, once the query returns) rejects an observation from a retired or reused stream. Negative queue results stay
unknown. Queue bytes use the 44.1 kHz, stereo S16 input format; converted audio, Windows/device buffering and physical
playback remain unobserved. Play, Stop and device teardown report snapshots through the existing bounded session-log
budget. At device teardown, one fixed-size snapshot is also staged for the next existing summary line, which is not
subject to the normal or error event budgets. It reports cumulative process-local tagged-mixer frame counts and the
last SDL input queue observation, not sound reaching the device or speakers. The launcher still has a fixed log-size
cap, and an abrupt process exit can prevent the final line: an absent snapshot cannot establish that overlap did not
occur. These observations add no callback allocation, formatting or file I/O. The existing callback does allocate
its PCM buffer and can grow mixer scratch storage. Faithful, replay, recording and private routes keep these
observations disabled.

`python3 port/tools/audio_media_tests.py` couples the complete mixer and music worker with the actual Bink
buffer-creation, first-play and cleanup bodies. Authored PCM and controlled SDL/decoder boundaries distinguish
real active-role overlap, an ended-but-unclosed film, a sequential queued tail, mute, stream reuse and failed queue
queries. Before/after PCM equality and causal mutations check the observation layer. This is not a decoder-fidelity,
Windows runtime, device-quality or reporter-reproduction result.

`python3 port/tools/audio_media_race_tests.py` uses ThreadSanitizer and controlled SDL boundaries to interleave a
snapshot with stream teardown. It also checks a mutant that restores the unlocked stream-pointer read.

`python3 port/tools/audio_media_summary_tests.py` couples the actual mixer, worker, Bink owner and session logger.
Authored PCM, exhausted event budgets, muted buffers, disabled diagnostics and maximum counters check that the final
summary survives a full event budget, stays bounded and does not claim audible output. This is not a physical-audio
or Windows-runtime observation.

The CE custom-playlist commands stop the existing music stream before starting a new track. Without that stop,
the music worker opens the new reader but sees its single looping buffer is already playing and does not fill it
from the beginning: previously queued PCM continues before later refills use the new reader. This affected adding a
folder while level music played, `music next`, and clearing the custom list. `ce_music_transition_tests.py` connects
the actual playlist, worker and mixer using distinct authored PCM; its stop-removal controls retain the old audio.
This fixes those transitions, not the reported Windows startup-film overlap, whose cause remains unconfirmed.

## Music refill publication

The ordinary CE worker decodes a music half into a 256 KiB staging buffer and publishes it under the mixer mutex.
It holds the existing stream guard before the mixer mutex; the callback never takes that stream guard. The decoder's
file read does not hold the mixer mutex. An unexpected buffer-lock failure or half size stops the stream instead of
writing into the live buffer. Faithful, private, virtual-clock, replay, recording and probe routes keep their previous
refill path, including when the CE drawing layer is forced on during those routes.

In `python3 port/tools/audio_refill_overlap_tests.py`, the actual worker and mixer use authored PCM, a fake SDL
stream and controlled thread scheduling. A predecessor control pauses a refill during a stereo frame after playback
has wrapped onto the same half: its submitted block contains new and old frames and one split stereo frame. The
candidate submits the old block until the completed half is published. A relaxed-atomic ThreadSanitizer control
reports the predecessor's reader/mixer data race; the staged and different-half controls are clean in that harness.
Pausing an instrumented publication halfway through the copy makes the callback wait; removing the publication lock
lets it submit both old and new frames. This checks the lock separately from staging the decoder's output.
Normal stereo PCM, short and empty streams, failed locks, and a fake shutdown while the decoder is held are checked.
The callback completes while that reader is held. These are PCM submitted to a fake stream, not sound heard at a device.

The publication copy holds the mixer mutex for up to one 256 KiB copy; it can delay a callback and has no proven
real-time bound on a player's machine. In one local host-only sample of 500 uncontended copies, the median was
4.7 microseconds, the 99th percentile 6.0 microseconds and the maximum 8.8 microseconds; scheduling, hardware and
Windows may differ. A late refill can still replay old samples before publication. This fixes the demonstrated
partial-update hazard in the admitted path; it does not establish the cause of any player's distortion or film/music
overlap, Windows device behavior, or audible quality.

The related late-worker risk has a separate limit. In `python3 port/tools/audio_refill_backlog_tests.py`, the actual
worker and mixer use authored PCM and controlled event and SDL boundaries. After an on-time first refill, a stalled
worker lets the second-half notification occur before the next first-half notification. With both pending, the
wait checks the first-half event first; the worker then puts the next two decoded halves into the opposite slots.
The fake SDL callback receives the later marker where the on-time control receives the earlier marker. Selecting the
known older event first in this one fixture preserves slot order but cannot recover the old sample already mixed, and
is not a general correction. A separate fixture produces four half notifications during two cycles but only two
pending auto-reset event states. The Windows [wait API](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitformultipleobjects)
specifies index-order selection when multiple objects are signaled, and [SetEvent](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-setevent)
does not count repeated signals on an already signaled event. These host controls do not run Windows.

In the same one-voice, step-1 fixture, the final valid frame of the initial ring brings the mix to 131072 frames;
the next frame is stale if no refill has been published. A single callback spanning that boundary submits both
valid and stale frames before a worker can inspect them. Another control pauses the actual reader just before the
deadline, lets a callback cross it, then observes the current worker publishing the completed but late half. The
fixture's global mix count happens to equal music frames only because it has one uninterrupted voice at step 1.
If the worker publishes exactly at that boundary before the next callback, its next sample is fresh: a recovery
rule that treats equality alone as an overrun would discard a still-recoverable track.

The play cursor is modulo the ring, the existing mix-frame counter covers all voices, and the logged refill sequence
counts worker operations. They do not provide a per-music-stream count or the chronological order of coalesced
events. A safe recovery must define what happens to audio already mixed or queued, how to handle clean EOF and
multiple missed halves, and how stop, replacement and shutdown interact with an in-flight read. Reordering the two
event handles alone cannot establish those properties. No late-refill recovery has been validated or connected to
the reported Windows symptoms.

Ordinary-session diagnostics can also report an unexpected handled refill-half order, once per observed playback
epoch and at most eight times per process, subject to the shared log budget. The worker arms the observation only
when the existing first-refill snapshot confirms the new voice is playing. Stop, failed waits or refills, an inactive
snapshot, or a consumed wake discarded during replacement leave order unknown; no later anomaly is reported until a
new observed start. A reader open while the same voice plays does not restart the order. The line describes handled
wake order only: it does not prove audible underrun. An absent line does not rule out missed or coalesced events,
unknown order, exhausted log budgets or an unobserved start. The observation does no
callback work or additional snapshot and does not change completion or playlist logic, although logging can affect
worker scheduling.
`python3 port/tools/audio_refill_order_tests.py` compares authored PCM with the preceding worker and exercises the
fences, lifecycle, bounded reporting and causal mutants; it does not establish Windows or physical-output behavior.

## Checks

`tests/run_tests.sh` builds `tests/dsound_test.cpp` for Linux and Windows and runs it on the timer clock, on SDL's
dummy driver (Linux) and under Wine (Windows). It checks what the game reads back: a 0.5 s one-shot stops after
0.50 to 0.53 s, the same at twice the frequency after 0.25 to 0.26 s, a duplicate keeps playing after its source's
release, and the music buffer's notifications alternate half-first every 1.486 s (measured 1.48 to 1.53). Then
`tests/dsound_check.py` measures the recording: a source to the right is heard on the right, one to the left on the
left, one beyond the maximum distance not at all, and a deferred move takes effect at the commit. All pass in all three
configurations.

The timings are asserted on the timer clock; SDL's dummy driver paces on real time, so under machine load its run
asserts only order, alternation and the recording's content (`DSOUND_TEST_ORDER_ONLY`, `--content-only`).

The game (maintainer recipe: needs `port/tools/run.py`, not in this tree): level 100 (`port/tools/run.py NAME --timeout 120 -- -level 100 -skipfmv`, with `BEA_AUDIO_CLOCK=timer`
and `BEA_AUDIO_RECORD`; `BEA_AUDIO_TRACE` logs every Play and `BEA_AUDIO_DUMP=dir` writes each played buffer) records
about 115 s of mix at -17.9 LUFS integrated, -3.2 dBFS true peak, no clipped samples. What the spectrogram shows,
traced to its buffers: the music stream from the start (the 44.1 kHz Ogg track, band-limited near 17 kHz by Vorbis),
whose percussion makes the thin vertical lines that run through it (attacks with decays, not clicks); five of the bank's nine looping
ambience samples at 22.05 kHz; and Tatiana's first voice line (a 5 s, 22.05 kHz sample with formant structure and
sibilants to 11 kHz), the bright broadband event about ten seconds in. The first build resampled linearly, which
mirrored that line's speech band up to 22 kHz; the windowed sinc ends it at about 12 kHz. That is measurement, not
listening: nobody has listened to the port's audio yet.

## The port's virtual clock

Under `BEA_PORT_CLOCK` (`run.py --virtual`, `--twice`; maintainer recipe: needs `port/tools/run.py`, not in this tree), no device opens and the mix follows the port's virtual clock.
Every call that reads or changes playback first mixes whole 10 ms blocks up to the virtual time now, read through
`PortClockPeekNs` (which does not count as a clock read). So play and write cursors, `GetStatus`, notifications, and
every volume, position or 3D change fall on the same block in every run. The 10 ms timer only keeps notifications
coming while the game makes no call. The log says `onslaught-ce: audio virtual clock, no device` (`bea-port:` in a
non-public build).

The replay mixer checks for the end of a one-shot before reading the next sample. If the last sample
fills a block exactly, the cursor stays at the end and `GetStatus` still reports playback until the next
block. That block stops the voice and signals the stop once, before reading any more audio. This matches
the reference replay clock. Ending the voice one block earlier can advance a campaign subtitle and change
the events the game schedules. The live callback and timer still report completion in the final block.

**The record-mode monitor.** With `BEA_AUDIO_MONITOR=1` (the launcher sets it for a recorded session), the virtual
clock's mix is also played: `Mixer::Start` opens SDL's default device as a stream with no callback, and `Mix` pushes
each block it made into it (`SDL_PutAudioStreamData`, return ignored). Data only flows from the mix to the device:
no cursor, status, notification or film clock reads the monitor, it never reads the game's clock, and the device list
and caps the game sees are the same constants. The device starts once about 60 ms is queued; a queue over about
200 ms is dropped (the virtual clock catching up after a stall), and an empty one plays silence. Virtual time stands
still while a level loads, so music gaps there, and films that run one frame per Present can drift from real time.
The log says `audio virtual clock, monitor <driver>`. Tests play it on SDL's `disk` driver (`run.py --audio-monitor
OUT.raw`, with `BEA_PORT_REQUIRE_DUMMY_AUDIO=silent`; maintainer recipe: needs `port/tools/run.py`, not in this tree), so nothing reaches the desktop.

`run.py vclock --twice --shot 1500 -- -level 100 -skipfmv` (maintainer recipe: needs `port/tools/run.py`, not in this tree) gives identical frames, with the tutorial's eighth subtitle
and its portrait on screen (2026-10-15).

Voice lines in level 100 (Presents at which each line's Play and the game's Stop fall):

- **The present clock** (`--virtual`, which also counts the main thread's sleeps): starts 190, 366, 581, 770, 940, 1012,
  1234, 1400; the same in every run.
- **The retail shim clock** (`--shim-clock`): starts 190/366/582/772/943/1015/1237/1403 and stops 342/558/748/919/991/
  1213/1379/1523. These are exactly retail's when retail's DirectSound is paced with this model under the same clock
  (two retail processes, level 100).

On the shim clock the starts are 0 to 3 Presents later than on the present clock: two are equal, one is one Present later, one is two Presents later, and four are three Presents later. That comes from the clock (the sleeps it counts move the
block phase), not from the mix.

## Compared with retail

The retail replay shim logged every DirectSound call retail BEA.exe makes in level 100 under Wine (3,600 Presents, virtual clock;
the capture is kept by the maintainers and is not part of this repository). The port's `BEA_AUDIO_CALLLOG` over the same 3,600
Presents, both logs passed through the same normaliser:

- The first 11 Plays agree: same frame (3), same order, same flags, sizes and peaks, and identical content hashes for
  all nine looping ambience samples (ADPCM from the sample bank). The music stream's first fill and the voice lines
  differ in content but not in size or peak: both are Ogg. At that comparison (not dated in this file) the port decoded them with libvorbis 1.3.7, and retail with
  its own `vorbis.dll` (libvorbis 1.0, linked on 2002-07-19). The current build links the VC6-built libvorbis 1.0 instead
  (`port/vorbis/`, `port/deps.lock`).
- Retail's timings are not a reference for the mixing clock: its Wine device was a null ALSA output that consumes
  audio far faster than real time (the 512 KB music buffer refilled 11 times within frame 4; a 5 s voice line reported
  finished after 20 frames).
- Retail plays a new voice line every 150 to 180 frames; the port plays the first (frame 190) and no other. That is not
  this module's doing: the same happens with the platform's silent stand-in and with this module made to finish every
  one-shot at once. The message box loads each line on a worker thread (MessageBox.cpp:480, `gVoiceLoader`), which is
  where the investigation goes next (the platform layer).
- Retail's log has 172 failing Unlocks (E_INVALIDARG) out of 854, and all are one case: a whole-buffer lock unlocked
  with twice the size the buffer was created with (164 sample-bank loads by frame 2, 8 voice lines). This module's rule
  (a size beyond the buffer is rejected; the data written under the lock is kept) rejects those 172 and accepts the
  other 682. Buffers are rounded up to whole frames, as Wine's DirectSound does: retail's 242,509-byte voice line locks
  as 242,510. (Retail's Play line still says bytes=242509; this module's says 242510 and hashes that many bytes.)
- The call log also writes calls retail's log never shows (the retail replay shim does not hook them): the listener's
  SetAllParameters and CommitDeferredSettings, and a 3D buffer's SetMode and SetAllParameters. Their lines are named
  `port.Listener.*` and `port.3D.*`; drop them before comparing (`grep -v ' port\.'`).
- The Ogg decoder behind the music and voice lines is in `port/vorbis/`: retail's libvorbis 1.0, rebuilt with VC6, matches all nine Ogg buffers in the log (the music fill and eight voice lines).
