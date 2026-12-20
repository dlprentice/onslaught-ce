#ifndef BEA_SEALED /* ce: 0061 */
#include "../platform/common/portlog.h"
#endif /* ce */
// PCMusic.cpp: the PC's music device (not in Stuart's release; rebuilt from the retail object, 005151b0..005154a8).

#include "common.h"
class CPCMusic;class CMusicMenu;	// STAND-IN (rtti-order): retail's ??_R4 order implies these type records were created in this order (an unidentified header mention); found by an RTTI-order search
#include "music.h"
#include "Platform.h"
#include "mathsconst.h"		// FUNCTION: 0x005151d0 init:ZERO_FVECTOR
							// FUNCTION: 0x005151f0 init:ID_FMATRIX
// the streaming player (PCPlatform's async music stream, 005282b0..00528680)
void	InitMusicStream();							// 005282b0
void	ShutdownMusicStream();						// 00528460
void	PlayMusicStream(char *filename);			// 00528540
void	StopMusicStream();							// 005285b0
void	SetMusicStreamVolume(float volume);			// 005285e0
#ifndef BEA_SEALED /* ce: 0062 */
bool GetMusicStreamFinished(); // port-only atomic completion poll
#else
extern bool	MUSIC_STREAM_FINISHED;				// 0089beac
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0103 */
#ifdef CE_VERSION
char	*PortCeMusicPlay(char *gameFile, int selection);	// patch 0103: the CE music playlist (port/game/ce_music.cpp)
bool	PortCeMusicTrackEnded();
#endif
#endif /* ce */

// FUNCTION: 0x005152c0 init:MUSIC
CPCMusic	MUSIC;										// 00889a48

void CPCMusic::DeviceInitialise()	// FUNCTION: 0x00515320
{
	InitMusicStream();
	AddDirectoryToPlaylist("data\\music");
}

void CPCMusic::DeviceShutdown()	// FUNCTION: 0x00515340
{
	ShutdownMusicStream();
}

void CPCMusic::DevicePlay(char *filename)	// FUNCTION: 0x00515350
{
#ifndef BEA_SEALED /* ce: 0103 */
#ifdef CE_VERSION
	// Patch 0103: a level's cue (mSelection, set just before by CMusic::PlaySelection) streams one of the player's own
	// tracks when the CE playlist has any; every other cue, and every fenced run, streams the game's file unchanged.
	filename = PortCeMusicPlay(filename, mSelection);
#endif
#endif /* ce */
	PlayMusicStream(filename);
}

void CPCMusic::DeviceStop()	// FUNCTION: 0x00515360
{
	StopMusicStream();
}

void CPCMusic::DeviceSetVolume(int vol)	// FUNCTION: 0x00515370
{
#ifndef BEA_SEALED /* ce: 0061 */
#ifdef CE_VERSION
	if (PortSessionEnabled())
	{
		static bool portVolumeSeen;
		static int portLastVolume;
		if (!portVolumeSeen || portLastVolume != vol)
		{
			PortSessionLog(PORT_SESSION_MUSIC, false, "requested volume_0_127=%d", vol);
			portVolumeSeen = true;
			portLastVolume = vol;
		}
	}
#endif
#endif /* ce */
	SetMusicStreamVolume(vol * (1.0f / 127.0f));	// spelling chosen to give retail's own float-folded 1/127 (Music.obj's is the division in music.h): placement evidence; Stuart's release has no such line
}

#ifndef BEA_SEALED /* ce: 0035 */
void PumpMusicStream();		// Port (patch 0035): PCMusicStream.cpp

#endif /* ce */
BOOL CPCMusic::DeviceGetTrackFinished()	// FUNCTION: 0x00515390
{
#ifndef BEA_SEALED /* ce: 0035 */
	PumpMusicStream();		// Port (patch 0035): under the virtual clocks, the stream's wakes are handled before the poll
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0103 */
#ifdef CE_VERSION
	// Patch 0103: the end of one of the player's tracks is the CE playlist's to handle (the next track, or silence in
	// single mode); the game's own music logic, and its rand() draw for the next cue, never sees it.
	if (GetMusicStreamFinished() && PortCeMusicTrackEnded())
		return FALSE;
#endif
#endif /* ce */
#ifndef BEA_SEALED /* ce: 0062 */
	return GetMusicStreamFinished();
#else
	return MUSIC_STREAM_FINISHED;
#endif /* ce */
}

void CPCMusic::DeviceAddDirectoryExtsToPlaylist(char *dir,char *ext)	// FUNCTION: 0x005153a0
{
	char			search[MAX_PATH];
	WIN32_FIND_DATA	find;
	char			path[MAX_PATH];

	strcpy(search, dir);
	strcat(search, "\\*.");
	strcat(search, ext);
	HANDLE h = FindFirstFile(ToTCHAR(search), &find);
	if (h != INVALID_HANDLE_VALUE)
	{
		do
		{
			sprintf(path, "%s\\%s", dir, find.cFileName);
			AddToPlayList(path);
		} while (FindNextFile(h, &find));
	}
	FindClose(h);
}
// STAND-IN (link-layout): retail's 1488 unreferenced .bss bytes at the end of this object; no code in the specimen addresses them (an
// end-stage concession, applied 2026-10-16; sized from the data-event alignment measurement).
char gLinkBss_PCMusic[1488] = { 0 };
