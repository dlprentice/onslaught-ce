// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_museum_turntable.cpp: On-demand wing-scoped Goodie 3D exhibit loader and
// rotating turntable renderer for the Grand Museum. Uses CChunkReader to load standalone
// goodie_NN_res_PC.aya assets into isolated slots (without touching CFEPGoodies or Level 100
// meshes) and renders via CMESHRENDERER::Render inside a local per-draw IDirect3DStateBlock9
// + LT.InvalidateAllStates() guard for full D3D9 Reset safety.
#ifdef CE_VERSION
#include "common.h"
#include "ltshell.h"
#include "renderinfo.h"
#include "state.h"
#include "Lights.h"
#include "chunker.h"
#include "resourceaccumulator.h"
#include "Texture.h"
#include "mesh.h"
#include "meshrenderer.h"
#include "ce_museum_turntable.h"
#include "ce_museum_render_state.h"
#include "ce_museum_cinema.h"
#include "ce_museum_world.h"
#include "../platform/common/portlog.h"
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" bool PortCeGoodieFiles(int goodie, const char **mesh, const char **picture, WCHAR *title);
extern "C" uint64_t PortCeD3dDeviceGeneration(void) __attribute__((weak));

namespace CeMuseumTurntable {
namespace {

enum { kGoodieTypeMesh = 1 }; // GT_MESH in FEPgoodies.h

// Hysteresis thresholds to prevent synchronous unload/reload thrashing when a visitor
// stands near a wing doorway or Atrium portal boundary.
constexpr float kWingSwitchDwellSeconds = 0.35f;
constexpr unsigned kWingSwitchDwellFrames = 4u;
constexpr float kWingSwitchCooldownSeconds = 0.60f;

struct ResidencyHysteresis {
    bool hasResident;
    CeMuseumTour::Wing residentWing;
    bool hasPending;
    CeMuseumTour::Wing pendingWing;
    float pendingSeconds;
    unsigned pendingFrames;
    float cooldownSeconds;
};

void ResetHysteresis(ResidencyHysteresis *h) {
    if (!h) return;
    h->hasResident = false;
    h->residentWing = CeMuseumTour::kWingCourtyard;
    h->hasPending = false;
    h->pendingWing = CeMuseumTour::kWingCourtyard;
    h->pendingSeconds = 0.0f;
    h->pendingFrames = 0u;
    h->cooldownSeconds = 0.0f;
}

bool StepWingResidencyPolicy(ResidencyHysteresis *h, CeMuseumTour::Wing requested,
                             float dtSeconds, bool paused) {
    if (!h) return false;
    const float dt = (dtSeconds > 0.0f) ? (dtSeconds > 0.25f ? 0.25f : dtSeconds) : 0.0f;
    if (!h->hasResident) {
        h->hasResident = true;
        h->residentWing = requested;
        h->hasPending = false;
        h->pendingWing = requested;
        h->pendingSeconds = 0.0f;
        h->pendingFrames = 0u;
        h->cooldownSeconds = 0.0f;
        return true;
    }
    if (paused) return false;
    if (h->cooldownSeconds > 0.0f) {
        h->cooldownSeconds -= dt;
        if (h->cooldownSeconds < 0.0f) h->cooldownSeconds = 0.0f;
    }
    if (requested == h->residentWing) {
        h->hasPending = false;
        h->pendingWing = requested;
        h->pendingSeconds = 0.0f;
        h->pendingFrames = 0u;
        return false;
    }
    if (!h->hasPending || h->pendingWing != requested) {
        h->hasPending = true;
        h->pendingWing = requested;
        h->pendingSeconds = dt;
        h->pendingFrames = 1u;
        return false;
    }
    h->pendingSeconds += dt;
    ++h->pendingFrames;
    if (h->cooldownSeconds > 0.0f) return false;
    if (h->pendingSeconds < kWingSwitchDwellSeconds || h->pendingFrames < kWingSwitchDwellFrames)
        return false;
    h->residentWing = requested;
    h->hasPending = false;
    h->pendingSeconds = 0.0f;
    h->pendingFrames = 0u;
    h->cooldownSeconds = kWingSwitchCooldownSeconds;
    return true;
}

struct LoadedGoodie {
    CMesh *mesh;
    CTEXTURE **textures;
    int numTextures;
    bool attempted;
};

BankState gBank = {};
LoadedGoodie gLoaded[kManifestCount] = {};
ResidencyHysteresis gHysteresis = {};
bool gAllPreloaded = false;
IDirect3DStateBlock9 *gStateBlock = NULL;
IDirect3DDevice9 *gStateBlockDevice = NULL;
uint64_t gStateBlockGen = 0u;

uint64_t CurrentTurntableDeviceGen() {
    return PortCeD3dDeviceGeneration ? PortCeD3dDeviceGeneration() : 0u;
}

void ReleaseTurntableStateBlock() {
    if (gStateBlock) {
        IDirect3DStateBlock9 *savedState = gStateBlock;
        gStateBlock = NULL;
        savedState->Release();
    }
    gStateBlockDevice = NULL;
    gStateBlockGen = 0u;
}

IDirect3DStateBlock9 *EnsureTurntableStateBlock(IDirect3DDevice9 *dev) {
    if (!dev) return NULL;
    const uint64_t gen = CurrentTurntableDeviceGen();
    if (gStateBlock && (gStateBlockDevice != dev || gStateBlockGen != gen))
        ReleaseTurntableStateBlock();
    if (!gStateBlock) {
        if (SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &gStateBlock)) && gStateBlock) {
            gStateBlockDevice = dev;
            gStateBlockGen = gen;
        }
    }
    return gStateBlock;
}

