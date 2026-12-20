#ifndef CE_NETWORK_OFF
#include "../../game/ce_network_chat_ui.h"
#endif
// SPDX-License-Identifier: GPL-3.0-only
// port/platform/common/dinput.cpp: the DirectInput 8 objects the game uses (ltshell.cpp, Controller.cpp,
// PCController.cpp), over SDL3, on both targets: the system keyboard and mouse, and game controllers as DIJOYSTATE2.
// Objects live in malloc'd memory (the game's operator new serves C++ allocations; port/include/port.h).
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include "testhooks.h"

#include <SDL3/SDL.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef CE_NETWORK_OFF
#include <limits.h>
#endif
#ifdef CE_VERSION
#include <cmath>
#include <limits>
#include "ce_pad_queue.h"
#endif

#include "platform.h"
#include "feel.h"
#ifndef CE_NETWORK_OFF
#include "input_activity.h"
#endif
#include "ce_tutorial_pad.h"

bool PortCeLayer();
#ifdef CE_VERSION
extern "C" void PortCePlayUnitMouse(long dx, long dy) __attribute__((weak));	// ce_playunit.cpp: the look camera of a driven unit
#endif

// ---- data formats (the SDK's c_dfDI* tables; only their identity and sizes matter to this implementation) ---------------
extern "C" {
const DIDATAFORMAT c_dfDIKeyboard = { sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_RELAXIS, 256, 0, NULL };
const DIDATAFORMAT c_dfDIMouse = { sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_RELAXIS, sizeof(DIMOUSESTATE), 0, NULL };
const DIDATAFORMAT c_dfDIMouse2 = { sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_RELAXIS, sizeof(DIMOUSESTATE2), 0, NULL };
const DIDATAFORMAT c_dfDIJoystick = { sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_ABSAXIS, sizeof(DIJOYSTATE), 0, NULL };
const DIDATAFORMAT c_dfDIJoystick2 = { sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_ABSAXIS, sizeof(DIJOYSTATE2), 0, NULL };
}

