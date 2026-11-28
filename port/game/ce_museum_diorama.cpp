// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_museum_diorama.cpp: Runtime GPU-buffered renderer for the Grand Museum's
// four blown-glass living tabletop battle dioramas. Loads miniature retail .msh.aya unit
// models via CeArchiveScanner (host-malloc SwapArena destroyed immediately after GPU VB/IB
// upload - zero retail heap allocations, zero leaks), uploads full mipmapped 256px textures
// plus a shared 256x256 procedural micro-relief terrain detail map, caches grounded circular
// drum pedestals, gap-free 6-face curator lecterns, 32x64 terrains, closed brass vitrine
// frames, unfaded water/wakes, floor-hugging magma, cloud decks, and 48x16 blown-glass domes
// in D3DPOOL_MANAGED VBs/IBs, lights pedestals with the Grand Atrium gallery rig while
// staging per-diorama 3-light moods strictly inside each vitrine, and draws curved multi-
// segment artillery arcs, true 3D orthonormal tracer ribbons, miniature starbursts, rising
// smoke puffs, and bevelled lectern status jewels.
#ifdef CE_VERSION
#include "common.h"
#include "ltshell.h"
#include "renderinfo.h"
#include "d3dx9.h"
#include "ce_asset_catalog.h"
#include "ce_archive_scanner.h"
#include "ce_museum_diorama.h"
#include "ce_museum_diorama_geom.h"
#include "ce_museum_render_state.h"
#include "ce_museum_cinema.h"
#include "ce_museum_textures.h"
#include "ce_museum_world.h"
#include "../platform/common/portlog.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

const char *PortGameDir();
extern "C" uint64_t PortCeD3dDeviceGeneration(void) __attribute__((weak));

namespace CeMuseumDiorama {
namespace {

inline uint64_t CurrentDioramaDeviceGen() {
    return PortCeD3dDeviceGeneration ? PortCeD3dDeviceGeneration() : 0u;
}

using CeArchiveScanner::ArchiveBatch;
using CeArchiveScanner::ArchiveVertex;
using CeArchiveScanner::kMaxMeshTextures;
using CeArchiveScanner::ParsedMesh;
using CeArchiveScanner::ParseError;
using CeArchiveScanner::SwapArena;

constexpr unsigned kMaxUniqueMeshes = 44u;
constexpr unsigned kMaxSharedTextures = 112u;
constexpr unsigned kDioramaTexMaxEdge = 256u;
constexpr unsigned kDetailTexEdge = 256u;
constexpr unsigned kMaxStageVerts = 32000u;
constexpr unsigned kMaxStageIdx = 128000u;
constexpr unsigned kMaxDomeVerts = 12288u;
constexpr unsigned kMaxDomeIdx = 56000u;
constexpr unsigned kMaxVfxVerts = 8192u;

static_assert(sizeof(StageVertex) == 36u, "StageVertex must match FVF XYZ|NORMAL|DIFFUSE|TEX1");
static_assert(sizeof(DomeVertex) == 28u, "DomeVertex must match FVF XYZ|NORMAL|DIFFUSE");
static_assert(sizeof(FallbackVertex) == sizeof(ArchiveVertex), "FallbackVertex must match ArchiveVertex");
static_assert(sizeof(Mat4) == sizeof(D3DMATRIX), "Mat4 must match D3DMATRIX layout");

constexpr DWORD kStageFvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;
constexpr DWORD kDomeFvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE;

struct FlatVfxVertex {
    float x, y, z;
    DWORD colour;
};
constexpr DWORD kFlatFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE;

struct SharedTexEntry {
    size_t catalogIndex;
    IDirect3DTexture9 *tex;
};

struct MeshBatchGpu {
    int sharedTexSlot; // -1 = untextured vertex colour
    uint32_t firstIndex;
    uint32_t triangleCount;
};

struct UniqueMeshGpu {
    char stem[64];
    uint32_t restFrame;
    FallbackShape fallback;
    bool isForseti;
    MeshMetrics metrics;
    IDirect3DVertexBuffer9 *vb;
    IDirect3DIndexBuffer9 *ib;
    uint32_t vertexCount;
    uint32_t indexCount;
    MeshBatchGpu batches[CeArchiveScanner::kMaxMeshBatches];
    uint32_t batchCount;
};

struct RuntimeData {
    DioramaState state;
    IDirect3DDevice9 *device;
    uint64_t deviceGen;
    bool assetsAttempted;
    bool stageAttempted;
    float stageFloorZ;

    // Deduplicated miniature unit meshes & full-mipmapped textures (all D3DPOOL_MANAGED).
    UniqueMeshGpu meshes[kMaxUniqueMeshes];
    unsigned meshCount;
    SharedTexEntry sharedTex[kMaxSharedTextures];
    unsigned sharedTexCount;
    int unitMeshMap[kDioramaCount][kMaxUnitsPerDiorama];

    // Shared 256x256 procedural micro-relief terrain detail map (D3DTOP_MODULATE2X).
    IDirect3DTexture9 *terrainDetailTex;

    // Static GPU buffers for all 4 circular drum pedestals, lecterns, 32x64 terrains & brass frames.
    IDirect3DVertexBuffer9 *stageVb;
    IDirect3DIndexBuffer9 *stageIb;
    unsigned stageVertCount;
    unsigned stageIdxCount;
    DrawRange pedSlateRange[kDioramaCount];
    DrawRange pedBrassRange[kDioramaCount];
    DrawRange terrainRange[kDioramaCount];

    // Static GPU buffers for floor shadows, water/wakes, magma ribbons, cloud decks & 48x16 glass domes.
    IDirect3DVertexBuffer9 *domeVb;
    IDirect3DIndexBuffer9 *domeIb;
    unsigned domeVertCount;
    unsigned domeIdxCount;
    DrawRange shadowRange;
    DrawRange waterRange;
    DrawRange magmaRange;
    DrawRange cloudRange;
    DrawRange domeGlassRange;

    // Dynamic host scratch buffer for curved tracers, starbursts, smoke & bevelled lectern jewels.
    FlatVfxVertex *vfxBatch;

