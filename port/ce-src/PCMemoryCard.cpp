#ifndef BEA_SEALED /* ce: 0139 */
#ifdef CE_VERSION
#include "ce_project.h"
#endif
#endif /* ce */
#include "common.h"
#define PCMEMORYCARD_CPP
#if TARGET==PC

#include "memorycard.h"
#include "Platform.h"
#include <io.h>
#include <direct.h>
#include <stdio.h>

// retail: the PC build keeps each career as a file, savegames\<name>.bes; Stuart's CPCMemoryCard was stubs.

WCHAR	*Localization_GetStringById(int id);			// 00524830

#define SAVE_DIRECTORY		"savegames\\"
#define SAVE_EXTENSION		".bes"
#define SAVE_PATTERN		"savegames\\*.bes"
#define SKIP_ATTRIBUTES		(_A_HIDDEN | _A_SYSTEM | _A_SUBDIR)

#ifndef BEA_SEALED /* ce: 0066 0101 0117 */
// Port 0066: Windows filenames are UTF-8 at the native API boundary. Linux keeps its legacy byte namespace.
#ifdef _WIN32
extern "C" unsigned PortSavePathUtf8(const void *, char *, unsigned);
extern "C" unsigned PortSaveNameUtf16(const char *, void *, unsigned);
extern "C" unsigned PortSaveLookupUtf16(const void *, int *);
extern "C" unsigned PortSaveReserveUtf8(const char *);
#endif
// Port 0117: a career is written whole and replaced atomically (port/platform/common/save_replace.h); 0 is success.
extern "C" int PortReplaceUserFile(const char *game_path, const void *data, unsigned size, const char *what);
#if defined(CE_VERSION) || !defined(_WIN32)
// Port 0117: track a freshly created 0-byte reservation so a failed WriteSave cleans it up instead of leaving a broken .bes.
static char sFreshReservePath[MAX_PATH];
static int PortSaveFinishWrite(CPCMemoryCard *card, int cardNo, int save, WCHAR *name, const char *path, int replaced)
{
	if (sFreshReservePath[0] && strcmp(sFreshReservePath, path) == 0)
	{
		sFreshReservePath[0] = 0;
		if (replaced != 0)
			card->DeleteSave(cardNo, save, name);
	}
	return replaced == 0 ? MCE_SUCCESS : 1;
}
#define PORT_SAVE_WRITE_CALL(expr) PortSaveFinishWrite(this, card, save, name, path, (expr))
#else
#define PORT_SAVE_WRITE_CALL(expr) expr == 0 ? MCE_SUCCESS : 1
#endif
#ifndef _WIN32
// Port 0101: Linux career names. A UTF-8 file name of code page 1252 characters reaches the game as those characters (so
// a Linux career named for the latete cheat has the 0xEA its code compares), and a career name with such characters is
// saved under its UTF-8 name; an existing one-byte file of that name keeps its own name.
// port/platform/linux/save_cp1252.cpp.
extern "C" unsigned PortSaveNameFromFileCp1252(const char *, void *, unsigned);
extern "C" int PortSaveFileFromNameCp1252(const void *, char *, unsigned);
extern "C" int PortSaveLegacyFromNameCp1252(const void *, char *, unsigned);
extern "C" unsigned PortSaveNameFromLegacyCp1252(const char *, void *, unsigned);

static BOOL PortSaveLeafOK(const char *leaf)
{
	if (!leaf || !leaf[0])
		return FALSE;
	if ((leaf[0] == '.' && leaf[1] == 0) || (leaf[0] == '.' && leaf[1] == '.' && leaf[2] == 0))
		return FALSE;
	for (const unsigned char *p = (const unsigned char *)leaf; *p; ++p)
	{
		if (*p < 0x20 || *p == 0x7f || *p == '/' || *p == '\\')
			return FALSE;
	}
	return TRUE;
}