namespace
{
HWND gMouseWindow;	// the window of the game's acquired mouse (relative mode is re-asserted for it each frame)
Uint64 gMouseReleasedAt;	// SDL event timestamp cutoff: queued captured events must not become menu input on release
unsigned gMouseActivitySeq;	// incremented on any non-zero DirectInput mouse poll (relative motion, wheel, or button)

#ifdef CE_VERSION
// SDL event watches can run on a producer thread. They copy only bounded records here; the main thread resolves
// device ownership, filters focus and consumes the ordered per-device queues. No SDL API is called under this lock.
struct PadEvent
{
	Uint64 timestamp;
	Uint32 type, device, window;
	Uint8 button;
	Sint16 value;
};
const unsigned kPadEvents = 256;
SDL_SpinLock gPadEventLock;
PadEvent gPadEvents[kPadEvents];
unsigned gPadEventCount;
bool gPadEventOverflow;

bool SDLCALL PadWatch(void *, SDL_Event *e)
{
	PadEvent v{};
	v.timestamp = e->common.timestamp;
	v.type = e->type;
	switch (e->type)
	{
	case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
		v.device = e->gbutton.which; v.button = e->gbutton.button; break;
	case SDL_EVENT_JOYSTICK_BUTTON_DOWN: case SDL_EVENT_JOYSTICK_BUTTON_UP:
		v.device = e->jbutton.which; v.button = e->jbutton.button; break;
	case SDL_EVENT_GAMEPAD_AXIS_MOTION:
		if (e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER && e->gaxis.axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
			return true;
		v.device = e->gaxis.which; v.button = e->gaxis.axis; v.value = e->gaxis.value; break;
	case SDL_EVENT_JOYSTICK_REMOVED:
		v.device = e->jdevice.which; break;
	case SDL_EVENT_GAMEPAD_REMAPPED:
		v.device = e->gdevice.which; break;
	case SDL_EVENT_WINDOW_FOCUS_LOST: case SDL_EVENT_WINDOW_FOCUS_GAINED:
	case SDL_EVENT_WINDOW_MINIMIZED: case SDL_EVENT_WINDOW_RESTORED: case SDL_EVENT_WINDOW_MAXIMIZED:
		v.window = e->window.windowID; break;
	default:
		return true;
	}
	SDL_LockSpinlock(&gPadEventLock);
	if (gPadEventCount == kPadEvents)
		gPadEventOverflow = true;
	else if (!gPadEventOverflow)
		gPadEvents[gPadEventCount++] = v;
	SDL_UnlockSpinlock(&gPadEventLock);
	return true;
}
#endif

// CE input additions are off in faithful, replay, recording and probe paths even if the CE layer is forced on.
// A separate tape fence below neutralizes unrecorded joystick state in CE recordings and replays.
bool OrdinaryCeInput()
{
#if defined(CE_VERSION)
	const char *const offline[] = { "BEA_PORT_TAPE", "BEA_PORT_RECORD", "BEA_PORT_CLOCK", "BEA_PORT_PROBES" };
	for (const char *name : offline)
	{
		const char *value = getenv(name);
		if (value && *value)
			return false;
	}
	return PortCeLayer();
#else
	return false;
#endif
}

// Physical triggers are bindable as joystick buttons only for ordinary CE play.
bool BindableGamepadTriggers() { return OrdinaryCeInput(); }

#ifdef CE_VERSION
// A session tape carries keyboard and mouse events, not joystick state. Do not let a connected pad or
// flight stick change a recording or its replay through a saved joystick binding.
bool TapeOwnsControllerInput()
{
	const char *tape = getenv("BEA_PORT_TAPE"), *record = getenv("BEA_PORT_RECORD");
	return (tape && *tape) || (record && *record);
}

// An invalid SDL value must not cause an out-of-range float-to-integer conversion or poison later input.
LONG CeMouseDelta(float delta, float &remainder)
{
	double value = (double)delta + (double)remainder;
	if (!std::isfinite(value) || value < (double)(std::numeric_limits<LONG>::min)() ||
		value > (double)(std::numeric_limits<LONG>::max)())
	{
		remainder = 0;
		return 0;
	}
	LONG whole = (LONG)value;
	remainder = (float)(value - (double)whole);
	return whole;
}
#endif

// BEA_PORT_FAKE_PAD (a test switch, as window.cpp's BEA_PORT_FAKE_KEYS): an SDL virtual gamepad is attached when
// DirectInput starts, so the game enumerates it as an ordinary pad, and its script changes it once a Present count is
// reached: PRESENT:bBUTTON:d|u presses or releases an SDL gamepad button, PRESENT:aAXIS:VALUE moves an SDL gamepad
// axis (-32768..32767), PRESENT:hHAT:VALUE sets a hat (SDL_HAT_* bits). Entries are comma-separated and in Present
// order. BEA_PORT_FAKE_PAD_KIND=stick attaches a flight stick (4 axes, 8 buttons, 1 hat, not a gamepad) instead.
// For hotplug, PRESENT:detach unplugs the device and PRESENT:attach plugs it in again; BEA_PORT_FAKE_PAD_LATE=1 leaves it
// unplugged until the first attach. BEA_PORT_FAKE_PAD=1 attaches the gamepad with no script. BEA_PORT_FAKE_PAD2 scripts a
// second gamepad the same way (no kind or late switch). The gamepad logs every
// rumble it is asked for (FakePadRumble).
#ifndef CE_NETWORK_OFF
// BEA_PORT_FAKE_PAD_GAME optionally replaces pad 0's flight-stick script when a genuine
// lockstep session starts. Its Presents are relative to that transition, so a
// slow connection cannot consume the exercise. It runs once per process and
// releases every control on entry and departure; it never starts a session.
// BEA_PORT_FAKE_PAD_END then optionally scripts the same pad from the session's end (the
// end screen each player answers alone), its Presents relative to that end.
#endif
extern "C" unsigned PortPresentCount(void);	// d3d9hooks.cpp
#ifndef CE_NETWORK_OFF
#ifdef CE_VERSION
extern "C" int CE_LockstepTicking(void) __attribute__((weak));
#endif
#endif
// Two test pads: BEA_PORT_FAKE_PAD and BEA_PORT_FAKE_PAD2 (always a gamepad), attached in that order, so the second is
// the game's pad 1 (player 2 in a local two-player game).
struct FakePad
{
	SDL_Joystick	*pad;
	SDL_JoystickID	id;
	const char		*script;
#ifndef CE_NETWORK_OFF
	const char		*game_script, *end_script;
	unsigned		game_present, end_present;
	bool			game_started, game_stopped;
	int				axes, buttons, hats;
#endif
};
FakePad gFakePads[2];

// A DIPROP_* "GUID" is MAKEDIPROP(n), a reference made from the integer n. Clang assumes a reference names a real
// object, so it folds &prop == &DIPROP_RANGE, and even the address converted to an integer and compared with 4, to
// false: no property ever matched (the controls page showed every pad as not present). The volatile read hides the
// value from that reasoning.
inline uintptr_t PropId(REFGUID prop)
{
	volatile uintptr_t id = (uintptr_t)&prop;
	return id;
}

// The test gamepad reports the rumble it is asked for (low and high motor strengths, and when, on stderr), so a run
// shows the CE rumble (patch 0105) firing without a physical controller.
bool SDLCALL FakePadRumble(void *, Uint16 low, Uint16 high)
{
	fprintf(stderr, PORT_LOG_PREFIX "fake pad rumble low=%u high=%u at %llu ms\n", (unsigned)low, (unsigned)high,
			(unsigned long long)SDL_GetTicks());
	return true;
}

void FakePadPlug(int n)
{
	SDL_VirtualJoystickDesc descriptor;
	SDL_INIT_INTERFACE(&descriptor);
	const char *kind = n ? NULL : getenv("BEA_PORT_FAKE_PAD_KIND");
	if (kind && !strcmp(kind, "stick"))
	{
		descriptor.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
		descriptor.naxes = 4;
		descriptor.nbuttons = 8;
		descriptor.nhats = 1;
		descriptor.name = "CE test flight stick";
	}
	else
	{
		descriptor.type = SDL_JOYSTICK_TYPE_GAMEPAD;
		descriptor.naxes = SDL_GAMEPAD_AXIS_COUNT;
		descriptor.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
		descriptor.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
		descriptor.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
		descriptor.name = n ? "CE test gamepad 2" : "CE test gamepad";
		descriptor.Rumble = FakePadRumble;
	}
	FakePad &f = gFakePads[n];
#ifndef CE_NETWORK_OFF
	f.axes = descriptor.naxes; f.buttons = descriptor.nbuttons; f.hats = descriptor.nhats;
#endif
	f.id = SDL_AttachVirtualJoystick(&descriptor);
	f.pad = f.id ? SDL_OpenJoystick(f.id) : NULL;
	fprintf(stderr, PORT_LOG_PREFIX "test: virtual %s%s %s\n", kind && !strcmp(kind, "stick") ? "flight stick" : "gamepad",
			n ? " 2" : "", f.pad ? "attached" : SDL_GetError());
}

void FakePadAttach()
{
	static const char *const names[2] = {"BEA_PORT_FAKE_PAD", "BEA_PORT_FAKE_PAD2"};
	for (int n = 0; n < 2; n++)
	{
		FakePad &f = gFakePads[n];
		const char *script = getenv(names[n]);
		if (!script || !*script || f.pad || f.script)
			continue;
		f.script = strcmp(script, "1") ? script : "";	// "1": a pad that sends nothing (rumble runs)
#ifndef CE_NETWORK_OFF
		const char *kind = n ? NULL : getenv("BEA_PORT_FAKE_PAD_KIND");
		f.game_script = kind && !strcmp(kind, "stick") ? getenv("BEA_PORT_FAKE_PAD_GAME") : NULL;
		f.end_script = f.game_script ? getenv("BEA_PORT_FAKE_PAD_END") : NULL;
#endif
		const char *late = n ? NULL : getenv("BEA_PORT_FAKE_PAD_LATE");
		if (!(late && *late == '1'))
			FakePadPlug(n);
	}
}

#ifndef CE_NETWORK_OFF
// CE_FAKE_PAD_GAME_BEGIN: exact transition logic is compiled by the focused checks.
void FakePadNeutral(FakePad &f)
{
	if (!f.pad) return;
	for (int i = 0; i < f.axes; ++i) SDL_SetJoystickVirtualAxis(f.pad, i, 0);
	for (int i = 0; i < f.buttons; ++i) SDL_SetJoystickVirtualButton(f.pad, i, false);
	for (int i = 0; i < f.hats; ++i) SDL_SetJoystickVirtualHat(f.pad, i, 0);
	SDL_UpdateJoysticks();
}

unsigned FakePadPresent(FakePad &f, unsigned present)
{
	if (!f.game_script || !*f.game_script) return present;
	bool running = false;
#ifdef CE_VERSION
	running = CE_LockstepTicking && CE_LockstepTicking();
#endif
	if (!f.game_started)
	{
		if (!running || !f.pad) return present;
		FakePadNeutral(f);
		f.game_present = present; f.game_started = true; f.script = f.game_script;
		fprintf(stderr, PORT_LOG_PREFIX "test: gameplay pad script begins at Present %u\n", present);
	}
	else if (!running && !f.game_stopped)
	{
		FakePadNeutral(f);
		f.game_stopped = true; f.script = f.end_script ? f.end_script : ""; f.end_present = present;
		fprintf(stderr, PORT_LOG_PREFIX "test: gameplay pad script ended\n");
	}
	if (f.game_stopped) return present - f.end_present;
	return present - f.game_present;
}
// CE_FAKE_PAD_GAME_END

#endif
void FakePadStep()
{
	for (int n = 0; n < 2; n++)
	{
		FakePad &f = gFakePads[n];
#ifndef CE_NETWORK_OFF
		unsigned now = FakePadPresent(f, PortPresentCount());
#endif
		while (f.script && *f.script)
		{
			unsigned present = 0;
			int which = 0;
			char change = 0;
			float value = 0;
			char word[8] = "";
			if (sscanf(f.script, "%u:%6[a-z]", &present, word) == 2 && (!strcmp(word, "attach") || !strcmp(word, "detach")))
			{
#ifndef CE_NETWORK_OFF
				if (now < present)
#else
				if (PortPresentCount() < present)
#endif
					break;
				if (!strcmp(word, "attach") && !f.pad)
#ifndef CE_NETWORK_OFF
				{
					FakePadPlug(n);
					const bool was_started = f.game_started;
					now = FakePadPresent(f, PortPresentCount());
					if (!was_started && f.game_started) continue;	// consume the new script, not a leftover menu press
				}
#else
					FakePadPlug(n);
#endif
				else if (!strcmp(word, "detach") && f.pad)
				{
					SDL_CloseJoystick(f.pad);
					SDL_DetachVirtualJoystick(f.id);
					f.pad = NULL;
					fprintf(stderr, PORT_LOG_PREFIX "test: virtual device detached\n");
				}
			}
			else if (!f.pad)
				break;
			else if (sscanf(f.script, "%u:b%d:%c", &present, &which, &change) == 3)
			{
#ifndef CE_NETWORK_OFF
				if (now < present)
#else
				if (PortPresentCount() < present)
#endif
					break;
				SDL_SetJoystickVirtualButton(f.pad, which, change == 'd');
			}
			else if (sscanf(f.script, "%u:a%d:%f", &present, &which, &value) == 3)
			{
#ifndef CE_NETWORK_OFF
				if (now < present)
#else
				if (PortPresentCount() < present)
#endif
					break;
				SDL_SetJoystickVirtualAxis(f.pad, which, (Sint16)value);
			}
			else if (sscanf(f.script, "%u:h%d:%f", &present, &which, &value) == 3)
			{
#ifndef CE_NETWORK_OFF
				if (now < present)
#else
				if (PortPresentCount() < present)
#endif
					break;
				SDL_SetJoystickVirtualHat(f.pad, which, (Uint8)value);
			}
			else
			{
				fprintf(stderr, PORT_LOG_PREFIX "test: BEA_PORT_FAKE_PAD entry not understood: %.40s\n", f.script);
				f.script = NULL;
				break;
			}
			SDL_UpdateJoysticks();
			const char *next = strchr(f.script, ',');
			f.script = next ? next + 1 : "";
		}
	}
}

template <class T, class... A> T *Make(A... a) { return new (malloc(sizeof(T))) T(a...); }
template <class T> void Destroy(T *p)
{
	p->~T();
	free(p);
}

// SDL scancode -> DirectInput key code (set-1 scan codes; extended keys carry 0x80).
unsigned char DikFor(SDL_Scancode s)
{
	if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z)
	{
		static const unsigned char letters[26] = { 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
												   0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C };
		return letters[s - SDL_SCANCODE_A];
	}
	if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_9)
		return (unsigned char)(DIK_1 + (s - SDL_SCANCODE_1));
	if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F10)
		return (unsigned char)(DIK_F1 + (s - SDL_SCANCODE_F1));
	switch (s)
	{
	case SDL_SCANCODE_0: return DIK_0;
	case SDL_SCANCODE_RETURN: return DIK_RETURN;
	case SDL_SCANCODE_ESCAPE: return DIK_ESCAPE;
	case SDL_SCANCODE_BACKSPACE: return DIK_BACK;
	case SDL_SCANCODE_TAB: return DIK_TAB;
	case SDL_SCANCODE_SPACE: return DIK_SPACE;
	case SDL_SCANCODE_MINUS: return DIK_MINUS;
	case SDL_SCANCODE_EQUALS: return DIK_EQUALS;
	case SDL_SCANCODE_LEFTBRACKET: return DIK_LBRACKET;
	case SDL_SCANCODE_RIGHTBRACKET: return DIK_RBRACKET;
	case SDL_SCANCODE_BACKSLASH: return DIK_BACKSLASH;
	case SDL_SCANCODE_SEMICOLON: return DIK_SEMICOLON;
	case SDL_SCANCODE_APOSTROPHE: return DIK_APOSTROPHE;
	case SDL_SCANCODE_GRAVE: return DIK_GRAVE;
	case SDL_SCANCODE_COMMA: return DIK_COMMA;
	case SDL_SCANCODE_PERIOD: return DIK_PERIOD;
	case SDL_SCANCODE_SLASH: return DIK_SLASH;
	case SDL_SCANCODE_CAPSLOCK: return DIK_CAPITAL;
	case SDL_SCANCODE_F11: return DIK_F11;
	case SDL_SCANCODE_F12: return DIK_F12;
	case SDL_SCANCODE_SCROLLLOCK: return DIK_SCROLL;
	case SDL_SCANCODE_PAUSE: return DIK_PAUSE;
	case SDL_SCANCODE_INSERT: return DIK_INSERT;
	case SDL_SCANCODE_HOME: return DIK_HOME;
	case SDL_SCANCODE_PAGEUP: return DIK_PRIOR;
	case SDL_SCANCODE_DELETE: return DIK_DELETE;
	case SDL_SCANCODE_END: return DIK_END;
	case SDL_SCANCODE_PAGEDOWN: return DIK_NEXT;
	case SDL_SCANCODE_RIGHT: return DIK_RIGHT;
	case SDL_SCANCODE_LEFT: return DIK_LEFT;
	case SDL_SCANCODE_DOWN: return DIK_DOWN;
	case SDL_SCANCODE_UP: return DIK_UP;
	case SDL_SCANCODE_NUMLOCKCLEAR: return DIK_NUMLOCK;
	case SDL_SCANCODE_KP_DIVIDE: return DIK_DIVIDE;
	case SDL_SCANCODE_KP_MULTIPLY: return DIK_MULTIPLY;
	case SDL_SCANCODE_KP_MINUS: return DIK_SUBTRACT;
	case SDL_SCANCODE_KP_PLUS: return DIK_ADD;
	case SDL_SCANCODE_KP_ENTER: return DIK_NUMPADENTER;
	case SDL_SCANCODE_KP_1: return DIK_NUMPAD1;
	case SDL_SCANCODE_KP_2: return DIK_NUMPAD2;
	case SDL_SCANCODE_KP_3: return DIK_NUMPAD3;
	case SDL_SCANCODE_KP_4: return DIK_NUMPAD4;
	case SDL_SCANCODE_KP_5: return DIK_NUMPAD5;
	case SDL_SCANCODE_KP_6: return DIK_NUMPAD6;
	case SDL_SCANCODE_KP_7: return DIK_NUMPAD7;
	case SDL_SCANCODE_KP_8: return DIK_NUMPAD8;
	case SDL_SCANCODE_KP_9: return DIK_NUMPAD9;
	case SDL_SCANCODE_KP_0: return DIK_NUMPAD0;
	case SDL_SCANCODE_KP_PERIOD: return DIK_DECIMAL;
	case SDL_SCANCODE_LCTRL: return DIK_LCONTROL;
	case SDL_SCANCODE_LSHIFT: return DIK_LSHIFT;
	case SDL_SCANCODE_LALT: return DIK_LMENU;
	case SDL_SCANCODE_RCTRL: return DIK_RCONTROL;
	case SDL_SCANCODE_RSHIFT: return DIK_RSHIFT;
	case SDL_SCANCODE_RALT: return DIK_RMENU;
	case SDL_SCANCODE_LGUI: return DIK_LWIN;
	case SDL_SCANCODE_RGUI: return DIK_RWIN;
	case SDL_SCANCODE_APPLICATION: return DIK_APPS;
	default: return 0;
	}
}