bool FileReadable(const char *path) {
    if (!path || !*path) return false;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

void ForceDeleteMeshChain(CMesh *mesh) {
    while (mesh) {
        CMesh *next = mesh->mNextInChain;
        if (next) {
            // Detach LOD child before deleting parent so ~CMesh() does not double-Release,
            // and delete every link in the chain before slot.textures[] are torn down.
            mesh->mNextInChain = NULL;
            next->Release();
        }
        mesh->ForceDelete();
        mesh = next;
    }
}

void FreeSlotMesh(unsigned index) {
    if (index >= kManifestCount) return;
    LoadedGoodie &slot = gLoaded[index];
    if (slot.mesh) {
        CMesh *root = slot.mesh;
        slot.mesh = NULL;
        root->Release();
        ForceDeleteMeshChain(root);
    }
}

void FreeSlot(unsigned index) {
    if (index >= kManifestCount) return;
    LoadedGoodie &slot = gLoaded[index];
    if (slot.mesh) {
        CMesh *root = slot.mesh;
        slot.mesh = NULL;
        root->Release();
        ForceDeleteMeshChain(root);
    }
    if (slot.textures) {
        for (int i = 0; i < slot.numTextures; ++i) {
            CTEXTURE *tex = slot.textures[i];
            if (!tex) continue;
            slot.textures[i] = NULL;
            tex->Release();
            if (tex->mRefCount <= 0) {
                tex->ForceDeleteVBuffer();
                CTEXTURE::mForceDeleting = TRUE;
                tex->ForceDelete();
                CTEXTURE::mForceDeleting = FALSE;
            }
        }
        delete[] slot.textures;
        slot.textures = NULL;
    }
    slot.numTextures = 0;
    slot.attempted = false;
    gBank.slots[index].loaded = false;
    gBank.slots[index].missing = false;
}

void FreeAllSlots() {
    // Pass 1: tear down ALL meshes across all 45 resident slots while every texture is alive,
    // so any texture shared across slots has its mesh refs released cleanly before Pass 2.
    for (unsigned i = 0; i < kManifestCount; ++i) FreeSlotMesh(i);
    // Pass 2: release slot texture arrays (only ForceDeleting textures once mRefCount <= 0).
    for (unsigned i = 0; i < kManifestCount; ++i) FreeSlot(i);
    ResetHysteresis(&gHysteresis);
    gAllPreloaded = false;
}

bool LoadSlot(unsigned index) {
    if (index >= kManifestCount) return false;
    LoadedGoodie &slot = gLoaded[index];
    if (slot.mesh) return true;
    if (slot.attempted) return false;
    slot.attempted = true;

    const Spec &sp = kManifest[index];
    // Pre-check both the goodie archive and its external mesh file so a missing retail file
    // degrades gracefully to a stone plaque instead of triggering a fatal resource error.
    const char *meshName = NULL, *picName = NULL;
    WCHAR titleBuf[256] = {};
    if (!PortCeGoodieFiles(sp.goodieId, &meshName, &picName, titleBuf) || !meshName || !meshName[0]) {
        gBank.slots[index].missing = true;
        return false;
    }
    char goodieFile[MAX_PATH] = {};
    CResourceAccumulator::GetFileName(goodieFile, -1000 - sp.goodieId, PC);
    char meshFile[MAX_PATH] = {};
    std::snprintf(meshFile, sizeof meshFile, "data\\resources\\meshes\\m_%s.aya", meshName);
    if (!FileReadable(goodieFile) || !FileReadable(meshFile)) {
        PortSessionLog(PORT_SESSION_GAME, false,
                       "museum turntable: %s (goodie %d) asset unavailable; showing plaque",
                       sp.title, sp.goodieId);
        gBank.slots[index].missing = true;
        return false;
    }

    CChunkReader *reader = new(MEMTYPE_UNKNOWN) CChunkReader;
    if (!reader) {
        gBank.slots[index].missing = true;
        return false;
    }
    if (!reader->Open(goodieFile)) {
        delete reader;
        gBank.slots[index].missing = true;
        return false;
    }

    UINT tag = 0;
    bool ok = false;
    while ((tag = reader->GetNext()) != 0) {
        if (tag == MKID("GDIE")) {
            reader->GetNext();
            int number = -1;
            int gtype = -1;
            reader->Read(&number, sizeof(number), 1);
            reader->Read(&gtype, sizeof(gtype), 1);
            if (gtype == kGoodieTypeMesh) {
                reader->GetNext();
                int numTex = 0;
                reader->Read(&numTex, sizeof(numTex), 1);
                if (numTex >= 0 && numTex <= 64) {
                    if (numTex > 0) {
                        slot.textures = new(MEMTYPE_TEXTURE) CTEXTURE *[numTex];
                        slot.numTextures = numTex;
                        for (int t = 0; t < numTex; ++t) {
                            slot.textures[t] = NULL;
                            reader->GetNext();
                            CTEXTURE *tex = CTEXTURE::Deserialize(0, reader);
                            if (tex) {
                                tex->AddRef();
                                slot.textures[t] = tex;
                            }
                        }
                    }
                    reader->GetNext();
                    CMesh *mesh = CMesh::Deserialize(reader, 0);
                    if (mesh && mesh->mNumParts > 0 && mesh->mBoundingBox && mesh->mBoundingBox->mValid) {
                        mesh->AddRef();
                        slot.mesh = mesh;
                        ok = true;
                    } else if (mesh) {
                        mesh->AddRef();
                        mesh->Release();
                        ForceDeleteMeshChain(mesh);
                    }
                }
            }
            break;
        } else {
            reader->Skip();
        }
    }
    reader->Close();
    delete reader;

    if (!ok) {
        FreeSlot(index);
        slot.attempted = true;
        gBank.slots[index].missing = true;
        return false;
    }
    gBank.slots[index].loaded = true;
    gBank.slots[index].missing = false;
    return true;
}

void EnsureAllSlotsLoaded() {
    if (gAllPreloaded) return;
    if (!LT.GetDevice()) return;
    gAllPreloaded = true;
    unsigned loadedCount = 0;
    for (unsigned i = 0; i < kManifestCount; ++i) {
        if (loadedCount >= static_cast<unsigned>(kMaxResidentGoodies)) break;
        if (LoadSlot(i)) ++loadedCount;
    }
    PortSessionLog(PORT_SESSION_GAME, false,
                   "museum turntables: preloaded %u of %u 3D Goodie exhibits across all wings",
                   loadedCount, static_cast<unsigned>(kManifestCount));
}

void SyncWingResidency(CeMuseumTour::Wing wing, float dtSeconds, bool paused) {
    EnsureAllSlotsLoaded();
    if (!StepWingResidencyPolicy(&gHysteresis, wing, dtSeconds, paused)) return;
    gBank.residentWing = gHysteresis.residentWing;
}

struct StudVertex { float x, y, z; DWORD colour; };

void AppendStudIndicator(StudVertex *batch, unsigned &used, unsigned cap,
                         unsigned index, float floorZ, bool hovered, bool paused) {
    float sx, sy, sz;
    StudPosition(index, &sx, &sy, &sz);
    const float wx = CeMuseumWorld::kEntranceX + sx;
    const float wy = CeMuseumWorld::kEntranceY + sy;
    const float wz = floorZ - sz;
    const float r = hovered ? 0.14f : 0.11f;
    const DWORD col = hovered ? 0xffffeb90 : (paused ? 0xff62a4dc : 0xffe4bc64);
    const DWORD rim = 0xff4c5864;
    const DWORD brassBase = 0xffb8924c;

    auto emitBox = [&](float cx, float cy, float cz, float hx, float hy, float hz, DWORD c) {
        if (used + 30u > cap) return;
        const float x0 = cx - hx, x1 = cx + hx, y0 = cy - hy, y1 = cy + hy, z0 = cz - hz, z1 = cz + hz;
        const StudVertex tris[30] = {
            {x0,y0,z0,c},{x1,y0,z0,c},{x1,y1,z0,c}, {x0,y0,z0,c},{x1,y1,z0,c},{x0,y1,z0,c},
            {x0,y0,z1,c},{x1,y0,z1,c},{x1,y0,z0,c}, {x0,y0,z1,c},{x1,y0,z0,c},{x0,y0,z0,c},
            {x1,y0,z1,c},{x1,y1,z1,c},{x1,y1,z0,c}, {x1,y0,z1,c},{x1,y1,z0,c},{x1,y0,z0,c},
            {x1,y1,z1,c},{x0,y1,z1,c},{x0,y1,z0,c}, {x1,y1,z1,c},{x0,y1,z0,c},{x1,y1,z0,c},
            {x0,y1,z1,c},{x0,y0,z1,c},{x0,y0,z0,c}, {x0,y1,z1,c},{x0,y0,z0,c},{x0,y1,z0,c},
        };
        std::memcpy(&batch[used], tris, sizeof(tris));
        used += 30u;
    };
    // Dressed slate stanchion with brass foot collar and interactive brass stud cap
    emitBox(wx, wy, floorZ - 0.06f, 0.12f, 0.12f, 0.06f, brassBase);
    emitBox(wx, wy, floorZ - 0.54f, 0.065f, 0.065f, 0.44f, rim);
    emitBox(wx, wy, wz, r, r, 0.06f, col);
}

struct PanoramaTexVertex { float x, y, z; DWORD colour; float u, v; };
struct PanoramaFlatVertex { float x, y, z; DWORD colour; };

static unsigned ResolvePanoramaPanels(const LoadedGoodie &slot, IDirect3DTexture9 *out[kPanoramaPanelCount]) {
    for (unsigned i = 0u; i < kPanoramaPanelCount; ++i) out[i] = NULL;
    if (!slot.textures || slot.numTextures <= 0) return 0u;
    unsigned filled = 0u;
    for (int t = 0; t < slot.numTextures; ++t) {
        CTEXTURE *ct = slot.textures[t];
        if (!ct) continue;
        IDirect3DTexture9 *d3dTex = ct->GetTexture();
        if (!d3dTex) continue;
        const int section = ParsePanoramaSection(ct->GetName());
        const int displaySlot = PanoramaSlotForSection(section);
        if (displaySlot < 0 || displaySlot >= int(kPanoramaPanelCount)) continue;
        if (!out[displaySlot]) {
            out[displaySlot] = d3dTex;
            ++filled;
        }
    }
    return filled;
}

// Renders goodie 76 (Lost Toys Team Panorama) as a large flat framed gallery wall mural on the
// Atrium South Wall East (x [6.95..14.95], y = 20.370, facing +Y North) stitched in the true
// retail 360-degree seam order section01 -> section02 -> section03 -> section05 -> section04
// at the authentic retail 1.885:1 per-panel aspect ratio, with optional seamless horizontal pan.
void DrawPanoramaMonument(IDirect3DDevice9 *dev, unsigned index, float floorZ) {
    if (!dev || index >= kManifestCount) return;
    constexpr float kTwoPi = 6.283185307f;
    const float yawRad = gBank.slots[index].yawRad;
    const float wxMin = CeMuseumWorld::kEntranceX + kPanoramaMuralMinX;
    const float wxMax = CeMuseumWorld::kEntranceX + kPanoramaMuralMaxX;
    const float wy = CeMuseumWorld::kEntranceY + kPanoramaMuralY;
    const float halfH = 0.5f * kPanoramaMuralHeight;
    // Native Z points downward: smaller Z is higher above floorZ.
    const float zTop = floorZ - (kPanoramaMuralCenterZ + halfH);
    const float zBot = floorZ - (kPanoramaMuralCenterZ - halfH);

    D3DMATRIX world = {}, view = {}, proj = {};
    world._11 = world._22 = world._33 = world._44 = 1.0f;
    RENDERINFO.GetView(&view);
    RENDERINFO.GetProjection(&proj);
    dev->SetVertexShader(NULL);
    dev->SetPixelShader(NULL);
    dev->SetTransform(D3DTS_WORLD, &world);
    dev->SetTransform(D3DTS_VIEW, &view);
    dev->SetTransform(D3DTS_PROJECTION, &proj);
    dev->SetTexture(1, NULL);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_RANGEFOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_NONE);
    dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_NONE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    const float zeroBias = 0.0f;
    dev->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD *>(&zeroBias));
    dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD *>(&zeroBias));
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    IDirect3DTexture9 *panels[kPanoramaPanelCount] = {};
    const unsigned panelCount = ResolvePanoramaPanels(gLoaded[index], panels);
    if (panelCount == kPanoramaPanelCount) {
        D3DCAPS9 caps = {};
        const bool hasAniso = SUCCEEDED(dev->GetDeviceCaps(&caps)) &&
            (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC) != 0 &&
            caps.MaxAnisotropy > 1u;
        const DWORD maxAniso = hasAniso ? (caps.MaxAnisotropy > 8u ? 8u : caps.MaxAnisotropy) : 1u;
        dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, hasAniso ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAXANISOTROPY, maxAniso);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);

        // On the +Y-facing Atrium South Wall, viewer facing South (-Y) sees +X on the left and -X on the right.
        // Map normalized screen-left->right coordinate t in [0..1] to wx = wxMax - t * kPanoramaMuralWidth,
        // offset by kPanoramaSeamYawRad so the 360-degree wrap edge lands in an empty office gap between people.
        float phase = std::fmod((yawRad + kPanoramaSeamYawRad) / kTwoPi, 1.0f);
        if (phase < 0.0f) phase += 1.0f;
        const float panelSpan = 1.0f / float(kPanoramaPanelCount);

        auto drawSubQuad = [&](IDirect3DTexture9 *tex, float tL, float tR, float uL, float uR) {
            if (!tex || !(tR > tL + 1e-5f)) return;
            const float xL = wxMax - tL * kPanoramaMuralWidth;
            const float xR = wxMax - tR * kPanoramaMuralWidth;
            const PanoramaTexVertex tl = {xL, wy, zTop, 0xffffffffu, uL, 0.0f};
            const PanoramaTexVertex tr = {xR, wy, zTop, 0xffffffffu, uR, 0.0f};
            const PanoramaTexVertex bl = {xL, wy, zBot, 0xfff6f4f0u, uL, 1.0f};
            const PanoramaTexVertex br = {xR, wy, zBot, 0xfff6f4f0u, uR, 1.0f};
            const PanoramaTexVertex tris[6] = {tl, tr, br, tl, br, bl};
            dev->SetTexture(0, tex);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2u, tris, sizeof(PanoramaTexVertex));
        };

        for (unsigned p = 0u; p < kPanoramaPanelCount; ++p) {
            float t0 = float(p) * panelSpan - phase;
            if (t0 < 0.0f) t0 += 1.0f;
            const float t1 = t0 + panelSpan;
            if (t1 <= 1.0f + 1e-5f) {
                drawSubQuad(panels[p], t0, t1 > 1.0f ? 1.0f : t1, 0.0f, 1.0f);
            } else {
                const float uSplit = (1.0f - t0) / panelSpan;
                drawSubQuad(panels[p], t0, 1.0f, 0.0f, uSplit);
                drawSubQuad(panels[p], 0.0f, t1 - 1.0f, uSplit, 1.0f);
            }
        }
        return;
    }

    // Clean honed-slate fallback plate when retail goodie 76 textures are unavailable.
    const PanoramaFlatVertex tl = {wxMax, wy, zTop, 0xff2b343eu};
    const PanoramaFlatVertex tr = {wxMin, wy, zTop, 0xff2b343eu};
    const PanoramaFlatVertex bl = {wxMax, wy, zBot, 0xff1c232au};
    const PanoramaFlatVertex br = {wxMin, wy, zBot, 0xff1c232au};
    const PanoramaFlatVertex tris[6] = {tl, tr, br, tl, br, bl};
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2u, tris, sizeof(PanoramaFlatVertex));
}

} // namespace