    // Reusable D3D9 state block for standalone ownStateBlock draws (avoids per-frame allocation).
    IDirect3DStateBlock9 *stateBlock;
    IDirect3DDevice9 *stateBlockDev;
    uint64_t stateBlockGen;
};

static RuntimeData *gDio = NULL;

RuntimeData *EnsureData() {
    if (!gDio) {
        gDio = static_cast<RuntimeData *>(std::calloc(1, sizeof(RuntimeData)));
        if (gDio) {
            Reset(&gDio->state);
            for (unsigned d = 0; d < kDioramaCount; ++d)
                for (unsigned u = 0; u < kMaxUnitsPerDiorama; ++u)
                    gDio->unitMeshMap[d][u] = -1;
            gDio->vfxBatch = static_cast<FlatVfxVertex *>(std::malloc(kMaxVfxVerts * sizeof(FlatVfxVertex)));
        }
    }
    return gDio;
}

inline DWORD FloatBits(float f) {
    DWORD bits = 0u;
    std::memcpy(&bits, &f, sizeof(bits));
    return bits;
}

bool UploadManagedVb(IDirect3DDevice9 *dev, const void *data, unsigned bytes,
                     DWORD fvf, IDirect3DVertexBuffer9 **outVb) {
    if (!dev || !data || !bytes || !outVb) return false;
    IDirect3DVertexBuffer9 *vb = NULL;
    if (FAILED(dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, fvf, D3DPOOL_MANAGED, &vb, NULL)) || !vb)
        return false;
    void *dst = NULL;
    if (FAILED(vb->Lock(0, bytes, &dst, 0)) || !dst) {
        vb->Release();
        return false;
    }
    std::memcpy(dst, data, bytes);
    vb->Unlock();
    *outVb = vb;
    return true;
}

bool UploadManagedIb(IDirect3DDevice9 *dev, const void *data, unsigned bytes,
                     D3DFORMAT fmt, IDirect3DIndexBuffer9 **outIb) {
    if (!dev || !data || !bytes || !outIb) return false;
    IDirect3DIndexBuffer9 *ib = NULL;
    if (FAILED(dev->CreateIndexBuffer(bytes, D3DUSAGE_WRITEONLY, fmt, D3DPOOL_MANAGED, &ib, NULL)) || !ib)
        return false;
    void *dst = NULL;
    if (FAILED(ib->Lock(0, bytes, &dst, 0)) || !dst) {
        ib->Release();
        return false;
    }
    std::memcpy(dst, data, bytes);
    ib->Unlock();
    *outIb = ib;
    return true;
}

// Generate ONE shared 256x256 tileable mipmapped procedural micro-relief rock/sand detail map
// centred around 0x808080 for crisp D3DTOP_MODULATE2X terrain shading (skipped on Skycarrier sea).
IDirect3DTexture9 *CreateTerrainDetailTexture(IDirect3DDevice9 *dev) {
    if (!dev) return NULL;
    const unsigned edge = kDetailTexEdge;
    const size_t tgaBytes = 18u + static_cast<size_t>(edge) * static_cast<size_t>(edge) * 4u;
    unsigned char *tga = static_cast<unsigned char *>(std::calloc(1, tgaBytes));
    if (!tga) return NULL;

    tga[2]  = 2u; // uncompressed true-color TGA
    tga[12] = static_cast<unsigned char>(edge & 0xffu);
    tga[13] = static_cast<unsigned char>((edge >> 8) & 0xffu);
    tga[14] = static_cast<unsigned char>(edge & 0xffu);
    tga[15] = static_cast<unsigned char>((edge >> 8) & 0xffu);
    tga[16] = 32u;
    tga[17] = 0x28u;

    auto hash2 = [](unsigned x, unsigned y, unsigned seed) -> float {
        uint32_t h = (x & 255u) * 374761393u + (y & 255u) * 668265263u + seed * 1442695041u;
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= (h >> 16);
        return float(h & 0xffffu) / 65535.0f;
    };
    auto tileNoise = [&](unsigned px, unsigned py, unsigned period, unsigned seed) -> float {
        const float fx = float(px) * float(period) / float(edge);
        const float fy = float(py) * float(period) / float(edge);
        // Derive both lattice cell and fractional offset from the same floor (x87 rounding safe).
        const float flx = std::floor(fx);
        const float fly = std::floor(fy);
        const unsigned x0 = static_cast<unsigned>(static_cast<int>(flx)) % period;
        const unsigned y0 = static_cast<unsigned>(static_cast<int>(fly)) % period;
        const unsigned x1 = (x0 + 1u) % period;
        const unsigned y1 = (y0 + 1u) % period;
        const float tx = fx - flx;
        const float ty = fy - fly;
        const float sx = tx * tx * (3.0f - 2.0f * tx);
        const float sy = ty * ty * (3.0f - 2.0f * ty);
        const float a = hash2(x0, y0, seed);
        const float b = hash2(x1, y0, seed);
        const float c = hash2(x0, y1, seed);
        const float d = hash2(x1, y1, seed);
        const float ab = a + (b - a) * sx;
        const float cd = c + (d - c) * sx;
        return ab + (cd - ab) * sy;
    };

    unsigned char *pix = tga + 18u;
    for (unsigned y = 0; y < edge; ++y) {
        for (unsigned x = 0; x < edge; ++x) {
            const float n0 = tileNoise(x, y, 8u, 11u);
            const float n1 = tileNoise(x, y, 16u, 29u);
            const float n2 = tileNoise(x, y, 32u, 53u);
            const float n3 = tileNoise(x, y, 64u, 97u);
            const float fine = hash2(x, y, 131u);
            const float strata = 0.5f + 0.5f * std::sin((float(y) * 6.0f + n0 * 14.0f) * (2.0f * kPi / float(edge)));
            const float v = (n0 * 0.24f + n1 * 0.28f + n2 * 0.24f + n3 * 0.14f + fine * 0.10f) * 0.85f
                          + strata * 0.15f;
            const float delta = (v - 0.5f) * 84.0f;
            int r = static_cast<int>(128.0f + delta * 1.03f + 0.5f);
            int g = static_cast<int>(128.0f + delta * 1.00f + 0.5f);
            int b = static_cast<int>(128.0f + delta * 0.96f + 0.5f);
            if (r < 70) r = 70; else if (r > 186) r = 186;
            if (g < 70) g = 70; else if (g > 186) g = 186;
            if (b < 70) b = 70; else if (b > 186) b = 186;
            const size_t off = (static_cast<size_t>(y) * edge + x) * 4u;
            pix[off + 0u] = static_cast<unsigned char>(b);
            pix[off + 1u] = static_cast<unsigned char>(g);
            pix[off + 2u] = static_cast<unsigned char>(r);
            pix[off + 3u] = 255u;
        }
    }

    IDirect3DTexture9 *tex = NULL;
    const HRESULT hr = D3DXCreateTextureFromFileInMemoryEx(
        dev, tga, static_cast<UINT>(tgaBytes),
        static_cast<UINT>(edge), static_cast<UINT>(edge),
        0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
        D3DX_FILTER_TRIANGLE, D3DX_FILTER_BOX, 0, NULL, NULL, &tex);
    std::free(tga);
    if (FAILED(hr) || !tex) {
        if (tex) tex->Release();
        return NULL;
    }
    return tex;
}

void ReleaseDioramaStateBlock(RuntimeData *d) {
    if (!d) return;
    if (d->stateBlock) { d->stateBlock->Release(); d->stateBlock = NULL; }
    d->stateBlockDev = NULL;
    d->stateBlockGen = 0u;
}

void ReleaseStageBuffers(RuntimeData *d) {
    if (!d) return;
    if (d->stageVb) { d->stageVb->Release(); d->stageVb = NULL; }
    if (d->stageIb) { d->stageIb->Release(); d->stageIb = NULL; }
    if (d->domeVb)  { d->domeVb->Release();  d->domeVb = NULL; }
    if (d->domeIb)  { d->domeIb->Release();  d->domeIb = NULL; }
    if (d->terrainDetailTex) { d->terrainDetailTex->Release(); d->terrainDetailTex = NULL; }
    ReleaseDioramaStateBlock(d);
    d->stageVertCount = 0;
    d->stageIdxCount = 0;
    d->domeVertCount = 0;
    d->domeIdxCount = 0;
    std::memset(d->pedSlateRange, 0, sizeof(d->pedSlateRange));
    std::memset(d->pedBrassRange, 0, sizeof(d->pedBrassRange));
    std::memset(d->terrainRange, 0, sizeof(d->terrainRange));
    d->shadowRange = {};
    d->waterRange = {};
    d->magmaRange = {};
    d->cloudRange = {};
    d->domeGlassRange = {};
    d->stageAttempted = false;
}

void ReleaseUnitAssets(RuntimeData *d) {
    if (!d) return;
    for (unsigned i = 0; i < d->meshCount && i < kMaxUniqueMeshes; ++i) {
        if (d->meshes[i].vb) { d->meshes[i].vb->Release(); d->meshes[i].vb = NULL; }
        if (d->meshes[i].ib) { d->meshes[i].ib->Release(); d->meshes[i].ib = NULL; }
    }
    d->meshCount = 0;
    for (unsigned i = 0; i < d->sharedTexCount && i < kMaxSharedTextures; ++i) {
        if (d->sharedTex[i].tex) { d->sharedTex[i].tex->Release(); d->sharedTex[i].tex = NULL; }
    }
    d->sharedTexCount = 0;
    for (unsigned di = 0; di < kDioramaCount; ++di)
        for (unsigned ui = 0; ui < kMaxUnitsPerDiorama; ++ui)
            d->unitMeshMap[di][ui] = -1;
    d->assetsAttempted = false;
}

struct DioTexUploadCtx {
    IDirect3DDevice9 *device;
    IDirect3DTexture9 **outTex;
};

int DioTexUploadCb(const unsigned char *dds, size_t bytes,
                   const CeAssetTextureHeader *h, void *context) {
    DioTexUploadCtx *ctx = static_cast<DioTexUploadCtx *>(context);
    if (!ctx || !ctx->device || !ctx->outTex || !dds || !bytes || !h) return 0;
    unsigned w = h->width, ht = h->height;
    const unsigned longest = w > ht ? w : ht;
    if (longest > kDioramaTexMaxEdge) {
        const float sc = float(kDioramaTexMaxEdge) / float(longest);
        w = static_cast<unsigned>(float(w) * sc + 0.5f);
        ht = static_cast<unsigned>(float(ht) * sc + 0.5f);
        if (!w) w = 1u;
        if (!ht) ht = 1u;
    }
    IDirect3DTexture9 *tex = NULL;
    // Full mipmap chain (MipLevels = 0, D3DX_FILTER_BOX) cures miniature minification shimmer.
    const HRESULT hr = D3DXCreateTextureFromFileInMemoryEx(
        ctx->device, dds, static_cast<UINT>(bytes),
        static_cast<UINT>(w), static_cast<UINT>(ht),
        0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
        D3DX_FILTER_TRIANGLE, D3DX_FILTER_BOX, 0, NULL, NULL, &tex);
    if (FAILED(hr) || !tex) {
        if (tex) tex->Release();
        return 0;
    }
    *ctx->outTex = tex;
    return 1;
}

int GetOrLoadSharedTexture(RuntimeData *d, IDirect3DDevice9 *dev,
                           const CeAssetCatalog *cat, const char *texName) {
    if (!d || !dev || !cat || !texName || !*texName) return -1;
    const size_t catIdx = PortCeAssetCatalogFindTexture(cat, texName);
    if (catIdx == SIZE_MAX) return -1;
    for (unsigned i = 0; i < d->sharedTexCount; ++i) {
        if (d->sharedTex[i].catalogIndex == catIdx) return static_cast<int>(i);
    }
    if (d->sharedTexCount >= kMaxSharedTextures) return -1;
    IDirect3DTexture9 *tex = NULL;
    DioTexUploadCtx ctx = {dev, &tex};
    if (!PortCeAssetCatalogReadTexture(cat, catIdx, DioTexUploadCb, &ctx) || !tex)
        return -1;
    const unsigned slot = d->sharedTexCount++;
    d->sharedTex[slot].catalogIndex = catIdx;
    d->sharedTex[slot].tex = tex;
    return static_cast<int>(slot);
}

// Upload closed 6-face procedural miniature silhouette fallback mesh from ce_museum_diorama_geom.h.
void BuildFallbackUnitMesh(IDirect3DDevice9 *dev, UniqueMeshGpu *out) {
    if (!dev || !out) return;
    FallbackVertex verts[144];
    uint16_t indices[288];
    unsigned vAt = 0u, iAt = 0u;
    MeshMetrics metrics = {};
    BuildFallbackUnitGeometry(out->fallback, out->isForseti, verts, 144u, indices, 288u, &vAt, &iAt, &metrics);

    if (vAt >= 3u && iAt >= 3u &&
        UploadManagedVb(dev, verts, vAt * sizeof(FallbackVertex),
                        D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1, &out->vb) &&
        UploadManagedIb(dev, indices, iAt * sizeof(uint16_t), D3DFMT_INDEX16, &out->ib)) {
        out->vertexCount = vAt;
        out->indexCount = iAt;
        out->batches[0] = {-1, 0u, iAt / 3u};
        out->batchCount = 1u;
        out->metrics = metrics;
    } else {
        if (out->vb) { out->vb->Release(); out->vb = NULL; }
        if (out->ib) { out->ib->Release(); out->ib = NULL; }
    }
}

// Find retail model relative path matching "data/resources/meshes/m_<stem>.msh.aya" case-insensitively.
const char *FindRetailModelPath(const CeAssetCatalog *cat, const char *stem) {
    if (!cat || !stem || !*stem) return NULL;
    char wantName[128];
    std::snprintf(wantName, sizeof(wantName), "m_%s.msh.aya", stem);
    const size_t total = PortCeAssetCatalogCount(cat);
    for (size_t i = 0; i < total; ++i) {
        if (PortCeAssetCatalogKind(cat, i) != CE_ASSET_MODEL) continue;
        const char *rel = PortCeAssetCatalogPath(cat, i);
        if (!rel) continue;
        const char *base = rel;
        for (const char *p = rel; *p; ++p)
            if (*p == '/' || *p == '\\') base = p + 1;
        if (CeArchiveScanner::EqualsFoldAscii(base, wantName)) return rel;
    }
    return NULL;
}

void EnsureUnitAssetsLoaded(RuntimeData *d, IDirect3DDevice9 *dev) {
    if (!d || !dev) return;
    const uint64_t gen = CurrentDioramaDeviceGen();
    if (d->assetsAttempted && d->device == dev && d->deviceGen == gen) return;
    if (d->device && (d->device != dev || d->deviceGen != gen)) {
        ReleaseUnitAssets(d);
        ReleaseStageBuffers(d);
    }
    d->device = dev;
    d->deviceGen = gen;
    d->assetsAttempted = true;

    // 1. Register deduplicated unique (meshStem, restFrame) pairs across all 4 dioramas.
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &ds = kDioramas[di];
        for (unsigned ui = 0; ui < ds.unitCount && ui < kMaxUnitsPerDiorama; ++ui) {
            const UnitSpec &u = ds.units[ui];
            int found = -1;
            for (unsigned m = 0; m < d->meshCount; ++m) {
                if (d->meshes[m].restFrame == u.restFrame &&
                    CeArchiveScanner::EqualsFoldAscii(d->meshes[m].stem, u.meshStem)) {
                    found = static_cast<int>(m);
                    break;
                }
            }
            if (found < 0 && d->meshCount < kMaxUniqueMeshes) {
                found = static_cast<int>(d->meshCount++);
                UniqueMeshGpu &um = d->meshes[found];
                std::memset(&um, 0, sizeof(um));
                std::snprintf(um.stem, sizeof(um.stem), "%s", u.meshStem);
                um.restFrame = u.restFrame;
                um.fallback = u.fallback;
                um.isForseti = u.isForseti;
            }
            d->unitMeshMap[di][ui] = found;
        }
    }