static WCHAR *PortSaveWide(char *base)
{
	static WCHAR wide[256];
	if (PortSaveNameFromFileCp1252(base, wide, 256))
		return wide;
	if (PortSaveNameFromLegacyCp1252(base, wide, 256))	// a one-byte name: its code page 1252 characters (0x99 is U+2122)
		return wide;
	return ToWCHAR(base);
}

static BOOL PortSaveLegacyExists(char *legacy)
{
	char path[MAX_PATH];
	if (!PortSaveLeafOK(legacy) || strlen(legacy) + sizeof(SAVE_DIRECTORY SAVE_EXTENSION) > sizeof(path))
		return FALSE;
	strcpy(path, SAVE_DIRECTORY);
	strcat(path, legacy);
	strcat(path, SAVE_EXTENSION);
	return _access(path, 0) == 0;
}

// The old byte-for-byte file of a name counts as that career's file only when it exists and its bytes are not the UTF-8
// file name of a different career: "BobA^(c)" written byte for byte is the UTF-8 file of "Bob(c)", and choosing it
// would overwrite or delete that other career.
static BOOL PortSaveLegacyTwin(char *legacy, const WCHAR *name)
{
	if (!PortSaveLegacyExists(legacy))
		return FALSE;
	static WCHAR decoded[256];
	if (!PortSaveNameFromFileCp1252(legacy, decoded, 256))
		return TRUE;
	size_t i = 0;
	for (; name[i] && decoded[i] == name[i]; ++i) {}
	return decoded[i] == name[i];
}

// The file of a career name: its UTF-8 name, or the older byte-for-byte file of the same name when that is the one on
// disk. The older name is the code page 1252 bytes of the name, never FromWCHAR's narrowing (U+2122 narrowed to '"', so
// "A(TM)" took the file of the career "A\"").
static char *PortSaveFile(WCHAR *name)
{
	static char file[256 * 3], legacy[256];
	if (!PortSaveFileFromNameCp1252(name, file, sizeof(file)))
		return FromWCHAR(name);		// ASCII only: the game's own name
	if (PortSaveLegacyFromNameCp1252(name, legacy, sizeof(legacy)) && PortSaveLegacyTwin(legacy, name))
		return legacy;
	return file;
}

static BOOL PortSaveBuildPath(const char *leaf, char *path, size_t cap)
{
	if (!path || cap == 0 || !PortSaveLeafOK(leaf))
		return FALSE;
	int n = snprintf(path, cap, "%s%s%s", SAVE_DIRECTORY, leaf, SAVE_EXTENSION);
	return n > 0 && (size_t)n < cap;
}
#endif

static inline BOOL PortSaveEntryOK(const char *filename)
{
#ifdef _WIN32
	return PortSaveNameUtf16(filename, NULL, 0) == 0;
#else
	// Reject names the load page would copy beyond the virtual keyboard's 32-unit buffer. Count the same 16-bit
	// name GetSaveName returns, not the UTF-8 filename bytes. Never alter the unsupported file.
	char base[256];
	if (!filename)
		return FALSE;
	size_t n = 0;
	while (n < sizeof(base) + 4 && filename[n]) ++n;
	if (n <= 4 || n >= sizeof(base) + 4 || filename[n - 4] != '.' ||
		(filename[n - 3] | 0x20) != 'b' || (filename[n - 2] | 0x20) != 'e' || (filename[n - 1] | 0x20) != 's')
		return FALSE;
	memcpy(base, filename, n - 4);
	base[n - 4] = 0;
	if (!PortSaveLeafOK(base))
		return FALSE;
	WCHAR *shown = PortSaveWide(base);
	size_t units = 0;
	while (units < 32 && shown[units]) ++units;
	if (units == 32)
	{
		static int reported = 0;
		if (!__sync_lock_test_and_set(&reported, 1))
			fprintf(stderr, "onslaught-ce: a career filename exceeds the supported name length; it was not listed or modified\n");
		return FALSE;
	}
	// A UTF-8 name whose Latin-1 twin also exists is listed once, as the twin (the file every name lookup chooses).
	static WCHAR wide[256];
	if (!PortSaveNameFromFileCp1252(base, wide, 256))
		return TRUE;
	static char legacy[256];
	return !(PortSaveLegacyFromNameCp1252(wide, legacy, sizeof(legacy)) && PortSaveLegacyTwin(legacy, wide));
#endif
}