// Mouse wheel motion arrives only as events; an event watch accumulates it for the next GetDeviceState. Watches can
// run off the main thread: keep their tiny state protected, and query SDL windows only on acquire (the main thread).
SDL_SpinLock gWheelLock;
float gWheel;
SDL_WindowID gWheelWindow;
Uint64 gWheelAcquiredAt;
bool gWheelFocused, gWheelMinimized;
unsigned gWheelFocusVersion;

#ifndef CE_NETWORK_OFF
// Only window.cpp's explicitly authored BEA_PORT_FAKE_KEYS b/m events feed this sampler. SDL_PushEvent alone
// does not change SDL's device cache. Keep physical SDL state authoritative and add bounded diagnostic input.
int gDiagnosticX, gDiagnosticY;
SDL_MouseButtonFlags gDiagnosticButtons;
bool gDiagnosticFailed, gDiagnosticLogged;
bool gDiagnosticDestroyed;
Uint64 gDiagnosticSince;

bool DiagnosticMouseEnabled()
{
	const char *fixture = getenv("BEA_PORT_FAKE_KEYS");
	return fixture && *fixture;
}

void ClearDiagnosticMouse()
{
	gDiagnosticX = gDiagnosticY = 0;
	gDiagnosticButtons = 0;
}

bool FailDiagnosticMouse()
{
	ClearDiagnosticMouse();
	gDiagnosticFailed = true;
	bool log = !gDiagnosticLogged;
	gDiagnosticLogged = true;
	return log;
}

void DiagnosticMousePoll(SDL_Window *source, LONG *dx, LONG *dy, SDL_MouseButtonFlags *buttons)
{
	// PortReplayMouse has already established replay/record priority before this function is reached.
	bool enabled = DiagnosticMouseEnabled();
	if (!enabled)
	{
		SDL_LockSpinlock(&gWheelLock);
		ClearDiagnosticMouse();
		SDL_UnlockSpinlock(&gWheelLock);
		return;
	}
	enabled = !PortRecording();
	SDL_WindowID id = source ? SDL_GetWindowID(source) : 0;
	bool log = false;
	SDL_LockSpinlock(&gWheelLock);
	if (!enabled || !id || id != gWheelWindow || !gWheelFocused || gWheelMinimized || gDiagnosticFailed || gDiagnosticDestroyed)
		ClearDiagnosticMouse();
	else
	{
		long long x = (long long)*dx + gDiagnosticX, y = (long long)*dy + gDiagnosticY;
		if (x < INT_MIN || x > INT_MAX || y < INT_MIN || y > INT_MAX)
			log = FailDiagnosticMouse();
		else
		{
			*dx = (LONG)x;
			*dy = (LONG)y;
			*buttons |= gDiagnosticButtons; // a synthetic release never cancels a physical hold
			gDiagnosticX = gDiagnosticY = 0;
		}
	}
	SDL_UnlockSpinlock(&gWheelLock);
	if (log) fprintf(stderr, PORT_LOG_PREFIX "diagnostic mouse fixture failed: relative accumulation overflow\n");
}

#endif
void ResetWheel(SDL_Window *w)
{
	Uint64 acquiredAt = w ? SDL_GetTicksNS() : 0;
	SDL_WindowID id = w ? SDL_GetWindowID(w) : 0;
	SDL_LockSpinlock(&gWheelLock);
	gWheel = 0;
#ifndef CE_NETWORK_OFF
	ClearDiagnosticMouse();
#endif
	gWheelWindow = id;
	gWheelAcquiredAt = acquiredAt;
#ifndef CE_NETWORK_OFF
	gDiagnosticSince = acquiredAt;
	gDiagnosticDestroyed = false;
#endif
	gWheelFocused = false;
	gWheelMinimized = false;
	unsigned version = gWheelFocusVersion;
	SDL_UnlockSpinlock(&gWheelLock);
	if (w)
	{
		SDL_WindowFlags flags = SDL_GetWindowFlags(w);
		bool focused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
		bool minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
		SDL_LockSpinlock(&gWheelLock);
		// A watch can report a newer focus event while the main thread queries SDL. Never overwrite that event.
		if (gWheelWindow == id && gWheelFocusVersion == version)
		{
			gWheelFocused = focused;
			gWheelMinimized = minimized;
		}
		SDL_UnlockSpinlock(&gWheelLock);
	}
}

bool SDLCALL WheelWatch(void *, SDL_Event *e)
{
	SDL_LockSpinlock(&gWheelLock);
	if (gWheelWindow)
	{
		if ((e->type == SDL_EVENT_WINDOW_FOCUS_LOST || e->type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
		    e->type == SDL_EVENT_WINDOW_MINIMIZED ||
		    (gWheelMinimized && (e->type == SDL_EVENT_WINDOW_RESTORED || e->type == SDL_EVENT_WINDOW_MAXIMIZED))) &&
			(!e->window.windowID || e->window.windowID == gWheelWindow))
		{
			gWheelFocusVersion++;
			if (e->type == SDL_EVENT_WINDOW_FOCUS_LOST || e->type == SDL_EVENT_WINDOW_FOCUS_GAINED)
				gWheelFocused = e->type == SDL_EVENT_WINDOW_FOCUS_GAINED;
			else
				gWheelMinimized = e->type == SDL_EVENT_WINDOW_MINIMIZED;
#ifndef CE_NETWORK_OFF
			if (e->common.timestamp > gDiagnosticSince) gDiagnosticSince = e->common.timestamp;
			ClearDiagnosticMouse();
#endif
			gWheel = 0;
		}
#ifndef CE_NETWORK_OFF
		if (e->type == SDL_EVENT_WINDOW_DESTROYED && e->window.windowID == gWheelWindow)
		{
			gDiagnosticDestroyed = true;
			ClearDiagnosticMouse();
		}
#endif
		if (e->type == SDL_EVENT_MOUSE_WHEEL && gWheelFocused && !gWheelMinimized && e->wheel.timestamp >= gWheelAcquiredAt &&
			(!e->wheel.windowID || e->wheel.windowID == gWheelWindow))
			gWheel += e->wheel.y;
	}
	SDL_UnlockSpinlock(&gWheelLock);
	return true;
}

enum Kind { KEYBOARD, MOUSE, JOYSTICK };
struct Device;
Device *gPadSlots[8];	// the game's pad devices, for hotplug (Rebind, below)
void Rebind(Device *d);

struct Device final : public IDirectInputDevice8A
{
	LONG refs = 1;
	Kind kind;
	SDL_JoystickID joystickId = 0;
	SDL_Gamepad *pad = NULL;
	SDL_Joystick *joy = NULL;	// a joystick SDL does not know as a gamepad (a flight stick): ordinary CE play only
	HWND window = NULL;
	DWORD cooperative = 0;
	bool acquired = false;
	bool triggerDown[2] = { false, false };
	Uint64 lastRebindTry = 0;
	LONG rangeMin = -1000, rangeMax = 1000;
#ifdef CE_VERSION
	float ceMouseRemainderX = 0, ceMouseRemainderY = 0;
	unsigned ceMouseFocusVersion = 0;
	bool ceMouseWasFocused = true;
	CePadQueue ceButtons;
	SDL_JoystickID ceIdentity = 0;
	Uint64 ceInputSince = 0;
	bool ceFocused = true;
	bool ceMinimized = false;
	bool ceMappingKnown = false;
	uint32_t ceSampleOnly = 0;
#endif