    // 2. Open CeAssetCatalog and one temporary SwapArena (destroyed right after GPU upload).
    const char *gameDir = PortGameDir();
    CeAssetCatalog *cat = NULL;
    SwapArena arena = {};
    if (gameDir && *gameDir) {
        char err[192] = {};
        cat = PortCeAssetCatalogOpenKinds(gameDir, CE_ASSET_MODEL | CE_ASSET_TEXTURE, err, sizeof(err));
        if (cat) arena.Init(false);
    }

    unsigned retailOk = 0u, fallbackOk = 0u;
    for (unsigned m = 0; m < d->meshCount; ++m) {
        UniqueMeshGpu &um = d->meshes[m];
        bool ok = false;
        if (cat && arena.base && gameDir) {
            const char *rel = FindRetailModelPath(cat, um.stem);
            if (rel) {
                char fullPath[1024];
                const size_t gl = std::strlen(gameDir);
                const bool slash = gl > 0 && (gameDir[gl - 1] == '/' || gameDir[gl - 1] == '\\');
                std::snprintf(fullPath, sizeof(fullPath), slash ? "%s%s" : "%s/%s", gameDir, rel);
                arena.Reset();
                unsigned char *ayaBytes = NULL;
                size_t ayaSize = 0;
                if (CeArchiveScanner::ReadWholeFileIntoArena(fullPath, &arena, &ayaBytes, &ayaSize, 2u * 1024u * 1024u)) {
                    ParsedMesh pm = {};
                    const ParseError pe = CeArchiveScanner::DecompressAndParseAyaMesh(
                        ayaBytes, ayaSize, &arena, &pm, um.restFrame);
                    if (pe == CeArchiveScanner::kParseOk && pm.bounds.valid &&
                        pm.vertexCount > 0u && pm.indexCount > 0u && pm.batchCount > 0u) {
                        if (UploadManagedVb(dev, pm.vertices, pm.vertexCount * sizeof(ArchiveVertex),
                                            D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1, &um.vb) &&
                            UploadManagedIb(dev, pm.indices, pm.indexCount * sizeof(uint16_t), D3DFMT_INDEX16, &um.ib)) {
                            int texSlots[kMaxMeshTextures];
                            for (unsigned t = 0; t < kMaxMeshTextures; ++t) texSlots[t] = -1;
                            for (uint32_t t = 0; t < pm.textureCount && t < kMaxMeshTextures; ++t)
                                texSlots[t] = GetOrLoadSharedTexture(d, dev, cat, pm.textureNames[t]);

                            um.vertexCount = pm.vertexCount;
                            um.indexCount = pm.indexCount;
                            um.batchCount = pm.batchCount < CeArchiveScanner::kMaxMeshBatches
                                ? pm.batchCount : CeArchiveScanner::kMaxMeshBatches;
                            for (uint32_t bi = 0; bi < um.batchCount; ++bi) {
                                const ArchiveBatch &b = pm.batches[bi];
                                um.batches[bi].firstIndex = b.firstIndex;
                                um.batches[bi].triangleCount = b.triangleCount;
                                um.batches[bi].sharedTexSlot =
                                    (b.textureIndex >= 0 && static_cast<uint32_t>(b.textureIndex) < kMaxMeshTextures)
                                        ? texSlots[b.textureIndex] : -1;
                            }
                            um.metrics.centerX = pm.bounds.centerX;
                            um.metrics.centerY = pm.bounds.centerY;
                            um.metrics.centerZ = pm.bounds.centerZ;
                            um.metrics.minZ = pm.bounds.minZ;
                            um.metrics.maxZ = pm.bounds.maxZ;
                            um.metrics.span = pm.bounds.span;
                            um.metrics.loadedRetail = true;
                            ok = true;
                            ++retailOk;
                        } else {
                            if (um.vb) { um.vb->Release(); um.vb = NULL; }
                            if (um.ib) { um.ib->Release(); um.ib = NULL; }
                        }
                    }
                }
            }
        }
        if (!ok) {
            BuildFallbackUnitMesh(dev, &um);
            if (um.vb) ++fallbackOk;
        }
    }

    arena.Shutdown();
    if (cat) PortCeAssetCatalogClose(cat);

    PortSessionLog(PORT_SESSION_GAME, false,
                   "museum dioramas: prepared %u retail + %u fallback miniature meshes (%u mipmapped textures) across 4 tables",
                   retailOk, fallbackOk, d->sharedTexCount);
}

void EnsureStageGpuBuffers(RuntimeData *d, IDirect3DDevice9 *dev, float floorZ) {
    if (!d || !dev) return;
    const uint64_t gen = CurrentDioramaDeviceGen();
    if (d->stageAttempted && d->device == dev && d->deviceGen == gen && std::fabs(d->stageFloorZ - floorZ) < 1e-4f)
        return;
    ReleaseStageBuffers(d);
    d->device = dev;
    d->deviceGen = gen;
    d->stageFloorZ = floorZ;
    d->stageAttempted = true;

    // 0. Create shared 256x256 mipmapped procedural micro-relief terrain detail texture.
    d->terrainDetailTex = CreateTerrainDetailTexture(dev);

    // 1. Build opaque grounded circular drum pedestals, gap-free 6-face lecterns, 32x64 terrains
    //    with flush cutaway strata rims, and closed 4-arch brushed-brass dome frames.
    StageVertex *sv = static_cast<StageVertex *>(std::malloc(kMaxStageVerts * sizeof(StageVertex)));
    uint32_t *si = static_cast<uint32_t *>(std::malloc(kMaxStageIdx * sizeof(uint32_t)));
    if (sv && si) {
        StageBuilder sb = {sv, si, kMaxStageVerts, kMaxStageIdx, 0u, 0u, false};
        for (unsigned di = 0; di < kDioramaCount; ++di) {
            const DioramaSpec &ds = kDioramas[di];
            const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
            const float wcy = CeMuseumWorld::kEntranceY + ds.localY;

            const unsigned slateStart = sb.iUsed;
            EmitDioramaPedestalSlate(sb, di, floorZ);
            d->pedSlateRange[di] = {slateStart, (sb.iUsed - slateStart) / 3u};

            const unsigned brassStart = sb.iUsed;
            EmitDioramaPedestalBrass(sb, di, floorZ);
            d->pedBrassRange[di] = {brassStart, (sb.iUsed - brassStart) / 3u};

            const unsigned terrStart = sb.iUsed;
            EmitDioramaTerrainAndStrata(sb, ds.theme, wcx, wcy, floorZ);
            d->terrainRange[di] = {terrStart, (sb.iUsed - terrStart) / 3u};
        }
        if (sb.vUsed >= 3u && sb.iUsed >= 3u) {
            if (UploadManagedVb(dev, sv, sb.vUsed * sizeof(StageVertex), kStageFvf, &d->stageVb) &&
                UploadManagedIb(dev, si, sb.iUsed * sizeof(uint32_t), D3DFMT_INDEX32, &d->stageIb)) {
                d->stageVertCount = sb.vUsed;
                d->stageIdxCount = sb.iUsed;
            } else {
                if (d->stageVb) { d->stageVb->Release(); d->stageVb = NULL; }
                if (d->stageIb) { d->stageIb->Release(); d->stageIb = NULL; }
            }
        }
    }
    if (sv) std::free(sv);
    if (si) std::free(si);

    // 2. Build floor contact shadows, translucent water/wakes, floor-hugging magma ribbons,
    //    low volumetric cloud decks, and 48x16 smooth-normal optical blown-glass hemispheres.
    DomeVertex *dv = static_cast<DomeVertex *>(std::malloc(kMaxDomeVerts * sizeof(DomeVertex)));
    uint16_t *diBuf = static_cast<uint16_t *>(std::malloc(kMaxDomeIdx * sizeof(uint16_t)));
    if (dv && diBuf) {
        DomeBuilder db = {dv, diBuf, kMaxDomeVerts, kMaxDomeIdx, 0u, 0u, false};

        const unsigned shadowStart = db.iUsed;
        for (unsigned dIdx = 0; dIdx < kDioramaCount; ++dIdx) {
            const DioramaSpec &ds = kDioramas[dIdx];
            EmitFloorContactShadow(db,
                                   CeMuseumWorld::kEntranceX + ds.localX,
                                   CeMuseumWorld::kEntranceY + ds.localY, floorZ);
        }
        d->shadowRange = {shadowStart, (db.iUsed - shadowStart) / 3u};

        const unsigned waterStart = db.iUsed;
        for (unsigned dIdx = 0; dIdx < kDioramaCount; ++dIdx) {
            const DioramaSpec &ds = kDioramas[dIdx];
            if (ds.theme == kThemeCoastal || ds.theme == kThemeNautilus) {
                EmitDioramaWaterAndFoam(db, ds,
                                        CeMuseumWorld::kEntranceX + ds.localX,
                                        CeMuseumWorld::kEntranceY + ds.localY, floorZ);
            }
        }
        d->waterRange = {waterStart, (db.iUsed - waterStart) / 3u};

        const unsigned magmaStart = db.iUsed;
        for (unsigned dIdx = 0; dIdx < kDioramaCount; ++dIdx) {
            const DioramaSpec &ds = kDioramas[dIdx];
            if (ds.theme == kThemeVolcanic) {
                EmitVolcanicMagmaRivers(db,
                                        CeMuseumWorld::kEntranceX + ds.localX,
                                        CeMuseumWorld::kEntranceY + ds.localY, floorZ);
            }
        }
        d->magmaRange = {magmaStart, (db.iUsed - magmaStart) / 3u};

        const unsigned cloudStart = db.iUsed;
        for (unsigned dIdx = 0; dIdx < kDioramaCount; ++dIdx) {
            const DioramaSpec &ds = kDioramas[dIdx];
            if (ds.theme == kThemeSkycarrier) {
                EmitSkycarrierClouds(db,
                                     CeMuseumWorld::kEntranceX + ds.localX,
                                     CeMuseumWorld::kEntranceY + ds.localY, floorZ);
            }
        }
        d->cloudRange = {cloudStart, (db.iUsed - cloudStart) / 3u};

        const unsigned glassStart = db.iUsed;
        for (unsigned dIdx = 0; dIdx < kDioramaCount; ++dIdx) {
            const DioramaSpec &ds = kDioramas[dIdx];
            EmitGlassDome(db,
                          CeMuseumWorld::kEntranceX + ds.localX,
                          CeMuseumWorld::kEntranceY + ds.localY, floorZ);
        }
        d->domeGlassRange = {glassStart, (db.iUsed - glassStart) / 3u};

        if (db.vUsed >= 3u && db.iUsed >= 3u) {
            if (UploadManagedVb(dev, dv, db.vUsed * sizeof(DomeVertex), kDomeFvf, &d->domeVb) &&
                UploadManagedIb(dev, diBuf, db.iUsed * sizeof(uint16_t), D3DFMT_INDEX16, &d->domeIb)) {
                d->domeVertCount = db.vUsed;
                d->domeIdxCount = db.iUsed;
            } else {
                if (d->domeVb) { d->domeVb->Release(); d->domeVb = NULL; }
                if (d->domeIb) { d->domeIb->Release(); d->domeIb = NULL; }
            }
        }
    }
    if (dv) std::free(dv);
    if (diBuf) std::free(diBuf);
}

