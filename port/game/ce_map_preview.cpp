// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_map_preview.cpp: Top-down tactical map preview decoder, relief-shaded
// rasterizer, and cached D3D9 renderer (qcxx, ZERO host STL).
//
// Reads data/resources/%03d_res_PC.aya lazily via standard read-only fopen/port_fopen,
// decompresses zlib blocks on demand, parses ERES->ENGN->MAP!->HFLD (CHFD+HFDT), optional
// MMAP lightmap, and optional WRES->WRLD (BSWD/RLWD CStart spawns & structures), rasterizes
// a crisp 160x120 tactical relief preview, and caches up to 24 D3DPOOL_MANAGED textures
// tracked against PortCeD3dDeviceGeneration().

#include "ce_map_preview.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include(<zlib.h>)
#include <zlib.h>
#define CE_MAP_PREVIEW_HAVE_ZLIB_H 1
#endif
#endif

#ifndef CE_MAP_PREVIEW_HAVE_ZLIB_H
extern "C" {
int uncompress(unsigned char *dest, unsigned long *destLen,
               const unsigned char *source, unsigned long sourceLen);
}
#ifndef Z_OK
#define Z_OK 0
#endif
#endif

#if defined(CE_VERSION) && !defined(CE_MAP_PREVIEW_HOST_TEST)
#include "common.h"
#include "frontend.h"
#include "ltshell.h"
#include "renderinfo.h"

extern "C" uint64_t PortCeD3dDeviceGeneration(void) __attribute__((weak));
#endif

