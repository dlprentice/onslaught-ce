// SPDX-License-Identifier: GPL-3.0-only
// port/platform/common/ce.cpp: whether the CE layer (additions over the faithful port, such as the version text of
// patch 0037) may draw: never in a replay or a recording (the virtual or shim clock, an input tape, probes), so those
// runs stay identical to the faithful build. Public builds only define CE_VERSION; the answer is fixed at start. Also the
// console's developer-chatter switch (portlog.h) and the public build's routing of the game's printf (port.h).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__has_include) || __has_include("ce_record_mode.h")
#include "ce_record_mode.h"
#endif
#if !defined(__has_include) || __has_include("ce_win_reparse.h")
#include "ce_win_reparse.h"
#endif
#include "portlog.h"

bool PortCeLayer()
{
	// Lazily latched on first call (zero static constructors). Kept self-contained inside this function
	// so standalone test harnesses that extract PortCeLayer() directly compile without extra headers.
	struct CeRunContext
	{
		bool initialized;
		bool layer;
		bool recordCeAllowed;
	};
	static CeRunContext ctx = {false, false, false};
	if (!ctx.initialized)
	{
		ctx.initialized = true;
		const char *force = getenv("BEA_PORT_CE_LAYER");	// screenshots of the CE layer during a replay: 1 forces it on
		if (force && *force)
		{
			ctx.layer = (force[0] == '1');
			return ctx.layer;
		}
		enum EnvRole
		{
			ENV_FENCE      = 1u << 0,
			ENV_RECORD_SRC = 1u << 1,
			ENV_HARD_BLOCK = 1u << 2
		};
		struct EnvRule
		{
			const char *name;
			unsigned roles;
		};
		static const EnvRule kEnvTable[] = {
			{"BEA_PORT_CLOCK",     ENV_FENCE},
			{"BEA_PORT_TAPE",      ENV_FENCE | ENV_RECORD_SRC},
			{"BEA_PORT_PROBES",    ENV_FENCE},
			{"BEA_PORT_RECORD",    ENV_FENCE | ENV_RECORD_SRC},
			{"BEA_PORT_PILOT",     ENV_HARD_BLOCK},
			{"BEA_PORT_AUTOPILOT", ENV_HARD_BLOCK},
			{"BEA_NET_HOST",       ENV_HARD_BLOCK},
			{"BEA_NET_JOIN",       ENV_HARD_BLOCK},
			{"BEA_LOCKSTEP_HOST",  ENV_HARD_BLOCK},
			{"BEA_LOCKSTEP_JOIN",  ENV_HARD_BLOCK}
		};
		bool fenced = false;
		bool hasRecordSrc = false;
		bool hardBlocked = false;
		for (size_t i = 0; i < sizeof(kEnvTable) / sizeof(kEnvTable[0]); ++i)
		{
			const char *v = getenv(kEnvTable[i].name);
			if (v && *v)
			{
				if (kEnvTable[i].roles & ENV_FENCE) fenced = true;
				if (kEnvTable[i].roles & ENV_RECORD_SRC) hasRecordSrc = true;
				if (kEnvTable[i].roles & ENV_HARD_BLOCK) hardBlocked = true;
			}
		}
#ifdef CE_VERSION
		const char *recCe = getenv("BEA_PORT_RECORD_CE");
		ctx.recordCeAllowed = (recCe && recCe[0] == '1' && recCe[1] == '\0') && hasRecordSrc && !hardBlocked;
#else
		(void)hasRecordSrc;
		(void)hardBlocked;
		ctx.recordCeAllowed = false;
#endif
		ctx.layer = !fenced || ctx.recordCeAllowed;
	}
	return ctx.layer;
}

extern "C" int PortCeRecordFeaturesAllowed(void)
{
#ifdef PORT_CE_RECORD_MODE_H
	return ce_record_ce_allowed();
#else
	return 0;
#endif
}

// Simulation-altering CE fixes (e.g., weapon.cpp ballistic pitch fallback): strictly FALSE during
// replays, tapes, probes, recordings, demos, attract mode, or legacy lockstep — EVEN when
// BEA_PORT_CE_LAYER=1 forces visual overlays on for screenshots.
extern bool PortRecording() __attribute__((weak));
extern "C" int CE_LockstepRequested(void) __attribute__((weak));
extern "C" int CE_LockstepSharing(void) __attribute__((weak));
extern "C" int CE_LockstepActive(void) __attribute__((weak));
extern "C" int PortCeDemoModeActive(void) __attribute__((weak));

bool PortCeSimulationAllowed()
{
#ifdef CE_VERSION
	const char *force = getenv("BEA_PORT_CE_LAYER");
	if (force && force[0] == '0' && force[1] == '\0')
		return false;
	static const char *const kSimFenceEnv[] = {
		"BEA_PORT_CLOCK",
		"BEA_PORT_TAPE",
		"BEA_PORT_PROBES",
		"BEA_PORT_RECORD",
		"BEA_PORT_PILOT",
		"BEA_PORT_AUTOPILOT",
		"BEA_NET_HOST",
		"BEA_NET_JOIN",
		"BEA_LOCKSTEP_HOST",
		"BEA_LOCKSTEP_JOIN"
	};
	for (size_t i = 0; i < sizeof(kSimFenceEnv) / sizeof(kSimFenceEnv[0]); ++i)
	{
		const char *v = getenv(kSimFenceEnv[i]);
		if (v && *v)
			return false;
	}
	if (PortRecording && PortRecording())
		return false;
	if ((CE_LockstepRequested && CE_LockstepRequested()) ||
	    (CE_LockstepSharing && CE_LockstepSharing()) ||
	    (CE_LockstepActive && CE_LockstepActive()))
		return false;
	if (PortCeDemoModeActive && PortCeDemoModeActive())
		return false;
	return true;
#else
	return false;
#endif
}