void SetDirectionalLight(IDirect3DDevice9 *dev, DWORD idx, float dx, float dy, float dz,
                         float dr, float dg, float db, float sr, float sg, float sb, float ambFrac) {
    const float l = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float inv = l > 1e-5f ? (1.0f / l) : 1.0f;
    D3DLIGHT9 lt = {};
    lt.Type = D3DLIGHT_DIRECTIONAL;
    lt.Direction.x = dx * inv; lt.Direction.y = dy * inv; lt.Direction.z = dz * inv;
    lt.Diffuse.r = dr; lt.Diffuse.g = dg; lt.Diffuse.b = db; lt.Diffuse.a = 1.0f;
    lt.Ambient.r = ambFrac * dr; lt.Ambient.g = ambFrac * dg; lt.Ambient.b = ambFrac * db; lt.Ambient.a = 1.0f;
    lt.Specular.r = sr; lt.Specular.g = sg; lt.Specular.b = sb; lt.Specular.a = 1.0f;
    dev->SetLight(idx, &lt);
    dev->LightEnable(idx, TRUE);
}

// Consistent Grand Atrium architectural gallery light rig for all 4 slate/brass pedestals,
// vitrine frames, and curator lecterns so all 4 display tables belong cohesively to the room.
void SetupAtriumPedestalLights(IDirect3DDevice9 *dev) {
    dev->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(54, 52, 50));
    SetDirectionalLight(dev, 0, -0.620f,  0.500f,  0.604f, 0.94f, 0.86f, 0.74f, 0.90f, 0.84f, 0.70f, 0.02f);
    SetDirectionalLight(dev, 1,  0.780f, -0.480f,  0.400f, 0.56f, 0.57f, 0.61f, 0.30f, 0.34f, 0.40f, 0.02f);
    SetDirectionalLight(dev, 2,  0.180f,  0.280f, -0.940f, 0.26f, 0.24f, 0.21f, 0.00f, 0.00f, 0.00f, 0.00f);
    for (DWORD li = 3; li < 8; ++li) dev->LightEnable(li, FALSE);
}

// Per-diorama 3-light biome mood applied strictly INSIDE each vitrine (terrain + miniature units).
void SetupDioramaLights(IDirect3DDevice9 *dev, Theme theme) {
    dev->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(28, 32, 40));
    switch (theme) {
    case kThemeCoastal:
        SetDirectionalLight(dev, 0, -0.58f,  0.46f,  0.67f, 1.02f, 0.94f, 0.80f, 0.92f, 0.86f, 0.74f, 0.04f);
        SetDirectionalLight(dev, 1,  0.62f, -0.48f,  0.62f, 0.38f, 0.56f, 0.80f, 0.36f, 0.54f, 0.76f, 0.04f);
        SetDirectionalLight(dev, 2, -0.24f, -0.22f, -0.94f, 0.14f, 0.32f, 0.40f, 0.12f, 0.28f, 0.36f, 0.04f);
        break;
    case kThemeVolcanic:
        // Bounded gallery spot + obsidian cool rim + restrained warm magma uplight (no blown-out orange wash!)
        SetDirectionalLight(dev, 0, -0.48f,  0.52f,  0.70f, 0.88f, 0.82f, 0.76f, 0.86f, 0.80f, 0.74f, 0.04f);
        SetDirectionalLight(dev, 1,  0.66f, -0.46f,  0.58f, 0.30f, 0.38f, 0.56f, 0.34f, 0.42f, 0.62f, 0.04f);
        SetDirectionalLight(dev, 2,  0.05f, -0.05f, -0.99f, 0.54f, 0.22f, 0.06f, 0.48f, 0.24f, 0.08f, 0.03f);
        break;
    case kThemeSkycarrier:
        SetDirectionalLight(dev, 0, -0.52f,  0.58f,  0.62f, 1.04f, 0.98f, 0.90f, 0.98f, 0.95f, 0.90f, 0.04f);
        SetDirectionalLight(dev, 1,  0.68f, -0.42f,  0.60f, 0.44f, 0.64f, 0.92f, 0.50f, 0.70f, 0.96f, 0.04f);
        SetDirectionalLight(dev, 2,  0.00f,  0.10f, -0.99f, 0.24f, 0.30f, 0.42f, 0.22f, 0.28f, 0.38f, 0.04f);
        break;
    case kThemeNautilus:
    default:
        SetDirectionalLight(dev, 0, -0.46f,  0.44f,  0.77f, 1.02f, 0.96f, 0.84f, 0.96f, 0.90f, 0.80f, 0.04f);
        SetDirectionalLight(dev, 1,  0.60f, -0.54f,  0.58f, 0.36f, 0.58f, 0.78f, 0.38f, 0.64f, 0.84f, 0.04f);
        SetDirectionalLight(dev, 2,  0.10f, -0.15f, -0.98f, 0.14f, 0.40f, 0.44f, 0.14f, 0.38f, 0.42f, 0.04f);
        break;
    }
    for (DWORD li = 3; li < 8; ++li) dev->LightEnable(li, FALSE);
}

// Project terrain-conforming per-unit soft contact & drop shadows BEFORE translucent water/clouds
// so sea shadows lie beneath clouds, Gill-M's seabed shadow lies beneath turquoise water, and rim
// vertices follow local slopes & ocean swells with zero uphill clipping or downhill floating.
void DrawDioramaContactShadows(IDirect3DDevice9 *dev, const RuntimeData *d, float floorZ) {
    if (!dev || !d || !d->vfxBatch) return;
    FlatVfxVertex *batch = d->vfxBatch;

    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1.0f;
    dev->SetTransform(D3DTS_WORLD, &id);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(-0.00003f));
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetStreamSource(0, NULL, 0, 0);
    dev->SetIndices(NULL);
    dev->SetFVF(kFlatFvf);

    unsigned used = 0u;
    auto pushContactBlob = [&](Theme theme, float wcx, float wcy, float topBase,
                               float cxRel, float cyRel, float rad, float fx, float fy,
                               float elong, unsigned alphaCtr, bool flatWater) {
        constexpr unsigned kSegs = 12u;
        if (used + kSegs * 3u > kMaxVfxVerts) return;
        const float rx = fy, ry = -fx;
        const float maxR = kTerrainRadius - 0.02f;
        auto sampleZ = [&](float px, float py) -> float {
            const float rr = std::sqrt(px * px + py * py);
            if (rr > maxR && rr > 1e-5f) {
                px *= maxR / rr;
                py *= maxR / rr;
            }
            const float h = flatWater ? WaterHeight(theme) : StageTerrainHeight(theme, px, py);
            return topBase - (h + 0.006f);
        };
        const DWORD cIn = PackArgb(alphaCtr, 8u, 12u, 16u);
        const DWORD cOut = PackArgb(0u, 8u, 12u, 16u);
        const FlatVfxVertex ctr = {wcx + cxRel, wcy + cyRel, sampleZ(cxRel, cyRel), cIn};
        for (unsigned s = 0; s < kSegs; ++s) {
            const float a0 = float(s) * (2.0f * kPi / float(kSegs));
            const float a1 = float((s + 1u) % kSegs) * (2.0f * kPi / float(kSegs));
            const float p0x = cxRel + (fx * std::cos(a0) * elong + rx * std::sin(a0)) * rad;
            const float p0y = cyRel + (fy * std::cos(a0) * elong + ry * std::sin(a0)) * rad;
            const float p1x = cxRel + (fx * std::cos(a1) * elong + rx * std::sin(a1)) * rad;
            const float p1y = cyRel + (fy * std::cos(a1) * elong + ry * std::sin(a1)) * rad;
            batch[used++] = ctr;
            batch[used++] = {wcx + p0x, wcy + p0y, sampleZ(p0x, p0y), cOut};
            batch[used++] = {wcx + p1x, wcy + p1y, sampleZ(p1x, p1y), cOut};
        }
    };

    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &ds = kDioramas[di];
        const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
        const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
        const float topBase = floorZ - kTabletopZ;
        const float simT = static_cast<float>(d->state.simTime[di]);
        for (unsigned ui = 0; ui < ds.unitCount && ui < kMaxUnitsPerDiorama; ++ui) {
            const UnitSpec &us = ds.units[ui];
            if (us.motion == kMotionOrbit) continue;
            UnitPose pose = {};
            EvaluateUnitPose(ds, ui, simT, &pose);
            const float fx = -std::sin(pose.yawRad), fy = std::cos(pose.yawRad);
            const bool flatWater = us.waterlineAnchor && (ds.theme != kThemeSkycarrier);
            if (us.isAirborne) {
                const float surfH = StageTerrainHeight(ds.theme, pose.dx, pose.dy);
                const float alt = pose.dz - surfH;
                const float rad = us.targetSpan * (0.42f + 0.14f * Clamp01F(alt));
                const unsigned a = FloatToByte(92.0f * (1.0f - 0.45f * Clamp01F(alt)));
                pushContactBlob(ds.theme, wcx, wcy, topBase, pose.dx, pose.dy, rad, fx, fy, 1.32f, a, false);
            } else {
                const float rad = us.targetSpan * 0.44f;
                const float elong = (us.fallback == kShapeShip || us.fallback == kShapeSubmarine) ? 1.45f : 1.12f;
                const unsigned a = us.waterlineAnchor ? 72u : 112u;
                pushContactBlob(ds.theme, wcx, wcy, topBase, pose.dx, pose.dy, rad, fx, fy, elong, a, flatWater);
            }
        }
    }
    if (used >= 3u) {
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, used / 3u, batch, sizeof(FlatVfxVertex));
    }
    dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(0.0f));
}