namespace {

static const size_t kMaxAyaFileBytes   = 24u * 1024u * 1024u;
static const size_t kMaxRawAyaBytes    = 48u * 1024u * 1024u;
static const size_t kMaxBlockOutBytes  = 1u * 1024u * 1024u;
static const int    kMaxZlibBlocks     = 512;
static const size_t kChfdMinBytes      = 0x10c4u;
static const size_t kHfdtTileCount     = 64u * 64u;
static const size_t kHfdtTileSamples   = 9u * 9u;
static const size_t kHfdtMinBytes      = kHfdtTileCount * kHfdtTileSamples * 2u;
static const size_t kLightmapBytes     = 512u * 512u;

inline uint16_t ReadU16LE(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline int16_t ReadI16LE(const uint8_t *p) {
    return static_cast<int16_t>(ReadU16LE(p));
}

inline uint32_t ReadU32LE(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline int32_t ReadI32LE(const uint8_t *p) {
    return static_cast<int32_t>(ReadU32LE(p));
}

inline float ReadF32LE(const uint8_t *p) {
    uint32_t u = ReadU32LE(p);
    float f = 0.f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

inline int TagEq(const uint8_t *p, const char *tag4) {
    return p[0] == static_cast<uint8_t>(tag4[0]) &&
           p[1] == static_cast<uint8_t>(tag4[1]) &&
           p[2] == static_cast<uint8_t>(tag4[2]) &&
           p[3] == static_cast<uint8_t>(tag4[3]);
}

inline float ClampF(float v, float lo, float hi) {
    if (!(v > lo)) return lo;
    if (!(v < hi)) return hi;
    return v;
}

inline uint8_t ClampU8(float v) {
    if (!(v > 0.f)) return 0u;
    if (!(v < 255.f)) return 255u;
    // Clamp AFTER float->int so /QIfist x87 round-to-nearest-even (255.5f -> 256) never wraps to 0.
    const int iv = static_cast<int>(v + 0.5f);
    return static_cast<uint8_t>(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
}

inline uint32_t PackARGB(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    return (static_cast<uint32_t>(a) << 24) |
           (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) |
           static_cast<uint32_t>(b);
}

inline uint32_t MixARGB(uint32_t c0, uint32_t c1, float t) {
    t = ClampF(t, 0.f, 1.f);
    const float inv = 1.f - t;
    const float a = ((c0 >> 24) & 0xffu) * inv + ((c1 >> 24) & 0xffu) * t;
    const float r = ((c0 >> 16) & 0xffu) * inv + ((c1 >> 16) & 0xffu) * t;
    const float g = ((c0 >> 8) & 0xffu) * inv + ((c1 >> 8) & 0xffu) * t;
    const float b = (c0 & 0xffu) * inv + (c1 & 0xffu) * t;
    return PackARGB(ClampU8(a), ClampU8(r), ClampU8(g), ClampU8(b));
}

inline uint32_t ScaleRGB(uint32_t c, float s) {
    const uint8_t a = static_cast<uint8_t>((c >> 24) & 0xffu);
    const float r = ((c >> 16) & 0xffu) * s;
    const float g = ((c >> 8) & 0xffu) * s;
    const float b = (c & 0xffu) * s;
    return PackARGB(a, ClampU8(r), ClampU8(g), ClampU8(b));
}

// ---------------------------------------------------------------------------
// Bounded byte reader for clean-room BSWD / RLWD world parsing
// ---------------------------------------------------------------------------
struct WorldReader {
    const uint8_t *buf;
    size_t pos;
    size_t end;
    int bad;

    const uint8_t *Take(size_t n) {
        if (bad || n > end - pos) {
            bad = 1;
            return NULL;
        }
        const uint8_t *p = buf + pos;
        pos += n;
        return p;
    }

    uint8_t U8() {
        const uint8_t *p = Take(1);
        return p ? p[0] : 0u;
    }

    int8_t I8() {
        return static_cast<int8_t>(U8());
    }

    uint16_t U16() {
        const uint8_t *p = Take(2);
        return p ? ReadU16LE(p) : 0u;
    }

    int32_t I32() {
        const uint8_t *p = Take(4);
        return p ? ReadI32LE(p) : 0;
    }

    float F32() {
        const uint8_t *p = Take(4);
        return p ? ReadF32LE(p) : 0.f;
    }

    void SkipCStr() {
        if (bad) return;
        size_t limit = 512;
        while (pos < end && limit > 0) {
            uint8_t c = buf[pos++];
            if (c == 0) return;
            --limit;
        }
        bad = 1;
    }

    void SkipLStrI32() {
        int32_t n = I32();
        if (n < 0 || n > 65536) { bad = 1; return; }
        (void)Take(static_cast<size_t>(n));
    }

    void SkipLStrI8() {
        int8_t n = I8();
        if (n < 0) { bad = 1; return; }
        (void)Take(static_cast<size_t>(n));
    }

    void SkipLStrU8() {
        uint8_t n = U8();
        (void)Take(static_cast<size_t>(n));
    }
};

void SkipWorldScript(WorldReader *r) {
    const int32_t instrCount = r->I32();
    if (instrCount < 0 || instrCount > 131072) { r->bad = 1; return; }
    (void)r->Take(static_cast<size_t>(instrCount) * 8u);
    (void)r->Take(13u * 4u); // eventPCs
    const int32_t symCount = r->I32();
    if (symCount < 0 || symCount > 32768) { r->bad = 1; return; }
    for (int32_t i = 0; i < symCount && !r->bad; ++i) {
        r->SkipLStrI32();
        const int32_t dtype = r->I32();
        if (dtype == 1 || dtype == 4 || dtype == 5) (void)r->I32();
        else if (dtype == 2) (void)r->Take(4);
        else if (dtype == 3) r->SkipLStrI32();
        else if (dtype == 6) (void)r->Take(12);
        else if (dtype != 0) { r->bad = 1; return; }
        (void)r->Take(12);
    }
    (void)r->I32(); // nextSymbolIndex
    const int32_t fnCount = r->I32();
    if (fnCount < 0 || fnCount > 4096) { r->bad = 1; return; }
    for (int32_t i = 0; i < fnCount && !r->bad; ++i) {
        (void)r->I32();
        const int32_t paramCount = r->I32();
        if (paramCount < 0 || paramCount > 1024) { r->bad = 1; return; }
        (void)r->Take(static_cast<size_t>(paramCount) * 4u);
    }
    (void)r->Take(8);
}

int IsDefinedThingOid(int32_t oid) {
    return oid == 8 || oid == 25 || oid == 28 || oid == 35 || oid == 39;
}

uint8_t NormalizeTeam(int32_t allegiance) {
    if (allegiance == 0) return 0u; // Forseti
    if (allegiance == 1) return 1u; // Muspell
    return 2u;                      // Neutral / Other
}

void ParseWorldBodyChunk(const uint8_t *buf, size_t start, size_t end, int isBase, CeMapPreviewData *out) {
    WorldReader r = { buf, start, end, 0 };
    const uint16_t version = r.U16();
    if (r.bad || version < 43u || version > 50u) return;
    const int32_t hversion = r.I32();
    (void)r.Take(8); // payloadSize, worldId
    const int32_t cfgCount = r.I32();
    if (r.bad || cfgCount < 0 || cfgCount > 128) return;
    for (int32_t i = 0; i < cfgCount && !r.bad; ++i) r.SkipLStrI8();
    if (hversion >= 2) (void)r.Take(12);
    if (hversion >= 3) (void)r.I32();
    (void)r.I32(); // baseLevel

    const int32_t scriptCount = r.I32();
    if (r.bad || scriptCount < 0 || scriptCount > 1024) return;
    for (int32_t i = 0; i < scriptCount && !r.bad; ++i) {
        r.SkipLStrI32();
        SkipWorldScript(&r);
        (void)r.Take(10);
    }
    (void)r.I32(); // mapNumber
    const int32_t namedMeshCount = r.I32();
    if (r.bad || namedMeshCount < 0 || namedMeshCount > 4096) return;
    for (int32_t i = 0; i < namedMeshCount && !r.bad; ++i) r.SkipLStrU8();

    const uint16_t thingCount = r.U16();
    if (r.bad || thingCount > 4096u) return;
    for (uint16_t i = 0; i < thingCount && !r.bad; ++i) {
        const int32_t oid = r.I32();
        const float px = r.F32();
        const float py = r.F32();
        (void)r.Take(16); // pz, yaw, pitch, roll
        (void)r.I32();    // meshNumber
        const int32_t alleg = r.I32();
        (void)r.I32();    // target
        r.SkipCStr();     // script
        r.SkipCStr();     // name
        r.SkipCStr();     // spawnScript
        (void)r.I32();    // active
        if (version > 45u) (void)r.I32();

        if (oid == 19) {
            (void)r.Take(20);
            r.SkipCStr();
            if (version > 43u) r.SkipCStr();
        } else if (oid == 28) {
            (void)r.Take(8);
        } else if (oid == 26) {
            r.SkipCStr();
            r.SkipCStr();
        } else if (oid == 15 || oid == 41) {
            (void)r.Take(8);
        } else if (oid == 7) {
            r.SkipCStr();
        } else if (oid == 33) {
            (void)r.Take(8);
            r.SkipCStr();
        } else if (oid == 36) {
            (void)r.Take(4);
        }

        if (IsDefinedThingOid(oid)) {
            r.SkipLStrI8();
            (void)r.I32(); // diesOn
        }
        if (r.bad) break;

        if (!(px >= 0.f && px < 512.f && py >= 0.f && py < 512.f)) continue;
        const float cx = ClampF(px, 0.f, 511.f);
        const float cy = ClampF(py, 0.f, 511.f);

        if ((oid == 15 || oid == 41) && !isBase) {
            if (out->spawnCount < CE_MAP_PREVIEW_MAX_SPAWNS) {
                CeMapPreviewSpawn &sp = out->spawns[out->spawnCount++];
                sp.x = cx;
                sp.y = cy;
                sp.team = NormalizeTeam(alleg);
                sp.kind = (oid == 15) ? 0u : 1u;
            }
        } else if (oid == 25 || oid == 35 || oid == 33 || oid == 8 || oid == 28) {
            // Reserve half of marker slots for RLWD level objects so BSWD never starves them.
            const int cap = isBase ? (CE_MAP_PREVIEW_MAX_MARKERS / 2) : CE_MAP_PREVIEW_MAX_MARKERS;
            if (out->markerCount < cap) {
                CeMapPreviewMarker &mk = out->markers[out->markerCount++];
                mk.x = cx;
                mk.y = cy;
                mk.team = NormalizeTeam(alleg);
                mk.kind = (oid == 25) ? 0u : (oid == 35 ? 1u : (oid == 33 ? 2u : 3u));
                mk.isBase = static_cast<uint8_t>(isBase ? 1u : 0u);
            }
        }
    }
}

void ParseHFLDChunk(const uint8_t *buf, size_t start, size_t end, CeMapPreviewData *out) {
    int gotChfd = 0;
    int gotHfdt = 0;
    size_t hfdtOff = 0;
    size_t hfdtLen = 0;

    size_t pos = start;
    while (pos + 8u <= end) {
        const uint8_t *hdr = buf + pos;
        const uint32_t sz = ReadU32LE(hdr + 4);
        pos += 8u;
        if (sz > end - pos) break;
        if (TagEq(hdr, "CHFD") && sz >= kChfdMinBytes) {
            out->heightScale = ReadF32LE(buf + pos + 0x102cu);
            out->waterLevel  = ReadF32LE(buf + pos + 0x1034u);
            out->gridW       = ReadI32LE(buf + pos + 0x10bcu);
            out->gridH       = ReadI32LE(buf + pos + 0x10c0u);
            if (!isfinite(out->heightScale) || fabsf(out->heightScale) > 1e6f) out->heightScale = 0.f;
            if (!isfinite(out->waterLevel)  || fabsf(out->waterLevel)  > 1e6f) out->waterLevel = 0.f;
            if (out->gridW != CE_MAP_PREVIEW_GRID || out->gridH != CE_MAP_PREVIEW_GRID) {
                out->gridW = CE_MAP_PREVIEW_GRID;
                out->gridH = CE_MAP_PREVIEW_GRID;
            }
            gotChfd = 1;
        } else if (TagEq(hdr, "HFDT") && sz >= kHfdtMinBytes) {
            hfdtOff = pos;
            hfdtLen = sz;
            gotHfdt = 1;
        }
        pos += sz;
    }

    if (!gotChfd || !gotHfdt || hfdtLen < kHfdtMinBytes) return;

    const size_t total = static_cast<size_t>(CE_MAP_PREVIEW_GRID) * static_cast<size_t>(CE_MAP_PREVIEW_GRID);
    int16_t *grid = static_cast<int16_t *>(malloc(total * sizeof(int16_t)));
    if (!grid) return;

    const uint8_t *src = buf + hfdtOff;
    int16_t minV = 32767;
    int16_t maxV = -32768;
    for (int y = 0; y < CE_MAP_PREVIEW_GRID; ++y) {
        const int ty = y >> 3;
        const int sy = y & 7;
        for (int x = 0; x < CE_MAP_PREVIEW_GRID; ++x) {
            const int tx = x >> 3;
            const int sx = x & 7;
            const size_t idx = (static_cast<size_t>((tx * 64 + ty) * 9 + sy) * 9u) + static_cast<size_t>(sx);
            const int16_t v = ReadI16LE(src + idx * 2u);
            grid[static_cast<size_t>(y) * CE_MAP_PREVIEW_GRID + static_cast<size_t>(x)] = v;
            if (v < minV) minV = v;
            if (v > maxV) maxV = v;
        }
    }

    if (out->heights) free(out->heights);
    out->heights = grid;
    out->hasTerrain = 1;
    const float hSpan = fabsf(static_cast<float>(maxV - minV) * out->heightScale);
    out->isFlat = (minV == maxV || hSpan < 0.05f) ? 1 : 0;
    // BEA Z grows downward: h > waterLevel is underwater. On flat ocean platform maps
    // (853, 857, 859, 865, 866), raw=0, h=0, waterLevel=-10.0 -> 0 > -10.0 (ocean).
    // On flat land city maps (856), raw=0, h=0, waterLevel=0.0 -> 0 <= 0.0 (flat land).
    const float sampleH = static_cast<float>(minV) * out->heightScale;
    out->isOceanFlat = (out->isFlat && (sampleH > out->waterLevel + 0.01f)) ? 1 : 0;
}

void ParseENGNChunk(const uint8_t *buf, size_t start, size_t end, CeMapPreviewData *out) {
    if (start + 4u > end) return;
    const uint32_t nmaptex = ReadU32LE(buf + start);
    if (nmaptex > 64u) return;
    size_t pos = start + 4u;
    for (uint32_t i = 0; i < nmaptex; ++i) {
        if (pos + 8u > end) return;
        const uint32_t sz = ReadU32LE(buf + pos + 4u);
        pos += 8u;
        if (sz > end - pos) return;
        pos += sz;
    }
    while (pos + 8u <= end) {
        const uint8_t *hdr = buf + pos;
        const uint32_t sz = ReadU32LE(hdr + 4u);
        pos += 8u;
        if (sz > end - pos) break;
        if (TagEq(hdr, "MAP!") && sz >= 4u) {
            size_t mpos = pos + 4u; // int32 mapNumber
            const size_t mend = pos + sz;
            while (mpos + 8u <= mend) {
                const uint8_t *mhdr = buf + mpos;
                const uint32_t msz = ReadU32LE(mhdr + 4u);
                mpos += 8u;
                if (msz > mend - mpos) break;
                if (TagEq(mhdr, "HFLD")) {
                    ParseHFLDChunk(buf, mpos, mpos + msz, out);
                } else if (TagEq(mhdr, "MMAP") && msz >= kLightmapBytes) {
                    // The final 512x512 bytes of MMAP store the precomputed surface lightmap.
                    uint8_t *lm = static_cast<uint8_t *>(malloc(kLightmapBytes));
                    if (lm) {
                        memcpy(lm, buf + mpos + msz - kLightmapBytes, kLightmapBytes);
                        if (out->lightmap) free(out->lightmap);
                        out->lightmap = lm;
                        out->hasLightmap = 1;
                    }
                }
                mpos += msz;
            }
        }
        pos += sz;
    }
}

void ParseWRESChunk(const uint8_t *buf, size_t start, size_t end, CeMapPreviewData *out) {
    size_t pos = start;
    while (pos + 8u <= end) {
        const uint8_t *hdr = buf + pos;
        const uint32_t sz = ReadU32LE(hdr + 4u);
        pos += 8u;
        if (sz > end - pos) break;
        if (TagEq(hdr, "WRLD")) {
            size_t wpos = pos;
            const size_t wend = pos + sz;
            while (wpos + 8u <= wend) {
                const uint8_t *whdr = buf + wpos;
                const uint32_t wsz = ReadU32LE(whdr + 4u);
                wpos += 8u;
                if (wsz > wend - wpos) break;
                if (TagEq(whdr, "BSWD")) {
                    ParseWorldBodyChunk(buf, wpos, wpos + wsz, 1, out);
                } else if (TagEq(whdr, "RLWD")) {
                    ParseWorldBodyChunk(buf, wpos, wpos + wsz, 0, out);
                }
                wpos += wsz;
            }
        }
        pos += sz;
    }
}

int DecompressAyaBlocks(const uint8_t *ayaBytes, size_t ayaLen, uint8_t **outBuf, size_t *outLen) {
    *outBuf = NULL;
    *outLen = 0;
    if (!ayaBytes || ayaLen < 8u) return 0;

    uint8_t *blockScratch = static_cast<uint8_t *>(malloc(kMaxBlockOutBytes));
    if (!blockScratch) return 0;

    size_t cap = 4u * 1024u * 1024u;
    uint8_t *raw = static_cast<uint8_t *>(malloc(cap));
    if (!raw) {
        free(blockScratch);
        return 0;
    }
    size_t used = 0;
    size_t off = 0;
    int blocks = 0;
    int ok = 1;

    while (off + 4u <= ayaLen) {
        const uint32_t packedLen = ReadU32LE(ayaBytes + off);
        off += 4u;
        if (packedLen == 0u) break;
        if (packedLen > ayaLen - off || blocks >= kMaxZlibBlocks) {
            ok = 0;
            break;
        }
        unsigned long destLen = static_cast<unsigned long>(kMaxBlockOutBytes);
        const int zr = uncompress(blockScratch, &destLen,
                                  ayaBytes + off, static_cast<unsigned long>(packedLen));
        if (zr != Z_OK || destLen == 0u || destLen > kMaxBlockOutBytes) {
            ok = 0;
            break;
        }
        off += packedLen;
        ++blocks;
        if (used + static_cast<size_t>(destLen) > kMaxRawAyaBytes) {
            ok = 0;
            break;
        }
        if (used + static_cast<size_t>(destLen) > cap) {
            size_t newCap = cap * 2u;
            while (newCap < used + static_cast<size_t>(destLen)) newCap *= 2u;
            if (newCap > kMaxRawAyaBytes) newCap = kMaxRawAyaBytes;
            uint8_t *grown = static_cast<uint8_t *>(realloc(raw, newCap));
            if (!grown) {
                ok = 0;
                break;
            }
            raw = grown;
            cap = newCap;
        }
        memcpy(raw + used, blockScratch, static_cast<size_t>(destLen));
        used += static_cast<size_t>(destLen);
    }

    free(blockScratch);
    if (!ok || blocks == 0 || used < 16u) {
        free(raw);
        return 0;
    }
    *outBuf = raw;
    *outLen = used;
    return 1;
}

// ---------------------------------------------------------------------------
// 2D pixel helpers for rasterizing tactical overlays and fallback text
// ---------------------------------------------------------------------------
void PutPixelBlend(uint32_t *buf, int w, int h, int x, int y, uint32_t argb, float alpha) {
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    buf[y * w + x] = MixARGB(buf[y * w + x], argb, alpha);
}

void DrawRectFill(uint32_t *buf, int w, int h, int x0, int y0, int x1, int y1, uint32_t col, float alpha) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            buf[y * w + x] = (alpha >= 0.999f) ? col : MixARGB(buf[y * w + x], col, alpha);
        }
    }
}

void DrawDisc(uint32_t *buf, int w, int h, int cx, int cy, int r, uint32_t fillCol, uint32_t rimCol) {
    const int rOut = r + 1;
    for (int dy = -rOut; dy <= rOut; ++dy) {
        for (int dx = -rOut; dx <= rOut; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 <= r * r) {
                PutPixelBlend(buf, w, h, cx + dx, cy + dy, fillCol, 1.0f);
            } else if (d2 <= rOut * rOut) {
                PutPixelBlend(buf, w, h, cx + dx, cy + dy, rimCol, 0.92f);
            }
        }
    }
}

void DrawTacticalFrame(uint32_t *buf, int w, int h, uint32_t cornerCol) {
    if (!buf || w < 4 || h < 4) return;
    // Subtle 4x4 tactical HUD gridlines inside the inner frame.
    const uint32_t gridCol = 0xff78c8e6u;
    for (int i = 1; i < 4; ++i) {
        const int gx = (w * i) / 4;
        for (int y = 2; y < h - 2; ++y) {
            if ((y & 1) == 0) PutPixelBlend(buf, w, h, gx, y, gridCol, 0.14f);
        }
    }
    for (int j = 1; j < 4; ++j) {
        const int gy = (h * j) / 4;
        for (int x = 2; x < w - 2; ++x) {
            if ((x & 1) == 0) PutPixelBlend(buf, w, h, x, gy, gridCol, 0.14f);
        }
    }

    // Crisp outer dark border + subtle inner highlight.
    const uint32_t darkEdge = 0xff0a1320u;
    const uint32_t midEdge  = 0xff466480u;
    for (int x = 0; x < w; ++x) {
        buf[0 * w + x] = darkEdge;
        buf[(h - 1) * w + x] = darkEdge;
        if (x > 0 && x < w - 1) {
            buf[1 * w + x] = MixARGB(buf[1 * w + x], midEdge, 0.55f);
            buf[(h - 2) * w + x] = MixARGB(buf[(h - 2) * w + x], midEdge, 0.55f);
        }
    }
    for (int y = 0; y < h; ++y) {
        buf[y * w + 0] = darkEdge;
        buf[y * w + (w - 1)] = darkEdge;
        if (y > 0 && y < h - 1) {
            buf[y * w + 1] = MixARGB(buf[y * w + 1], midEdge, 0.55f);
            buf[y * w + (w - 2)] = MixARGB(buf[y * w + (w - 2)], midEdge, 0.55f);
        }
    }

    // Corner tactical L-brackets (7px arms).
    const int arm = (w < 64 || h < 48) ? 4 : 7;
    for (int i = 0; i < arm; ++i) {
        if (1 + i < w - 1) {
            buf[1 * w + (1 + i)] = cornerCol;
            buf[(h - 2) * w + (1 + i)] = cornerCol;
            buf[1 * w + (w - 2 - i)] = cornerCol;
            buf[(h - 2) * w + (w - 2 - i)] = cornerCol;
        }
        if (1 + i < h - 1) {
            buf[(1 + i) * w + 1] = cornerCol;
            buf[(1 + i) * w + (w - 2)] = cornerCol;
            buf[(h - 2 - i) * w + 1] = cornerCol;
            buf[(h - 2 - i) * w + (w - 2)] = cornerCol;
        }
    }
}

// Compact 5x7 bitmap glyphs for the uppercase fallback label ("MAP PREVIEW UNAVAILABLE").
void DrawTinyChar5x7(uint32_t *buf, int w, int h, int x0, int y0, char ch, uint32_t col) {
    static const struct { char c; uint8_t r[7]; } kGlyphs[] = {
        { 'A', { 0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11 } },
        { 'B', { 0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e } },
        { 'E', { 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f } },
        { 'I', { 0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e } },
        { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f } },
        { 'M', { 0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11 } },
        { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
        { 'P', { 0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10 } },
        { 'R', { 0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11 } },
        { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e } },
        { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04 } },
        { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x1b, 0x11 } },
        { '0', { 0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e } },
        { '1', { 0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e } },
        { '2', { 0x0e, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1f } },
        { '3', { 0x1e, 0x01, 0x01, 0x0e, 0x01, 0x01, 0x1e } },
        { '4', { 0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02 } },
        { '5', { 0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e } },
        { '6', { 0x0e, 0x10, 0x1e, 0x11, 0x11, 0x11, 0x0e } },
        { '7', { 0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
        { '8', { 0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e } },
        { '9', { 0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c } },
        { ' ', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } }
    };
    const int n = static_cast<int>(sizeof(kGlyphs) / sizeof(kGlyphs[0]));
    const uint8_t *rows = NULL;
    for (int i = 0; i < n; ++i) {
        if (kGlyphs[i].c == ch) { rows = kGlyphs[i].r; break; }
    }
    if (!rows) return;
    for (int ry = 0; ry < 7; ++ry) {
        for (int rx = 0; rx < 5; ++rx) {
            if (rows[ry] & (1u << (4 - rx))) {
                PutPixelBlend(buf, w, h, x0 + rx + 1, y0 + ry + 1, 0xff060a12u, 0.85f);
                PutPixelBlend(buf, w, h, x0 + rx, y0 + ry, col, 1.0f);
            }
        }
    }
}