// Developer chatter on the console (portlog.h): private builds always; public builds only with BEA_PORT_VERBOSE=1.
bool PortDevLog()
{
#if defined(CE_VERSION)
	static int on = -1;
	if (on < 0)
	{
		const char *v = getenv("BEA_PORT_VERBOSE");
		on = v && *v && *v != '0';
	}
	return on == 1;
#else
	return true;
#endif
}

// The game's printf in public builds (port.h): its debugging lines are developer chatter; everything else prints.
int PortGamePrintf(const char *fmt, ...)
{
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	static const char *const chatter[] = {"Pause() called\n"};
	if (!PortDevLog())
		for (const char *c : chatter)
			if (strcmp(line, c) == 0)
				return n;
	fputs(line, stdout);
	return n;
}

// "Report a problem" for the CE layer's menu: opens the pre-filled GitHub issue page in the player's browser (the
// launcher's --report, port/updater/ce_report.h). Nothing is sent; the player submits the page or not. Returns 1 when the
// browser was asked to open it, 0 otherwise, and always 0 where the CE layer is off (replays, recordings, private builds).
#include <errno.h>
#include <stdio.h>
#include "../../updater/ce_report.h"
#ifndef _WIN32
#include <sys/stat.h>
#endif

extern "C" int CE_OpenReportPage(void)
{
#ifdef CE_VERSION
	if (!PortCeLayer())
		return 0;
	static char url[32768];
	char user[4096];
	ce_user_dir(user, sizeof(user));
	int opened = ce_open_report(CE_VERSION, getenv("BEA_CE_BUILD"), user, url, sizeof(url));
	fprintf(stderr, PORT_LOG_PREFIX "report page %s: %s\n", opened ? "opened" : "not opened", url);
	return opened;
#else
	return 0;
#endif
}

// ce.ini, the launcher's key=value file in the per-user folder (port/updater/README.md), as the CE menus read and write
// it: the CE Settings page's rows (CE_SettingSetText; record_sessions and update_check are read by the launcher at the next
// start) and the Cheats page's switches, cheat_<code>=1. The game reads the file once and keeps what it writes; other lines
// are kept as they are.
static const char *const kCheatKeys[6] = {"cheat_malloy", "cheat_turkey", "cheat_v3r5iof", "cheat_maladim", "cheat_aurore",
										  "cheat_latete"};

static void ce_ini_path(char *out, size_t n)
{
	char user[4096];
	ce_user_dir(user, sizeof(user));
#ifdef _WIN32
	snprintf(out, n, "%s\\ce.ini", user);
#else
	snprintf(out, n, "%s/ce.ini", user);
#endif
}