void RuntimeInit() {
    ReleaseTurntableStateBlock();
    FreeAllSlots();
    Reset(&gBank);
    EnsureAllSlotsLoaded();
}

void RuntimeShutdown() {
    ReleaseTurntableStateBlock();
    FreeAllSlots();
    Reset(&gBank);
}

void RuntimeUpdate(CeMuseumTour::Wing wing, float dtSeconds, bool paused,
                   float eyeX, float eyeY, float eyeZ,
                   float aimX, float aimY, float aimZ) {
    if (!gBank.initialized) Reset(&gBank);
    if (paused) {
        gBank.fireHeld = false;
        gBank.fireCaptured = false;
    }
    SyncWingResidency(wing, dtSeconds, paused);
    StepRotation(&gBank, dtSeconds, paused);
    gBank.hoveredIndex = PickStud(eyeX, eyeY, eyeZ, aimX, aimY, aimZ, wing);
}

bool RuntimeHandleFire(bool release, float value) {
    if (!gBank.initialized) return false;
    const bool usable = gBank.hoveredIndex >= 0 && static_cast<unsigned>(gBank.hoveredIndex) < kManifestCount;
    const CeCinemaRoom::FireIntent intent = CeCinemaRoom::FireEdge(
        release || value <= 0.0f, usable, gBank.fireHeld, gBank.fireCaptured);
    if (intent == CeCinemaRoom::FireIntent::Operate && usable) {
        TogglePause(&gBank, gBank.hoveredIndex);
        PortSessionLog(PORT_SESSION_GAME, false,
                       "museum turntable: %s %s",
                       kManifest[gBank.hoveredIndex].title,
                       gBank.slots[gBank.hoveredIndex].paused ? "paused" : "resumed");
        return true;
    }
    return intent != CeCinemaRoom::FireIntent::Ordinary;
}