void DrawTinyCenteredString(uint32_t *buf, int w, int h, int y0, const char *str, uint32_t col) {
    const int len = static_cast<int>(strlen(str));
    const int totalW = len * 6 - 1;
    int x = (w - totalW) / 2;
    for (int i = 0; i < len; ++i) {
        DrawTinyChar5x7(buf, w, h, x, y0, str[i], col);
        x += 6;
    }
}

inline float SanitizeScaleF(float v) {
    return (isfinite(v) && fabsf(v) <= 1e6f) ? v : 0.f;
}

inline float SampleHeightGrid(const CeMapPreviewData *d, int gx, int gy, float hScale) {
    if (gx < 0) gx = 0;
    if (gx >= CE_MAP_PREVIEW_GRID) gx = CE_MAP_PREVIEW_GRID - 1;
    if (gy < 0) gy = 0;
    if (gy >= CE_MAP_PREVIEW_GRID) gy = CE_MAP_PREVIEW_GRID - 1;
    return static_cast<float>(d->heights[gy * CE_MAP_PREVIEW_GRID + gx]) * hScale;
}

inline uint8_t SampleLightmapGrid(const CeMapPreviewData *d, int gx, int gy) {
    if (!d->lightmap) return 180u;
    if (gx < 0) gx = 0;
    if (gx >= CE_MAP_PREVIEW_GRID) gx = CE_MAP_PREVIEW_GRID - 1;
    if (gy < 0) gy = 0;
    if (gy >= CE_MAP_PREVIEW_GRID) gy = CE_MAP_PREVIEW_GRID - 1;
    return d->lightmap[gy * CE_MAP_PREVIEW_GRID + gx];
}