// Draw depth-buffered bevelled lectern status jewels, rising miniature smoke puffs,
// curved multi-segment artillery arcs, true 3D orthonormal tracer ribbons, and miniature-scale
// additive starbursts strictly BEFORE the blown-glass dome passes.
void DrawDioramaVfx(IDirect3DDevice9 *dev, const RuntimeData *d, float floorZ) {
    if (!dev || !d || !d->vfxBatch) return;
    FlatVfxVertex *batch = d->vfxBatch;

    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1.0f;
    dev->SetTransform(D3DTS_WORLD, &id);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetStreamSource(0, NULL, 0, 0);
    dev->SetIndices(NULL);
    dev->SetFVF(kFlatFvf);

    // Evaluate all active tracers once per frame and share results across smoke + additive passes.
    TracerSegment evaluated[kDioramaCount][kMaxTracersPerDiorama] = {};
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &ds = kDioramas[di];
        const float simT = static_cast<float>(d->state.simTime[di]);
        for (unsigned ti = 0; ti < ds.tracerCount && ti < kMaxTracersPerDiorama; ++ti)
            EvaluateTracer(ds, ds.tracers[ti], simT, &evaluated[di][ti]);
    }

    // -------------------------------------------------------------------------
    // Sub-pass 0: Depth-buffered opaque bevelled lectern status jewels (ZWRITEENABLE = TRUE
    //             so back bevels NEVER paint over front crown facets at oblique angles!)
    // -------------------------------------------------------------------------
    unsigned used = 0u;
    auto pushBevelledJewel = [&](unsigned di, float pulse, bool hovered, bool paused) {
        constexpr unsigned kSides = 8u;
        if (used + kSides * 9u > kMaxVfxVerts) return;
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        StudPosition(di, &sx, &sy, &sz);
        const DioramaSpec &ds = kDioramas[di];
        const float fx = ds.studDirX, fy = ds.studDirY;
        const float rx = -fy, ry = fx;
        const float ct = std::cos(kLecternTiltRad), st = std::sin(kLecternTiltRad);
        const float dfx = ct * fx, dfy = ct * fy, dfz = st;
        const float dux = st * fx, duy = st * fy, duz = -ct;

        const float jx = CeMuseumWorld::kEntranceX + sx;
        const float jy = CeMuseumWorld::kEntranceY + sy;
        const float jz = floorZ - sz;

        const float rBase = hovered ? 0.025f : 0.021f;
        const float rCrown = rBase * 0.56f;
        const float hLift = hovered ? 0.011f : 0.008f;

        const DWORD colCore  = hovered ? 0xfffff6b8u : (paused ? 0xffa8e0ffu : 0xffb8ffdcu);
        const DWORD colFacet = hovered ? 0xffeec448u : (paused ? 0xff2c8ce0u : 0xff2cd488u);
        const DWORD colRim   = ScaleRgb(colFacet, 0.58f + 0.20f * pulse);

        const float tx = jx + dux * hLift, ty = jy + duy * hLift, tz = jz + duz * hLift;
        const float bx = jx - dux * 0.004f, by = jy - duy * 0.004f, bz = jz - duz * 0.004f;
        const FlatVfxVertex crownCtr = {tx, ty, tz, colCore};

        for (unsigned s = 0; s < kSides; ++s) {
            const float a0 = float(s) * (2.0f * kPi / float(kSides));
            const float a1 = float((s + 1u) % kSides) * (2.0f * kPi / float(kSides));
            const float c0 = std::cos(a0), s0 = std::sin(a0);
            const float c1 = std::cos(a1), s1 = std::sin(a1);
            const DWORD sideCol = (s & 1u) ? ScaleRgb(colFacet, 0.82f + 0.16f * pulse) : colFacet;

            const FlatVfxVertex t0 = {tx + (dfx * c0 + rx * s0) * rCrown,
                                      ty + (dfy * c0 + ry * s0) * rCrown,
                                      tz + (dfz * c0) * rCrown, colCore};
            const FlatVfxVertex t1 = {tx + (dfx * c1 + rx * s1) * rCrown,
                                      ty + (dfy * c1 + ry * s1) * rCrown,
                                      tz + (dfz * c1) * rCrown, colCore};
            const FlatVfxVertex b0 = {bx + (dfx * c0 + rx * s0) * rBase,
                                      by + (dfy * c0 + ry * s0) * rBase,
                                      bz + (dfz * c0) * rBase, colRim};
            const FlatVfxVertex b1 = {bx + (dfx * c1 + rx * s1) * rBase,
                                      by + (dfy * c1 + ry * s1) * rBase,
                                      bz + (dfz * c1) * rBase, colRim};
            batch[used++] = crownCtr; batch[used++] = t0; batch[used++] = t1;
            batch[used++] = t0; batch[used++] = b0; batch[used++] = b1;
            batch[used++] = t0; batch[used++] = b1; batch[used++] = t1;
            batch[used - 6u].colour = sideCol;
            batch[used - 3u].colour = sideCol;
        }
    };
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const bool hovered = (d->state.hoveredIndex == static_cast<int>(di));
        const bool paused = d->state.paused[di];
        const float pulse = 0.78f + 0.22f * std::sin(static_cast<float>(d->state.simTime[di]) * 3.0f + float(di));
        pushBevelledJewel(di, pulse, hovered, paused);
    }
    if (used >= 3u) {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, used / 3u, batch, sizeof(FlatVfxVertex));
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    }

    // -------------------------------------------------------------------------
    // Sub-pass A: Rising soft miniature smoke puffs above impacts
    // -------------------------------------------------------------------------
    used = 0u;
    auto pushCrossedPuff = [&](float cx, float cy, float cz, float rad, DWORD cCenter, DWORD cEdge) {
        if (used + 36u > kMaxVfxVerts) return;
        auto emitDiamond = [&](float ax, float ay, float az, float bx, float by, float bz) {
            const FlatVfxVertex ctr = {cx, cy, cz, cCenter};
            const FlatVfxVertex p0  = {cx + ax, cy + ay, cz + az, cEdge};
            const FlatVfxVertex p1  = {cx + bx, cy + by, cz + bz, cEdge};
            const FlatVfxVertex p2  = {cx - ax, cy - ay, cz - az, cEdge};
            const FlatVfxVertex p3  = {cx - bx, cy - by, cz - bz, cEdge};
            batch[used++] = ctr; batch[used++] = p0; batch[used++] = p1;
            batch[used++] = ctr; batch[used++] = p1; batch[used++] = p2;
            batch[used++] = ctr; batch[used++] = p2; batch[used++] = p3;
            batch[used++] = ctr; batch[used++] = p3; batch[used++] = p0;
        };
        emitDiamond(rad, 0.0f, 0.0f, 0.0f, rad, 0.0f);
        emitDiamond(rad, 0.0f, 0.0f, 0.0f, 0.0f, rad);
        emitDiamond(0.0f, rad, 0.0f, 0.0f, 0.0f, rad);
    };

    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &ds = kDioramas[di];
        const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
        const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
        const float topBase = floorZ - kTabletopZ;
        for (unsigned ti = 0; ti < ds.tracerCount && ti < kMaxTracersPerDiorama; ++ti) {
            const TracerSegment &seg = evaluated[di][ti];
            if (seg.smokeAlpha > 0.04f) {
                const float r = 0.032f + 0.042f * (1.0f - seg.smokeAlpha);
                const unsigned a = FloatToByte(Clamp01F(seg.smokeAlpha) * 105.0f);
                const DWORD cMid = PackArgb(a, 54u, 58u, 64u);
                const DWORD cOut = PackArgb(0u, 36u, 40u, 46u);
                pushCrossedPuff(wcx + seg.impactX, wcy + seg.impactY,
                                topBase - (seg.impactZ + seg.smokeRise), r, cMid, cOut);
            }
        }
    }
    if (used >= 3u) {
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, used / 3u, batch, sizeof(FlatVfxVertex));
    }

    // -------------------------------------------------------------------------
    // Sub-pass B: Pure additive 3D orthonormal tracers, curved artillery arcs,
    //             miniature starbursts & soft lectern jewel hover aura
    // -------------------------------------------------------------------------
    used = 0u;
    auto pushRibbon = [&](float ax, float ay, float az, float bx, float by, float bz,
                          float r, DWORD colTail, DWORD colHead) {
        if (used + 12u > kMaxVfxVerts) return;
        float ux = 0.0f, uy = 0.0f, uz = 0.0f;
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (!ComputeRibbonFrame(bx - ax, by - ay, bz - az, r, &ux, &uy, &uz, &vx, &vy, &vz))
            return;
        // True 3D orthonormal crossed ribbons: steep AA flak shots retain full cross-section!
        batch[used++] = {ax - ux, ay - uy, az - uz, colTail};
        batch[used++] = {bx - ux, by - uy, bz - uz, colHead};
        batch[used++] = {bx + ux, by + uy, bz + uz, colHead};
        batch[used++] = {ax - ux, ay - uy, az - uz, colTail};
        batch[used++] = {bx + ux, by + uy, bz + uz, colHead};
        batch[used++] = {ax + ux, ay + uy, az + uz, colTail};

        batch[used++] = {ax - vx, ay - vy, az - vz, colTail};
        batch[used++] = {bx - vx, by - vy, bz - vz, colHead};
        batch[used++] = {bx + vx, by + vy, bz + vz, colHead};
        batch[used++] = {ax - vx, ay - vy, az - vz, colTail};
        batch[used++] = {bx + vx, by + vy, bz + vz, colHead};
        batch[used++] = {ax + vx, ay + vy, az + vz, colTail};
    };

    // Miniature-scale 3-plane crossed additive starburst impact flare (0.028..0.054m radius).
    auto pushStarburst = [&](float cx, float cy, float cz, float rad, float alpha, DWORD rgb) {
        if (used + 48u > kMaxVfxVerts) return;
        const unsigned aCore = FloatToByte(Clamp01F(alpha) * 245.0f);
        const DWORD cCore = PackArgb(aCore, 255u, 250u, 232u);
        const DWORD cMid  = (static_cast<DWORD>(FloatToByte(Clamp01F(alpha) * 180.0f)) << 24) | (rgb & 0x00ffffffu);
        const DWORD cTip  = rgb & 0x00ffffffu;
        auto emitStar = [&](float ax, float ay, float az, float bx, float by, float bz, DWORD cCtr) {
            const FlatVfxVertex ctr = {cx, cy, cz, cCtr};
            const FlatVfxVertex p0  = {cx + ax, cy + ay, cz + az, cTip};
            const FlatVfxVertex p1  = {cx + bx, cy + by, cz + bz, cTip};
            const FlatVfxVertex p2  = {cx - ax, cy - ay, cz - az, cTip};
            const FlatVfxVertex p3  = {cx - bx, cy - by, cz - bz, cTip};
            batch[used++] = ctr; batch[used++] = p0; batch[used++] = p1;
            batch[used++] = ctr; batch[used++] = p1; batch[used++] = p2;
            batch[used++] = ctr; batch[used++] = p2; batch[used++] = p3;
            batch[used++] = ctr; batch[used++] = p3; batch[used++] = p0;
        };
        emitStar(rad, 0.0f, 0.0f, 0.0f, rad, 0.0f, cCore);
        emitStar(rad, 0.0f, 0.0f, 0.0f, 0.0f, rad, cCore);
        emitStar(0.0f, rad, 0.0f, 0.0f, 0.0f, rad, cCore);
        const float dRad = rad * 0.72f;
        emitStar(dRad, dRad, 0.0f, -dRad * 0.5f, dRad * 0.5f, dRad, cMid);
    };

    // 1. Subtle flush glowing aura on each bevelled lectern status jewel (no explosion spikes!)
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        constexpr unsigned kHaloSegs = 12u;
        if (used + kHaloSegs * 3u > kMaxVfxVerts) break;
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        StudPosition(di, &sx, &sy, &sz);
        const DioramaSpec &ds = kDioramas[di];
        const float fx = ds.studDirX, fy = ds.studDirY;
        const float rx = -fy, ry = fx;
        const float ct = std::cos(kLecternTiltRad), st = std::sin(kLecternTiltRad);
        const float dfx = ct * fx, dfy = ct * fy, dfz = st;
        const float dux = st * fx, duy = st * fy, duz = -ct;

        const bool hovered = (d->state.hoveredIndex == static_cast<int>(di));
        const bool paused = d->state.paused[di];
        const float pulse = 0.75f + 0.25f * std::sin(static_cast<float>(d->state.simTime[di]) * 3.0f + float(di));
        const DWORD rgb = hovered ? 0x00ffe470u : (paused ? 0x0046b4ffu : 0x004effa8u);
        const unsigned aCtr = FloatToByte((hovered ? 140.0f : 72.0f) * pulse);
        const float haloR = hovered ? 0.042f : 0.028f;
        // Sit 4mm strictly ABOVE the hovered crown top (0.011m) so depth-buffered gem never Z-fights halo!
        const float cx = CeMuseumWorld::kEntranceX + sx + dux * 0.015f;
        const float cy = CeMuseumWorld::kEntranceY + sy + duy * 0.015f;
        const float cz = floorZ - sz + duz * 0.015f;
        const FlatVfxVertex ctr = {cx, cy, cz, (aCtr << 24) | rgb};
        const DWORD cEdge = rgb;
        for (unsigned s = 0; s < kHaloSegs; ++s) {
            const float a0 = float(s) * (2.0f * kPi / float(kHaloSegs));
            const float a1 = float((s + 1u) % kHaloSegs) * (2.0f * kPi / float(kHaloSegs));
            const FlatVfxVertex p0 = {cx + (dfx * std::cos(a0) + rx * std::sin(a0)) * haloR,
                                      cy + (dfy * std::cos(a0) + ry * std::sin(a0)) * haloR,
                                      cz + (dfz * std::cos(a0)) * haloR, cEdge};
            const FlatVfxVertex p1 = {cx + (dfx * std::cos(a1) + rx * std::sin(a1)) * haloR,
                                      cy + (dfy * std::cos(a1) + ry * std::sin(a1)) * haloR,
                                      cz + (dfz * std::cos(a1)) * haloR, cEdge};
            batch[used++] = ctr; batch[used++] = p0; batch[used++] = p1;
        }
    }

    // 2. Live 3D curved artillery arcs, multi-salvo tracers, beams & miniature starbursts
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &ds = kDioramas[di];
        const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
        const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
        const float topBase = floorZ - kTabletopZ;
        for (unsigned ti = 0; ti < ds.tracerCount && ti < kMaxTracersPerDiorama; ++ti) {
            const TracerSegment &seg = evaluated[di][ti];
            if (seg.active) {
                const DWORD rgb = seg.colour & 0x00ffffffu;
                if (seg.style == kTracerBeam) {
                    const float ax = wcx + seg.ax, ay = wcy + seg.ay, az = topBase - seg.az;
                    const float bx = wcx + seg.bx, by = wcy + seg.by, bz = topBase - seg.bz;
                    pushRibbon(ax, ay, az, bx, by, bz, 0.017f, (0x8cu << 24) | rgb, (0xdcu << 24) | rgb);
                    pushRibbon(ax, ay, az, bx, by, bz, 0.006f, 0xc8ffffffu, 0xffffffffu);
                } else if (seg.style == kTracerArtillery && seg.arcHeight > 0.001f) {
                    // Multi-segment curved parabolic artillery trail (4 smooth curved segments!)
                    constexpr unsigned kArcSub = 4u;
                    for (unsigned k = 0; k < kArcSub; ++k) {
                        const float t0 = float(k) / float(kArcSub);
                        const float t1 = float(k + 1u) / float(kArcSub);
                        const float s0 = seg.sTail + (seg.sHead - seg.sTail) * t0;
                        const float s1 = seg.sTail + (seg.sHead - seg.sTail) * t1;
                        float p0x, p0y, p0z, p1x, p1y, p1z;
                        SampleTracerCurve(seg, s0, &p0x, &p0y, &p0z);
                        SampleTracerCurve(seg, s1, &p1x, &p1y, &p1z);
                        const DWORD c0 = (static_cast<DWORD>(FloatToByte(32.0f + 210.0f * t0)) << 24) | rgb;
                        const DWORD c1 = (static_cast<DWORD>(FloatToByte(32.0f + 210.0f * t1)) << 24) | rgb;
                        pushRibbon(wcx + p0x, wcy + p0y, topBase - p0z,
                                   wcx + p1x, wcy + p1y, topBase - p1z, 0.015f, c0, c1);
                        if (k + 1u == kArcSub) {
                            pushRibbon(wcx + p0x, wcy + p0y, topBase - p0z,
                                       wcx + p1x, wcy + p1y, topBase - p1z, 0.007f, 0xa0fff4d8u, 0xffffffffu);
                        }
                    }
                } else if (seg.style == kTracerPulse) {
                    const float ax = wcx + seg.ax, ay = wcy + seg.ay, az = topBase - seg.az;
                    const float bx = wcx + seg.bx, by = wcy + seg.by, bz = topBase - seg.bz;
                    const float mx = ax + (bx - ax) * 0.56f;
                    const float my = ay + (by - ay) * 0.56f;
                    const float mz = az + (bz - az) * 0.56f;
                    const float gx = ax + (bx - ax) * 0.42f;
                    const float gy = ay + (by - ay) * 0.42f;
                    const float gz = az + (bz - az) * 0.42f;
                    pushRibbon(mx, my, mz, bx, by, bz, 0.012f, (0x38u << 24) | rgb, (0xf0u << 24) | rgb);
                    pushRibbon(ax, ay, az, gx, gy, gz, 0.010f, (0x24u << 24) | rgb, (0xc0u << 24) | rgb);
                } else {
                    const float ax = wcx + seg.ax, ay = wcy + seg.ay, az = topBase - seg.az;
                    const float bx = wcx + seg.bx, by = wcy + seg.by, bz = topBase - seg.bz;
                    const float thick = 0.013f;
                    pushRibbon(ax, ay, az, bx, by, bz, thick, (0x28u << 24) | rgb, (0xf8u << 24) | rgb);
                    pushRibbon(ax + (bx - ax) * 0.65f, ay + (by - ay) * 0.65f, az + (bz - az) * 0.65f,
                               bx, by, bz, thick * 0.45f, 0xa0fff4d8u, 0xffffffffu);
                }
            }
            if (seg.impactAlpha > 0.05f) {
                const float baseRad = (seg.style == kTracerArtillery) ? 0.036f :
                                      (seg.style == kTracerBeam)      ? 0.028f : 0.031f;
                const float rad = baseRad + 0.018f * (1.0f - seg.impactAlpha);
                pushStarburst(wcx + seg.impactX, wcy + seg.impactY, topBase - seg.impactZ,
                              rad, seg.impactAlpha, seg.colour);
            }
        }
    }

    if (used >= 3u) {
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, used / 3u, batch, sizeof(FlatVfxVertex));
    }
}

} // namespace