#endif /* ce */
static long					sFindHandle;			// 008898d8
static struct _finddata_t	sFindData;				// 008898e0

// the next save from the current find, past folders and hidden or system files
static inline BOOL NextSave()
{
	do
	{
		if (_findnext(sFindHandle, &sFindData) != 0)
		{
			_findclose(sFindHandle);
			return FALSE;
		}
#ifndef BEA_SEALED /* ce: 0066 */
	} while ((sFindData.attrib & SKIP_ATTRIBUTES) || !PortSaveEntryOK(sFindData.name));
#else
	} while (sFindData.attrib & SKIP_ATTRIBUTES);
#endif /* ce */
	return TRUE;
}

static inline BOOL FirstSave()
{
	sFindHandle = _findfirst(SAVE_PATTERN, &sFindData);
	if (sFindHandle == -1)
		return FALSE;
#ifndef BEA_SEALED /* ce: 0066 */
	if ((sFindData.attrib & SKIP_ATTRIBUTES) || !PortSaveEntryOK(sFindData.name))
#else
	if (sFindData.attrib & SKIP_ATTRIBUTES)
#endif /* ce */
		return NextSave();
	return TRUE;
}

int CPCMemoryCard::GetNumCards(int *num)	// FUNCTION: 0x00514950
{
	*num=1;
	return(MCE_SUCCESS);
}

int CPCMemoryCard::GetCardInfo(int card,BOOL *present,BOOL *formatted,int *bytesfree,int *bytestotal)	// FUNCTION: 0x00514960
{
	if (present)
		*present=TRUE;
	if (formatted)
		*formatted=TRUE;
	if (bytesfree)
		*bytesfree=0x7fffffff;
	if (bytestotal)
		*bytestotal=0x7fffffff;
	return(MCE_SUCCESS);
}

int CPCMemoryCard::GetCardName(int card,WCHAR *buffer)	// FUNCTION: 0x005149a0
{
	wcscpy(buffer,Localization_GetStringById(0x28));
	return(MCE_SUCCESS);
}

#ifndef BEA_SEALED /* ce: 0352 */
#include "../platform/common/replay_cheat.h"	// port 0352: PortReplayCheatRequested
#include "../platform/common/portlog.h"	// port 0352: PORT_LOG_PREFIX
// Port (patch 0352): a cheat replay (BEA_PORT_REPLAY_CHEAT, replay.cpp) keeps the careers in memory and touches no career
// file. Its first card call takes the list from disk; from then on GetNumSaves, GetSaveName, CreateSave, ReadSave,
// WriteSave and DeleteSave answer from that list, so the front end goes the way it went when the tape was recorded. A
// career's bytes are its file's until the replay writes it.
struct SCheatCareer
{
	WCHAR	name[256];
	BOOL	held;		// data/size are the career (created or written in this replay); otherwise its file is
	char	*data;
	int		size;
};
static SCheatCareer	*sCheatCareers;
static int			sCheatCount, sCheatRoom;
static BOOL			sCheatListed, sCheatListing;

// Whether a card call answers from the list: a cheat replay, and not the card's own listing that fills it.
static BOOL CheatCareers()
{
	return PortReplayCheatRequested() && !sCheatListing;
}

static int CheatFind(const WCHAR *name)
{
	if (!name)
		return -1;
	for (int k = 0; k < sCheatCount; k++)
		if (_wcsicmp(sCheatCareers[k].name, name) == 0)
			return k;
	return -1;
}