// ---------------------------------------------------------------------------
// D3D9 LRU Texture Cache (runtime game builds only)
// ---------------------------------------------------------------------------
#if defined(CE_VERSION) && !defined(CE_MAP_PREVIEW_HOST_TEST)

struct PreviewCacheSlot {
    int level;
    int occupied;
    int isFallback;
    uint64_t lastUse;
    IDirect3DTexture9 *tex;
};

struct PreviewVertex {
    float x, y, z, rhw;
    float u, v;
};

PreviewCacheSlot sCache[CE_MAP_PREVIEW_CACHE_SLOTS];
IDirect3DDevice9 *sCacheDevice = NULL;
uint64_t sCacheGen = 0;
uint64_t sUseClock = 0;

uint64_t CurrentDeviceGeneration() {
    return PortCeD3dDeviceGeneration ? PortCeD3dDeviceGeneration() : 0u;
}

void ReleaseAllCacheTextures() {
    for (int i = 0; i < CE_MAP_PREVIEW_CACHE_SLOTS; ++i) {
        if (sCache[i].tex) {
            sCache[i].tex->Release();
            sCache[i].tex = NULL;
        }
        sCache[i].occupied = 0;
        sCache[i].isFallback = 0;
        sCache[i].level = -1;
        sCache[i].lastUse = 0;
    }
    sCacheDevice = NULL;
    sCacheGen = 0;
}

