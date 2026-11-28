// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_map_preview.h: Lazily decoded HFLD + MMAP + WRES top-down tactical map
// preview thumbnails with cached D3D9 rendering (qcxx, zero STL) and pure host-testable core.
#ifndef PORT_GAME_CE_MAP_PREVIEW_H
#define PORT_GAME_CE_MAP_PREVIEW_H

#include <stddef.h>
#include <stdint.h>

#define CE_MAP_PREVIEW_W 128
#define CE_MAP_PREVIEW_H 128
#define CE_MAP_PREVIEW_GRID 512
#define CE_MAP_PREVIEW_MAX_SPAWNS 64
#define CE_MAP_PREVIEW_MAX_MARKERS 256
#define CE_MAP_PREVIEW_CACHE_SLOTS 24

struct CeMapPreviewSpawn {
    float x;
    float y;
    uint8_t team;   // 0 = Forseti, 1 = Muspell, 2 = Neutral/Other
    uint8_t kind;   // 0 = CStart (primary), 1 = CSpawnPoint (secondary)
};

struct CeMapPreviewMarker {
    float x;
    float y;
    uint8_t team;   // 0 = Forseti, 1 = Muspell, 2 = Neutral/Other
    uint8_t kind;   // 0 = Building, 1 = Feature/Platform, 2 = Wall, 3 = Unit/Squad
    uint8_t isBase; // 1 = from BSWD base world, 0 = from RLWD level world
};

struct CeMapPreviewData {
    int level;
    int hasTerrain;
    int isFlat;
    int isOceanFlat;
    int hasLightmap;
    float heightScale;
    float waterLevel;
    int gridW;
    int gridH;
    int16_t *heights;   // decoded gridW * gridH row-major int16 heights (malloc-owned)
    uint8_t *lightmap;  // optional 512 * 512 MMAP lightmap (malloc-owned)
    CeMapPreviewSpawn spawns[CE_MAP_PREVIEW_MAX_SPAWNS];
    int spawnCount;
    CeMapPreviewMarker markers[CE_MAP_PREVIEW_MAX_MARKERS];
    int markerCount;
};

#ifdef __cplusplus
extern "C" {
#endif

// Pure host-testable parser & rasterizer API (zero D3D9, zero STL).
void CeMapPreviewDataInit(CeMapPreviewData *data);
void CeMapPreviewDataFree(CeMapPreviewData *data);
int  CeMapPreviewParseAyaBuffer(const uint8_t *ayaBytes, size_t ayaLen, int level, CeMapPreviewData *out);
int  CeMapPreviewLoadFromFile(const char *path, int level, CeMapPreviewData *out);
void CeMapPreviewRasterize(const CeMapPreviewData *data, uint32_t *argbOut, int w, int h);
void CeMapPreviewRasterizeFallback(int level, uint32_t *argbOut, int w, int h);

// Runtime D3D9 cached drawing API (implemented in ce_map_preview.cpp under CE_VERSION).
void PortCeMapPreviewDraw(int level, float x0, float y0, float x1, float y1);
void PortCeMapPreviewClear(void);

#ifdef __cplusplus
}
#endif

#endif // PORT_GAME_CE_MAP_PREVIEW_H
