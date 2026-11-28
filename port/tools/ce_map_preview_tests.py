#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Host ASan/UBSan test suite for port/game/ce_map_preview.{h,cpp}.

Verifies:
  1. Synthetic multi-block zlib AYA decoding (ERES->ENGN->MAP!->HFLD + MMAP + WRES->WRLD->BSWD/RLWD).
  2. Sunlit relief-shaded terrain rasterization, ocean bathymetry, shoreline highlights,
     and Forseti cyan / Muspell orange CStart spawn blips.
  3. Flat open-ocean platform maps (e.g. 853/857/859/865/866) and flat city ground maps (856).
  4. Missing / corrupt / truncated / malformed archive resilience and stylized fallback rendering.
  5. Real retail archives (850, 851, 853, 856, 857, 100, 901) whenever BEA_GAME_DIR is set.
  6. Zero-STL qcxx hygiene, D3D9 device-generation reset guards, and causal mutants.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PREVIEW_H = ROOT / "port/game/ce_map_preview.h"
PREVIEW_CPP = ROOT / "port/game/ce_map_preview.cpp"

DRIVER_CPP = r'''
#include "ce_map_preview.h"
#include <zlib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <set>
#include <string>
#include <vector>

static int gChecks = 0;
static int gFails = 0;

#define CHECK(cond, msg) do { \
    ++gChecks; \
    if (!(cond)) { \
        ++gFails; \
        std::fprintf(stderr, "FAIL [%d]: %s\n", __LINE__, msg); \
    } \
} while (0)

static void PushU8(std::vector<uint8_t> &b, uint8_t v) { b.push_back(v); }
static void PushU16(std::vector<uint8_t> &b, uint16_t v) {
    b.push_back(uint8_t(v & 0xffu));
    b.push_back(uint8_t((v >> 8) & 0xffu));
}
static void PushU32(std::vector<uint8_t> &b, uint32_t v) {
    b.push_back(uint8_t(v & 0xffu));
    b.push_back(uint8_t((v >> 8) & 0xffu));
    b.push_back(uint8_t((v >> 16) & 0xffu));
    b.push_back(uint8_t((v >> 24) & 0xffu));
}
static void PushI32(std::vector<uint8_t> &b, int32_t v) { PushU32(b, uint32_t(v)); }
static void PushF32(std::vector<uint8_t> &b, float f) {
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    PushU32(b, u);
}
static void PushCStr(std::vector<uint8_t> &b, const char *s) {
    while (*s) b.push_back(uint8_t(*s++));
    b.push_back(0);
}
static void PushLStrI8(std::vector<uint8_t> &b, const char *s) {
    uint8_t n = uint8_t(strlen(s));
    PushU8(b, n);
    for (uint8_t i = 0; i < n; ++i) b.push_back(uint8_t(s[i]));
}

static std::vector<uint8_t> MakeChunk(const char *tag4, const std::vector<uint8_t> &body) {
    std::vector<uint8_t> out;
    out.reserve(8 + body.size());
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(tag4[i]));
    PushU32(out, uint32_t(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

static std::vector<uint8_t> PackAyaBlocks(const std::vector<uint8_t> &raw, size_t blockSize) {
    std::vector<uint8_t> aya;
    size_t off = 0;
    while (off < raw.size()) {
        size_t chunk = raw.size() - off;
        if (chunk > blockSize) chunk = blockSize;
        uLongf destLen = compressBound(uLong(chunk));
        std::vector<uint8_t> comp(destLen);
        int r = compress(comp.data(), &destLen, raw.data() + off, uLong(chunk));
        if (r != Z_OK) return {};
        PushU32(aya, uint32_t(destLen));
        aya.insert(aya.end(), comp.begin(), comp.begin() + destLen);
        off += chunk;
    }
    return aya;
}

struct SynthThing {
    int32_t oid;
    float x, y;
    int32_t alleg;
};

static std::vector<uint8_t> MakeWorldBody(const std::vector<SynthThing> &things) {
    std::vector<uint8_t> w;
    PushU16(w, 50); // version
    PushI32(w, 3);  // hversion
    PushI32(w, 24); // payloadSize
    PushI32(w, 850);// worldId
    PushI32(w, 1);  // cfgCount
    PushLStrI8(w, "Standard");
    PushI32(w, 0); PushI32(w, 0); PushI32(w, 0);
    PushI32(w, 1);  // worldType
    PushI32(w, -1); // baseLevel
    PushI32(w, 0);  // scriptCount
    PushI32(w, 3);  // mapNumber
    PushI32(w, 0);  // namedMeshCount
    PushU16(w, uint16_t(things.size()));
    for (size_t i = 0; i < things.size(); ++i) {
        const SynthThing &t = things[i];
        PushI32(w, t.oid);
        PushF32(w, t.x); PushF32(w, t.y); PushF32(w, 0.f);
        PushF32(w, 0.f); PushF32(w, 0.f); PushF32(w, 0.f);
        PushI32(w, 0); PushI32(w, t.alleg); PushI32(w, -1);
        PushCStr(w, ""); PushCStr(w, ""); PushCStr(w, "");
        PushI32(w, 1); // active
        PushI32(w, 0); // attachScriptsToUnits
        if (t.oid == 15 || t.oid == 41) {
            PushI32(w, 0); PushI32(w, 0);
        }
        if (t.oid == 8 || t.oid == 25 || t.oid == 28 || t.oid == 35 || t.oid == 39) {
            PushLStrI8(w, "TestDef");
            PushI32(w, 0);
        }
    }
    return w;
}

static std::vector<uint8_t> BuildSynthAya(
    float hscale, float waterLevel,
    const std::vector<int16_t> &grid512,
    const std::vector<uint8_t> *lightmap512,
    const std::vector<SynthThing> &baseThings,
    const std::vector<SynthThing> &levelThings,
    size_t zlibBlockSize) {
    // CHFD (5084 bytes)
    std::vector<uint8_t> chfd(5084, 0);
    uint32_t u = 0;
    memcpy(&u, &hscale, 4);
    chfd[0x102c] = uint8_t(u & 0xffu); chfd[0x102d] = uint8_t((u >> 8) & 0xffu);
    chfd[0x102e] = uint8_t((u >> 16) & 0xffu); chfd[0x102f] = uint8_t((u >> 24) & 0xffu);
    memcpy(&u, &waterLevel, 4);
    chfd[0x1034] = uint8_t(u & 0xffu); chfd[0x1035] = uint8_t((u >> 8) & 0xffu);
    chfd[0x1036] = uint8_t((u >> 16) & 0xffu); chfd[0x1037] = uint8_t((u >> 24) & 0xffu);
    int32_t g = 512;
    memcpy(&chfd[0x10bc], &g, 4);
    memcpy(&chfd[0x10c0], &g, 4);

    // HFDT (64*64*81 int16)
    std::vector<uint8_t> hfdt(64u * 64u * 81u * 2u, 0);
    for (int y = 0; y < 512; ++y) {
        int ty = y >> 3, sy = y & 7;
        for (int x = 0; x < 512; ++x) {
            int tx = x >> 3, sx = x & 7;
            size_t idx = (size_t((tx * 64 + ty) * 9 + sy) * 9u) + size_t(sx);
            int16_t v = grid512[size_t(y) * 512u + size_t(x)];
            hfdt[idx * 2u] = uint8_t(uint16_t(v) & 0xffu);
            hfdt[idx * 2u + 1u] = uint8_t((uint16_t(v) >> 8) & 0xffu);
        }
    }

    std::vector<uint8_t> hfldBody;
    auto cChfd = MakeChunk("CHFD", chfd);
    auto cHfdt = MakeChunk("HFDT", hfdt);
    hfldBody.insert(hfldBody.end(), cChfd.begin(), cChfd.end());
    hfldBody.insert(hfldBody.end(), cHfdt.begin(), cHfdt.end());
    auto cHfld = MakeChunk("HFLD", hfldBody);

    std::vector<uint8_t> mapBody;
    PushI32(mapBody, 3);
    mapBody.insert(mapBody.end(), cHfld.begin(), cHfld.end());
    if (lightmap512 && lightmap512->size() == 512u * 512u) {
        std::vector<uint8_t> mm(64, 0);
        mm.insert(mm.end(), lightmap512->begin(), lightmap512->end());
        auto cMmap = MakeChunk("MMAP", mm);
        mapBody.insert(mapBody.end(), cMmap.begin(), cMmap.end());
    }
    auto cMap = MakeChunk("MAP!", mapBody);

    std::vector<uint8_t> engnBody;
    PushU32(engnBody, 1); // 1 dummy maptex chunk before MAP!
    auto dummyTex = MakeChunk("MTEX", std::vector<uint8_t>(16, 0x42));
    engnBody.insert(engnBody.end(), dummyTex.begin(), dummyTex.end());
    engnBody.insert(engnBody.end(), cMap.begin(), cMap.end());
    auto cEngn = MakeChunk("ENGN", engnBody);
    auto cEres = MakeChunk("ERES", cEngn);

    std::vector<uint8_t> wrldBody;
    if (!baseThings.empty()) {
        auto cBswd = MakeChunk("BSWD", MakeWorldBody(baseThings));
        wrldBody.insert(wrldBody.end(), cBswd.begin(), cBswd.end());
    }
    if (!levelThings.empty()) {
        auto cRlwd = MakeChunk("RLWD", MakeWorldBody(levelThings));
        wrldBody.insert(wrldBody.end(), cRlwd.begin(), cRlwd.end());
    }
    auto cWrld = MakeChunk("WRLD", wrldBody);
    auto cWres = MakeChunk("WRES", cWrld);

    std::vector<uint8_t> raw;
    auto cLvlr = MakeChunk("LVLR", std::vector<uint8_t>(4, 0));
    raw.insert(raw.end(), cLvlr.begin(), cLvlr.end());
    raw.insert(raw.end(), cEres.begin(), cEres.end());
    raw.insert(raw.end(), cWres.begin(), cWres.end());
    return PackAyaBlocks(raw, zlibBlockSize);
}

static uint64_t HashPixels(const uint32_t *px, int n) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < n; ++i) {
        h ^= uint64_t(px[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

static size_t UniqueColorCount(const uint32_t *px, int n) {
    std::set<uint32_t> s;
    for (int i = 0; i < n; ++i) s.insert(px[i]);
    return s.size();
}

static void TestSyntheticTerrainAndSpawns() {
    std::vector<int16_t> grid(512u * 512u, 0);
    for (int y = 0; y < 512; ++y) {
        for (int x = 0; x < 512; ++x) {
            float dx = (float(x) - 256.f) / 180.f;
            float dy = (float(y) - 256.f) / 180.f;
            float r2 = dx * dx + dy * dy;
            // BEA Z grows downward: negative = tall central island, positive = deep ocean.
            float z = (r2 < 1.0f) ? (-30.f * (1.f - r2) - 4.f) : (2.f + (r2 - 1.f) * 4.f);
            int32_t raw = int32_t(z / 0.0012f);
            if (raw < -32000) raw = -32000;
            if (raw > 32000) raw = 32000;
            grid[size_t(y) * 512u + size_t(x)] = int16_t(raw);
        }
    }
    std::vector<uint8_t> lm(512u * 512u, 192u);
    std::vector<SynthThing> levelThings = {
        { 15, 160.f, 256.f, 0 }, // Forseti CStart
        { 15, 352.f, 256.f, 1 }, // Muspell CStart
        { 41, 256.f, 128.f, 0 }, // Forseti CSpawnPoint
        { 25, 256.f, 256.f, 0 }, // Central building
    };
    // Force multi-block zlib streaming (3+ blocks)
    std::vector<uint8_t> aya = BuildSynthAya(0.0012f, -4.0f, grid, &lm, {}, levelThings, 300000u);
    CHECK(!aya.empty(), "synthetic terrain AYA built");

    CeMapPreviewData d;
    CeMapPreviewDataInit(&d);
    CHECK(CeMapPreviewParseAyaBuffer(aya.data(), aya.size(), 850, &d) == 1, "synthetic terrain AYA parses");
    CHECK(d.hasTerrain == 1 && d.isFlat == 0 && d.isOceanFlat == 0, "terrain classified as non-flat land+ocean");
    CHECK(d.hasLightmap == 1, "MMAP lightmap extracted");
    CHECK(d.spawnCount == 3, "3 spawn points extracted from RLWD");
    CHECK(d.markerCount == 1, "1 building marker extracted from RLWD");

    std::vector<uint32_t> px(CE_MAP_PREVIEW_W * CE_MAP_PREVIEW_H, 0u);
    CeMapPreviewRasterize(&d, px.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
    bool allOpaque = true;
    int cyanSpawnHits = 0;
    int orangeSpawnHits = 0;
    for (size_t i = 0; i < px.size(); ++i) {
        uint32_t c = px[i];
        if ((c >> 24) != 0xffu) allOpaque = false;
        uint32_t r = (c >> 16) & 0xffu, g = (c >> 8) & 0xffu, b = c & 0xffu;
        if (b >= 230u && g >= 210u && r <= 80u) ++cyanSpawnHits;
        if (r >= 230u && g >= 95u && g <= 140u && b <= 70u) ++orangeSpawnHits;
    }
    CHECK(allOpaque, "all terrain preview pixels are opaque");
    CHECK(UniqueColorCount(px.data(), int(px.size())) > 80u, "terrain preview has rich sunlit relief colors");
    CHECK(cyanSpawnHits >= 12, "Forseti cyan CStart blip rendered");
    CHECK(orangeSpawnHits >= 12, "Muspell orange CStart blip rendered");

    // Corner water pixel should be navy ocean (B > R + 20)
    uint32_t cornerSea = px[8 * CE_MAP_PREVIEW_W + 8];
    CHECK((cornerSea & 0xffu) > (((cornerSea >> 16) & 0xffu) + 20u), "outer ocean pixel is deep blue");
    CeMapPreviewDataFree(&d);
}

static void TestSyntheticFlatOceanAndFlatCity() {
    std::vector<int16_t> flat(512u * 512u, 0);
    // 1. Flat open-ocean platform map (like 853/857/859/865/866: raw=0, water=-10.0)
    std::vector<SynthThing> bswd = {
        { 35, 180.f, 240.f, 2 },
        { 35, 330.f, 260.f, 2 },
    };
    std::vector<SynthThing> rlwd = {
        { 15, 180.f, 240.f, 0 },
        { 15, 330.f, 260.f, 1 },
        { 25, 256.f, 256.f, 1 },
    };
    auto oceanAya = BuildSynthAya(0.00003f, -10.0f, flat, nullptr, bswd, rlwd, 512000u);
    CeMapPreviewData dOcean;
    CeMapPreviewDataInit(&dOcean);
    CHECK(CeMapPreviewParseAyaBuffer(oceanAya.data(), oceanAya.size(), 857, &dOcean) == 1, "flat ocean AYA parses");
    CHECK(dOcean.isFlat == 1 && dOcean.isOceanFlat == 1, "flat ocean map classified as isOceanFlat=1");
    std::vector<uint32_t> pxOcean(CE_MAP_PREVIEW_W * CE_MAP_PREVIEW_H, 0u);
    CeMapPreviewRasterize(&dOcean, pxOcean.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
    CHECK(UniqueColorCount(pxOcean.data(), int(pxOcean.size())) > 30u, "flat ocean map renders varied ocean + platforms");
    CeMapPreviewDataFree(&dOcean);

    // 2. Flat city map (like 856 Building Defence: raw=0, hscale=0, water=0, lightmap present)
    std::vector<uint8_t> cityLm(512u * 512u, 110u);
    for (int y = 0; y < 512; ++y) {
        for (int x = 0; x < 512; ++x) {
            if ((x % 64) < 12 || (y % 64) < 12) cityLm[size_t(y) * 512u + size_t(x)] = 230u;
        }
    }
    auto cityAya = BuildSynthAya(0.0f, 0.0f, flat, &cityLm, {}, rlwd, 512000u);
    CeMapPreviewData dCity;
    CeMapPreviewDataInit(&dCity);
    CHECK(CeMapPreviewParseAyaBuffer(cityAya.data(), cityAya.size(), 856, &dCity) == 1, "flat city AYA parses");
    CHECK(dCity.isFlat == 1 && dCity.isOceanFlat == 0, "flat city map classified as land (isOceanFlat=0)");
    std::vector<uint32_t> pxCity(CE_MAP_PREVIEW_W * CE_MAP_PREVIEW_H, 0u);
    CeMapPreviewRasterize(&dCity, pxCity.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
    CHECK(UniqueColorCount(pxCity.data(), int(pxCity.size())) > 20u, "flat city map uses lightmap + structures");
    CHECK(HashPixels(pxOcean.data(), int(pxOcean.size())) != HashPixels(pxCity.data(), int(pxCity.size())),
          "flat ocean and flat city previews are visually distinct");
    CeMapPreviewDataFree(&dCity);
}

static void TestCorruptAndFallback() {
    CeMapPreviewData d;
    CeMapPreviewDataInit(&d);
    CHECK(CeMapPreviewLoadFromFile("/nonexistent/path/999_res_PC.aya", 999, &d) == 0, "missing file returns 0");

    const uint8_t garbage[] = { 0x10, 0x00, 0x00, 0x00, 0xde, 0xad, 0xbe, 0xef, 1, 2, 3, 4 };
    CHECK(CeMapPreviewParseAyaBuffer(garbage, sizeof(garbage), 850, &d) == 0, "corrupt zlib returns 0");

    const uint8_t hugeLen[] = { 0xff, 0xff, 0xff, 0x7f, 0x78, 0x9c, 0x03, 0x00 };
    CHECK(CeMapPreviewParseAyaBuffer(hugeLen, sizeof(hugeLen), 850, &d) == 0, "oversized block length rejected");

    // Valid zlib stream without HFLD chunk
    std::vector<uint8_t> noHfld = PackAyaBlocks(MakeChunk("LVLR", std::vector<uint8_t>(32, 0)), 1024u);
    CHECK(CeMapPreviewParseAyaBuffer(noHfld.data(), noHfld.size(), 850, &d) == 0, "AYA without HFLD returns 0");

    std::vector<uint32_t> fb(CE_MAP_PREVIEW_W * CE_MAP_PREVIEW_H, 0u);
    CeMapPreviewRasterize(nullptr, fb.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
    bool allOpaque = true;
    int brightTextPixels = 0;
    for (size_t i = 0; i < fb.size(); ++i) {
        if ((fb[i] >> 24) != 0xffu) allOpaque = false;
        uint32_t r = (fb[i] >> 16) & 0xffu, g = (fb[i] >> 8) & 0xffu, b = fb[i] & 0xffu;
        if (r > 120u && g > 170u && b > 120u) ++brightTextPixels;
    }
    CHECK(allOpaque, "fallback preview pixels are opaque");
    CHECK(UniqueColorCount(fb.data(), int(fb.size())) > 15u, "fallback renders stylized radar grid (not flat fill)");
    CHECK(brightTextPixels > 60, "fallback renders MAP PREVIEW UNAVAILABLE bitmap text");
    // Tiny output buffer safety check (must never write OOB under ASan)
    uint32_t tiny[4] = { 0, 0, 0, 0 };
    CeMapPreviewRasterizeFallback(999, tiny, 2, 2);
    CHECK((tiny[0] >> 24) == 0xffu, "2x2 fallback buffer renders safely without OOB");

    CeMapPreviewDataFree(&d);
}

static void TestRetailArchivesIfPresent() {
    const char *gameDir = getenv("BEA_GAME_DIR");
    if (!gameDir || !gameDir[0]) {
        std::printf("retail archive check: skipped (BEA_GAME_DIR not set)\n");
        return;
    }
    // Verify ALL 16 online retail MP maps + representative Campaign, Bonus, and Race maps (21 total)
    const int kLevels[] = {
        850, 851, 852, 853, 854, 855, 856, 857, 859, 860, 861, 862, 863, 864, 865, 866,
        100, 201, 700, 742, 901
    };
    const int nLevels = int(sizeof(kLevels) / sizeof(kLevels[0]));
    std::set<uint64_t> hashes;
    for (int i = 0; i < nLevels; ++i) {
        const int lv = kLevels[i];
        char path[512];
        snprintf(path, sizeof(path), "%s/data/resources/%03d_res_PC.aya", gameDir, lv);
        CeMapPreviewData d;
        CeMapPreviewDataInit(&d);
        int ok = CeMapPreviewLoadFromFile(path, lv, &d);
        CHECK(ok == 1, "retail archive parsed cleanly");
        if (!ok) continue;
        CHECK(d.hasTerrain == 1, "retail archive has HFLD terrain");
        CHECK(d.spawnCount >= 1, "retail archive has >= 1 CStart spawn");
        if (lv == 853 || lv == 857 || lv == 859 || lv == 865 || lv == 866 || lv == 742) {
            CHECK(d.isFlat == 1 && d.isOceanFlat == 1, "retail open-ocean platform map classified as isOceanFlat=1");
            CHECK(d.markerCount >= (lv == 742 ? 1 : 10), "retail open-ocean map extracted platforms & bases");
        } else if (lv == 856) {
            CHECK(d.isFlat == 1 && d.isOceanFlat == 0 && d.hasLightmap == 1,
                  "retail 856 Building Defence classified as flat city ground with MMAP lightmap");
        } else {
            CHECK(d.isFlat == 0, "retail terrain map has non-flat relief");
        }
        std::vector<uint32_t> px(CE_MAP_PREVIEW_W * CE_MAP_PREVIEW_H, 0u);
        CeMapPreviewRasterize(&d, px.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
        CHECK(UniqueColorCount(px.data(), int(px.size())) > 30u, "retail map preview is visually rich");
        hashes.insert(HashPixels(px.data(), int(px.size())));
        CeMapPreviewDataFree(&d);
    }
    CHECK(hashes.size() >= 14u, "retail map previews produce distinct tactical thumbnails across maps");
    std::printf("retail archive check: verified %d levels (%zu distinct hashes)\n", nLevels, hashes.size());
}

static void TestExtremeScalesReuseAndOffMapMarkers() {
    // 1. Insane heightScale (1e35f) and NaN in CHFD must be sanitized (zero UB / NaN pixels)
    std::vector<int16_t> hills(512u * 512u, 0);
    for (int y = 0; y < 512; ++y) {
        for (int x = 0; x < 512; ++x) {
            hills[size_t(y) * 512u + size_t(x)] = int16_t(((x - 256) * 40) + ((y - 256) * 20));
        }
    }
    const float nanVal = nanf("");
    const float badScales[2] = { 1e35f, nanVal };
    for (int s = 0; s < 2; ++s) {
        auto badAya = BuildSynthAya(badScales[s], badScales[s], hills, nullptr, {}, {}, 512000u);
        CHECK(!badAya.empty(), "extreme-scale synthetic AYA built");
        CeMapPreviewData d;
        CeMapPreviewDataInit(&d);
        CHECK(CeMapPreviewParseAyaBuffer(badAya.data(), badAya.size(), 850, &d) == 1,
              "extreme/NaN CHFD scale parses safely");
        CHECK(d.heightScale == 0.f && d.waterLevel == 0.f,
              "extreme/NaN CHFD heightScale and waterLevel sanitized to 0");
        std::vector<uint32_t> px(CE_MAP_PREVIEW_W * CE_MAP_PREVIEW_H, 0u);
        CeMapPreviewRasterize(&d, px.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
        bool allOpaque = true;
        for (size_t i = 0; i < px.size(); ++i) {
            if ((px[i] >> 24) != 0xffu) allOpaque = false;
        }
        CHECK(allOpaque, "rasterizer produces opaque finite pixels after extreme/NaN CHFD scale");

        // Also test direct struct injection with NaN / 1e35f without going through ParseHFLDChunk
        d.isFlat = 0;
        d.isOceanFlat = 0;
        d.heightScale = badScales[s];
        d.waterLevel = badScales[s];
        std::fill(px.begin(), px.end(), 0u);
        CeMapPreviewRasterize(&d, px.data(), CE_MAP_PREVIEW_W, CE_MAP_PREVIEW_H);
        allOpaque = true;
        for (size_t i = 0; i < px.size(); ++i) {
            if ((px[i] >> 24) != 0xffu) allOpaque = false;
        }
        CHECK(allOpaque, "rasterizer resists direct NaN/1e35f struct scales without UB");
        CeMapPreviewDataFree(&d);
    }

    // 2. Reused CeMapPreviewData is cleared cleanly when CeMapPreviewLoadFromFile fails
    {
        std::vector<uint8_t> lm(512u * 512u, 180u);
        std::vector<SynthThing> things = {
            { 15, 200.f, 200.f, 0 },
            { 25, 250.f, 250.f, 1 },
        };
        auto goodAya = BuildSynthAya(0.001f, -2.0f, hills, &lm, {}, things, 512000u);
        CeMapPreviewData reused;
        CeMapPreviewDataInit(&reused);
        CHECK(CeMapPreviewParseAyaBuffer(goodAya.data(), goodAya.size(), 850, &reused) == 1,
              "initial load populates reused struct");
        CHECK(reused.hasTerrain == 1 && reused.heights != NULL && reused.lightmap != NULL &&
              reused.spawnCount == 1 && reused.markerCount == 1,
              "reused struct holds valid terrain, lightmap, spawn, and marker");

        CHECK(CeMapPreviewLoadFromFile("/nonexistent/failed_reload_999.aya", 999, &reused) == 0,
              "failed CeMapPreviewLoadFromFile returns 0 on reused struct");
        CHECK(reused.hasTerrain == 0 && reused.heights == NULL && reused.lightmap == NULL &&
              reused.hasLightmap == 0 && reused.spawnCount == 0 && reused.markerCount == 0,
              "failed CeMapPreviewLoadFromFile clears stale data & frees owned buffers");
        CeMapPreviewDataFree(&reused);
    }

    // 3. Off-map markers & spawns at (-5, 100), (520, 100), (100, -1), (100, 512) are strictly skipped
    {
        std::vector<SynthThing> offMapBase = {
            { 35, -5.f, 100.f, 2 },
            { 25, 520.f, 100.f, 1 },
        };
        std::vector<SynthThing> offMapLevel = {
            { 25, -5.f, 100.f, 0 },
            { 35, 520.f, 100.f, 1 },
            { 25, 100.f, -1.f, 2 },
            { 25, 100.f, 512.f, 2 },
            { 15, -5.f, 100.f, 0 },
            { 15, 520.f, 100.f, 1 },
            { 41, nanVal, 100.f, 0 },
        };
        auto offAya = BuildSynthAya(0.001f, -2.0f, hills, nullptr, offMapBase, offMapLevel, 512000u);
        CeMapPreviewData d;
        CeMapPreviewDataInit(&d);
        CHECK(CeMapPreviewParseAyaBuffer(offAya.data(), offAya.size(), 850, &d) == 1,
              "AYA with only off-map markers parses cleanly");
        CHECK(d.markerCount == 0, "off-map markers at (-5,100), (520,100), etc. skipped (count == 0)");
        CHECK(d.spawnCount == 0, "off-map and NaN spawns skipped (count == 0)");
        CeMapPreviewDataFree(&d);
    }

    // 4. PortCeMapPreviewClear C symbol is exported & callable cleanly
    PortCeMapPreviewClear();
    CHECK(true, "PortCeMapPreviewClear extern C symbol links and executes cleanly");
}

int main() {
    TestSyntheticTerrainAndSpawns();
    TestSyntheticFlatOceanAndFlatCity();
    TestCorruptAndFallback();
    TestExtremeScalesReuseAndOffMapMarkers();
    TestRetailArchivesIfPresent();
    std::printf("ce_map_preview checks=%d failures=%d\n", gChecks, gFails);
    return gFails == 0 ? 0 : 1;
}
'''