	Device(Kind k, SDL_JoystickID id) : kind(k), joystickId(id) {}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID *out) override
	{
		*out = this;
		AddRef();
		return S_OK;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		ULONG r = --refs;
		if (!r)
		{
			Unacquire();
			for (Device *&slot : gPadSlots)
				if (slot == this)
					slot = NULL;
			if (pad)
				SDL_CloseGamepad(pad);
			if (joy)
				SDL_CloseJoystick(joy);
			Destroy(this);
		}
		return r;
	}
	HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS caps) override
	{
		DWORD size = caps->dwSize;
		memset(caps, 0, size);
		caps->dwSize = size;
		caps->dwFlags = DIDC_ATTACHED;
		caps->dwDevType = kind == JOYSTICK ? (joy ? DI8DEVTYPE_JOYSTICK : DI8DEVTYPE_GAMEPAD) : 0;
		caps->dwAxes = kind == JOYSTICK ? 6 : kind == MOUSE ? 3 : 0;
		caps->dwButtons = joy ? (DWORD)SDL_min(SDL_GetNumJoystickButtons(joy), 32) :
			kind == JOYSTICK ? (BindableGamepadTriggers() ? 18 : 16) : kind == MOUSE ? 8 : 0;
		caps->dwPOVs = kind == JOYSTICK ? 1 : 0;
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA cb, LPVOID ctx, DWORD flags) override
	{
		if (kind != JOYSTICK || !(flags & DIDFT_AXIS))
			return DI_OK;
		// The game's PCController reads the right stick from Z and Rz, not Rx/Ry. The latter carry the triggers.
		static const GUID *const types[6] = { &GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis };
		static const char *const names[6] = { "X Axis", "Y Axis", "Z Axis", "X Rotation", "Y Rotation", "Z Rotation" };
		for (int i = 0; i < 6; i++)
		{
			DIDEVICEOBJECTINSTANCEA o;
			memset(&o, 0, sizeof(o));
			o.dwSize = sizeof(o);
			o.guidType = *types[i];
			o.dwOfs = DIJOFS_X + 4 * i;
			o.dwType = DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE(i);
			snprintf(o.tszName, sizeof(o.tszName), "%s", names[i]);
			if (cb(&o, ctx) == DIENUM_STOP)
				break;
		}
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE GetProperty(REFGUID prop, LPDIPROPHEADER h) override
	{
		if (PropId(prop) == 13 || PropId(prop) == 14)	// DIPROP_INSTANCENAME, DIPROP_PRODUCTNAME
		{
			const char *name = pad ? SDL_GetGamepadName(pad) : joy ? SDL_GetJoystickName(joy) : kind == MOUSE ? "Mouse" : "Keyboard";
			LPDIPROPSTRING s = (LPDIPROPSTRING)h;
			unsigned short *w = (unsigned short *)s->wsz;
			int i = 0;
			// At most 63 characters: the game copies the name into its own text buffers (the Controller Options page's
			// joystick line is 208 characters, after "Joystick 1: " and before ": Enabled").
			for (; name && name[i] && i < 63; i++)
				w[i] = (unsigned char)name[i];
			w[i] = 0;
			return DI_OK;
		}
		if (PropId(prop) == 4)	// DIPROP_RANGE
		{
			LPDIPROPRANGE r = (LPDIPROPRANGE)h;
			r->lMin = rangeMin;
			r->lMax = rangeMax;
			return DI_OK;
		}
		return DIERR_UNSUPPORTED;
	}
	HRESULT STDMETHODCALLTYPE SetProperty(REFGUID prop, LPCDIPROPHEADER h) override
	{
		if (PropId(prop) == 4)	// DIPROP_RANGE
		{
			const DIPROPRANGE *r = (const DIPROPRANGE *)h;
			rangeMin = r->lMin;
			rangeMax = r->lMax;
		}
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE Acquire() override
	{
		if (acquired)
			return S_FALSE;
		acquired = true;
#ifdef CE_VERSION
		if (kind == JOYSTICK)
		{
			ceButtons.Reset();
			ceInputSince = SDL_GetTicksNS();
			SDL_Window *w = !(cooperative & DISCL_BACKGROUND) ? PortSdlWindow(window) : NULL;
			if (w)
			{
				SDL_WindowFlags wf = SDL_GetWindowFlags(w);
				ceFocused = (wf & SDL_WINDOW_INPUT_FOCUS) != 0;
				ceMinimized = (wf & SDL_WINDOW_MINIMIZED) != 0;
			}
			else
			{
				ceFocused = true;
				ceMinimized = false;
			}
		}
#endif
		if (getenv("BEA_PORT_INPUT_LOG"))
			fprintf(stderr, PORT_LOG_PREFIX "input: DirectInput %s acquired (cooperative %08lx)\n",
					kind == MOUSE ? "mouse" : kind == KEYBOARD ? "keyboard" : "pad", (unsigned long)cooperative);
		// DirectInput reports a mouse's own movement (mickeys) whether acquired exclusive or not, so turning never stops
		// at the screen's edge. SDL gives that only in relative mode, so an acquired mouse is always relative (-forcewindowed
		// runs acquire it non-exclusive: the cursor used to stop at the edge and with it the battle engine's turning).
		if (kind == MOUSE)
		{
			ResetWheel(PortSdlWindow(window));	// do not inherit menu or previous-acquisition wheel input
#ifdef CE_VERSION
			ceMouseRemainderX = ceMouseRemainderY = 0;
			SDL_LockSpinlock(&gWheelLock);
			ceMouseFocusVersion = gWheelFocusVersion;
			ceMouseWasFocused = gWheelFocused && !gWheelMinimized;
			SDL_UnlockSpinlock(&gWheelLock);
#endif
			PortSessionLog(PORT_SESSION_WINDOW, false, "mouse acquired cooperative=%08lx relative_mode=requested", (unsigned long)cooperative);
			gMouseWindow = window;
#ifndef CE_NETWORK_OFF
			PortInputActivity::Acquired(true);
#endif
			if (SDL_Window *w = PortSdlWindow(window))
			{
				if (!SDL_SetWindowRelativeMouseMode(w, true))
				{
					PortSessionLog(PORT_SESSION_WINDOW, true, "relative mouse acquire refused: %.200s", SDL_GetError());
					fprintf(stderr, PORT_LOG_PREFIX "input: relative mouse mode refused at acquire: %s\n", SDL_GetError());
				}
				if (PortSessionEnabled()) PortSessionLog(PORT_SESSION_WINDOW, false, "mouse relative_mode=%d input_focus=%d",
					SDL_GetWindowRelativeMouseMode(w) ? 1 : 0, (SDL_GetWindowFlags(w) & SDL_WINDOW_INPUT_FOCUS) ? 1 : 0);
			}
		}
		if (kind == MOUSE)
			SDL_GetRelativeMouseState(NULL, NULL);
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE Unacquire() override
	{
		if (!acquired)
			return S_FALSE;
		acquired = false;
		if (kind == JOYSTICK)
		{
			triggerDown[0] = triggerDown[1] = false;
#ifdef CE_VERSION
			ceButtons.Reset();
#endif
		}
		if (kind == MOUSE)
		{
			gMouseReleasedAt = SDL_GetTicksNS();
			ResetWheel(NULL);
#ifdef CE_VERSION
			ceMouseRemainderX = ceMouseRemainderY = 0;
#endif
			PortSessionLog(PORT_SESSION_WINDOW, false, "mouse unacquired");
			gMouseWindow = NULL;
#ifndef CE_NETWORK_OFF
			PortInputActivity::Acquired(false);
#endif
			if (SDL_Window *w = PortSdlWindow(window))
				SDL_SetWindowRelativeMouseMode(w, false);
		}
		return DI_OK;
	}
	// A plain joystick's raw axis, scaled as Axis (absent axes rest at the centre).
	LONG RawAxis(int a)
	{
		int v = joy && a < SDL_GetNumJoystickAxes(joy) ? SDL_GetJoystickAxis(joy, a) : 0;
		return rangeMin + (LONG)((long long)(v + 32768) * (rangeMax - rangeMin) / 65535);
	}
	LONG Axis(SDL_GamepadAxis a)
	{
		int v = pad ? SDL_GetGamepadAxis(pad, a) : 0;	// -32768..32767 (triggers 0..32767)
		return rangeMin + (LONG)((long long)(v + 32768) * (rangeMax - rangeMin) / 65535);
	}
	HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD size, LPVOID data) override
	{
		if (!acquired)
#ifndef CE_NETWORK_OFF
		{
			if (kind == MOUSE) PortInputActivity::Count(PortInputActivity::UNACQUIRED_POLL);
#endif
			return DIERR_NOTACQUIRED;
#ifndef CE_NETWORK_OFF
		}
#endif
		memset(data, 0, size);
		PortPumpInput();
#ifndef CE_NETWORK_OFF
#if defined(CE_NETWORK_TEXT)
        if (PortCeChatCapturingInput()) {
            if (kind == MOUSE) {
                float ignored_x = 0, ignored_y = 0;
                SDL_GetRelativeMouseState(&ignored_x, &ignored_y);
                SDL_LockSpinlock(&gWheelLock);
                gWheel = 0;
                ClearDiagnosticMouse();
                SDL_UnlockSpinlock(&gWheelLock);
#ifdef CE_VERSION
                ceMouseRemainderX = ceMouseRemainderY = 0;
#endif
            } else if (kind == JOYSTICK) {
                triggerDown[0] = triggerDown[1] = false;
#ifdef CE_VERSION
                ceButtons.Reset();
                ceInputSince = SDL_GetTicksNS();
#endif
                if (size >= sizeof(DIJOYSTATE)) {
                    DIJOYSTATE2 *j = (DIJOYSTATE2 *)data;
                    LONG centre = rangeMin + (rangeMax - rangeMin) / 2;
                    j->lX = j->lY = j->lZ = j->lRx = j->lRy = j->lRz = centre;
                    for (int i = 0; i < 4; ++i) j->rgdwPOV[i] = 0xFFFFFFFF;
                }
            }
            return DI_OK;
        }
#endif

#endif
		if (kind == JOYSTICK)
		{
			FakePadStep();
			Rebind(this);
#ifdef CE_VERSION
			if (TapeOwnsControllerInput() && size >= sizeof(DIJOYSTATE))
			{
				// Keep the device and its configured range, but report a released, centered pad.
				// The tape owns only keyboard/mouse input; neither a held stick nor a button can add
				// an unrecorded action. Other modes, including ordinary and faithful play, are unchanged.
				DIJOYSTATE2 *j = (DIJOYSTATE2 *)data;
				LONG centre = rangeMin + (rangeMax - rangeMin) / 2;
				j->lX = j->lY = j->lZ = j->lRx = j->lRy = j->lRz = centre;
				for (int i = 0; i < 4; ++i) j->rgdwPOV[i] = 0xFFFFFFFF;
				return DI_OK;
			}
#endif
			SDL_Window *padWindow = !(cooperative & DISCL_BACKGROUND) ? PortSdlWindow(window) : NULL;
			if (padWindow)
			{
				SDL_WindowFlags padFlags = SDL_GetWindowFlags(padWindow);
				if (!(padFlags & SDL_WINDOW_INPUT_FOCUS) || (padFlags & SDL_WINDOW_MINIMIZED))
				{
					triggerDown[0] = triggerDown[1] = false;
#ifdef CE_VERSION
					if (ceFocused || !(padFlags & SDL_WINDOW_MINIMIZED) != !ceMinimized)
					{
						ceFocused = (padFlags & SDL_WINDOW_INPUT_FOCUS) != 0;
						ceMinimized = (padFlags & SDL_WINDOW_MINIMIZED) != 0;
						ceButtons.Reset();
						ceInputSince = SDL_GetTicksNS();
					}
#endif
					if (size >= sizeof(DIJOYSTATE))
					{
						DIJOYSTATE2 *j = (DIJOYSTATE2 *)data;
						LONG centre = rangeMin + (rangeMax - rangeMin) / 2;
						j->lX = j->lY = j->lZ = j->lRx = j->lRy = j->lRz = centre;
						for (int i = 0; i < 4; ++i) j->rgdwPOV[i] = 0xFFFFFFFF;
					}
					return DI_OK;
				}
			}
		}
		if (kind == KEYBOARD)
		{
			SDL_Window *kbWindow = !(cooperative & DISCL_BACKGROUND) ? PortSdlWindow(window) : NULL;
			if (kbWindow)
			{
				SDL_WindowFlags kbFlags = SDL_GetWindowFlags(kbWindow);
				if (!(kbFlags & SDL_WINDOW_INPUT_FOCUS) || (kbFlags & SDL_WINDOW_MINIMIZED))
					return DI_OK;
			}
			int n = 0;
			const bool *keys = SDL_GetKeyboardState(&n);
			unsigned char *out = (unsigned char *)data;
			for (int s = 0; s < n; s++)
				if (keys[s])
					if (unsigned char d = DikFor((SDL_Scancode)s))
						if (d < size)
							out[d] = 0x80;
			if (PORT_FEEL_ON())
			{
				// frame-feel measurement (feel.h): how many keys are down and a hash of which
				unsigned count = 0, hash = 2166136261u;
				for (DWORD i = 0; i < size && i < 256; i++)
				{
					if (out[i]) count++;
					hash = (hash ^ out[i]) * 16777619u;
				}
				PortFeelKeyPoll(count, hash);
			}
			if (getenv("BEA_PORT_INPUT_LOG"))
			{
				static int last = -1;
				int down = 0;
				for (int s = 0; s < n; s++)
					down += keys[s] ? 1 : 0;
				if (down != last)
					fprintf(stderr, PORT_LOG_PREFIX "input: keyboard poll sees %d keys down\n", down);
				last = down;
			}
		}
		else if (kind == MOUSE)
		{
#ifndef CE_NETWORK_OFF
			PortInputActivity::Count(PortInputActivity::POLL);
#endif
			DIMOUSESTATE2 *m = (DIMOUSESTATE2 *)data;
			long tx, ty, tz;
			int tb;
			if (PortReplayMouse(&tx, &ty, &tz, &tb))
			{
#ifndef CE_NETWORK_OFF
				SDL_LockSpinlock(&gWheelLock);
				ClearDiagnosticMouse();
				SDL_UnlockSpinlock(&gWheelLock);
#endif
				// A tape plays the mouse (replay.cpp): its movement once, its buttons as a level; SDL's is ignored.
				m->lX = tx;
				m->lY = ty;
				m->lZ = tz;
				for (int i = 0; i < 3; i++)
					m->rgbButtons[i] = (tb >> i) & 1 ? 0x80 : 0;
				return DI_OK;
			}
			float dx = 0, dy = 0;
			SDL_Window* mouseWindow = PortSdlWindow(window);
			SDL_WindowFlags mouseFlags = mouseWindow ? SDL_GetWindowFlags(mouseWindow) : 0;
			bool windowFocused = (mouseFlags & SDL_WINDOW_INPUT_FOCUS) && !(mouseFlags & SDL_WINDOW_MINIMIZED);
			bool foreground = mouseWindow && !(cooperative & DISCL_BACKGROUND);
			SDL_MouseButtonFlags b = SDL_GetRelativeMouseState(&dx, &dy);
			SDL_LockSpinlock(&gWheelLock);
			unsigned focusVersion = gWheelFocusVersion;
			bool wheelActive = gWheelFocused && !gWheelMinimized;
			float wheel = windowFocused && wheelActive ? gWheel : 0.0f;
			gWheel = 0;
			SDL_UnlockSpinlock(&gWheelLock);
			if (foreground && (!windowFocused || !wheelActive))
			{
#ifdef CE_VERSION
				ceMouseRemainderX = ceMouseRemainderY = 0;
				ceMouseFocusVersion = focusVersion;
				ceMouseWasFocused = false;
#endif
#ifndef CE_NETWORK_OFF
				LONG ignoredX = 0, ignoredY = 0;
				SDL_MouseButtonFlags ignoredButtons = 0;
				DiagnosticMousePoll(mouseWindow, &ignoredX, &ignoredY, &ignoredButtons);
#endif
				if (PORT_FEEL_ON())
				{
					long ax = 0, ay = 0;
					PortFeelMouseTake(&ax, &ay);
					PortFeelMousePoll(0, 0, 0);
				}
				return DI_OK;
			}
#ifdef CE_VERSION
			if (OrdinaryCeInput())
			{
				bool focused = !mouseWindow || (windowFocused && wheelActive);
				if (!focused || !ceMouseWasFocused || focusVersion != ceMouseFocusVersion)
				{
					ceMouseRemainderX = ceMouseRemainderY = 0;
					ceMouseFocusVersion = focusVersion;
					ceMouseWasFocused = focused;
					// SDL's own accumulator has no per-event epoch. Discard the first poll after a focus transition:
					// it may mix stale motion with new motion, so at most one interval of new movement is also discarded.
					dx = dy = 0;
				}
				m->lX = CeMouseDelta(dx, ceMouseRemainderX);
				m->lY = CeMouseDelta(dy, ceMouseRemainderY);
			}
			else
#endif
			{
				m->lX = (LONG)dx;
				m->lY = (LONG)dy;
			}
#ifndef CE_NETWORK_OFF
			DiagnosticMousePoll(mouseWindow, &m->lX, &m->lY, &b);
#endif
			m->lZ = (LONG)(wheel * WHEEL_DELTA);
			m->rgbButtons[0] = (b & SDL_BUTTON_LMASK) ? 0x80 : 0;
			m->rgbButtons[1] = (b & SDL_BUTTON_RMASK) ? 0x80 : 0;
			m->rgbButtons[2] = (b & SDL_BUTTON_MMASK) ? 0x80 : 0;
			if (PORT_FEEL_ON() && PortFeelMouseButtons)		// buttons the feel script holds (feel.h), as a press of the real ones
				if (const unsigned held = PortFeelMouseButtons())
					for (int i = 0; i < 3; ++i) if (held & (1u << i)) m->rgbButtons[i] = 0x80;
			if (getenv("BEA_PORT_INPUT_LOG"))
			{
				static SDL_MouseButtonFlags lastb = 0xffffffff;
				if (b != lastb || dx || dy)
					fprintf(stderr, PORT_LOG_PREFIX "input: mouse poll buttons %x move %.0f,%.0f\n", (unsigned)b, dx, dy);
				lastb = b;
			}
			if (PORT_FEEL_ON())
			{
				long ax = 0, ay = 0;
				PortFeelMouseTake(&ax, &ay);		// authored movement from the feel script, if there is one (feel.h)
				m->lX += ax;
				m->lY += ay;
			}
			if (gPortTestHooks && gPortTestHooks->mouseTake)		// testhooks.h: null in every build but a --test-kit one
			{
				long kx = 0, ky = 0;
				unsigned held = 0;
				gPortTestHooks->mouseTake(&kx, &ky, &held);
				m->lX += kx;
				m->lY += ky;
				for (int i = 0; i < 3; ++i) if (held & (1u << i)) m->rgbButtons[i] = 0x80;
			}
#ifdef CE_VERSION
			// Play as a unit's look camera reads the same movement the game is given (ce_playunit.cpp; it acts only while a unit is driven). A tape's mouse returned above.
			if (PortCePlayUnitMouse) PortCePlayUnitMouse(m->lX, m->lY);
#endif
			if (PORT_FEEL_ON())
				PortFeelMousePoll(m->lX, m->lY, (m->rgbButtons[0] ? 1u : 0u) | (m->rgbButtons[1] ? 2u : 0u) | (m->rgbButtons[2] ? 4u : 0u));
			if (size >= sizeof(DIMOUSESTATE2))
			{
				m->rgbButtons[3] = (b & SDL_BUTTON_X1MASK) ? 0x80 : 0;
				m->rgbButtons[4] = (b & SDL_BUTTON_X2MASK) ? 0x80 : 0;
			}
			if (m->lX || m->lY || m->lZ || m->rgbButtons[0] || m->rgbButtons[1] || m->rgbButtons[2] ||
			    (size >= sizeof(DIMOUSESTATE2) && (m->rgbButtons[3] || m->rgbButtons[4])))
				++gMouseActivitySeq;
#ifndef CE_NETWORK_OFF
			if (m->lX || m->lY || m->lZ || b) PortInputActivity::Count(PortInputActivity::NONZERO_POLL);
#endif
		}
		else if (joy && size >= sizeof(DIJOYSTATE))
		{
			// A flight stick, laid out for the fields the game reads (PCController.cpp): the stick's X and Y as the
			// right stick (Z and Rz: look and steer), the twist (axis 2 on 4+ axis sticks, where axis 3 is the
			// non-centering throttle slider) as the left stick's X (X: strafe), and the hat as the POV. A 3-axis
			// stick typically reports its non-centering throttle on axis 2 with no twist, so leave X centred unless
			// a 4th axis is present; never map the throttle slider, which rests at one end.
			DIJOYSTATE2 *j = (DIJOYSTATE2 *)data;
			LONG centre = rangeMin + (rangeMax - rangeMin) / 2;
			j->lX = SDL_GetNumJoystickAxes(joy) > 3 ? RawAxis(2) : centre;
			j->lY = centre;
			j->lZ = RawAxis(0);
			j->lRz = RawAxis(1);
			j->lRx = j->lRy = centre;
			for (int i = 0; i < 4; i++)
				j->rgdwPOV[i] = 0xFFFFFFFF;
			if (SDL_GetNumJoystickHats(joy) > 0)
			{
				Uint8 h = SDL_GetJoystickHat(joy, 0);
				int dx = ((h & SDL_HAT_RIGHT) ? 1 : 0) - ((h & SDL_HAT_LEFT) ? 1 : 0);
				int dy = ((h & SDL_HAT_DOWN) ? 1 : 0) - ((h & SDL_HAT_UP) ? 1 : 0);
				static const DWORD pov[3][3] = { { 31500, 0, 4500 }, { 27000, 0xFFFFFFFF, 9000 }, { 22500, 18000, 13500 } };
				j->rgdwPOV[0] = pov[dy + 1][dx + 1];
			}
			int buttons = SDL_min(SDL_GetNumJoystickButtons(joy), 32);
			for (int i = 0; i < buttons; i++)
				j->rgbButtons[i] = SDL_GetJoystickButton(joy, i) ? 0x80 : 0;
		}
		else if (kind == JOYSTICK && !pad && size >= sizeof(DIJOYSTATE))
		{
			// A slot with no controller (unplugged, or the empty slot): an idle pad, sticks centred and the hat released.
			DIJOYSTATE2 *j = (DIJOYSTATE2 *)data;
			LONG centre = rangeMin + (rangeMax - rangeMin) / 2;
			j->lX = j->lY = j->lZ = j->lRx = j->lRy = j->lRz = centre;
			for (int i = 0; i < 4; i++)
				j->rgdwPOV[i] = 0xFFFFFFFF;
		}
		else if (pad && size >= sizeof(DIJOYSTATE))
		{
			DIJOYSTATE2 *j = (DIJOYSTATE2 *)data;
			j->lX = Axis(SDL_GAMEPAD_AXIS_LEFTX);
			j->lY = Axis(SDL_GAMEPAD_AXIS_LEFTY);
			j->lZ = Axis(SDL_GAMEPAD_AXIS_RIGHTX);
			j->lRx = Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
			j->lRy = Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
			j->lRz = Axis(SDL_GAMEPAD_AXIS_RIGHTY);
			for (int i = 0; i < 4; i++)
				j->rgdwPOV[i] = 0xFFFFFFFF;
			bool up = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP), down = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
			bool left = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT), right = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
			if (up || down || left || right)
			{
				int dx = right - left, dy = down - up;
				static const DWORD pov[3][3] = { { 31500, 0, 4500 }, { 27000, 0xFFFFFFFF, 9000 }, { 22500, 18000, 13500 } };
				j->rgdwPOV[0] = pov[dy + 1][dx + 1];
			}
			for (int i = 0; i < 16 && i < SDL_GAMEPAD_BUTTON_DPAD_UP; i++)
				j->rgbButtons[i] = SDL_GetGamepadButton(pad, (SDL_GamepadButton)i) ? 0x80 : 0;
			// Slots 16 and 17 were not emitted by the SDL adapter. Keep existing
			// gamepad button numbers intact and expose actual trigger pressure there.
			// Hysteresis prevents a noisy trigger from repeatedly pressing at rest.
			if (BindableGamepadTriggers() && SDL_GamepadConnected(pad))
			{
				const SDL_GamepadAxis axes[] = { SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER };
				for (int i = 0; i < 2; i++)
				{
					int value = SDL_GetGamepadAxis(pad, axes[i]); // SDL gamepad triggers: 0..32767
					triggerDown[i] = triggerDown[i] ? value > 12288 : value >= 16384;
					j->rgbButtons[16 + i] = triggerDown[i] ? 0x80 : 0;
				}
			}
			else
				triggerDown[0] = triggerDown[1] = false;
		}
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, LPDIDEVICEOBJECTDATA, LPDWORD n, DWORD) override
	{
		if (n)
			*n = 0;
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND w, DWORD flags) override
	{
		window = w;
		cooperative = flags;
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEA) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID, LPCDIEFFECT, LPDIRECTINPUTEFFECT *out, IUnknown *) override
	{
		*out = NULL;
		return DIERR_UNSUPPORTED;
	}
	HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKA, LPVOID, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE GetEffectInfo(LPDIEFFECTINFOA, REFGUID) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE GetForceFeedbackState(LPDWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK, LPVOID, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { return DIERR_UNSUPPORTED; }
	// UpdateJoystick acquires only after Poll fails. Reporting success before acquisition leaves every pad inert.
	HRESULT STDMETHODCALLTYPE Poll() override { return acquired ? DI_NOEFFECT_OR_OK : DIERR_NOTACQUIRED; }
	HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD, LPCDIDEVICEOBJECTDATA, LPDWORD, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE EnumEffectsInFile(LPCSTR, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE WriteEffectToFile(LPCSTR, DWORD, LPDIFILEEFFECT, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE BuildActionMap(LPDIACTIONFORMATA, LPCSTR, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE SetActionMap(LPDIACTIONFORMATA, LPCSTR, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE GetImageInfo(LPDIDEVICEIMAGEINFOHEADERA) override { return DIERR_UNSUPPORTED; }

	static const HRESULT DI_NOEFFECT_OR_OK = DI_OK;
};

#ifdef CE_VERSION
// SDL permits multiple physical inputs for one logical output. Its individual UP events can disagree with the
// aggregate level; sample those outputs instead of inventing a release when a second source is still held.
void RefreshPadMapping(Device *d)
{
	d->ceMappingKnown = true;
	d->ceSampleOnly = 0;
	if (!d->pad) return;
	int count = 0;
	SDL_GamepadBinding **bindings = SDL_GetGamepadBindings(d->pad, &count);
	if (!bindings)
	{
		d->ceSampleOnly = 0xffffffffu; // unable to prove an unambiguous mapping
		return;
	}
	unsigned seen = 0;
	for (int i = 0; i < count; ++i)
	{
		const SDL_GamepadBinding &binding = *bindings[i];
		int button = -1;
		if (binding.output_type == SDL_GAMEPAD_BINDTYPE_BUTTON && binding.output.button >= 0 &&
			binding.output.button < 16 && binding.output.button < SDL_GAMEPAD_BUTTON_DPAD_UP)
		{
			button = binding.output.button;
			if (button < 4) button = (button + 3) % 4;
		}
		else if (binding.output_type == SDL_GAMEPAD_BINDTYPE_AXIS &&
			(binding.output.axis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || binding.output.axis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
			button = binding.output.axis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 16 : 17;
		if (button < 0) continue;
		unsigned bit = 1u << button;
		if (seen & bit) d->ceSampleOnly |= bit;
		seen |= bit;
	}
	SDL_free(bindings);
}

void DrainPadEvents()
{
	PadEvent pending[kPadEvents];
	unsigned count;
	bool overflow;
	SDL_LockSpinlock(&gPadEventLock);
	count = gPadEventCount;
	overflow = gPadEventOverflow;
	memcpy(pending, gPadEvents, count * sizeof(PadEvent));
	gPadEventCount = 0;
	gPadEventOverflow = false;
	SDL_UnlockSpinlock(&gPadEventLock);
	if (overflow)
	{
		for (Device *d : gPadSlots)
			if (d)
			{
				d->ceButtons.Reset();
				d->ceInputSince = SDL_GetTicksNS();
				SDL_Window *w = !(d->cooperative & DISCL_BACKGROUND) ? PortSdlWindow(d->window) : NULL;
				if (w)
				{
					SDL_WindowFlags wf = SDL_GetWindowFlags(w);
					d->ceFocused = (wf & SDL_WINDOW_INPUT_FOCUS) != 0;
					d->ceMinimized = (wf & SDL_WINDOW_MINIMIZED) != 0;
				}
				else
				{
					d->ceFocused = true;
					d->ceMinimized = false;
				}
			}
		PortSessionLog(PORT_SESSION_WINDOW, true, "controller event queue overflow; resynchronizing buttons");
		return;
	}
	for (unsigned i = 0; i < count; ++i)
	{
		const PadEvent &v = pending[i];
		for (Device *d : gPadSlots)
		{
			if (!d || !d->acquired) continue;
			if (v.timestamp && v.timestamp < d->ceInputSince) continue;
			if (v.type == SDL_EVENT_WINDOW_FOCUS_LOST || v.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
				v.type == SDL_EVENT_WINDOW_MINIMIZED || v.type == SDL_EVENT_WINDOW_RESTORED ||
				v.type == SDL_EVENT_WINDOW_MAXIMIZED)
			{
				if (d->cooperative & DISCL_BACKGROUND) continue;
				SDL_Window *w = PortSdlWindow(d->window);
				if (!w || (v.window && SDL_GetWindowID(w) != v.window)) continue;
				if (v.type == SDL_EVENT_WINDOW_FOCUS_LOST || v.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
					d->ceFocused = v.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
				else if (v.type == SDL_EVENT_WINDOW_MINIMIZED)
					d->ceMinimized = true;
				else if (d->ceMinimized)
					d->ceMinimized = false;
				else
					continue;
				d->ceButtons.Reset();
				d->ceInputSince = v.timestamp;
				continue;
			}
			if (d->joystickId != v.device) continue;
			if (v.type == SDL_EVENT_JOYSTICK_REMOVED || v.type == SDL_EVENT_GAMEPAD_REMAPPED)
			{
				d->ceButtons.Reset();
				if (v.type == SDL_EVENT_GAMEPAD_REMAPPED) RefreshPadMapping(d);
				continue;
			}
			if (!d->ceFocused || d->ceMinimized || !d->ceButtons.active) continue;
#if !defined(CE_NETWORK_OFF) && defined(CE_NETWORK_TEXT)
			if (PortCeChatCapturingInput()) {
				d->ceButtons.Reset();
				continue;
			}
#endif
			unsigned button;
			bool down;
			if ((v.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || v.type == SDL_EVENT_GAMEPAD_BUTTON_UP) && d->pad)
			{
				if (v.button >= 16 || v.button >= SDL_GAMEPAD_BUTTON_DPAD_UP) continue;
				button = v.button < 4 ? (v.button + 3) % 4 : v.button;
				down = v.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
			}
			else if ((v.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || v.type == SDL_EVENT_JOYSTICK_BUTTON_UP) && d->joy)
			{
				if (v.button >= 32) continue;
				button = v.button < 4 ? (v.button + 3) % 4 : v.button;
				down = v.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN;
			}
			else if (v.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && d->pad)
			{
				button = v.button == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 16 : 17;
				bool wasDown = (d->ceButtons.observed & (uint32_t(1) << button)) != 0;
				down = wasDown ? v.value > 12288 : v.value >= 16384;
			}
			else continue;
			if (d->ceSampleOnly & (uint32_t(1) << button)) continue;
			if (!d->ceButtons.Change(button, down))
				PortSessionLog(PORT_SESSION_WINDOW, true, "controller button queue overflow; resynchronizing buttons");
		}
	}
}
#endif

// Device instance GUIDs for controllers carry the SDL joystick id.
// Hotplug in ordinary CE play: the game builds its pad list once, when DirectInput starts, so a slot whose controller
// has gone re-binds to the first connected controller no other slot holds (a gamepad first, then a flight stick), at
// most twice a second; with fewer than two controllers attached at startup the game is offered empty placeholder slots
// (kPlaceholder, kPlaceholder2) up to 2 total so both P1 and P2 controllers plugged in later bind via Rebind.
const SDL_JoystickID kPlaceholder = 0xffff;
const SDL_JoystickID kPlaceholder2 = 0xfffe;
bool IsPlaceholderId(SDL_JoystickID id) { return id == kPlaceholder || id == kPlaceholder2; }

bool Claimed(SDL_JoystickID id)
{
	for (Device *d : gPadSlots)
		if (d && (d->pad || d->joy) && d->joystickId == id)
			return true;
	return false;
}

void Rebind(Device *d)
{
	if (!BindableGamepadTriggers())
		return;
	if ((d->pad && SDL_GamepadConnected(d->pad)) || (d->joy && SDL_JoystickConnected(d->joy)))
		return;
	if (d->pad)
		SDL_CloseGamepad(d->pad);
	if (d->joy)
		SDL_CloseJoystick(d->joy);
	d->pad = NULL;
	d->joy = NULL;
	d->joystickId = 0;
	d->triggerDown[0] = d->triggerDown[1] = false;
#ifdef CE_VERSION
	d->ceButtons.Reset();
	d->ceInputSince = SDL_GetTicksNS();
	d->ceMappingKnown = false;
	d->ceSampleOnly = 0;
#endif
	Uint64 now = SDL_GetTicks();
	if (d->lastRebindTry && now - d->lastRebindTry < 500)
		return;
	d->lastRebindTry = now;
	int count = 0;
	SDL_JoystickID *ids = SDL_GetJoysticks(&count);
	for (int pass = 0; pass < 2 && ids && !d->pad && !d->joy; pass++)
		for (int i = 0; i < count && !d->pad && !d->joy; i++)
			if (SDL_IsGamepad(ids[i]) == (pass == 0) && !Claimed(ids[i]))
			{
				if (pass == 0)
					d->pad = SDL_OpenGamepad(ids[i]);
				else
					d->joy = SDL_OpenJoystick(ids[i]);
				if (d->pad || d->joy)
				{
					d->joystickId = ids[i];
					fprintf(stderr, PORT_LOG_PREFIX "input: controller connected to a game pad slot: %s\n",
							d->pad ? SDL_GetGamepadName(d->pad) : SDL_GetJoystickName(d->joy));
				}
			}
	SDL_free(ids);
}

GUID PadGuid(SDL_JoystickID id)
{
	GUID g = GUID_Joystick;
	g.Data4[7] = (unsigned char)id;
	g.Data4[6] = (unsigned char)(id >> 8);
	return g;
}

struct Input final : public IDirectInput8A
{
	LONG refs = 1;

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID *out) override
	{
		*out = this;
		AddRef();
		return S_OK;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		ULONG r = --refs;
		if (!r)
			Destroy(this);
		return r;
	}
	HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID guid, LPDIRECTINPUTDEVICE8A *out, IUnknown *) override
	{
		if (memcmp(&guid, &GUID_SysKeyboard, sizeof(GUID)) == 0)
			*out = Make<Device>(KEYBOARD, (SDL_JoystickID)0);
		else if (memcmp(&guid, &GUID_SysMouse, sizeof(GUID)) == 0)
			*out = Make<Device>(MOUSE, (SDL_JoystickID)0);
		else
		{
			SDL_JoystickID id = (SDL_JoystickID)(guid.Data4[7] | (guid.Data4[6] << 8));
			Device *d = Make<Device>(JOYSTICK, id);
			if (IsPlaceholderId(id) && BindableGamepadTriggers())
				d->joystickId = 0;	// unbound until a controller connects (Rebind)
			else if (SDL_IsGamepad(id))
				d->pad = SDL_OpenGamepad(id);
			else if (BindableGamepadTriggers())
				d->joy = SDL_OpenJoystick(id);
			if (!d->pad && !d->joy && !(IsPlaceholderId(id) && BindableGamepadTriggers()))
			{
				d->Release();
				*out = NULL;
				return DIERR_DEVICENOTREG;
			}
			for (Device *&slot : gPadSlots)
				if (!slot)
				{
					slot = d;
					break;
				}
			*out = d;
		}
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE EnumDevices(DWORD devclass, LPDIENUMDEVICESCALLBACKA cb, LPVOID ctx, DWORD) override
	{
		if (devclass != DI8DEVCLASS_GAMECTRL && devclass != DI8DEVCLASS_ALL)
			return DI_OK;
		int count = 0, offered = 0;
		bool stop = false;
		SDL_JoystickID *ids = SDL_GetGamepads(&count);
		for (int i = 0; i < count && !stop; i++)
		{
			DIDEVICEINSTANCEA d;
			memset(&d, 0, sizeof(d));
			d.dwSize = sizeof(d);
			d.guidInstance = PadGuid(ids[i]);
			d.guidProduct = d.guidInstance;
			d.dwDevType = DI8DEVTYPE_GAMEPAD;
			const char *name = SDL_GetGamepadNameForID(ids[i]);
			snprintf(d.tszInstanceName, sizeof(d.tszInstanceName), "%s", name ? name : "Controller");
			snprintf(d.tszProductName, sizeof(d.tszProductName), "%s", name ? name : "Controller");
			stop = cb(&d, ctx) == DIENUM_STOP;
			offered++;
		}
		SDL_free(ids);
		// Ordinary CE play also offers joysticks SDL does not know as gamepads (flight sticks), after the gamepads.
		ids = BindableGamepadTriggers() ? SDL_GetJoysticks(&count) : NULL;
		for (int i = 0; ids && i < count && !stop; i++)
		{
			if (SDL_IsGamepad(ids[i]))
				continue;
			DIDEVICEINSTANCEA d;
			memset(&d, 0, sizeof(d));
			d.dwSize = sizeof(d);
			d.guidInstance = PadGuid(ids[i]);
			d.guidProduct = d.guidInstance;
			d.dwDevType = DI8DEVTYPE_JOYSTICK;
			const char *name = SDL_GetJoystickNameForID(ids[i]);
			snprintf(d.tszInstanceName, sizeof(d.tszInstanceName), "%s", name ? name : "Joystick");
			snprintf(d.tszProductName, sizeof(d.tszProductName), "%s", name ? name : "Joystick");
			stop = cb(&d, ctx) == DIENUM_STOP;
			offered++;
		}
		SDL_free(ids);
		// Ordinary CE play: always offer at least two slots so both P1 and P2 controllers plugged in later still bind.
		const SDL_JoystickID placeholders[2] = { kPlaceholder, kPlaceholder2 };
		for (int p = 0; offered < 2 && p < 2 && !stop && BindableGamepadTriggers(); p++)
		{
			DIDEVICEINSTANCEA d;
			memset(&d, 0, sizeof(d));
			d.dwSize = sizeof(d);
			d.guidInstance = PadGuid(placeholders[p]);
			d.guidProduct = d.guidInstance;
			d.dwDevType = DI8DEVTYPE_GAMEPAD;
			snprintf(d.tszInstanceName, sizeof(d.tszInstanceName), "Controller (connect any time)");
			snprintf(d.tszProductName, sizeof(d.tszProductName), "Controller (connect any time)");
			stop = cb(&d, ctx) == DIENUM_STOP;
			offered++;
		}
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE FindDevice(REFGUID, LPCSTR, LPGUID) override { return DIERR_DEVICENOTREG; }
	HRESULT STDMETHODCALLTYPE EnumDevicesBySemantics(LPCSTR, LPDIACTIONFORMATA, LPDIENUMDEVICESBYSEMANTICSCBA, LPVOID, DWORD) override
	{
		return DI_OK;
	}
	HRESULT STDMETHODCALLTYPE ConfigureDevices(LPDICONFIGUREDEVICESCALLBACK, LPDICONFIGUREDEVICESPARAMSA, DWORD, LPVOID) override
	{
		return DIERR_UNSUPPORTED;
	}
};
}

#ifdef CE_VERSION
// Controller.cpp also uses this fence before interpreting saved joystick mappings, including legacy demo playback.
extern "C" bool PortCeTapeOwnsControllerInput()
{
	return TapeOwnsControllerInput();
}

// The tutorial asks what the already-bound SDL device can actually read. In particular an empty placeholder slot is
// not a connected gamepad, and a flight stick need not have a twist axis or all the buttons in the default preset.
extern "C" int PortCeTutorialPadInfo(void *device, CeTutorialPadInfo *info)
{
	if (!device || !info)
		return 0;
	Device *d = static_cast<Device *>(static_cast<IDirectInputDevice8A *>(device));
	if (d->kind != JOYSTICK)
		return 0;
	CeTutorialPadInfo result = {};
	if (d->pad && SDL_GamepadConnected(d->pad))
	{
		result.kind = CE_TUTORIAL_GAMEPAD;
		const SDL_GamepadAxis axes[] = { SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY,
			SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY };
		for (int i = 0; i < 4; ++i)
			if (SDL_GamepadHasAxis(d->pad, axes[i])) result.axes |= 1u << i;
		const SDL_GamepadButton hats[] = { SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
			SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN };
		for (int i = 0; i < 4; ++i)
			if (SDL_GamepadHasButton(d->pad, hats[i])) result.axes |= 1u << (i + 4);
		// The adapter reads SDL buttons before the D-pad as buttons, and exposes the triggers at 16 and 17.
		for (int i = 0; i < SDL_GAMEPAD_BUTTON_DPAD_UP; ++i)
			if (SDL_GamepadHasButton(d->pad, (SDL_GamepadButton)i)) result.buttons |= 1u << i;
		if (BindableGamepadTriggers() && SDL_GamepadHasAxis(d->pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)) result.buttons |= 1u << 16;
		if (BindableGamepadTriggers() && SDL_GamepadHasAxis(d->pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) result.buttons |= 1u << 17;
	}
	else if (d->joy && SDL_JoystickConnected(d->joy))
	{
		result.kind = CE_TUTORIAL_STICK;
		int axes = SDL_GetNumJoystickAxes(d->joy);
		if (axes > 3) result.axes |= CE_PAD_X1; // twist (axis 2 on 4+ axis sticks; 3-axis sticks put throttle on axis 2)
		if (axes > 0) result.axes |= CE_PAD_X2;
		if (axes > 1) result.axes |= CE_PAD_Y2;
		if (SDL_GetNumJoystickHats(d->joy) > 0)
			result.axes |= CE_PAD_HAT_LEFT | CE_PAD_HAT_RIGHT | CE_PAD_HAT_UP | CE_PAD_HAT_DOWN;
		int buttons = SDL_GetNumJoystickButtons(d->joy);
		for (int i = 0; i < buttons && i < 32; ++i) result.buttons |= 1u << i;
	}
	else
		return 0;
	*info = result;
	return 1;
}
#endif

// The CE rumble (patch 0105, CPCPlatform::TriggerRumble): one effect of the given motor strengths and length on the
// controller behind a joystick device this shim made. 1 when SDL took it, 0 otherwise (no such pad, or no rumble).
extern "C" int PortRumblePad(void *device, unsigned short low, unsigned short high, unsigned ms)
{
	Device *d = device ? static_cast<Device *>(static_cast<IDirectInputDevice8A *>(device)) : NULL;
	if (!d || d->kind != JOYSTICK || !d->pad)
		return 0;
	return SDL_RumbleGamepad(d->pad, low, high, ms) ? 1 : 0;
}

extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE, DWORD, REFIID, LPVOID *out, IUnknown *)
{
	if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
		return DIERR_NOTINITIALIZED;
	FakePadAttach();
	static bool watching;
	if (!watching)
	{
		SDL_AddEventWatch(WheelWatch, NULL);
		watching = true;
	}
#ifdef CE_VERSION
	static bool padWatching;
	if (!padWatching && BindableGamepadTriggers())
	{
		padWatching = SDL_AddEventWatch(PadWatch, NULL);
		if (!padWatching)
			PortSessionLog(PORT_SESSION_WINDOW, true, "controller event watch unavailable; using sampled buttons: %.200s", SDL_GetError());
	}
#endif
	*out = static_cast<IDirectInput8A *>(Make<Input>());
	return DI_OK;
}

#ifdef CE_VERSION
// Consume distinct button changes, stopping before a second transition of the same button. A return of 0 means the
// consumer must rebase both its old and new states (focus/device change or queue overflow), not synthesize an edge.
int PortCePadNext(void *device, bool rotate, unsigned *out)
{
	Device *d = device ? static_cast<Device *>(static_cast<IDirectInputDevice8A *>(device)) : NULL;
	if (!d || d->kind != JOYSTICK || !out) return -1;
	// LT's joystick poll can be stale when updates run without Process (PreRun). Refresh before reconciling.
	DIJOYSTATE2 state{};
	bool sampled = d->acquired && SUCCEEDED(d->GetDeviceState(sizeof(state), &state));
	if (sampled && !d->ceMappingKnown) RefreshPadMapping(d);
	DrainPadEvents();
	SDL_Window *w = !(d->cooperative & DISCL_BACKGROUND) ? PortSdlWindow(d->window) : NULL;
	if (w)
	{
		SDL_WindowFlags wf = SDL_GetWindowFlags(w);
		bool focused = (wf & SDL_WINDOW_INPUT_FOCUS) != 0;
		bool min = (wf & SDL_WINDOW_MINIMIZED) != 0;
		if (focused != d->ceFocused || min != d->ceMinimized)
		{
			d->ceFocused = focused;
			d->ceMinimized = min;
			d->ceButtons.Reset();
			d->ceInputSince = SDL_GetTicksNS();
		}
	}
	bool connected = (d->pad && SDL_GamepadConnected(d->pad)) || (d->joy && SDL_JoystickConnected(d->joy));
	bool chatCapturing = false;
#if !defined(CE_NETWORK_OFF) && defined(CE_NETWORK_TEXT)
	chatCapturing = PortCeChatCapturingInput() != 0;
#endif
	if (!sampled || !d->ceFocused || d->ceMinimized || !connected || chatCapturing)
	{
		d->ceButtons.Reset();
		*out = 0;
		return 0;
	}
	if (d->ceIdentity != d->joystickId)
	{
		d->ceButtons.Reset();
		d->ceIdentity = d->joystickId;
	}
	unsigned observed = 0;
	for (int b = 0; b < 32; ++b)
		if (state.rgbButtons[rotate && b < 4 ? (b + 1) % 4 : b]) observed |= 1u << b;
	if (!d->ceButtons.active)
	{
		d->ceButtons.Arm(observed);
		*out = observed;
		return 0;
	}
	// Outputs with ambiguous SDL mappings use their aggregate sampled state, without sacrificing other queued buttons.
	unsigned sampleOnly = (d->ceButtons.observed & ~d->ceSampleOnly) | (observed & d->ceSampleOnly);
	if (!d->ceButtons.Snapshot(sampleOnly))
	{
		d->ceButtons.Arm(observed);
		*out = observed;
		return 0;
	}
	// If a backend supplies a level without an SDL button event, retain the sampled transition too. A queued event
	// takes precedence so its earlier transition cannot be overwritten by the latest physical state.
	if (!d->ceButtons.count && !d->ceButtons.Snapshot(observed))
	{
		d->ceButtons.Arm(observed);
		*out = observed;
		return 0;
	}
	*out = d->ceButtons.Next();
	return 1;
}

void PortCePadForget(void *device)
{
	DrainPadEvents();
	Device *d = device ? static_cast<Device *>(static_cast<IDirectInputDevice8A *>(device)) : NULL;
	if (d && d->kind == JOYSTICK)
	{
		d->ceButtons.Reset();
		d->ceInputSince = SDL_GetTicksNS();
	}
}
#endif

bool PortDinputMouseAcquired() { return gMouseWindow != NULL; }

// SDL timestamps events before queueing them. Keep input from a completed capture epoch out of later menu messages;
// checking only current acquisition would deliver an unread gameplay wheel/button after ShutdownMouse releases it.
bool PortDinputOwnsMouseEvent(Uint64 timestamp)
{
	return gMouseWindow != NULL || (timestamp && timestamp <= gMouseReleasedAt);
}

#ifndef CE_NETWORK_OFF
// Called only by window.cpp's authored b/m diagnostic branches after queue admission (or to cancel a failed push).
// A window-destroy notification revokes diagnostic ownership before SDL frees the window. No SDL queries run under
// the lock: the event watch can revoke focus concurrently with these main-thread calls or with an acquired poll.
void PortDinputDiagnosticMouseEvent(SDL_Window *source, const SDL_Event *event, bool queued)
{
	SDL_WindowID id = source ? SDL_GetWindowID(source) : 0;
	if (event->type == SDL_EVENT_WINDOW_DESTROYED)
	{
		SDL_LockSpinlock(&gWheelLock);
		if (id && id == gWheelWindow) { gDiagnosticDestroyed = true; ClearDiagnosticMouse(); }
		SDL_UnlockSpinlock(&gWheelLock);
		return;
	}
	const char *tape = getenv("BEA_PORT_TAPE"), *record = getenv("BEA_PORT_RECORD");
	bool enabled = DiagnosticMouseEnabled() && !(tape && *tape) && !(record && *record);
	bool log = false;
	SDL_LockSpinlock(&gWheelLock);
	if (!enabled)
		ClearDiagnosticMouse();
	else if (!id || id != gWheelWindow)
	{
		// Another window cannot feed or cancel this acquisition's authored input.
	}
	else if (!queued)
		log = FailDiagnosticMouse();
	else if (gWheelFocused && !gWheelMinimized && event->common.timestamp >= gDiagnosticSince && !gDiagnosticFailed && !gDiagnosticDestroyed)
	{
		SDL_WindowID eventWindow = event->type == SDL_EVENT_MOUSE_MOTION ? event->motion.windowID : event->button.windowID;
		if (eventWindow && eventWindow != id) { SDL_UnlockSpinlock(&gWheelLock); return; }
		if (event->type == SDL_EVENT_MOUSE_MOTION)
		{
			float x = event->motion.xrel, y = event->motion.yrel;
			// Authored integer mickeys only; reject NaN/infinity/fractions before conversion. A failed fixture stays
			// empty until its end, rather than silently wrapping or clipping an apparently successful aim sample.
			if (!(x >= -32767.f && x <= 32767.f && y >= -32767.f && y <= 32767.f) || (float)(int)x != x || (float)(int)y != y)
				log = FailDiagnosticMouse();
			else
			{
				long long dx = (long long)gDiagnosticX + (int)x, dy = (long long)gDiagnosticY + (int)y;
				if (dx < -1048576 || dx > 1048576 || dy < -1048576 || dy > 1048576)
					log = FailDiagnosticMouse();
				else { gDiagnosticX = (int)dx; gDiagnosticY = (int)dy; }
			}
		}
		else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP)
		{
			unsigned button = event->button.button;
			if (button < SDL_BUTTON_LEFT || button > SDL_BUTTON_X2)
				log = FailDiagnosticMouse();
			else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN)
				gDiagnosticButtons |= SDL_BUTTON_MASK(button);
			else
				gDiagnosticButtons &= ~SDL_BUTTON_MASK(button);
		}
	}
	SDL_UnlockSpinlock(&gWheelLock);
	if (log) fprintf(stderr, PORT_LOG_PREFIX "diagnostic mouse fixture failed: queue, input or accumulation bound\n");
}

void PortDinputDiagnosticMouseEnd(SDL_Window *source)
{
	SDL_WindowID id = source ? SDL_GetWindowID(source) : 0;
	bool log = false;
	SDL_LockSpinlock(&gWheelLock);
	if (!id || id == gWheelWindow)
	{
		if (gDiagnosticButtons) log = FailDiagnosticMouse();
		gDiagnosticButtons = 0;
		// Keep a valid final motion for one eligible poll in this acquisition. Focus/release/destroy resets still
		// discard it. Buttons require an explicit bounded pair; an unmatched final press is never left held.
		gDiagnosticFailed = gDiagnosticLogged = false;
	}
	SDL_UnlockSpinlock(&gWheelLock);
	if (log) fprintf(stderr, PORT_LOG_PREFIX "diagnostic mouse fixture failed: unmatched press at end\n");
}

#endif
// Each frame (window.cpp's pump): while the game holds the mouse and its window has keyboard focus, relative mode must be on.
// A compositor can refuse it (the window not yet focused at acquire) or drop it (a focus change); without it the pointer
// stops at the screen's edges and the battle engine stops turning or pitching (recorded play, 2026-10-16).
extern "C" unsigned PortMouseActivitySeq(void)
{
	return gMouseActivitySeq;
}

void PortMouseKeepRelative()
{
	if (!gMouseWindow)
		return;
	SDL_Window *w = PortSdlWindow(gMouseWindow);
	if (w && (SDL_GetWindowFlags(w) & SDL_WINDOW_MINIMIZED)) return;
	if (!w || !(SDL_GetWindowFlags(w) & SDL_WINDOW_INPUT_FOCUS) || SDL_GetWindowRelativeMouseMode(w))
		return;
	static Uint64 lastTry;
	static int logged;
	Uint64 now = SDL_GetTicks();
	if (lastTry && now - lastTry < 1000)
		return;	// at most one attempt a second (a driver without relative mode, such as offscreen, refuses every time)
	lastTry = now;
	bool ok = SDL_SetWindowRelativeMouseMode(w, true);
	if (logged < 5)
		PortSessionLog(PORT_SESSION_WINDOW, !ok, "relative mouse was off; recovery=%s detail=%.200s", ok ? "success" : "failed", ok ? "none" : SDL_GetError());
	if (logged++ < 5 && PortDevLog())
		fprintf(stderr, PORT_LOG_PREFIX "input: relative mouse mode was off; re-enabled: %s\n", ok ? "yes" : SDL_GetError());
}

#ifdef CE_VERSION
// The physical key whose state the game reads as DirectInput key code dik (the first scancode DikFor maps to it), or
// SDL_SCANCODE_UNKNOWN. CE help uses it to name a key binding in the current keyboard layout (ce_tutorial_keys.cpp).
SDL_Scancode PortScancodeForDik(int dik)
{
	if (dik <= 0 || dik > 0xff)
		return SDL_SCANCODE_UNKNOWN;
	for (int s = 1; s < SDL_SCANCODE_COUNT; ++s)
		if (DikFor((SDL_Scancode)s) == dik)
			return (SDL_Scancode)s;
	return SDL_SCANCODE_UNKNOWN;
}
#endif