void SyncCacheDevice(IDirect3DDevice9 *device) {
    const uint64_t gen = CurrentDeviceGeneration();
    if (sCacheDevice != device || sCacheGen != gen) {
        ReleaseAllCacheTextures();
        sCacheDevice = device;
        sCacheGen = gen;
    }
}

IDirect3DTexture9 *UploadPreviewTexture(IDirect3DDevice9 *device, const uint32_t *pixels) {
    if (!device || !pixels) return NULL;
    IDirect3DTexture9 *tex = NULL;
    if (FAILED(device->CreateTexture(CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H, 1, 0,
                                     D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL)) || !tex) {
        if (tex) tex->Release();
        return NULL;
    }
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    if (SUCCEEDED(tex->LockRect(0, &lr, NULL, 0))) {
        unsigned char *dst = static_cast<unsigned char *>(lr.pBits);
        for (int y = 0; y < CE_MAP_PREVIEW_H; ++y) {
            memcpy(dst + y * lr.Pitch,
                   pixels + static_cast<size_t>(y) * CE_MAP_PREVIEW_W,
                   static_cast<size_t>(CE_MAP_PREVIEW_W) * sizeof(uint32_t));
        }
        tex->UnlockRect(0);
        return tex;
    }
    tex->Release();
    return NULL;
}