MUTANTS = [
    ("ocean-flat-inverted",
     "out->isOceanFlat = (out->isFlat && (sampleH > out->waterLevel + 0.01f)) ? 1 : 0;",
     "out->isOceanFlat = (out->isFlat && (sampleH <= out->waterLevel + 0.01f)) ? 1 : 0;"),
    ("ignore-hfld-tag",
     'if (TagEq(mhdr, "HFLD")) {',
     'if (TagEq(mhdr, "XXXX")) {'),
    ("drop-spawn-parse",
     "if ((oid == 15 || oid == 41) && !isBase) {",
     "if (false && (oid == 15 || oid == 41) && !isBase) {"),
    ("fallback-blank",
     'DrawTinyCenteredString(argbOut, w, h, h / 2 - 9, "MAP PREVIEW", 0xff8ec8e8u);',
     'memset(argbOut, 0, size_t(w) * size_t(h) * 4u); return;'),
]


def check_source_guards(report):
    hdr = PREVIEW_H.read_text(encoding="utf-8")
    cpp = PREVIEW_CPP.read_text(encoding="utf-8")

    # Zero STL in qcxx header and implementation
    for stl in ("<vector>", "<string>", "<map>", "<set>", "<memory>", "std::"):
        clean = (stl not in hdr) and (stl not in cpp)
        report(clean, f"source guard: zero STL token {stl} in ce_map_preview.{{h,cpp}}")

    d3d_guards = (
        "PortCeD3dDeviceGeneration" in cpp and
        "D3DPOOL_MANAGED" in cpp and
        "PortWideActive()" in cpp and
        "LT.D3D_SetTexture(0, NULL);" in cpp and
        "CE_MAP_PREVIEW_CACHE_SLOTS" in cpp and
        "CreateStateBlock(D3DSBT_ALL" in cpp and
        "sb->Apply();" in cpp and
        "DrawPreviewFallbackBox(" in cpp and
        "void PortCeMapPreviewClear(void)" in hdr and
        "void PortCeMapPreviewClear(void)" in cpp
    )
    report(d3d_guards, "source guard: D3D9 device-generation reset, state block, fallback box, PortCeMapPreviewClear export, and state restore present")