static BOOL CheatInsert(int at, const WCHAR *name)
{
	if (sCheatCount == sCheatRoom)
	{
		int room = sCheatRoom ? sCheatRoom * 2 : 16;
		SCheatCareer *grown = (SCheatCareer *)realloc(sCheatCareers, room * sizeof(SCheatCareer));
		if (!grown)
			return FALSE;
		sCheatCareers = grown;
		sCheatRoom = room;
	}
	memmove(sCheatCareers + at + 1, sCheatCareers + at, (sCheatCount - at) * sizeof(SCheatCareer));
	SCheatCareer *c = sCheatCareers + at;
	int n = 0;
	for (; n < 255 && name[n]; n++)
		c->name[n] = name[n];
	c->name[n] = 0;
	c->held = FALSE;
	c->data = NULL;
	c->size = 0;
	sCheatCount++;
	return TRUE;
}

static void CheatList(CPCMemoryCard *card, int number)
{
	if (sCheatListed)
		return;
	sCheatListed = sCheatListing = TRUE;
	int count = 0;
	card->GetNumSaves(number, &count);
	for (int k = 0; k < count; k++)
	{
		WCHAR name[256];
		if (card->GetSaveName(number, k, name) == MCE_SUCCESS && CheatFind(name) < 0)
			CheatInsert(sCheatCount, name);
	}
	sCheatListing = FALSE;
	fprintf(stderr, PORT_LOG_PREFIX "replay: cheat replay: careers kept in memory (%d on disk)\n", sCheatCount);
	fflush(stderr);
}

// CreateSave: an existing career is admitted as the card admits it; a new one goes in at the place the card would list it,
// empty, as the card's new file is.
static int CheatCreateSave(CPCMemoryCard *card, int number, WCHAR *name, int *save, BOOL allowed_overwrite)
{
	if (save) *save = -1;
	if (!name)
		return MCE_FAILURE;
	CheatList(card, number);
	int k = CheatFind(name);
	if (k >= 0)
	{
		if (save) *save = k;
		return allowed_overwrite ? MCE_SUCCESS : MCE_FILEEXISTS;
	}
	int at = 0;
	for (k = 0; k < sCheatCount; k++)
		if (_wcsicmp(sCheatCareers[k].name, name) < 0)
			at++;
	if (!CheatInsert(at, name))
		return MCE_FAILURE;
	sCheatCareers[at].held = TRUE;
	if (save) *save = at;
	return MCE_SUCCESS;
}

#endif /* ce */
int CPCMemoryCard::GetNumSaves(int card,int *num)	// FUNCTION: 0x005149c0
{
#ifndef BEA_SEALED /* ce: 0352 */
	// Port (patch 0352): a cheat replay counts the careers it keeps.
	if (CheatCareers())
	{
		CheatList(this, card);
		*num = sCheatCount;
		return MCE_SUCCESS;
	}
#endif /* ce */
	*num=0;
	if (FirstSave())
	{
		do
		{
			(*num)++;
		} while (NextSave());
	}
	return(MCE_SUCCESS);
}

int CPCMemoryCard::GetSaveName(int card,int save,WCHAR *name)	// FUNCTION: 0x00514a80
{
#ifndef BEA_SEALED /* ce: 0352 */
	// Port (patch 0352): a cheat replay names the careers it keeps. A name the load page's 32-unit buffer cannot hold fails,
	// as on the card.
	if (CheatCareers())
	{
		CheatList(this, card);
		if (save < 0 || save >= sCheatCount || wcslen(sCheatCareers[save].name) >= 32)
			return MCE_FAILURE;
		wcscpy(name, sCheatCareers[save].name);
		return MCE_SUCCESS;
	}
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0066 */
#ifndef _WIN32
	char	buffer[256];
#endif
#else
	char	buffer[256];
#endif /* ce */

	if (FirstSave())
	{
		while (save)
		{
			save--;
			if (!NextSave())
				return 1;
		}

#ifndef BEA_SEALED /* ce: 0066 0101 */
#ifdef _WIN32
		// Every load also copies this name into the virtual keyboard's 32-unit buffer (FEPLoadGame.cpp).
		if (DWORD error = PortSaveNameUtf16(sFindData.name, name, 32))
		{
			SetLastError(error);
			_findclose(sFindHandle);
			sFindHandle = -1;
			return MCE_FAILURE;
		}
#else
		strcpy(buffer, sFindData.name);
		buffer[strlen(buffer) - 4] = 0;			// drop the extension
		wcscpy(name, PortSaveWide(buffer));		// port 0101
#endif
#else
		strcpy(buffer, sFindData.name);
		buffer[strlen(buffer) - 4] = 0;			// drop the extension
		wcscpy(name, ToWCHAR(buffer));
#endif /* ce */

		if (sFindHandle != -1)
		{
			_findclose(sFindHandle);
			sFindHandle = -1;
		}
		return(MCE_SUCCESS);
	}
	return 1;
}