bool RuntimeIsAimingControl() {
    return gBank.initialized && gBank.hoveredIndex >= 0;
}

bool RuntimeCue(float visitorX, float visitorY, float fwdX, float fwdY,
                CeMuseumTour::Wing wing,
                char *title, unsigned titleCap,
                char *line, unsigned lineCap,
                char *note, unsigned noteCap) {
    if (!gBank.initialized || !title || !titleCap || !line || !lineCap) return false;
    int idx = gBank.hoveredIndex;
    const bool atStud = idx >= 0 && static_cast<unsigned>(idx) < kManifestCount;
    if (!atStud) idx = FocusExhibit(visitorX, visitorY, fwdX, fwdY, wing);
    if (idx < 0 || static_cast<unsigned>(idx) >= kManifestCount) return false;
    const Spec &sp = kManifest[idx];
    std::snprintf(title, titleCap, "%s", sp.title);
    std::snprintf(line, lineCap, "%s", atStud ? sp.category : sp.caption);
    if (note && noteCap) {
        const bool isMural = (sp.style == kStageMural);
        if (gBank.slots[idx].missing)
            std::snprintf(note, noteCap, "%s",
                          isMural ? "Panorama artwork unavailable in this install."
                                  : "3D display model unavailable in this install.");
        else if (atStud)
            std::snprintf(note, noteCap, "%s",
                          isMural
                              ? (gBank.slots[idx].paused
                                     ? "Panoramic mural paused. Press Fire to pan across the studio."
                                     : "Panoramic mural panning. Press Fire to pause.")
                              : (gBank.slots[idx].paused
                                     ? "Turntable paused. Press Fire to resume rotation."
                                     : "Turntable rotating. Press Fire to pause rotation."));
        else
            std::snprintf(note, noteCap, "%s - aim at the brass stud to %s %s.",
                          sp.category,
                          gBank.slots[idx].paused ? "resume" : "pause",
                          isMural ? "panning" : "rotation");
    }
    return true;
}