void RuntimeInit() {
    RuntimeShutdown();
    RuntimeData *d = EnsureData();
    if (!d) return;
    Reset(&d->state);
    IDirect3DDevice9 *dev = LT.GetDevice();
    if (dev) EnsureUnitAssetsLoaded(d, dev);
}

void RuntimeShutdown() {
    if (!gDio) return;
    ReleaseStageBuffers(gDio);
    ReleaseUnitAssets(gDio);
    if (gDio->vfxBatch) {
        std::free(gDio->vfxBatch);
        gDio->vfxBatch = NULL;
    }
    std::free(gDio);
    gDio = NULL;
}

void RuntimeUpdate(CeMuseumTour::Wing wing, float dtSeconds, bool paused,
                   float eyeX, float eyeY, float eyeZ,
                   float aimX, float aimY, float aimZ) {
    RuntimeData *d = EnsureData();
    if (!d) return;
    if (paused) {
        d->state.fireHeld = false;
        d->state.fireCaptured = false;
    }
    Step(&d->state, dtSeconds, paused);
    d->state.hoveredIndex = PickStud(eyeX, eyeY, eyeZ, aimX, aimY, aimZ, wing);
}

bool RuntimeHandleFire(bool release, float value) {
    if (!gDio || !gDio->state.initialized) return false;
    const bool usable = gDio->state.hoveredIndex >= 0 &&
                        static_cast<unsigned>(gDio->state.hoveredIndex) < kDioramaCount;
    const CeCinemaRoom::FireIntent intent = CeCinemaRoom::FireEdge(
        release || value <= 0.0f, usable, gDio->state.fireHeld, gDio->state.fireCaptured);
    if (intent == CeCinemaRoom::FireIntent::Operate && usable) {
        TogglePause(&gDio->state, gDio->state.hoveredIndex);
        PortSessionLog(PORT_SESSION_GAME, false,
                       "museum diorama: %s %s",
                       kDioramas[gDio->state.hoveredIndex].title,
                       gDio->state.paused[gDio->state.hoveredIndex] ? "paused" : "resumed");
        return true;
    }
    return intent != CeCinemaRoom::FireIntent::Ordinary;
}