#ifndef BEA_SEALED /* ce: 0185 */
#ifndef CE_NETWORK_OFF
extern "C" int CE_BootRequested(void);
extern "C" int CE_LockstepRequested(void);
#endif
#endif /* ce */
int CPCMemoryCard::CreateSave(int card,WCHAR *name,int *save,BOOL allowed_overwrite)	// FUNCTION: 0x00514be0
{
#ifndef BEA_SEALED /* ce: 0185 */
#ifndef CE_NETWORK_OFF
	// A network boot or test co-op request may not create, replace or delete a career.
	if (CE_BootRequested() || CE_LockstepRequested())
	{
		if (save) *save = -1;
		return 1;
	}
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0139 0352 */
#ifdef CE_VERSION
    if (!PortCeProjectCareerAllowed()) return MCE_FAILURE;
#endif
	// Port (patch 0352): a cheat replay makes no file; the career goes in the list it keeps.
	if (PortReplayCheatRequested())
		return CheatCreateSave(this, card, name, save, allowed_overwrite);

#endif /* ce */
#ifndef BEA_SEALED /* ce: 0066 0101 0117 */
#ifdef _WIN32
	if (save) *save = -1;
	char path[MAX_PATH];
	DWORD error = PortSavePathUtf8(name, path, sizeof(path));
	int index = -1;
	if (!error) error = PortSaveLookupUtf16(name, &index);
	if (error) { SetLastError(error); return MCE_FAILURE; }
	if (index != -1)
	{
#ifdef CE_VERSION
		sFreshReservePath[0] = 0;
#endif
		if (save) *save = index;
		// Admission reserves the existing slot, without opening or truncating its file. WriteSave owns writing.
		return allowed_overwrite ? MCE_SUCCESS : MCE_FILEEXISTS;
	}
	_mkdir(SAVE_DIRECTORY);
	struct PortSaveReserveGuard { const char *p; bool reserved; DWORD *err; int *idx; ~PortSaveReserveGuard() { if (reserved && (*err || *idx == -1)) { DWORD saved = GetLastError(); DeleteFile(p); SetLastError(saved); } } } reserveGuard = { path, false, &error, &index };
	error = PortSaveReserveUtf8(path); // CREATE_NEW: a file appearing after lookup is never overwritten here.
	reserveGuard.reserved = (error == 0);
	if (error)
	{
		if (error == 80 || error == 183) // ERROR_FILE_EXISTS / ERROR_ALREADY_EXISTS
		{
			DWORD lookupError = PortSaveLookupUtf16(name, &index);
			if (!lookupError && index != -1) { if (save) *save = index; return MCE_FILEEXISTS; }
			if (lookupError) error = lookupError;
		}
		SetLastError(error); return MCE_FAILURE;
	}
	error = PortSaveLookupUtf16(name, &index);
	if (error || index == -1) { SetLastError(error ? error : 2); return MCE_FAILURE; }
#ifdef CE_VERSION
	snprintf(sFreshReservePath, sizeof(sFreshReservePath), "%s", path);
#endif
	if (save) *save = index;
	return MCE_SUCCESS;
#else

	char	buffer[256];
	char	path[MAX_PATH];
	FILE	*f;

	if (save)
		*save = -1;

	if (!PortSaveBuildPath(PortSaveFile(name), path, sizeof(path)))		// port 0101
		return MCE_FAILURE;
	_mkdir(SAVE_DIRECTORY);

	if (!allowed_overwrite)
	{
		f = fopen(path, "rb");
		if (f)
		{
			fclose(f);
			return MCE_FILEEXISTS;
		}
	}

	// Port 0117: an existing career is admitted as it is. The retail fopen "wb" cut it to nothing here, before the new bytes
	// existed; WriteSave now replaces it as a whole. Only a name nobody has gets an empty file, created exclusively.
	BOOL freshReserve = FALSE;
	f = fopen(path, "rb");
	if (!f)
	{
		f = fopen(path, "wbx");
		freshReserve = (f != NULL);
	}
	if (f)
	{
		fclose(f);

		// find the new file's index among the saves
		int index = 0;
		if (FirstSave())
		{
			strcpy(buffer, sFindData.name);
			buffer[strlen(buffer) - 4] = 0;
			while (_wcsicmp(name, PortSaveWide(buffer)) != 0)	// port 0101
			{
				index++;
				if (!NextSave())
				{
					if (freshReserve)
						DeleteSave(card, -1, name);
					return 1;
				}
				strcpy(buffer, sFindData.name);
				buffer[strlen(buffer) - 4] = 0;
			}

			if (*save)
				*save = index;

			if (sFindHandle != -1)
			{
				_findclose(sFindHandle);
				sFindHandle = -1;
			}
			if (freshReserve)
				snprintf(sFreshReservePath, sizeof(sFreshReservePath), "%s", path);
			else
				sFreshReservePath[0] = 0;
			return(MCE_SUCCESS);
		}
		if (freshReserve)
			DeleteSave(card, -1, name);
	}
	return 1;
#endif
}