def compile_and_run(work_dir: Path, cpp_text: str, sanitize: bool, pass_game_dir: bool) -> tuple:
    work_dir.mkdir(parents=True, exist_ok=True)
    (work_dir / "ce_map_preview.h").write_text(PREVIEW_H.read_text(encoding="utf-8"), encoding="utf-8")
    (work_dir / "ce_map_preview.cpp").write_text(cpp_text, encoding="utf-8")
    (work_dir / "driver.cpp").write_text(DRIVER_CPP, encoding="utf-8")
    exe = work_dir / "driver"
    cxx = shutil.which("g++") or shutil.which("clang++") or "c++"
    cmd = [cxx, "-std=c++14", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
           "-DCE_MAP_PREVIEW_HOST_TEST=1", "-I", str(work_dir)]
    if sanitize:
        cmd += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    cmd += [str(work_dir / "ce_map_preview.cpp"), str(work_dir / "driver.cpp"), "-lz", "-o", str(exe)]
    comp = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    if comp.returncode != 0:
        return False, "compile failed: " + comp.stderr
    env = dict(os.environ)
    if not pass_game_dir:
        env.pop("BEA_GAME_DIR", None)
    env["ASAN_OPTIONS"] = "detect_leaks=1:abort_on_error=1"
    env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1"
    run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30, env=env)
    return run.returncode == 0, (run.stdout + run.stderr).strip()


def main() -> int:
    cpp_src = PREVIEW_CPP.read_text(encoding="utf-8")
    ok = True

    def report(passed: bool, label: str, detail: str = ""):
        nonlocal ok
        ok &= bool(passed)
        line = ("PASS " if passed else "FAIL ") + label
        if detail and not passed:
            line += "\n  " + detail
        print(line, flush=True)

    with tempfile.TemporaryDirectory(prefix="ce-map-preview-tests-") as tmp:
        root = Path(tmp)
        p_main, out_main = compile_and_run(root / "main", cpp_src, True, True)
        report(p_main, f"C++14 ASan/UBSan map preview suite ({out_main})", out_main)

        for name, old, new in MUTANTS:
            if cpp_src.count(old) != 1:
                report(False, f"mutant {name}: anchor count={cpp_src.count(old)} (expected 1)")
                continue
            mpass, mout = compile_and_run(root / ("mut-" + name), cpp_src.replace(old, new, 1), False, False)
            report(not mpass, f"mutant {name} is caught", mout if mpass else "")

        check_source_guards(report)

    print("ce_map_preview_tests: " + ("OK" if ok else "FAILED"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