bool RuntimeIsAimingControl() {
    return gDio && gDio->state.initialized && gDio->state.hoveredIndex >= 0;
}

bool RuntimeCue(float visitorX, float visitorY, float fwdX, float fwdY,
                CeMuseumTour::Wing wing,
                char *title, unsigned titleCap,
                char *line, unsigned lineCap,
                char *note, unsigned noteCap) {
    if (!gDio || !gDio->state.initialized || !title || !titleCap || !line || !lineCap) return false;
    int idx = gDio->state.hoveredIndex;
    const bool atStud = idx >= 0 && static_cast<unsigned>(idx) < kDioramaCount;
    if (!atStud) idx = FocusDiorama(visitorX, visitorY, fwdX, fwdY, wing);
    if (idx < 0 || static_cast<unsigned>(idx) >= kDioramaCount) return false;
    const DioramaSpec &ds = kDioramas[idx];
    std::snprintf(title, titleCap, "%s", ds.title);
    std::snprintf(line, lineCap, "%s", atStud ? ds.subtitle : ds.caption);
    if (note && noteCap) {
        if (atStud)
            std::snprintf(note, noteCap, "%s",
                          gDio->state.paused[idx] ? "Battle motion paused. Press Fire to resume."
                                                  : "Battle in progress. Press Fire to pause motion.");
        else
            std::snprintf(note, noteCap, "%s - aim at lectern to %s.",
                          ds.subtitle, gDio->state.paused[idx] ? "resume" : "pause");
    }
    return true;
}