#else
	char	buffer[256];
	char	path[MAX_PATH];
	FILE	*f;

	if (save)
		*save = -1;

	_mkdir(SAVE_DIRECTORY);
	strcpy(path, SAVE_DIRECTORY);
	strcat(path, FromWCHAR(name));
	strcat(path, SAVE_EXTENSION);

	if (!allowed_overwrite)
	{
		f = fopen(path, "rb");
		if (f)
		{
			fclose(f);
			return MCE_FILEEXISTS;
		}
	}

	f = fopen(path, "wb");
	if (f)
	{
		fclose(f);

		// find the new file's index among the saves
		int index = 0;
		if (FirstSave())
		{
			strcpy(buffer, sFindData.name);
			buffer[strlen(buffer) - 4] = 0;
			while (_wcsicmp(name, ToWCHAR(buffer)) != 0)
			{
				index++;
				if (!NextSave())
					return 1;
				strcpy(buffer, sFindData.name);
				buffer[strlen(buffer) - 4] = 0;
			}

			if (*save)
				*save = index;

			if (sFindHandle != -1)
			{
				_findclose(sFindHandle);
				sFindHandle = -1;
			}
			return(MCE_SUCCESS);
		}
	}
	return 1;
}
#endif /* ce */

int CPCMemoryCard::DeleteSave(int card,int save,WCHAR *name)	// FUNCTION: 0x00514ec0
{
#ifndef BEA_SEALED /* ce: 0185 */
#ifndef CE_NETWORK_OFF
	// A network boot or test co-op request may not create, replace or delete a career.
	if (CE_BootRequested() || CE_LockstepRequested())
		return 1;
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0139 0352 */
#ifdef CE_VERSION
    if (!PortCeProjectCareerAllowed()) return MCE_FAILURE;
#endif
	// Port (patch 0352): a cheat replay deletes no file; the career leaves the list it keeps.
	if (PortReplayCheatRequested())
	{
		CheatList(this, card);
		int k = CheatFind(name);
		if (k < 0)
			return 1;
		free(sCheatCareers[k].data);
		memmove(sCheatCareers + k, sCheatCareers + k + 1, (sCheatCount - k - 1) * sizeof(SCheatCareer));
		sCheatCount--;
		return MCE_SUCCESS;
	}

#endif /* ce */
	char	path[MAX_PATH];

#ifndef BEA_SEALED /* ce: 0066 0101 */
#ifdef _WIN32
	if (DWORD error = PortSavePathUtf8(name, path, sizeof(path))) { SetLastError(error); return MCE_FAILURE; }
	int admitted = -1;
	DWORD lookupError = PortSaveLookupUtf16(name, &admitted);
	if (lookupError || admitted == -1) { SetLastError(lookupError ? lookupError : 2); return MCE_FAILURE; }
#else
	if (!PortSaveBuildPath(PortSaveFile(name), path, sizeof(path)))	// port 0101
		return MCE_FAILURE;
#endif
#else
	strcpy(path, SAVE_DIRECTORY);
	strcat(path, FromWCHAR(name));
	strcat(path, SAVE_EXTENSION);
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0117 */
#if defined(CE_VERSION) || !defined(_WIN32)
	if (sFreshReservePath[0] && strcmp(sFreshReservePath, path) == 0)
		sFreshReservePath[0] = 0;
#endif
#endif /* ce */
	return DeleteFile(path) ? MCE_SUCCESS : 1;
}