IDirect3DTexture9 *GetOrBuildPreviewTexture(IDirect3DDevice9 *device, int level) {
    if (!device) return NULL;
    SyncCacheDevice(device);
    ++sUseClock;

    for (int i = 0; i < CE_MAP_PREVIEW_CACHE_SLOTS; ++i) {
        if (sCache[i].occupied && sCache[i].level == level) {
            sCache[i].lastUse = sUseClock;
            return sCache[i].tex;
        }
    }

    // Choose empty or least-recently-used slot.
    int victim = 0;
    uint64_t oldest = ~static_cast<uint64_t>(0);
    for (int i = 0; i < CE_MAP_PREVIEW_CACHE_SLOTS; ++i) {
        if (!sCache[i].occupied) {
            victim = i;
            break;
        }
        if (sCache[i].lastUse < oldest) {
            oldest = sCache[i].lastUse;
            victim = i;
        }
    }
    uint32_t *pixels = static_cast<uint32_t *>(
        malloc(static_cast<size_t>(CE_MAP_PREVIEW_W) * static_cast<size_t>(CE_MAP_PREVIEW_H) * sizeof(uint32_t)));
    if (!pixels) return NULL;

    if (sCache[victim].tex) {
        sCache[victim].tex->Release();
        sCache[victim].tex = NULL;
    }

    int isFallback = 1;
    if (level >= 0 && level <= 999) {
        char relPath[96];
        snprintf(relPath, sizeof(relPath), "data/resources/%03d_res_PC.aya", level);
        CeMapPreviewData data;
        CeMapPreviewDataInit(&data);
        if (CeMapPreviewLoadFromFile(relPath, level, &data)) {
            CeMapPreviewRasterize(&data, pixels, CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
            isFallback = 0;
        }
        CeMapPreviewDataFree(&data);
    }
    if (isFallback) {
        CeMapPreviewRasterizeFallback(level, pixels, CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
    }

    IDirect3DTexture9 *tex = UploadPreviewTexture(device, pixels);
    free(pixels);

    // Record slot even if GPU upload failed so we do not re-inflate the archive every frame;
    // any device generation change clears the cache and retries cleanly.
    sCache[victim].level = level;
    sCache[victim].occupied = 1;
    sCache[victim].isFallback = isFallback;
    sCache[victim].lastUse = sUseClock;
    sCache[victim].tex = tex;
    return tex;
}

void DrawPreviewFallbackBox(float x0v, float y0v, float x1v, float y1v) {
    if (x1v <= x0v || y1v <= y0v) return;
    FRONTEND.DrawPanel(x0v, y0v, x1v, y1v, 0.55f, 0xe808111eu);
    FRONTEND.DrawBox(x0v, y0v, x1v, y1v, 0x90809cb8u, 2.f, 0.50f);

    CDXBitmapFont *font = PLATFORM.Font(FONT_SMALL);
    if (!font) return;
    LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    RENDERINFO.SetFogEnabled(false);
    RENDERINFO.SetUnknown2ed(false);
    RENDERINFO.STS(0, TSS_ADDRESSU, TADDRESS_CLAMP);
    RENDERINFO.STS(0, TSS_ADDRESSV, TADDRESS_CLAMP);
    LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    LT.STS(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
    LT.SRS(D3DRS_ALPHAREF, 8);
    LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
    LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
    LT.SRS(D3DRS_ZENABLE, FALSE);
    RENDERINFO.Apply();

    static const char kMsg[] = "Preview unavailable";
    WCHAR wbuf[32];
    int n = 0;
    for (; kMsg[n] && n < 31; ++n) wbuf[n] = static_cast<WCHAR>(kMsg[n]);
    wbuf[n] = 0;

    SIZE sz = { 0, 0 };
    font->GetTextExtent(wbuf, &sz);
    const float boxW = x1v - x0v;
    const float boxH = y1v - y0v;
    const float availW = (boxW > 14.f) ? (boxW - 14.f) : boxW;
    float scale = 1.f;
    if (sz.cx > 0 && static_cast<float>(sz.cx) > availW) {
        scale = availW / static_cast<float>(sz.cx);
        if (scale < 0.55f) scale = 0.55f;
    }
    const float drawW = static_cast<float>(sz.cx) * scale;
    const float fh = static_cast<float>(font->GetHeight());
    const float tx = x0v + (boxW - drawW) * 0.5f;
    const float ty = y0v + (boxH - fh) * 0.5f;
    font->DrawTextWithShadow(tx, ty, 0xffd8c490u, wbuf, 0, 0, scale, 1.f);
}

void DrawPreviewQuad(IDirect3DDevice9 *device, IDirect3DTexture9 *tex,
                     float x0v, float y0v, float x1v, float y1v) {
    if (!device || !tex || x1v <= x0v || y1v <= y0v) return;
    // Draw a subtle dark radar backdrop across the full slot, then letterbox the 1:1 square
    // heightfield preview centered inside it so circular terrain & spawn blips never stretch.
    FRONTEND.DrawPanel(x0v, y0v, x1v, y1v, 0.55f, 0xe808111eu);
    FRONTEND.DrawBox(x0v, y0v, x1v, y1v, 0x90809cb8u, 2.f, 0.50f);

    const float slotW = x1v - x0v;
    const float slotH = y1v - y0v;
    const float side = (slotW < slotH) ? slotW : slotH;
    const float qx0v = x0v + (slotW - side) * 0.5f;
    const float qy0v = y0v + (slotH - side) * 0.5f;
    const float qx1v = qx0v + side;
    const float qy1v = qy0v + side;

    D3DVIEWPORT9 vp;
    if (FAILED(device->GetViewport(&vp))) return;
    float sx = vp.Width / 640.f;
    float sy = vp.Height / 480.f;
    float left = static_cast<float>(vp.X);
    float up = static_cast<float>(vp.Y);
    if (PortWideActive()) {
        sx = sy = PortUiScale();
        left = PortUiLeft();
        up = PortUiTop();
    }
    const float x0 = left + qx0v * sx - 0.5f;
    const float x1 = left + qx1v * sx - 0.5f;
    const float y0 = up + qy0v * sy - 0.5f;
    const float y1 = up + qy1v * sy - 0.5f;

    IDirect3DStateBlock9 *sb = NULL;
    if (SUCCEEDED(device->CreateStateBlock(D3DSBT_ALL, &sb)) && sb) {
        if (FAILED(sb->Capture())) {
            sb->Release();
            sb = NULL;
        }
    }

    device->SetVertexShader(NULL);
    device->SetPixelShader(NULL);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    const PreviewVertex quad[4] = {
        { x0, y0, 0.f, 1.f, 0.f, 0.f },
        { x1, y0, 0.f, 1.f, 1.f, 0.f },
        { x0, y1, 0.f, 1.f, 0.f, 1.f },
        { x1, y1, 0.f, 1.f, 1.f, 1.f }
    };
    device->SetTexture(0, tex);
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(PreviewVertex));

    if (sb) {
        sb->Apply();
        sb->Release();
        LT.InvalidateAllStates();
        RENDERINFO.mFVFChanged = true;
        LT.D3D_SetTexture(0, NULL);
    } else {
        // Fallback manual restore if CreateStateBlock failed.
        LT.InvalidateAllStates();
        RENDERINFO.mFVFChanged = true;
        LT.D3D_SetTexture(0, NULL);
        LT.SetModulate(0);
        LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        LT.SSS_NoCache(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        LT.SSS_NoCache(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        LT.SSS_NoCache(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        LT.SRS(D3DRS_ZENABLE, TRUE);
        LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
        LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
        LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
    }
}

#endif // CE_VERSION && !CE_MAP_PREVIEW_HOST_TEST

} // namespace

extern "C" {

void CeMapPreviewDataInit(CeMapPreviewData *data) {
    if (!data) return;
    memset(data, 0, sizeof(*data));
    data->gridW = CE_MAP_PREVIEW_GRID;
    data->gridH = CE_MAP_PREVIEW_GRID;
}

void CeMapPreviewDataFree(CeMapPreviewData *data) {
    if (!data) return;
    if (data->heights) {
        free(data->heights);
        data->heights = NULL;
    }
    if (data->lightmap) {
        free(data->lightmap);
        data->lightmap = NULL;
    }
    data->hasTerrain = 0;
    data->hasLightmap = 0;
    data->spawnCount = 0;
    data->markerCount = 0;
}

int CeMapPreviewParseAyaBuffer(const uint8_t *ayaBytes, size_t ayaLen, int level, CeMapPreviewData *out) {
    if (!out) return 0;
    CeMapPreviewDataFree(out);
    CeMapPreviewDataInit(out);
    out->level = level;
    if (!ayaBytes || ayaLen < 8u || ayaLen > kMaxAyaFileBytes) return 0;

    uint8_t *raw = NULL;
    size_t rawLen = 0;
    if (!DecompressAyaBlocks(ayaBytes, ayaLen, &raw, &rawLen)) return 0;

    size_t pos = 0;
    while (pos + 8u <= rawLen) {
        const uint8_t *hdr = raw + pos;
        const uint32_t sz = ReadU32LE(hdr + 4u);
        pos += 8u;
        if (sz > rawLen - pos) break;
        if (TagEq(hdr, "ERES")) {
            size_t epos = pos;
            const size_t eend = pos + sz;
            while (epos + 8u <= eend) {
                const uint8_t *ehdr = raw + epos;
                const uint32_t esz = ReadU32LE(ehdr + 4u);
                epos += 8u;
                if (esz > eend - epos) break;
                if (TagEq(ehdr, "ENGN")) {
                    ParseENGNChunk(raw, epos, epos + esz, out);
                }
                epos += esz;
            }
        } else if (TagEq(hdr, "WRES")) {
            ParseWRESChunk(raw, pos, pos + sz, out);
        }
        pos += sz;
    }

    free(raw);
    if (!out->hasTerrain) {
        CeMapPreviewDataFree(out);
        return 0;
    }
    return 1;
}

int CeMapPreviewLoadFromFile(const char *path, int level, CeMapPreviewData *out) {
    if (!out) return 0;
    CeMapPreviewDataFree(out);
    CeMapPreviewDataInit(out);
    out->level = level;
    if (!path || !path[0]) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    long szLong = ftell(f);
    if (szLong <= 0 || static_cast<size_t>(szLong) > kMaxAyaFileBytes) {
        fclose(f);
        return 0;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return 0;
    }
    const size_t fsz = static_cast<size_t>(szLong);
    uint8_t *buf = static_cast<uint8_t *>(malloc(fsz));
    if (!buf) {
        fclose(f);
        return 0;
    }
    const size_t got = fread(buf, 1, fsz, f);
    fclose(f);
    if (got != fsz) {
        free(buf);
        return 0;
    }
    const int ok = CeMapPreviewParseAyaBuffer(buf, fsz, level, out);
    free(buf);
    return ok;
}

void CeMapPreviewRasterizeFallback(int level, uint32_t *argbOut, int w, int h) {
    if (!argbOut || w <= 0 || h <= 0) return;
    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float maxR = sqrtf(cx * cx + cy * cy);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx = static_cast<float>(x) - cx;
            const float dy = static_cast<float>(y) - cy;
            const float r = sqrtf(dx * dx + dy * dy);
            const float t = ClampF(r / (maxR > 1.f ? maxR : 1.f), 0.f, 1.f);
            uint32_t col = MixARGB(0xff142538u, 0xff09111cu, t);
            // Subtle radar rings and diagonal hatch ticks.
            const float rNorm = r / (h * 0.22f);
            const float frac = rNorm - floorf(rNorm);
            if (r > 8.f && (frac < 0.05f || frac > 0.95f)) {
                col = MixARGB(col, 0xff4ea4c8u, 0.22f);
            }
            if ((x % 16 == 0) || (y % 16 == 0)) {
                col = MixARGB(col, 0xff5a8eb0u, 0.16f);
            }
            argbOut[y * w + x] = col;
        }
    }
    // Center crosshair.
    const int ix = w / 2;
    const int iy = h / 2;
    for (int x = 10; x < w - 10; ++x) {
        if (abs(x - ix) > 4) PutPixelBlend(argbOut, w, h, x, iy, 0xff66ccffu, 0.22f);
    }
    for (int y = 10; y < h - 10; ++y) {
        if (abs(y - iy) > 4) PutPixelBlend(argbOut, w, h, ix, y, 0xff66ccffu, 0.22f);
    }
    if (w >= 96 && h >= 56) {
        DrawTinyCenteredString(argbOut, w, h, h / 2 - 9, "MAP PREVIEW", 0xff8ec8e8u);
        DrawTinyCenteredString(argbOut, w, h, h / 2 + 2, "UNAVAILABLE", 0xffd8c490u);
    }
    (void)level;
    DrawTacticalFrame(argbOut, w, h, 0xffd0a850u);
}

void CeMapPreviewRasterize(const CeMapPreviewData *data, uint32_t *argbOut, int w, int h) {
    if (!argbOut || w <= 0 || h <= 0) return;
    if (!data || !data->hasTerrain || !data->heights) {
        CeMapPreviewRasterizeFallback(data ? data->level : -1, argbOut, w, h);
        return;
    }

    // Scan elevation bounds (BEA Z grows downward: smaller Z = higher land).
    const float hScale = SanitizeScaleF(data->heightScale);
    const float water = SanitizeScaleF(data->waterLevel);
    float loZ = 1e30f;
    float hiZ = -1e30f;
    if (!data->isFlat) {
        for (int gy = 0; gy < CE_MAP_PREVIEW_GRID; gy += 2) {
            for (int gx = 0; gx < CE_MAP_PREVIEW_GRID; gx += 2) {
                const float z = SampleHeightGrid(data, gx, gy, hScale);
                if (z < loZ) loZ = z;
                if (z > hiZ) hiZ = z;
            }
        }
    } else {
        loZ = 0.f;
        hiZ = 0.f;
    }

    const float toLand = (water > loZ + 0.05f) ? (water - loZ) : 1.f;
    const float toSea  = (hiZ > water + 0.05f) ? (hiZ - water) : 1.f;

    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float maxR = sqrtf(cx * cx + cy * cy);

    // 1. Base terrain / bathymetry / flat-ocean / flat-city lightmap pass.
    for (int py = 0; py < h; ++py) {
        const float v = (static_cast<float>(py) + 0.5f) / static_cast<float>(h);
        const int gy = static_cast<int>(ClampF(v * 511.f, 0.f, 511.f));
        for (int px = 0; px < w; ++px) {
            const float u = (static_cast<float>(px) + 0.5f) / static_cast<float>(w);
            const int gx = static_cast<int>(ClampF(u * 511.f, 0.f, 511.f));

            uint32_t col = 0xff102c48u;
            if (data->isOceanFlat) {
                // Open-ocean fortress/carrier map (e.g. 853, 857, 859, 865, 866).
                const float dx = static_cast<float>(px) - cx;
                const float dy = static_cast<float>(py) - cy;
                const float r = sqrtf(dx * dx + dy * dy);
                const float vig = ClampF(r / (maxR > 1.f ? maxR : 1.f), 0.f, 1.f);
                col = MixARGB(0xff144b78u, 0xff09213cu, vig);
                // Subtle ocean sonar contour rings.
                const float ring = r / (h * 0.24f);
                const float rf = ring - floorf(ring);
                if (r > 6.f && (rf < 0.045f || rf > 0.955f)) {
                    col = MixARGB(col, 0xff5ab4dcu, 0.16f);
                }
            } else if (data->isFlat) {
                // Flat land / city map (e.g. 856 Building Defence): 3x3 smoothed MMAP lightmap
                // reveals clean urban blocks and streets without high-frequency speckle.
                float lmSum = 0.f;
                for (int dy = -2; dy <= 2; dy += 2) {
                    for (int dx = -2; dx <= 2; dx += 2) {
                        lmSum += static_cast<float>(SampleLightmapGrid(data, gx + dx, gy + dy));
                    }
                }
                const float lm = (lmSum / 9.f) / 255.f;
                col = MixARGB(0xff384840u, 0xff8fa48au, ClampF((lm - 0.15f) * 1.35f, 0.f, 1.f));
            } else {
                // Box-sampled height for crisp anti-aliased coastlines + central-difference NW relief shading.
                const float hC = 0.25f * (SampleHeightGrid(data, gx, gy, hScale) +
                                          SampleHeightGrid(data, gx + 1, gy, hScale) +
                                          SampleHeightGrid(data, gx, gy + 1, hScale) +
                                          SampleHeightGrid(data, gx + 1, gy + 1, hScale));
                const float hW = SampleHeightGrid(data, gx - 2, gy, hScale);
                const float hE = SampleHeightGrid(data, gx + 2, gy, hScale);
                const float hN = SampleHeightGrid(data, gx, gy - 2, hScale);
                const float hS = SampleHeightGrid(data, gx, gy + 2, hScale);

                if (hC > water) {
                    // Ocean bathymetry: coastal shelf teal -> mid ocean -> deep abyssal navy.
                    const float depthT = ClampF((hC - water) / toSea, 0.f, 1.f);
                    if (depthT < 0.30f) {
                        col = MixARGB(0xff1c6c94u, 0xff10406au, depthT / 0.30f);
                    } else {
                        col = MixARGB(0xff10406au, 0xff081c36u, (depthT - 0.30f) / 0.70f);
                    }
                    // Shoreline shallow glow right beside land.
                    if (hW <= water || hE <= water || hN <= water || hS <= water) {
                        col = MixARGB(col, 0xff70cce0u, 0.50f);
                    }
                } else {
                    // Sunlit land relief (ce_cmdmap.cpp convention: smaller Z rises toward NW sun).
                    const float elevT = ClampF((water - hC) / toLand, 0.f, 1.f);
                    const float slope = ((hE - hW) + (hS - hN)) * 0.5f;
                    const float light = ClampF(0.92f + (slope / (toLand * 0.14f + 0.01f)), 0.52f, 1.34f);

                    if (elevT < 0.14f) {
                        col = MixARGB(0xff72865cu, 0xff547c4cu, elevT / 0.14f);
                    } else if (elevT < 0.48f) {
                        col = MixARGB(0xff547c4cu, 0xff808452u, (elevT - 0.14f) / 0.34f);
                    } else if (elevT < 0.78f) {
                        col = MixARGB(0xff808452u, 0xff9e8864u, (elevT - 0.48f) / 0.30f);
                    } else {
                        col = MixARGB(0xff9e8864u, 0xffc6beb0u, (elevT - 0.78f) / 0.22f);
                    }

                    float lmBoost = 1.0f;
                    if (data->hasLightmap) {
                        const float lm = static_cast<float>(SampleLightmapGrid(data, gx, gy)) / 255.f;
                        lmBoost = 0.84f + 0.30f * lm;
                    }
                    col = ScaleRGB(col, light * lmBoost);

                    // Bright tactical shoreline contour when bordering water.
                    if (hW > water || hE > water || hN > water || hS > water) {
                        col = MixARGB(col, 0xff98e6f0u, 0.65f);
                    }
                }
            }
            argbOut[py * w + px] = col;
        }
    }

    // 2. Render BSWD platforms / structures first (especially vital on open-ocean platform maps).
    for (int i = 0; i < data->markerCount; ++i) {
        const CeMapPreviewMarker &mk = data->markers[i];
        const int mx = static_cast<int>(ClampF((mk.x / 511.f) * static_cast<float>(w - 4) + 2.f, 2.f, static_cast<float>(w - 3)));
        const int my = static_cast<int>(ClampF((mk.y / 511.f) * static_cast<float>(h - 4) + 2.f, 2.f, static_cast<float>(h - 3)));

        if (data->isOceanFlat) {
            if (mk.isBase) {
                // Large steel ocean platform / fortress deck pad with crisp shoreline rim.
                DrawRectFill(argbOut, w, h, mx - 4, my - 3, mx + 5, my + 4, 0xff1c4d70u, 0.75f);
                DrawRectFill(argbOut, w, h, mx - 3, my - 2, mx + 4, my + 3, 0xff7e92a4u, 0.92f);
                DrawRectFill(argbOut, w, h, mx - 2, my - 1, mx + 3, my + 2, 0xffa8bac8u, 0.85f);
            } else {
                const uint32_t col = (mk.team == 0u) ? 0xff46b8e0u
                                   : (mk.team == 1u ? 0xffe87448u : 0xffcfd8dcu);
                DrawRectFill(argbOut, w, h, mx - 2, my - 2, mx + 3, my + 3, 0xff0c1824u, 0.75f);
                DrawRectFill(argbOut, w, h, mx - 1, my - 1, mx + 2, my + 2, col, 0.92f);
            }
        } else if (data->isFlat) {
            // Flat city map (856): highlight defendable buildings & walls clearly.
            const uint32_t col = (mk.team == 0u) ? 0xff62d0f2u
                               : (mk.team == 1u ? 0xfff07a4cu : 0xffd2cab4u);
            const int r = (mk.kind == 0u) ? 2 : 1;
            DrawRectFill(argbOut, w, h, mx - r, my - r, mx + r + 1, my + r + 1, 0xff161e24u, 0.70f);
            DrawRectFill(argbOut, w, h, mx - r + 1, my - r + 1, mx + r, my + r, col, 0.92f);
        } else if (mk.kind == 0u || mk.kind == 1u) {
            // Normal terrain map: subtle building/base footprints.
            const uint32_t col = (mk.team == 0u) ? 0xff48b4dcu
                               : (mk.team == 1u ? 0xffe46c44u : 0xffd4ccb8u);
            DrawRectFill(argbOut, w, h, mx - 1, my - 1, mx + 2, my + 2, col, 0.60f);
        }
    }

    // 3. Render secondary spawn points first, then primary CStart player spawns on top.
    for (int pass = 0; pass < 2; ++pass) {
        const uint8_t wantKind = (pass == 0) ? 1u : 0u;
        for (int i = 0; i < data->spawnCount; ++i) {
            const CeMapPreviewSpawn &sp = data->spawns[i];
            if (sp.kind != wantKind) continue;
            const int sx = static_cast<int>(ClampF((sp.x / 511.f) * static_cast<float>(w - 8) + 4.f, 4.f, static_cast<float>(w - 5)));
            const int sy = static_cast<int>(ClampF((sp.y / 511.f) * static_cast<float>(h - 8) + 4.f, 4.f, static_cast<float>(h - 5)));
            const uint32_t col = (sp.team == 0u) ? 0xff38e8ffu
                               : (sp.team == 1u ? 0xffff7430u : 0xffffe060u);
            const int rad = (wantKind == 0u) ? 3 : 2;
            DrawDisc(argbOut, w, h, sx, sy, rad, col, 0xff08101cu);
        }
    }

    DrawTacticalFrame(argbOut, w, h, 0xff66ccffu);
}

#if defined(CE_VERSION) && !defined(CE_MAP_PREVIEW_HOST_TEST)

void PortCeMapPreviewDraw(int level, float x0, float y0, float x1, float y1) {
    if (x1 <= x0 || y1 <= y0) return;
    IDirect3DDevice9 *device = LT.GetDevice();
    if (!device) return;
    IDirect3DTexture9 *tex = GetOrBuildPreviewTexture(device, level);
    if (!tex) {
        DrawPreviewFallbackBox(x0, y0, x1, y1);
        return;
    }
    DrawPreviewQuad(device, tex, x0, y0, x1, y1);
}

void PortCeMapPreviewClear(void) {
    ReleaseAllCacheTextures();
}

#else

void PortCeMapPreviewDraw(int level, float x0, float y0, float x1, float y1) {
    (void)level; (void)x0; (void)y0; (void)x1; (void)y1;
}

void PortCeMapPreviewClear(void) {}

#endif

} // extern "C"