void RuntimeDraw(float floorZ) {
    if (!gBank.initialized) return;
    IDirect3DDevice9 *dev = LT.GetDevice();
    if (!dev) return;
    EnsureAllSlotsLoaded();

    bool anyResident = false;
    bool anyMesh = false;
    for (unsigned i = 0; i < kManifestCount; ++i) {
        if (!ShouldBeResident(i, gBank.residentWing)) continue;
        anyResident = true;
        if (gLoaded[i].mesh || kManifest[i].style == kStageMural ||
            (kManifest[i].goodieId == 76 && gLoaded[i].textures && gLoaded[i].numTextures > 0))
            anyMesh = true;
    }
    if (!anyResident) return;

    // Reuse one cached D3D9 state block for both brass control studs and resident 3D Goodie meshes.
    IDirect3DStateBlock9 *savedState = EnsureTurntableStateBlock(dev);
    if (!savedState || FAILED(savedState->Capture())) return;

    // 1. Draw interactive brass control studs (simple unlit geometry)
    {
        D3DMATRIX world = {}, view, proj;
        world._11 = world._22 = world._33 = world._44 = 1.0f;
        RENDERINFO.GetView(&view);
        RENDERINFO.GetProjection(&proj);
        dev->SetVertexShader(NULL);
        dev->SetPixelShader(NULL);
        dev->SetTransform(D3DTS_WORLD, &world);
        dev->SetTransform(D3DTS_VIEW, &view);
        dev->SetTransform(D3DTS_PROJECTION, &proj);
        dev->SetTexture(0, NULL);
        dev->SetTexture(1, NULL);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        // Batch all 45 brass control stud stanchions into ONE single DrawPrimitiveUP call!
        constexpr unsigned kStudBatchCap = kManifestCount * 90u;
        static StudVertex studBatch[kStudBatchCap];
        unsigned studUsed = 0u;
        for (unsigned i = 0; i < kManifestCount; ++i) {
            if (!ShouldBeResident(i, gBank.residentWing)) continue;
            AppendStudIndicator(studBatch, studUsed, kStudBatchCap, i, floorZ,
                                gBank.hoveredIndex == static_cast<int>(i), gBank.slots[i].paused);
        }
        if (studUsed >= 3u)
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, studUsed / 3u, studBatch, sizeof(StudVertex));
    }

    // 2. Render each resident 3D Goodie mesh inside the same state guard
    if (!anyMesh) {
        savedState->Apply();
        CeMuseumRestoreEngineRenderState();
        return;
    }

    // Step 1 drew brass studs directly through raw `dev->` calls (FVF without UVs,
    // CULLMODE=NONE, ALPHATEST=FALSE, COLOROP=SELECTARG1/DIFFUSE, LIGHTING=FALSE).
    // Invalidate LT and RENDERINFO caches before step 2 so cached state from
    // CeMuseumRestoreEngineRenderState() cannot cause LT/RENDERINFO to elide updates.
    LT.InvalidateAllStates();
    RENDERINFO.mWorldChanged = true;
    RENDERINFO.mViewChanged = true;
    RENDERINFO.mProjectionChanged = true;
    RENDERINFO.mFVFChanged = true;

    // Save RENDERINFO cached lighting/fog state alongside the D3D9 state block
    D3DMATRIX savedWorld;
    RENDERINFO.GetWorld(&savedWorld);
    const DWORD savedAmbient = RENDERINFO.mAmbient;
    const bool savedLighting = RENDERINFO.mUnknown2ed;
    const bool savedFog = RENDERINFO.mFogEnabled;
    CLight savedLights[8];
    bool savedLightEnable[8];
    for (SINT li = 0; li < 8; ++li) {
        savedLights[li] = RENDERINFO.mLights[li];
        savedLightEnable[li] = RENDERINFO.mLightEnable[li];
    }

    // Balanced 3-point gallery lighting calibrated for D3DTOP_MODULATE2X (warm key + cool fill + rim)
    CLight light;
    RENDERINFO.SetAmbient(0x00262a32);
    FVector dir1(-0.55f, 0.55f, 0.62f);
    dir1.Normalise();
    light.Init(LIGHT_DIRECTIONAL, dir1, 0.62f, 0.56f, 0.48f);
    RENDERINFO.SetLight(0, &light);
    RENDERINFO.SetLightEnable(0, TRUE);

    FVector dir2(0.65f, -0.45f, 0.55f);
    dir2.Normalise();
    light.Init(LIGHT_DIRECTIONAL, dir2, 0.34f, 0.40f, 0.52f);
    RENDERINFO.SetLight(1, &light);
    RENDERINFO.SetLightEnable(1, TRUE);

    FVector dir3(0.0f, 0.2f, 0.95f);
    dir3.Normalise();
    light.Init(LIGHT_DIRECTIONAL, dir3, 0.28f, 0.29f, 0.30f);
    RENDERINFO.SetLight(2, &light);
    RENDERINFO.SetLightEnable(2, TRUE);
    for (SINT li = 3; li < 8; ++li) RENDERINFO.SetLightEnable(li, FALSE);

    RENDERINFO.SetLightingEnabled(TRUE);
    RENDERINFO.SetFogEnabled(false);

    LT.D3D_SetMaterial(STATE.GetDefaultMaterial());
    LT.SRS(D3DRS_ZENABLE, D3DZB_TRUE);
    LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
    LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
    LT.SRS(D3DRS_FILLMODE, D3DFILL_SOLID);
    LT.SRS(D3DRS_NORMALIZENORMALS, TRUE);
    LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
    LT.SetAlphaRef(8);
    LT.SRS(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
    LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    LT.SRS(D3DRS_COLORVERTEX, TRUE);
    LT.SRS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
    LT.SRS(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1);
    LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    LT.SetModulate(0);
    LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    LT.STS(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    LT.STS(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    LT.STS(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    RENDERINFO.STS(0, TSS_ADDRESSU, TADDRESS_WRAP);
    RENDERINFO.STS(0, TSS_ADDRESSV, TADDRESS_WRAP);
    RENDERINFO.Apply();

    const SINT alphaWas = CMESHRENDERER::GetRenderAlpha();
    const ERenderMode modeWas = CMESHRENDERER::GetRenderMode();
    CMESHRENDERER::SetRenderAlpha(255);
    CMESHRENDERER::SetRenderMode(R_Normal);

    int panoramaSlot = -1;
    for (unsigned i = 0; i < kManifestCount; ++i) {
        if (!ShouldBeResident(i, gBank.residentWing)) continue;
        const Spec &sp = kManifest[i];
        if (sp.goodieId == 76 || sp.style == kStageMural) {
            panoramaSlot = static_cast<int>(i);
            continue;
        }
        CMesh *mesh = gLoaded[i].mesh;
        if (!mesh || !mesh->mBoundingBox || !mesh->mBoundingBox->mValid) continue;

        const CBoundingBox *box = mesh->mBoundingBox;
        const float spanXY = 2.0f * std::sqrt(box->mAxes.X * box->mAxes.X + box->mAxes.Y * box->mAxes.Y);
        const float span = spanXY > (2.0f * box->mAxes.Z) ? spanXY : (2.0f * box->mAxes.Z);
        const float scale = ComputeScale(span, sp.targetSpan);

        FMatrix rot;
        rot.MakeRotationF(gBank.slots[i].yawRad, 0.0f, sp.bankRad);
        FMatrix scaledOri = rot * scale;

        // Place rotated bounding box bottom cleanly on top of the plinth / flight pylon (native Z counts downward!).
        const float lowestZ = box->mOrigin.Z + box->mAxes.Z;
        const float halfH = (std::fabs(rot.Row[2].X) * box->mAxes.X +
                             std::fabs(rot.Row[2].Y) * box->mAxes.Y +
                             std::fabs(rot.Row[2].Z) * box->mAxes.Z) * scale;
        const FVector localCentre(box->mOrigin.X, box->mOrigin.Y, lowestZ - box->mAxes.Z);
        const FVector offset = scaledOri * localCentre;

        const float wx = CeMuseumWorld::kEntranceX + sp.localX;
        const float wy = CeMuseumWorld::kEntranceY + sp.localY;
        const float plinthZ = floorZ - sp.plinthTopZ;
        FVector pos(wx - offset.X, wy - offset.Y, plinthZ - halfH - offset.Z);

        CMESHRENDERER::Render(&pos, &scaledOri, mesh, NULL, NULL, 0, FALSE, 0);
    }

    CMESHRENDERER::SetRenderAlpha(alphaWas);
    CMESHRENDERER::SetRenderMode(modeWas);

    if (panoramaSlot >= 0) {
        DrawPanoramaMonument(dev, static_cast<unsigned>(panoramaSlot), floorZ);
    }

    savedState->Apply();
    LT.InvalidateAllStates();
    RENDERINFO.SetAmbient(savedAmbient);
    for (SINT li = 0; li < 8; ++li) {
        RENDERINFO.SetLight(li, &savedLights[li]);
        RENDERINFO.SetLightEnable(li, savedLightEnable[li]);
    }
    RENDERINFO.SetLightingEnabled(savedLighting);
    RENDERINFO.SetFogEnabled(savedFog);
    RENDERINFO.mWorld = *(SRenderMatrix *)&savedWorld;
    // savedState->Apply() reverts D3D9 transforms/fog/FVF to before our Apply() ran; mark
    // RENDERINFO dirty so subsequent WORLD.Render() native exhibits receive the live view/proj.
    RENDERINFO.mWorldChanged = true;
    RENDERINFO.mViewChanged = true;
    RENDERINFO.mProjectionChanged = true;
    RENDERINFO.mFogStartChanged = true;
    RENDERINFO.mFogEndChanged = true;
    RENDERINFO.mFogDensityChanged = true;
    RENDERINFO.mFVFChanged = true;
    RENDERINFO.Apply();
    // The world renderer's own between-pass defaults, sent through LT so its
    // cache (just invalidated) and the device agree again.
    LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
    LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
    LT.SetModulate(0);
}

} // namespace CeMuseumTurntable

extern "C" void PortCeMuseumTurntableDeleteDeviceObjects(void) {
    CeMuseumTurntable::ReleaseTurntableStateBlock();
}

extern "C" void PortCeMuseumTurntableInvalidateStateBlock(void) {
    CeMuseumTurntable::ReleaseTurntableStateBlock();
}
#else
#include "ce_museum_turntable.h"
namespace CeMuseumTurntable {
void RuntimeInit() {}
void RuntimeShutdown() {}
void RuntimeUpdate(CeMuseumTour::Wing, float, bool, float, float, float, float, float, float) {}
bool RuntimeHandleFire(bool, float) { return false; }
bool RuntimeIsAimingControl() { return false; }
bool RuntimeCue(float, float, float, float, CeMuseumTour::Wing, char *, unsigned, char *, unsigned, char *, unsigned) { return false; }
void RuntimeDraw(float) {}
} // namespace CeMuseumTurntable

extern "C" void PortCeMuseumTurntableInvalidateStateBlock(void) {}
#endif