int CPCMemoryCard::WriteSave(int card,int save,WCHAR *name,void *data,int datasize)	// FUNCTION: 0x00514f80
{
#ifndef BEA_SEALED /* ce: 0185 */
#ifndef CE_NETWORK_OFF
	// A network boot or test co-op request may not create, replace or delete a career.
	if (CE_BootRequested() || CE_LockstepRequested())
		return 1;
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0139 0352 */
#ifdef CE_VERSION
    if (!PortCeProjectCareerAllowed()) return MCE_FAILURE;
#endif
	// Port (patch 0352): a cheat replay writes no file; it keeps a copy of the career, which later reads give back. As on the
	// card, only an admitted career is written, and never with nothing.
	if (PortReplayCheatRequested())
	{
		CheatList(this, card);
		int k = CheatFind(name);
		if (k < 0)
			return MCE_FAILURE;
		char *copy = data && datasize > 0 ? (char *)malloc(datasize) : NULL;
		if (!copy)
			return 1;
		memcpy(copy, data, datasize);
		free(sCheatCareers[k].data);
		sCheatCareers[k].data = copy;
		sCheatCareers[k].size = datasize;
		sCheatCareers[k].held = TRUE;
		fprintf(stderr, PORT_LOG_PREFIX "replay: cheat replay: career not written (kept in memory)\n");
		fflush(stderr);
		return MCE_SUCCESS;
	}

#endif /* ce */
	char	path[MAX_PATH];

#ifndef BEA_SEALED /* ce: 0066 0101 */
#ifdef _WIN32
	if (DWORD error = PortSavePathUtf8(name, path, sizeof(path))) { SetLastError(error); return MCE_FAILURE; }
	int admitted = -1;
	DWORD lookupError = PortSaveLookupUtf16(name, &admitted);
	if (lookupError || admitted == -1) { SetLastError(lookupError ? lookupError : 2); return MCE_FAILURE; }
#else
	if (!PortSaveBuildPath(PortSaveFile(name), path, sizeof(path)))	// port 0101
		return MCE_FAILURE;
#endif
#else
	strcpy(path, SAVE_DIRECTORY);
	strcat(path, FromWCHAR(name));
	strcat(path, SAVE_EXTENSION);
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0117 */
	// Port 0117: the whole career or nothing. The retail fopen "wb" cut the old file short first, so any failure lost it.
	return PORT_SAVE_WRITE_CALL(PortReplaceUserFile(path, data, datasize, "career"));
#else
	FILE *f = fopen(path, "wb");
	if (f)
	{
		if (fwrite(data, datasize, 1, f) == 1)
		{
			fclose(f);
			return(MCE_SUCCESS);
		}
	}
	return 1;
#endif /* ce */
}