// Open only an ordinary settings file under a checked directory. In particular, a FIFO must not block startup, and
// neither a final link nor a linked parent may redirect reads. Keep Windows parent handles until the read is finished.
// *missing: the file is not there, or the folder it would be in does not exist yet (the first write makes it); a folder
// that is refused for any other reason (a link, a file in the way, no access) is a failed read, not a missing file.
static FILE *ce_ini_open_regular(CeSettingsDir *dir, int *missing = NULL)
{
	if (missing) *missing = 0;
	char user[4096];
	ce_user_dir(user, sizeof(user));
	int absent = 0;
	if (!ce_settings_dir_open_ex(user, 0, dir, &absent))
	{
		if (missing && absent) *missing = 1;
		return NULL;
	}
	int input = -1;
#ifdef _WIN32
	char path[4500];
	int path_len = snprintf(path, sizeof(path), "%s\\ce.ini", dir->path);
	HANDLE in = path_len >= 0 && (size_t)path_len < sizeof(path) ?
		CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL) :
		INVALID_HANDLE_VALUE;
	if (missing && in == INVALID_HANDLE_VALUE && path_len >= 0 && (size_t)path_len < sizeof(path) &&
		GetLastError() == ERROR_FILE_NOT_FOUND) *missing = 1;
	if (in != INVALID_HANDLE_VALUE)
	{
		BY_HANDLE_FILE_INFORMATION info;
		if (GetFileType(in) == FILE_TYPE_DISK && GetFileInformationByHandle(in, &info) &&
#ifdef CE_WIN_REPARSE_H
			!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !ce_win_handle_is_link(in, info.dwFileAttributes) &&
			ce_win_hydrate_handle_a(path, &in, &info, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0, 0))
#else
			!(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
#endif
			input = _open_osfhandle((intptr_t)in, _O_RDONLY | _O_BINARY);
		if (input < 0 && in != INVALID_HANDLE_VALUE) CloseHandle(in);
	}
	FILE *f = input >= 0 ? _fdopen(input, "rb") : NULL;
	if (!f && input >= 0) _close(input);
#else
	input = openat(dir->fd, "ce.ini", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (missing && input < 0 && errno == ENOENT) *missing = 1;
	if (input >= 0)
	{
		struct stat st;
		if (fstat(input, &st) != 0 || !S_ISREG(st.st_mode)) { close(input); input = -1; }
	}
	FILE *f = input >= 0 ? fdopen(input, "rb") : NULL;
	if (!f && input >= 0) close(input);
#endif
	if (!f) ce_settings_dir_close(dir);
	return f;
}

// Read the entire bounded file, or fail without returning a partial prefix. A missing file, or a user folder that does
// not exist yet, is a successful empty read; an inaccessible or refused directory or an invalid/failed file is not. Linux also
// checks the open and named file's identity, size and timestamps around the read. These checks cannot prevent a
// same-user change and reversal between observations, and are not a cross-process transaction.
static char *ce_ini_read(int *ok = NULL, size_t *length = NULL)
{
	if (ok) *ok = 0;
	if (length) *length = 0;
	CeSettingsDir dir;
	int missing = 0;
	FILE *f = ce_ini_open_regular(&dir, &missing);
	if (!f && !missing) return NULL;
	char *t = (char *)malloc(1);
	if (!t) { if (f) { fclose(f); ce_settings_dir_close(&dir); } return NULL; }
	t[0] = 0;
	if (!f) { if (ok) *ok = 1; return t; }
	size_t len = 0, cap = 1, got;
	bool bad = false;
#ifndef _WIN32
	struct stat before, after, named;
	if (fstat(fileno(f), &before) != 0 || before.st_size < 0 || static_cast<unsigned long long>(before.st_size) > (1ull << 20)) bad = true;
#endif
	char buf[4096];
	while (!bad && (got = fread(buf, 1, sizeof(buf), f)) > 0)
	{
		if (got > (1u << 20) - len) { bad = true; break; }
		if (len + got + 1 > cap)
		{
			size_t next = cap * 2;
			if (next < len + got + 1) next = len + got + 1;
			if (next > (1u << 20) + 1) next = (1u << 20) + 1;
			char *m = (char *)realloc(t, next);
			if (!m)
			{
				bad = true;
				break;
			}
			t = m;
			cap = next;
		}
		memcpy(t + len, buf, got);
		len += got;
		t[len] = 0;
	}
	if (ferror(f) || !feof(f)) bad = true;
#ifndef _WIN32
	auto same = [](const struct stat &a, const struct stat &b) {
		return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode &&
			a.st_nlink == b.st_nlink && a.st_size == b.st_size &&
			a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
			a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
	};
	if (!bad && (fstat(fileno(f), &after) != 0 || fstatat(dir.fd, "ce.ini", &named, AT_SYMLINK_NOFOLLOW) != 0 ||
		!same(before, after) || !same(after, named) || (size_t)after.st_size != len)) bad = true;
#endif
	if (fclose(f) != 0) bad = true;
	ce_settings_dir_close(&dir);
	if (bad) { free(t); return NULL; }
	if (len >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF)
	{
		len -= 3;
		memmove(t, t + 3, len + 1);
	}
	if (ok) *ok = 1;
	if (length) *length = len;
	return t;
}

// Preserve the existing first-key and integer parsing behavior for a complete read, bounded strictly within the matched
// line span [eq + 1, n) so empty "key=\n1234" never bleeds across lines and huge digit runs never trigger signed overflow UB.
static int ce_ini_value(const char *t, const char *key, int def)
{
	size_t k = strlen(key);
	int v = def;
	for (const char *l = t; l && *l;)
	{
		const char *nl = strchr(l, '\n');
		size_t n = nl ? (size_t)(nl - l) : strlen(l);
		size_t eq = 0;
		if (ce_ini_match_key(l, n, key, k, &eq))
		{
			size_t pos = eq + 1;
			while (pos < n && (l[pos] == ' ' || l[pos] == '\t')) ++pos;
			bool neg = false;
			if (pos < n && (l[pos] == '+' || l[pos] == '-')) neg = l[pos++] == '-';
			unsigned long long acc = 0;
			const unsigned long long lim = neg ? 2147483648ULL : 2147483647ULL;
			while (pos < n && l[pos] >= '0' && l[pos] <= '9')
			{
				unsigned d = (unsigned)(l[pos++] - '0');
				if (acc > (lim - d) / 10ULL) { acc = lim; break; }
				acc = acc * 10ULL + d;
			}
			v = neg ? (acc == 2147483648ULL ? (-2147483647 - 1) : -(int)acc) : (int)acc;
			break;
		}
		l = nl ? nl + 1 : NULL;
	}
	return v;
}

// Cheat settings use the same first-key rule, but unrelated lines may contain NULs that the writer preserves.
// The entire read is NUL-terminated; integer parsing stays strictly bounded within the matched line span [eq + 1, n).
static int ce_ini_value_span(const char *t, size_t len, const char *key, int def)
{
	size_t k = strlen(key);
	for (size_t at = 0; at < len;)
	{
		const char *line = t + at;
		const char *nl = (const char *)memchr(line, '\n', len - at);
		size_t n = nl ? (size_t)(nl - line) : len - at;
		size_t eq = 0;
		if (ce_ini_match_key(line, n, key, k, &eq))
		{
			size_t pos = eq + 1;
			while (pos < n && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
			bool neg = false;
			if (pos < n && (line[pos] == '+' || line[pos] == '-')) neg = line[pos++] == '-';
			unsigned long long acc = 0;
			const unsigned long long lim = neg ? 2147483648ULL : 2147483647ULL;
			while (pos < n && line[pos] >= '0' && line[pos] <= '9')
			{
				unsigned d = (unsigned)(line[pos++] - '0');
				if (acc > (lim - d) / 10ULL) { acc = lim; break; }
				acc = acc * 10ULL + d;
			}
			return neg ? (acc == 2147483648ULL ? (-2147483647 - 1) : -(int)acc) : (int)acc;
		}
		at += n + (nl ? 1 : 0);
	}
	return def;
}

// A checked read for settings whose callers must distinguish a missing key from an unreadable file. Unlike the
// legacy integer getter, it scans complete lines after unrelated embedded NULs.
extern "C" int CE_TrySettingGet(const char *key, int def, int *out)
{
	if (!key || !*key || !out) return 0;
	int ok = 0;
	size_t len = 0;
	char *t = ce_ini_read(&ok, &len);
	if (!ok) return 0;
	int v = ce_ini_value_span(t, len, key, def);
	free(t);
	*out = v;
	return 1;
}

// The value of key in ce.ini as an integer, or def when it is missing or the file could not be read whole.
extern "C" int CE_SettingGet(const char *key, int def)
{
	char *t = ce_ini_read();
	if (!t) return def;
	int v = ce_ini_value(t, key, def);
	free(t);
	return v;
}

// Bounded in-memory cache of raw ce.ini bytes for the frequent preference readers (CE_SettingGetBool, CE_SettingIs,
// CE_SettingGetText, CE_SettingLauncherIs) so per-frame UI/gameplay queries do not malloc 1 MiB and reopen ce.ini
// every frame. Invalidated immediately on any in-process write or user-dir change, and refreshed after 250 ms so
// external edits still take effect promptly. When SDL_GetTicks() == 0 (pre-timer startup or unit drivers with a zero
// stub clock), reads bypass the cache while still using dynamic growth instead of a 1 MiB allocation.
#define CE_INI_HAS_CACHE 1
struct CeIniRawCache
{
	bool	valid;
	bool	present;
	Uint64	readAt;
	char	userDir[4096];
	char	*data;
	size_t	len;
};
static CeIniRawCache sIniRawCache;

static void ce_ini_cache_invalidate(void)
{
	free(sIniRawCache.data);
	sIniRawCache.data = NULL;
	sIniRawCache.len = 0;
	sIniRawCache.valid = false;
	sIniRawCache.present = false;
	sIniRawCache.readAt = 0;
	sIniRawCache.userDir[0] = 0;
}

static char *ce_ini_read_raw_dynamic(size_t *outLen, int *outMissing)
{
	if (outLen) *outLen = 0;
	if (outMissing) *outMissing = 0;
	CeSettingsDir dir;
	int missing = 0;
	FILE *f = ce_ini_open_regular(&dir, &missing);
	if (!f)
	{
		if (outMissing) *outMissing = missing;
		return NULL;
	}
	const size_t limit = 1u << 20;
	size_t cap = 4096, len = 0, got;
	char *text = (char *)malloc(cap);
	if (!text) { fclose(f); ce_settings_dir_close(&dir); return NULL; }
	bool bad = false;
#ifndef _WIN32
	struct stat before, after, named;
	if (fstat(fileno(f), &before) != 0 || before.st_size < 0 || before.st_size > (off_t)limit) bad = true;
#endif
	char buf[4096];
	while (!bad && (got = fread(buf, 1, sizeof(buf), f)) > 0)
	{
		if (got > limit - len) { bad = true; break; }
		if (len + got + 1 > cap)
		{
			size_t next = cap * 2;
			if (next < len + got + 1) next = len + got + 1;
			if (next > limit + 1) next = limit + 1;
			char *m = (char *)realloc(text, next);
			if (!m) { bad = true; break; }
			text = m;
			cap = next;
		}
		memcpy(text + len, buf, got);
		len += got;
	}
	if (ferror(f) || !feof(f) || len > limit) bad = true;
#ifndef _WIN32
	auto same = [](const struct stat &a, const struct stat &b) {
		return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode &&
			a.st_nlink == b.st_nlink && a.st_size == b.st_size &&
			a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
			a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
	};
	if (!bad && (fstat(fileno(f), &after) != 0 || fstatat(dir.fd, "ce.ini", &named, AT_SYMLINK_NOFOLLOW) != 0 ||
		!same(before, after) || !same(after, named) || (size_t)after.st_size != len)) bad = true;
#endif
	if (fclose(f) != 0) bad = true;
	ce_settings_dir_close(&dir);
	if (bad) { free(text); return NULL; }
	text[len] = 0;
	if (outLen) *outLen = len;
	return text;
}

static char *ce_ini_cached_raw(size_t *outLen, bool *outOwned)
{
	if (outLen) *outLen = 0;
	if (outOwned) *outOwned = false;
	const Uint64 now = SDL_GetTicks();
	if (now == 0)
	{
		char *fresh = ce_ini_read_raw_dynamic(outLen, NULL);
		if (fresh && outOwned) *outOwned = true;
		return fresh;
	}
	char user[4096];
	ce_user_dir(user, sizeof(user));
	if (sIniRawCache.valid && strcmp(sIniRawCache.userDir, user) == 0 && (now - sIniRawCache.readAt) < 250)
	{
		if (!sIniRawCache.present) return NULL;
		if (outLen) *outLen = sIniRawCache.len;
		return sIniRawCache.data;
	}
	ce_ini_cache_invalidate();
	size_t len = 0;
	int missing = 0;
	char *fresh = ce_ini_read_raw_dynamic(&len, &missing);
	if (!fresh)
	{
		if (missing)
		{
			snprintf(sIniRawCache.userDir, sizeof(sIniRawCache.userDir), "%s", user);
			sIniRawCache.valid = true;
			sIniRawCache.present = false;
			sIniRawCache.readAt = now;
		}
		return NULL;
	}
	snprintf(sIniRawCache.userDir, sizeof(sIniRawCache.userDir), "%s", user);
	sIniRawCache.data = fresh;
	sIniRawCache.len = len;
	sIniRawCache.valid = true;
	sIniRawCache.present = true;
	sIniRawCache.readAt = now;
	if (outLen) *outLen = len;
	return sIniRawCache.data;
}

// A boolean preference must be the complete value 0 or 1. Scan by length, not as a C string: unrelated lines may
// contain arbitrary bytes, including NUL. Ambiguous duplicates or an incomplete read keep the caller's default.
extern "C" int CE_SettingGetBool(const char *key, int def)
{
	if (!key || !*key) return def;
	size_t len = 0;
	bool owned = false;
#ifdef CE_INI_HAS_CACHE
	char *text = ce_ini_cached_raw(&len, &owned);
#else
	char *text = ce_ini_read(NULL, &len);
	owned = true;
#endif
	if (!text) return def;
	size_t start = (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) ? 3 : 0;
	size_t size = strlen(key);
	int value = def;
	bool seen = false;
	for (size_t at = start; at < len;)
	{
		const char *line = text + at;
		const char *nl = (const char *)memchr(line, '\n', len - at);
		size_t n = nl ? (size_t)(nl - line) : len - at;
		at += n + (nl ? 1 : 0);
		size_t eq = 0;
		if (!ce_ini_match_key(line, n, key, size, &eq)) continue;
		if (seen) { value = def; break; }
		seen = true;
		size_t pos = eq + 1;
		while (pos < n && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
		if (pos == n || (line[pos] != '0' && line[pos] != '1')) { value = def; continue; }
		int parsed = line[pos++] - '0';
		while (pos < n && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
		if (pos < n && line[pos] == '\r') ++pos;
		value = pos == n ? parsed : def;
	}
	if (owned) free(text);
	return value;
}

// Whether ce.ini contains at least one line matching key (even if duplicated or malformed).
// Returns 1 if present, 0 if absent (including missing ce.ini), or -1 if ce.ini could not be read cleanly.
extern "C" int CE_SettingHasKey(const char *key)
{
	if (!key || !*key) return 0;
	int ok = 0;
	size_t len = 0;
	char *text = ce_ini_read(&ok, &len);
	if (!ok || !text) return -1;
	size_t size = strlen(key);
	int found = 0;
	for (size_t at = 0; at < len;)
	{
		const char *line = text + at;
		const char *nl = (const char *)memchr(line, '\n', len - at);
		size_t n = nl ? (size_t)(nl - line) : len - at;
		at += n + (nl ? 1 : 0);
		size_t eq = 0;
		if (ce_ini_match_key(line, n, key, size, &eq))
		{
			found = 1;
			break;
		}
	}
	free(text);
	return found;
}

// Missing is normal for a new profile. Reject unreadable files, embedded NULs and broken section headers.
bool PortCeSettingsWellFormed()
{
	int ok = 0;
	size_t len = 0;
	char *t = ce_ini_read(&ok, &len);
	const bool good = ok && t && ce_ini_well_formed(t, len);
	free(t);
	return good;
}

// Whether ce.ini sets key to exactly value (ASCII letters compared ignoring case, surrounding blanks and a final CR
// ignored), read as CE_SettingGetBool reads: by length, refusing linked or odd files and ambiguous duplicates. 0 when the
// key is missing, set to something else, set twice, or the file cannot be read whole.
extern "C" int CE_SettingIs(const char *key, const char *value)
{
	if (!key || !*key || !value) return 0;
	size_t len = 0;
	bool owned = false;
	char *text = ce_ini_cached_raw(&len, &owned);
	if (!text) return 0;
	size_t start = (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) ? 3 : 0;
	size_t size = strlen(key), want = strlen(value);
	int match = 0;
	bool seen = false;
	for (size_t at = start; at < len;)
	{
		const char *line = text + at;
		const char *nl = (const char *)memchr(line, '\n', len - at);
		size_t n = nl ? (size_t)(nl - line) : len - at;
		at += n + (nl ? 1 : 0);
		size_t eq = 0;
		if (!ce_ini_match_key(line, n, key, size, &eq)) continue;
		if (seen) { match = 0; break; }
		seen = true;
		size_t pos = eq + 1, end = n;
		if (end > pos && line[end - 1] == '\r') --end;
		while (pos < end && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
		while (end > pos && (line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
		match = end - pos == want;
		for (size_t i = 0; match && i < want; ++i)
		{
			char a = line[pos + i], b = value[i];
			if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
			if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
			match = a == b;
		}
	}
	if (owned) free(text);
	return match;
}

// The text ce.ini sets key to (surrounding blanks and a final CR removed), read as CE_SettingIs reads: by length,
// refusing linked or odd files and ambiguous duplicates. 1 with out holding the text; 0 (out empty) when the key is
// missing, set twice, empty, longer than n - 1 bytes, holds a control byte, or the file cannot be read whole.
extern "C" int CE_SettingGetText(const char *key, char *out, int n)
{
	if (!out || n <= 0) return 0;
	out[0] = 0;
	if (!key || !*key) return 0;
	size_t len = 0;
	bool owned = false;
	char *text = ce_ini_cached_raw(&len, &owned);
	if (!text) return 0;
	size_t start = (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) ? 3 : 0;
	size_t size = strlen(key);
	const char *found = NULL;
	size_t foundLen = 0;
	bool seen = false, ambiguous = false;
	for (size_t at = start; at < len;)
	{
		const char *line = text + at;
		const char *nl = (const char *)memchr(line, '\n', len - at);
		size_t n2 = nl ? (size_t)(nl - line) : len - at;
		at += n2 + (nl ? 1 : 0);
		size_t eq = 0;
		if (!ce_ini_match_key(line, n2, key, size, &eq)) continue;
		if (seen) { ambiguous = true; break; }
		seen = true;
		size_t pos = eq + 1, end = n2;
		if (end > pos && line[end - 1] == '\r') --end;
		while (pos < end && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
		while (end > pos && (line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
		found = line + pos;
		foundLen = end - pos;
	}
	int ok = 0;
	if (found && !ambiguous && foundLen > 0 && foundLen < (size_t)n)
	{
		ok = 1;
		for (size_t i = 0; i < foundLen; ++i)
			if ((unsigned char)found[i] < 0x20 || found[i] == 0x7f) ok = 0;
		if (ok)
		{
			memcpy(out, found, foundLen);
			out[foundLen] = 0;
		}
	}
	if (owned) free(text);
	return ok;
}

// Whether ce.ini says value for a line the launcher owns (update_check and record_sessions: the launcher reads them before the
// game starts). The launcher's own reader (ce_launch.c, ini_get) strips a leading UTF-8 BOM, takes the first line that sets
// key=value (optional spaces or tabs before key, around '=', and after value up to CR or LF), and tests that trimmed text
// exactly (no case folding, and a line that comes twice counts once). It reads the file as one C string, so a NUL byte ends
// what it sees. This is that reading, on the file as the game's other readers open it (by length, refusing linked or odd files
// and files over 1 MiB). 0 when the key is missing, says something else, or the file cannot be read whole. The CE Settings page
// shows these two lines as the launcher takes them from a file the game can read; for a file the game refuses it shows the
// defaults, which the launcher, reading the file its own way, need not follow (port/PARITY.md, CE Settings: known limit).
extern "C" int CE_SettingLauncherIs(const char *key, const char *value)
{
	if (!key || !*key || !value) return 0;
	size_t len = 0;
	bool owned = false;
	char *text = ce_ini_cached_raw(&len, &owned);
	if (!text) return 0;
	text[len] = 0;
	len = strlen(text);
	size_t start = (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) ? 3 : 0;
	size_t size = strlen(key), want = strlen(value);
	int match = 0;
	for (size_t at = start; at < len;)
	{
		const char *line = text + at;
		const char *nl = (const char *)memchr(line, '\n', len - at);
		size_t n = nl ? (size_t)(nl - line) : len - at;
		at += n + (nl ? 1 : 0);
		size_t eq = 0;
		if (!ce_ini_match_key(line, n, key, size, &eq)) continue;
		size_t pos = eq + 1, end = pos;
		while (end < n && line[end] != '\r') ++end;
		while (pos < end && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
		while (end > pos && (line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
		match = end - pos == want && !memcmp(line + pos, value, want);
		break;
	}
	if (owned) free(text);
	return match;
}

static int sLastIniRefusal = CE_INI_REFUSED_NONE;

// Refusal reason from the most recent CE_SettingSet* call in ce.cpp (CE_INI_REFUSED_*), shared across TUs.
extern "C" int CE_SettingLastRefusal(void)
{
	return sLastIniRefusal;
}

// Sets key=value in ce.ini (replacing its line, or adding one) through ce_ini_write_ex's write-and-rename, so a failed write
// leaves the old file whole; 1 when the file was written, 0 (and a log line) when it was not.
extern "C" int CE_SettingSet(const char *key, int value)
{
	char path[4200];
	ce_ini_path(path, sizeof(path));
	char v[16];
	snprintf(v, sizeof(v), "%d", value);
	if (!ce_ini_write_ex(path, key, v, &sLastIniRefusal))
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not write ce.ini (%s=%d); it is unchanged\n", key, value);
		return 0;
	}
	ce_ini_cache_invalidate();
	return 1;
}

// Sets key to a text in ce.ini as CE_SettingSet sets a number: through ce_ini_write's write-and-rename, with the same log line
// when that fails. The writer puts the value in as it is, so one thing is refused here: a key or value that is not part of a
// single line of text (a key with a blank or "=", an empty value, or either holding a control byte, which would join or split
// lines of the file). 1 when the file was written, 0 (the file as it was) when it was not.
extern "C" int CE_SettingSetText(const char *key, const char *value)
{
	bool plain = key && *key && value && *value;
	for (const char *c = plain ? key : ""; *c; c++)
		if ((unsigned char)*c <= 0x20 || *c == 0x7f || *c == '=')
			plain = false;
	for (const char *c = plain ? value : ""; *c; c++)
		if ((unsigned char)*c < 0x20 || *c == 0x7f)
			plain = false;
	if (!plain)
	{
		sLastIniRefusal = CE_INI_REFUSED_OTHER;
		fprintf(stderr, PORT_LOG_PREFIX "refused a ce.ini setting that is not one line of text; it is unchanged\n");
		return 0;
	}
	char path[4200];
	ce_ini_path(path, sizeof(path));
	int wrote = ce_ini_write(path, key, value);
	sLastIniRefusal = ce_ini_refusal;
	if (!wrote)
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not write ce.ini (%s=%s); it is unchanged\n", key, value);
		return 0;
	}
	ce_ini_cache_invalidate();
	return 1;
}

// Sets key to nothing in ce.ini ("key="), which every reader above takes as the key not being set (CE_SettingGetText answers 0 for an
// empty value): the Mods page's way to say that no mod is enabled, as CE_SettingSetText refuses an empty value. Through the same
// write-and-rename, with the same log line when it fails. 1 when the file was written, 0 (the file as it was) when it was not.
extern "C" int CE_SettingSetEmpty(const char *key)
{
	bool plain = key && *key;
	for (const char *c = plain ? key : ""; *c; c++)
		if ((unsigned char)*c <= 0x20 || *c == 0x7f || *c == '=')
			plain = false;
	if (!plain)
	{
		sLastIniRefusal = CE_INI_REFUSED_OTHER;
		fprintf(stderr, PORT_LOG_PREFIX "refused a ce.ini setting that is not one line of text; it is unchanged\n");
		return 0;
	}
	char path[4200];
	ce_ini_path(path, sizeof(path));
	if (!ce_ini_write_ex(path, key, "", &sLastIniRefusal))
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not write ce.ini (%s=); it is unchanged\n", key);
		return 0;
	}
	ce_ini_cache_invalidate();
	return 1;
}

static int sCheats[6] = {-1, -1, -1, -1, -1, -1};	// -1 until read from ce.ini
static bool sCheatReadFailed = false;
static Uint64 sCheatReadFailedAt = 0;
static bool sMaladimNeedsRestart = false;
enum { kMaladimCheat = 3 };

// The explicit overlay-forced capture mode historically cached failed reads as off; do not introduce a later
// automatic settings change into that mode. It is not the ordinary faithful replay path or a parity guarantee.
static bool ce_forced_capture()
{
	const char *force = getenv("BEA_PORT_CE_LAYER");
	if (!force || force[0] != '1') return false;
	const char *names[] = {"BEA_PORT_CLOCK", "BEA_PORT_TAPE", "BEA_PORT_PROBES", "BEA_PORT_RECORD"};
	for (const char *name : names) { const char *value = getenv(name); if (value && *value) return true; }
	return false;
}

// A failed read is not a valid off snapshot. Retry automatic reads at most once per second while the file remains
// unavailable (the menu queries each row every frame); an explicit player action always gets an immediate retry.
// In an explicitly forced CE capture, retain the previous one-time fallback for automatic queries instead.
static bool ce_cheats_init(bool action)
{
	if (sCheats[0] >= 0) return true;
	bool capture = ce_forced_capture();
	if (!action && sCheatReadFailed && (capture || SDL_GetTicks() - sCheatReadFailedAt < 1000)) return false;
	int ok = 0;
	size_t len = 0;
	char *t = ce_ini_read(&ok, &len);
	if (!ok)
	{
		sCheatReadFailed = true;
		// If a career loaded while this read failed, turning Maladim on later would let a save overwrite an
		// unrestored god_mode. Keep that one switch unavailable for this process; other switches may recover.
		sMaladimNeedsRestart = true;
		if (!capture) sCheatReadFailedAt = SDL_GetTicks();
		return false;
	}
	for (int i = 0; i < 6; i++) sCheats[i] = ce_ini_value_span(t, len, kCheatKeys[i], 0) ? 1 : 0;
	free(t);
	sCheatReadFailed = false;
	return true;
}

// The Cheats page uses this to distinguish an unreadable setting from a real off value.
extern "C" int CE_CheatReady(int n)
{
#ifdef CE_VERSION
	return n >= 0 && n < 6 && PortCeLayer() && ce_cheats_init(false) &&
		!(n == kMaladimCheat && sMaladimNeedsRestart) ? 1 : 0;
#else
	(void)n;
	return 0;
#endif
}

extern "C" int CE_CheatRestartRequired(int n)
{
#ifdef CE_VERSION
	return n == kMaladimCheat && sMaladimNeedsRestart ? 1 : 0;
#else
	(void)n;
	return 0;
#endif
}

// A failed god_mode read during career load leaves the runtime flags unrestored. Do not permit a later cheat-only
// save to overwrite that value in this process; the player can restart after the settings file is readable.
extern "C" void CE_MaladimRequireRestart(void)
{
#ifdef CE_VERSION
	sMaladimNeedsRestart = true;
#endif
}

// Whether the Cheats page has cheat n (IsCheatActive's number, 0..5) on: always 0 where the CE layer is off, so replays,
// recordings and the harness see only the career's name, as retail does.
extern "C" int CE_CheatOn(int n)
{
#ifdef CE_VERSION
	if (n < 0 || n >= 6 || !PortCeLayer())
		return 0;
	return ce_cheats_init(false) && !(n == kMaladimCheat && sMaladimNeedsRestart) ? sCheats[n] : 0;
#else
	return 0;
#endif
}

// Switches cheat n and saves it in ce.ini; 1 when saved, 0 (the switch as it was) when ce.ini could not be written.
extern "C" int CE_CheatSet(int n, int on)
{
#ifdef CE_VERSION
	if (n < 0 || n >= 6 || !PortCeLayer())
		return 0;
	if (n == kMaladimCheat && sMaladimNeedsRestart) return 0;
	if (!ce_cheats_init(true)) return 0;
	if (n == kMaladimCheat && sMaladimNeedsRestart) return 0;
	if (!CE_SettingSet(kCheatKeys[n], on ? 1 : 0))
		return 0;
	sCheats[n] = on ? 1 : 0;
	fprintf(stderr, PORT_LOG_PREFIX "cheat %s %s\n", kCheatKeys[n] + 6, on ? "on" : "off");
	return 1;
#else
	return 0;
#endif
}

// The per-user folder for an in-game message, in characters the game's font has (shown(c) is CDXBitmapFont::CanDisplay;
// bytes above 0x7f count as missing, since the message turns bytes into Latin-1 characters). The font has no "~", "\\",
// "_", "$", "@", "[", "]", "^", "{", "|" or "}" (src/Font.cpp, FONT_UNMAPPED_CHARACTERS): the full path, with "/" for
// Windows' "\\"; else the home part in words (Linux "your home folder/...") or %APPDATA% (Windows); else the folder in
// words a player can follow without a command line (ce_user_dir, port/updater/ce_report.h, says which folder it is).
// Returns 1 when out is a folder that "/tapes" can follow, 0 when it is a description.
static int ce_all_shown(const char *s, int (*shown)(int))
{
	for (const unsigned char *c = (const unsigned char *)s; *c; c++)
		if (*c > 0x7f || !shown(*c))
			return 0;
	return 1;
}

static void ce_forward_slashes(char *s)
{
	for (; *s; s++)
		if (*s == '\\')
			*s = '/';
}

extern "C" int CE_UserDirForDialog(char *out, int n, int (*shown)(int))
{
	char user[4096], base[4096];
	ce_user_dir(user, sizeof(user));
	ce_forward_slashes(user);
	if (ce_all_shown(user, shown))
	{
		snprintf(out, (size_t)n, "%s", user);
		return 1;
	}
#ifdef _WIN32
	const char *env = getenv("APPDATA"), *name = "%APPDATA%";
#else
	const char *env = getenv("HOME"), *name = "your home folder";
#endif
	snprintf(base, sizeof(base), "%s", env ? env : "");
	ce_forward_slashes(base);
	size_t l = strlen(base);
	while (l > 1 && base[l - 1] == '/')
		base[--l] = 0;
	const char *custom = getenv("BEA_USER_DIR");
	if (l && !(custom && *custom) && !strncmp(user, base, l) && user[l] == '/' && ce_all_shown(user + l, shown))
	{
		snprintf(out, (size_t)n, "%s%s", name, user + l);
		return 1;
	}
	if (custom && *custom)
		snprintf(out, (size_t)n, "the folder that was chosen for Onslaught CE's careers and settings");
#ifdef _WIN32
	else
		snprintf(out, (size_t)n, "the Onslaught CE folder in your AppData Roaming folder (to open it, type %%APPDATA%% "
				 "into File Explorer's address bar)");
#else
	else
	{
		const char *xdg = getenv("XDG_DATA_HOME");
		if (xdg && *xdg)
			snprintf(out, (size_t)n, "the onslaught-ce folder in your data folder (the folder your XDG data home setting "
					 "names)");
		else
			snprintf(out, (size_t)n, "the onslaught-ce folder in .local/share in your home folder (.local is a hidden folder: in "
					 "your file manager, press Ctrl+H to show it)");
	}
#endif
	return 0;
}

// The build commit the launcher passed (BEA_CE_BUILD), or "".
extern "C" const char *CE_BuildName(void)
{
	const char *b = getenv("BEA_CE_BUILD");
	return b ? b : "";
}