void RuntimeDraw(float floorZ, bool ownStateBlock) {
    RuntimeData *d = EnsureData();
    IDirect3DDevice9 *dev = LT.GetDevice();
    if (!d || !dev) return;

    EnsureUnitAssetsLoaded(d, dev);
    EnsureStageGpuBuffers(d, dev, floorZ);

    IDirect3DStateBlock9 *saved = NULL;
    if (ownStateBlock) {
        const uint64_t gen = CurrentDioramaDeviceGen();
        if (d->stateBlock && (d->stateBlockDev != dev || d->stateBlockGen != gen)) {
            d->stateBlock->Release();
            d->stateBlock = NULL;
            d->stateBlockDev = NULL;
            d->stateBlockGen = 0u;
        }
        if (!d->stateBlock) {
            if (SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &d->stateBlock)) && d->stateBlock) {
                d->stateBlockDev = dev;
                d->stateBlockGen = gen;
            }
        }
        saved = d->stateBlock;
        if (!saved || FAILED(saved->Capture())) return;
    }

    D3DMATRIX id = {}, view = {}, proj = {};
    id._11 = id._22 = id._33 = id._44 = 1.0f;
    RENDERINFO.GetView(&view);
    RENDERINFO.GetProjection(&proj);
    dev->SetVertexShader(NULL);
    dev->SetPixelShader(NULL);
    dev->SetTransform(D3DTS_WORLD, &id);
    dev->SetTransform(D3DTS_VIEW, &view);
    dev->SetTransform(D3DTS_PROJECTION, &proj);
    dev->SetTexture(1, NULL);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);

    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(0.0f));
    dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, FloatBits(0.0f));

    // -------------------------------------------------------------------------
    // 1. Soft radial floor contact shadows hugging all 4 grounded drum pedestals
    // -------------------------------------------------------------------------
    if (d->domeVb && d->domeIb && d->shadowRange.triCount > 0u) {
        dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(-0.00002f));
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetTexture(0, NULL);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        dev->SetFVF(kDomeFvf);
        dev->SetStreamSource(0, d->domeVb, 0, sizeof(DomeVertex));
        dev->SetIndices(d->domeIb);
        dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->domeVertCount,
                                  d->shadowRange.firstIndex, d->shadowRange.triCount);
        dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(0.0f));
    }

    // Shared lit opaque state setup
    dev->SetRenderState(D3DRS_LIGHTING, TRUE);
    dev->SetRenderState(D3DRS_NORMALIZENORMALS, TRUE);
    dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
    dev->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
    dev->SetRenderState(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1);
    dev->SetRenderState(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
    dev->SetRenderState(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL);
    dev->SetRenderState(D3DRS_LOCALVIEWER, TRUE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);

    IDirect3DTexture9 *slateTex = CeMuseumTextures::Get(CE_MUSEUM_TEX_SLATE_PIER);
    IDirect3DTexture9 *brassTex = CeMuseumTextures::Get(CE_MUSEUM_TEX_BRUSHED_BRASS);

    auto makeMat = [](float sr, float sg, float sb, float power) -> D3DMATERIAL9 {
        D3DMATERIAL9 m = {};
        m.Diffuse.r = m.Diffuse.g = m.Diffuse.b = m.Diffuse.a = 1.0f;
        m.Ambient = m.Diffuse;
        m.Specular.r = sr; m.Specular.g = sg; m.Specular.b = sb; m.Specular.a = 1.0f;
        m.Power = power;
        return m;
    };
    const D3DMATERIAL9 matSlate = makeMat(0.24f, 0.26f, 0.30f, 24.0f);
    const D3DMATERIAL9 matBrass = makeMat(0.95f, 0.80f, 0.46f, 44.0f);
    const D3DMATERIAL9 matUnit  = makeMat(0.38f, 0.40f, 0.44f, 28.0f);

    // -------------------------------------------------------------------------
    // 2A. All 4 slate pedestals, brushed-brass vitrine frames & curator lecterns
    //     lit uniformly by the Grand Atrium architectural gallery light rig!
    // -------------------------------------------------------------------------
    if (d->stageVb && d->stageIb && d->stageIdxCount >= 3u) {
        SetupAtriumPedestalLights(dev);
        dev->SetTransform(D3DTS_WORLD, &id);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetFVF(kStageFvf);
        dev->SetStreamSource(0, d->stageVb, 0, sizeof(StageVertex));
        dev->SetIndices(d->stageIb);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

        dev->SetMaterial(&matSlate);
        dev->SetTexture(0, slateTex);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, slateTex ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, slateTex ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        for (unsigned di = 0; di < kDioramaCount; ++di) {
            if (d->pedSlateRange[di].triCount > 0u) {
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->stageVertCount,
                                          d->pedSlateRange[di].firstIndex, d->pedSlateRange[di].triCount);
            }
        }

        dev->SetMaterial(&matBrass);
        dev->SetTexture(0, brassTex);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, brassTex ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, brassTex ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        for (unsigned di = 0; di < kDioramaCount; ++di) {
            if (d->pedBrassRange[di].triCount > 0u) {
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->stageVertCount,
                                          d->pedBrassRange[di].firstIndex, d->pedBrassRange[di].triCount);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 2B. Per-diorama biome 3-light moods applied strictly INSIDE each vitrine:
    //     sculpted 32x64 terrain + opaque alpha-tested mipmapped miniature units!
    // -------------------------------------------------------------------------
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &ds = kDioramas[di];
        SetupDioramaLights(dev, ds.theme);

        // (a) 32x64 sculpted terrain + flush cutaway strata rim
        //     (Skycarrier open ocean skips rock MODULATE2X detail map for crisp specular sea shading!)
        if (d->stageVb && d->stageIb && d->terrainRange[di].triCount > 0u) {
            dev->SetTransform(D3DTS_WORLD, &id);
            dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            dev->SetFVF(kStageFvf);
            dev->SetStreamSource(0, d->stageVb, 0, sizeof(StageVertex));
            dev->SetIndices(d->stageIb);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

            const D3DMATERIAL9 matTerr = (ds.theme == kThemeSkycarrier)
                ? makeMat(0.62f, 0.74f, 0.88f, 42.0f)
                : (ds.theme == kThemeVolcanic ? makeMat(0.26f, 0.20f, 0.18f, 20.0f)
                                              : makeMat(0.18f, 0.20f, 0.20f, 16.0f));
            dev->SetMaterial(&matTerr);
            const bool useMicroDetail = (ds.theme != kThemeSkycarrier) && (d->terrainDetailTex != NULL);
            if (useMicroDetail) {
                dev->SetTexture(0, d->terrainDetailTex);
                dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE2X);
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            } else {
                dev->SetTexture(0, NULL);
                dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            }
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->stageVertCount,
                                      d->terrainRange[di].firstIndex, d->terrainRange[di].triCount);
        }

        // (b) Opaque alpha-tested miniature 3D units (ALPHABLENDENABLE = FALSE eliminates Z-holes!)
        dev->SetMaterial(&matUnit);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
        dev->SetRenderState(D3DRS_ALPHAREF, 128);
        dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1);

        const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
        const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
        const float topBase = floorZ - kTabletopZ;
        for (unsigned ui = 0; ui < ds.unitCount && ui < kMaxUnitsPerDiorama; ++ui) {
            const int midx = d->unitMeshMap[di][ui];
            if (midx < 0 || static_cast<unsigned>(midx) >= d->meshCount) continue;
            const UniqueMeshGpu &um = d->meshes[midx];
            if (!um.vb || !um.ib || um.batchCount == 0u) continue;

            const UnitSpec &us = ds.units[ui];
            UnitPose pose = {};
            EvaluateUnitPose(ds, ui, static_cast<float>(d->state.simTime[di]), &pose);

            Mat4 worldMat = {};
            BuildUnitWorldMatrix(um.metrics, wcx + pose.dx, wcy + pose.dy, topBase - pose.dz,
                                 us.targetSpan, pose.yawRad, pose.pitchRad, pose.rollRad,
                                 us.meshYawOffsetRad, us.isAirborne, us.waterlineAnchor,
                                 us.motion == kMotionTurretSweep, &worldMat);
            D3DMATRIX world = {};
            std::memcpy(&world, &worldMat, sizeof(world));
            dev->SetTransform(D3DTS_WORLD, &world);
            dev->SetStreamSource(0, um.vb, 0, sizeof(ArchiveVertex));
            dev->SetIndices(um.ib);
            for (uint32_t bi = 0; bi < um.batchCount; ++bi) {
                const MeshBatchGpu &b = um.batches[bi];
                if (b.triangleCount == 0u) continue;
                IDirect3DTexture9 *tex = (b.sharedTexSlot >= 0 && static_cast<unsigned>(b.sharedTexSlot) < d->sharedTexCount)
                    ? d->sharedTex[b.sharedTexSlot].tex : NULL;
                dev->SetTexture(0, tex);
                if (tex) {
                    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
                    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
                    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
                    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
                    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
                } else {
                    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
                    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
                }
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, um.vertexCount, b.firstIndex, b.triangleCount);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 2C. Per-unit terrain-projected soft contact & drop shadows (drawn strictly BEFORE
    //     translucent water & cloud layers so seabed/sea shadows sit beneath water & clouds!)
    // -------------------------------------------------------------------------
    DrawDioramaContactShadows(dev, d, floorZ);

    // -------------------------------------------------------------------------
    // 3. Translucent interior environmental layers: water/wakes, magma, cloud decks
    // -------------------------------------------------------------------------
    if (d->domeVb && d->domeIb && d->domeIdxCount >= 3u) {
        dev->SetTransform(D3DTS_WORLD, &id);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetTexture(0, NULL);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        dev->SetFVF(kDomeFvf);
        dev->SetStreamSource(0, d->domeVb, 0, sizeof(DomeVertex));
        dev->SetIndices(d->domeIb);

        if (d->waterRange.triCount > 0u) {
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->domeVertCount,
                                      d->waterRange.firstIndex, d->waterRange.triCount);
        }
        if (d->magmaRange.triCount > 0u) {
            // Polar-aligned magma shimmer with negative depth bias + live molten breathing pulse!
            const float pulse = 0.72f + 0.28f * std::sin(static_cast<float>(d->state.simTime[kThemeVolcanic]) * 2.1f);
            const unsigned pByte = FloatToByte(pulse * 255.0f);
            dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(-0.00004f));
            dev->SetRenderState(D3DRS_TEXTUREFACTOR, PackArgb(pByte, 255u, 255u, 255u));
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->domeVertCount,
                                      d->magmaRange.firstIndex, d->magmaRange.triCount);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xffffffffu);
            dev->SetRenderState(D3DRS_DEPTHBIAS, FloatBits(0.0f));
        }
        if (d->cloudRange.triCount > 0u) {
            // Gentle slow clockwise drift of the 3 off-centre Skycarrier cloud banks around table centre
            const DioramaSpec &sky = kDioramas[kThemeSkycarrier];
            const float sx = CeMuseumWorld::kEntranceX + sky.localX;
            const float sy = CeMuseumWorld::kEntranceY + sky.localY;
            const float ang = static_cast<float>(d->state.simTime[kThemeSkycarrier]) * 0.055f;
            const float ca = std::cos(ang), sa = std::sin(ang);
            D3DMATRIX cloudM = id;
            cloudM._11 =  ca; cloudM._12 = sa;
            cloudM._21 = -sa; cloudM._22 = ca;
            cloudM._41 = sx - (sx * ca - sy * sa);
            cloudM._42 = sy - (sx * sa + sy * ca);
            dev->SetTransform(D3DTS_WORLD, &cloudM);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->domeVertCount,
                                      d->cloudRange.firstIndex, d->cloudRange.triCount);
            dev->SetTransform(D3DTS_WORLD, &id);
        }
    }

    // -------------------------------------------------------------------------
    // 4. Combat VFX (smoke puffs, curved arcs, 3D ribbons, miniature starbursts)
    //    & bevelled lectern status jewels - strictly BEFORE the blown-glass dome!
    // -------------------------------------------------------------------------
    DrawDioramaVfx(dev, d, floorZ);

    // -------------------------------------------------------------------------
    // 5. Optical Blown-Glass Domes (48x16, front-face D3DCULL_CW only!):
    //    Pass A: ultra-clear ~4-8% tinted crystal shell
    //    Pass B: refined view-dependent hardware specular skylight gleam (Power = 144)
    // -------------------------------------------------------------------------
    if (d->domeVb && d->domeIb && d->domeGlassRange.triCount > 0u) {
        dev->SetTransform(D3DTS_WORLD, &id);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetTexture(0, NULL);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        dev->SetFVF(kDomeFvf);
        dev->SetStreamSource(0, d->domeVb, 0, sizeof(DomeVertex));
        dev->SetIndices(d->domeIb);

        // Pass A: Ultra-clear tinted blown-glass shell (front-face only)
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->domeVertCount,
                                  d->domeGlassRange.firstIndex, d->domeGlassRange.triCount);

        // Pass B: Live view-dependent hardware specular skylight reflection (additive ONE/ONE)
        auto setGlassLight = [&](DWORD idx, float dx, float dy, float dz, float sr, float sg, float sb) {
            const float l = std::sqrt(dx * dx + dy * dy + dz * dz);
            D3DLIGHT9 lt = {};
            lt.Type = D3DLIGHT_DIRECTIONAL;
            lt.Direction.x = dx / l; lt.Direction.y = dy / l; lt.Direction.z = dz / l;
            lt.Specular.r = sr; lt.Specular.g = sg; lt.Specular.b = sb; lt.Specular.a = 1.0f;
            dev->SetLight(idx, &lt);
            dev->LightEnable(idx, TRUE);
        };
        setGlassLight(0, -0.45f,  0.40f, 0.80f, 0.42f, 0.40f, 0.36f);
        setGlassLight(1,  0.60f, -0.48f, 0.64f, 0.24f, 0.32f, 0.40f);
        for (DWORD li = 2; li < 8; ++li) dev->LightEnable(li, FALSE);

        D3DMATERIAL9 glassMat = {};
        glassMat.Specular.r = 0.42f; glassMat.Specular.g = 0.40f; glassMat.Specular.b = 0.36f; glassMat.Specular.a = 1.0f;
        glassMat.Power = 144.0f;
        dev->SetMaterial(&glassMat);

        dev->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(0, 0, 0));
        dev->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRS_LIGHTING, TRUE);
        dev->SetRenderState(D3DRS_NORMALIZENORMALS, TRUE);
        dev->SetRenderState(D3DRS_SPECULARENABLE, TRUE);
        dev->SetRenderState(D3DRS_LOCALVIEWER, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, d->domeVertCount,
                                  d->domeGlassRange.firstIndex, d->domeGlassRange.triCount);
    }

    // Complete D3D9 state teardown for sibling draws sharing the Museum Hall state block
    // (restores Atrium light rig, neutral material, blend modes, alpha/sampler/TSS state cleanly).
    SetupAtriumPedestalLights(dev);
    D3DMATERIAL9 neutralMat = {};
    neutralMat.Diffuse.r = neutralMat.Diffuse.g = neutralMat.Diffuse.b = neutralMat.Diffuse.a = 1.0f;
    neutralMat.Ambient = neutralMat.Diffuse;
    dev->SetMaterial(&neutralMat);
    dev->SetTransform(D3DTS_WORLD, &id);
    dev->SetStreamSource(0, NULL, 0, 0);
    dev->SetIndices(NULL);
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xffffffffu);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(54, 52, 50));
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_NORMALIZENORMALS, FALSE);
    dev->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
    dev->SetRenderState(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1);
    dev->SetRenderState(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
    dev->SetRenderState(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_LOCALVIEWER, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHAREF, 0);
    dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

    if (saved) {
        saved->Apply();
        CeMuseumRestoreEngineRenderState();
    }
}

} // namespace CeMuseumDiorama

extern "C" void PortCeMuseumDioramaDeleteDeviceObjects(void) {
    if (CeMuseumDiorama::gDio) {
        CeMuseumDiorama::ReleaseUnitAssets(CeMuseumDiorama::gDio);
        CeMuseumDiorama::ReleaseStageBuffers(CeMuseumDiorama::gDio);
    }
}

extern "C" void PortCeMuseumDioramaInvalidateStateBlock(void) {
    CeMuseumDiorama::ReleaseDioramaStateBlock(CeMuseumDiorama::gDio);
}
#else
#include "ce_museum_diorama.h"
namespace CeMuseumDiorama {
void RuntimeInit() {}
void RuntimeShutdown() {}
void RuntimeUpdate(CeMuseumTour::Wing, float, bool, float, float, float, float, float, float) {}
bool RuntimeHandleFire(bool, float) { return false; }
bool RuntimeIsAimingControl() { return false; }
bool RuntimeCue(float, float, float, float, CeMuseumTour::Wing, char *, unsigned, char *, unsigned, char *, unsigned) { return false; }
void RuntimeDraw(float, bool) {}
} // namespace CeMuseumDiorama

extern "C" void PortCeMuseumDioramaDeleteDeviceObjects(void) {}
extern "C" void PortCeMuseumDioramaInvalidateStateBlock(void) {}
#endif