// retail: a complete read closes the file twice
int CPCMemoryCard::ReadSave(int card,int save,WCHAR *name,void *data,int datasize,int *bytesread)	// FUNCTION: 0x00515080
{
#ifndef BEA_SEALED /* ce: 0139 0352 */
#ifdef CE_VERSION
    if (!PortCeProjectCareerAllowed()) return MCE_FAILURE;
#endif
	// Port (patch 0352): a cheat replay reads the careers it keeps: the bytes it wrote or created, else the file below.
	if (PortReplayCheatRequested())
	{
		CheatList(this, card);
		int k = CheatFind(name);
		if (k < 0)
			return 1;
		if (sCheatCareers[k].held)
		{
			int n = sCheatCareers[k].size < datasize ? sCheatCareers[k].size : datasize;
			if (n > 0)
				memcpy(data, sCheatCareers[k].data, n);
			*bytesread = n;
			return n == datasize ? MCE_SUCCESS : 1;
		}
	}

#endif /* ce */
	char	path[MAX_PATH];

#ifndef BEA_SEALED /* ce: 0066 0101 */
#ifdef _WIN32
	if (DWORD error = PortSavePathUtf8(name, path, sizeof(path))) { SetLastError(error); return MCE_FAILURE; }
	int admitted = -1;
	DWORD lookupError = PortSaveLookupUtf16(name, &admitted);
	if (lookupError || admitted == -1) { SetLastError(lookupError ? lookupError : 2); return MCE_FAILURE; }
#else
	if (!PortSaveBuildPath(PortSaveFile(name), path, sizeof(path)))	// port 0101
		return MCE_FAILURE;
#endif
#else
	strcpy(path, SAVE_DIRECTORY);
	strcat(path, FromWCHAR(name));
	strcat(path, SAVE_EXTENSION);
#endif /* ce */
	FILE *f = fopen(path, "rb");
	if (f)
	{
		int read = fread(data, 1, datasize, f);
		fclose(f);
		if (read != datasize)
		{
			*bytesread = read;
		}
		else
		{
			*bytesread = read;
			fclose(f);
			return(MCE_SUCCESS);
		}
	}
	return 1;
}

int CPCMemoryCard::GetSaveSize(int datasize,int *savesize)	// FUNCTION: 0x00515190
{
	*savesize=datasize;
	return(MCE_SUCCESS);
}

int CPCMemoryCard::MakeHumanReadableSize(int bytes,WCHAR *buffer)	// FUNCTION: 0x005151a0
{
	buffer[0]=0;
	return(MCE_SUCCESS);
}

//******************************************************************************************
// The PC memory card's console-only answers that no code above defined. Each compiles to a body another function
// already has, so the linker folds it into that one (/OPT:ICF): the retail table's slot points at the survivor, whose
// address each annotation names (the class header notes the slots' survivors too).

// FUNCTION: 0x005019c0
BOOL CPCMemoryCard::IsHDDAvailable()
{
	return FALSE;
}

// FUNCTION: 0x004d6b20
BOOL CPCMemoryCard::CardBeenUnpluggedSinceLastTimeIAsked(int card)
{
	return FALSE;
}

// FUNCTION: 0x0041a200
bool CPCMemoryCard::Update()
{
	return false;
}

// FUNCTION: 0x0040c640
void CPCMemoryCard::Initialise()
{
}

// FUNCTION: 0x0040c640
void CPCMemoryCard::Shutdown()
{
}

// FUNCTION: 0x004d6b20
int CPCMemoryCard::Format(int card)
{
	return 0;
}

#endif

// The object's last initializer, after its code (.CRT$XCU order).
// FUNCTION: 0x005151b0 init:ZERO_FVECTOR
#include "mathsconst.h"
