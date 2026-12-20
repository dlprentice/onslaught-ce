#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Real-geometry host regression suite for Grand Museum floor Z-fighting, Lost Toys Team Panorama
mural (seam order 01->02->03->05->04 & 1.885:1 aspect), and coastal headland terrain generation."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
GAME = ROOT / "port/game"
HALL_CPP = GAME / "ce_museum_hall.cpp"
TURNTABLE_H = GAME / "ce_museum_turntable.h"
TURNTABLE_CPP = GAME / "ce_museum_turntable.cpp"
TEXTURES_CPP = GAME / "ce_museum_textures.cpp"
CINEMA_INC = GAME / "ce_museum_cinema.inc"


def extract_braced_function(src: str, signature: str) -> str:
    idx = src.index(signature)
    brace = src.index("{", idx)
    depth = 0
    in_str = False
    in_chr = False
    in_line = False
    in_block = False
    i = brace
    n = len(src)
    while i < n:
        c = src[i]
        nxt = src[i + 1] if i + 1 < n else ""
        if in_line:
            if c == "\n":
                in_line = False
        elif in_block:
            if c == "*" and nxt == "/":
                in_block = False
                i += 1
        elif in_str:
            if c == "\\":
                i += 1
            elif c == '"':
                in_str = False
        elif in_chr:
            if c == "\\":
                i += 1
            elif c == "'":
                in_chr = False
        else:
            if c == "/" and nxt == "/":
                in_line = True
                i += 1
            elif c == "/" and nxt == "*":
                in_block = True
                i += 1
            elif c == '"':
                in_str = True
            elif c == "'":
                in_chr = True
            elif c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    return src[idx:i + 1]
        i += 1
    raise RuntimeError(f"Unmatched braces while extracting {signature}")


def build_floor_audit_source(hall_src: str) -> str:
    mat_enum = extract_braced_function(hall_src, "enum Material") + ";\n"

    helpers_start = hall_src.index("void LocalBox(")
    helpers_end = hall_src.index("void BuildGrandComplex(float floorZ) {")
    helpers_src = hall_src[helpers_start:helpers_end]
    build_fn = extract_braced_function(hall_src, "void BuildGrandComplex(float floorZ)")

    return r"""
#include "ce_museum_exhibition.h"
#include "ce_museum_exhibition_host.h"
#include "ce_museum_tour.h"
#include "ce_museum_world.h"
#include "ce_museum_textures.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

using DWORD = uint32_t;
""" + mat_enum + r"""
static constexpr DWORD kBrass = 0xffd6b264u, kSlate = 0xff46505au, kIvory = 0xfff0ece2u;
static constexpr DWORD kIron = 0xff363e46u, kLight = 0xfffff2d4u;
static constexpr float kSunDirX = 0.56f, kSunDirY = -0.38f, kSunDirZ = -0.73f;

static float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

struct TestTri {
    float x[3], y[3], z[3];
    float nx, ny, nz;
    Material mat;
};

struct TestShadow {
    float cx, cy, hx, hy, spread, lift;
};

struct TestVert {
    float x, y, z, nx, ny, nz;
};

struct FakeGallery {
    std::vector<TestVert> verts;
    std::vector<TestTri> tris;
    std::vector<TestShadow> shadows;
    bool overflow = false;
    unsigned shadowVertCount = 0, shadowIdxCount = 0;
    unsigned glassVertCount = 0, glassIdxCount = 0;
    unsigned signVertCount = 0, signIdxCount = 0;
    struct { float x, y, z; DWORD c; } shadowVerts[65536];
    uint16_t shadowIndices[131072];
    struct { float x, y, z; DWORD c; } glassVerts[4096];
    uint16_t glassIndices[8192];
    struct { float x, y, z; DWORD c; float u, v; } signVerts[1024];
    uint16_t signIndices[2048];
};

static constexpr unsigned kShadowVertCap = 65536u, kShadowIdxCap = 131072u;
static constexpr unsigned kGlassVertCap = 4096u, kGlassIdxCap = 8192u;
static constexpr unsigned kPortalSignVertCap = 1024u, kPortalSignIdxCap = 2048u;

static FakeGallery *gPtr = nullptr;
static CeMuseumExhibition::Grand::RoomGraph gGrandGraph = {};
static CeMuseumExhibition::Plan gExhibition = {};

static uint32_t AddLitVertex(float x, float y, float z, float nx, float ny, float nz,
                             Material /*mat*/, DWORD /*col*/ = 0xffffffffu,
                             float /*uOverride*/ = -1.0f, float /*vOverride*/ = -1.0f) {
    uint32_t idx = static_cast<uint32_t>(gPtr->verts.size());
    gPtr->verts.push_back({x - CeMuseumWorld::kEntranceX, y - CeMuseumWorld::kEntranceY, -z, nx, ny, nz});
    return idx;
}

static void AddLitTriangle(uint32_t i0, uint32_t i1, uint32_t i2, Material mat) {
    const TestVert &a = gPtr->verts[i0];
    const TestVert &b = gPtr->verts[i1];
    const TestVert &c = gPtr->verts[i2];
    TestTri t;
    t.x[0] = a.x; t.y[0] = a.y; t.z[0] = a.z;
    t.x[1] = b.x; t.y[1] = b.y; t.z[1] = b.z;
    t.x[2] = c.x; t.y[2] = c.y; t.z[2] = c.z;
    t.nx = (a.nx + b.nx + c.nx) / 3.0f;
    t.ny = (a.ny + b.ny + c.ny) / 3.0f;
    t.nz = (a.nz + b.nz + c.nz) / 3.0f;
    t.mat = mat;
    gPtr->tris.push_back(t);
}

static void EmitIndexedHorizontalGrid(float x0, float y0, float x1, float y1,
                                      float zPlane, float nz, unsigned nx, unsigned ny,
                                      Material mat, DWORD col = 0xffffffffu) {
    if (!gPtr || !(x1 > x0 && y1 > y0) || !nx || !ny) return;
    const uint32_t base = static_cast<uint32_t>(gPtr->verts.size());
    const unsigned stride = nx + 1u;
    for (unsigned iy = 0; iy <= ny; ++iy) {
        const float y = y0 + (y1 - y0) * (float(iy) / float(ny));
        for (unsigned ix = 0; ix <= nx; ++ix) {
            const float x = x0 + (x1 - x0) * (float(ix) / float(nx));
            const CeHallPoint wp = CeMuseumExhibitionHost::World({x, y});
            AddLitVertex(wp.x, wp.y, zPlane, 0.0f, 0.0f, nz, mat, col);
        }
    }
    for (unsigned iy = 0; iy < ny; ++iy) {
        for (unsigned ix = 0; ix < nx; ++ix) {
            const uint32_t v00 = base + iy * stride + ix;
            const uint32_t v10 = v00 + 1u;
            const uint32_t v01 = v00 + stride;
            const uint32_t v11 = v01 + 1u;
            AddLitTriangle(v00, v10, v11, mat);
            AddLitTriangle(v00, v11, v01, mat);
        }
    }
}

static void EmitIndexedVerticalWall(float ax, float ay, float bx, float by,
                                    float z0, float z1, float floorZ,
                                    float nx, float ny, Material mat, DWORD col = 0xffffffffu) {
    if (!gPtr || !(z1 > z0)) return;
    const CeHallPoint wa = CeMuseumExhibitionHost::World({ax, ay});
    const CeHallPoint wb = CeMuseumExhibitionHost::World({bx, by});
    const uint32_t v0 = AddLitVertex(wa.x, wa.y, floorZ - z0, nx, ny, 0.0f, mat, col);
    const uint32_t v1 = AddLitVertex(wb.x, wb.y, floorZ - z0, nx, ny, 0.0f, mat, col);
    const uint32_t v2 = AddLitVertex(wb.x, wb.y, floorZ - z1, nx, ny, 0.0f, mat, col);
    const uint32_t v3 = AddLitVertex(wa.x, wa.y, floorZ - z1, nx, ny, 0.0f, mat, col);
    AddLitTriangle(v0, v1, v2, mat);
    AddLitTriangle(v0, v2, v3, mat);
}

static void Ceiling(float floorZ, float x0, float y0, float x1, float y1, float h, Material mat) {
    EmitIndexedHorizontalGrid(x0, y0, x1, y1, floorZ - h, 1.0f, 2u, 2u, mat);
}

namespace CeMuseumTextures {
CeMuseumAtlasUv PortalSignUv(CeMuseumPortalSignId) { return CeMuseumAtlasUv{0.0f, 0.0f, 1.0f, 1.0f}; }
}

""" + helpers_src + "\n" + build_fn + r"""

struct Pt2 { float x, y; };

static float PolyArea(const std::vector<Pt2> &p) {
    if (p.size() < 3u) return 0.0f;
    double a = 0.0;
    for (size_t i = 0; i < p.size(); ++i) {
        const Pt2 &u = p[i];
        const Pt2 &v = p[(i + 1u) % p.size()];
        a += double(u.x) * double(v.y) - double(v.x) * double(u.y);
    }
    return static_cast<float>(0.5 * std::fabs(a));
}

static std::vector<Pt2> ClipHalfPlane(const std::vector<Pt2> &poly, Pt2 a, Pt2 b) {
    std::vector<Pt2> out;
    if (poly.empty()) return out;
    const double ex = double(b.x) - double(a.x);
    const double ey = double(b.y) - double(a.y);
    auto inside = [&](Pt2 p) -> double {
        return ex * (double(p.y) - double(a.y)) - ey * (double(p.x) - double(a.x));
    };
    Pt2 prev = poly.back();
    double prevD = inside(prev);
    for (const Pt2 &cur : poly) {
        const double curD = inside(cur);
        if (curD >= -1e-9) {
            if (prevD < -1e-9) {
                const double t = prevD / (prevD - curD);
                out.push_back({static_cast<float>(prev.x + t * (cur.x - prev.x)),
                               static_cast<float>(prev.y + t * (cur.y - prev.y))});
            }
            out.push_back(cur);
        } else if (prevD >= -1e-9) {
            const double t = prevD / (prevD - curD);
            out.push_back({static_cast<float>(prev.x + t * (cur.x - prev.x)),
                           static_cast<float>(prev.y + t * (cur.y - prev.y))});
        }
        prev = cur;
        prevD = curD;
    }
    return out;
}

static float TriOverlapArea2D(const TestTri &t1, const TestTri &t2) {
    auto orient = [](const TestTri &t) -> std::vector<Pt2> {
        std::vector<Pt2> p = {{t.x[0], t.y[0]}, {t.x[1], t.y[1]}, {t.x[2], t.y[2]}};
        const double cr = (double(p[1].x) - p[0].x) * (double(p[2].y) - p[0].y) -
                          (double(p[1].y) - p[0].y) * (double(p[2].x) - p[0].x);
        if (cr < 0.0) std::swap(p[1], p[2]);
        return p;
    };
    std::vector<Pt2> poly = orient(t1);
    const std::vector<Pt2> clip = orient(t2);
    for (int e = 0; e < 3; ++e) {
        poly = ClipHalfPlane(poly, clip[e], clip[(e + 1) % 3]);
        if (poly.size() < 3u) return 0.0f;
    }
    return PolyArea(poly);
}

static void Need(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(2);
    }
}

int main() {
    FakeGallery gal;
    gPtr = &gal;
    gGrandGraph = CeMuseumExhibition::Grand::MakeRoomGraph();
    BuildGrandComplex(0.0f);

    Need(gal.tris.size() > 5000u, "BuildGrandComplex produced full Grand Museum mesh");

    // 1. Collect all upward-facing floor triangles (z < 0.20 m) and assert ZERO XY overlaps within 15 mm Z!
    struct FloorTri {
        size_t idx;
        float minX, maxX, minY, maxY, zAvg;
    };
    std::vector<FloorTri> floors;
    bool foundHeroRingCap = false;
    bool foundRotundaCollarTop = false;
    bool foundMuralBacking = false;
    bool foundSteleTop = false;
    float hangarSouthRunnerMaxY = -1e9f;
    float hangarHubOuterMinY = 1e9f;

    for (size_t i = 0; i < gal.tris.size(); ++i) {
        const TestTri &t = gal.tris[i];
        const float zMin = std::min({t.z[0], t.z[1], t.z[2]});
        const float zMax = std::max({t.z[0], t.z[1], t.z[2]});
        const float zAvg = (t.z[0] + t.z[1] + t.z[2]) / 3.0f;
        const float minX = std::min({t.x[0], t.x[1], t.x[2]});
        const float maxX = std::max({t.x[0], t.x[1], t.x[2]});
        const float minY = std::min({t.y[0], t.y[1], t.y[2]});
        const float maxY = std::max({t.y[0], t.y[1], t.y[2]});

        if (t.nz < -0.9f && (zMax - zMin) < 1e-3f) {
            if (zAvg < 0.20f) {
                const float area = PolyArea({{t.x[0], t.y[0]}, {t.x[1], t.y[1]}, {t.x[2], t.y[2]}});
                if (area > 1e-6f) {
                    floors.push_back({i, minX, maxX, minY, maxY, zAvg});
                    // Track Hangar south runner north end vs Hangar Hub outer ring south edge
                    if (t.mat == kMatInlay && minX >= -1.50f && maxX <= 1.50f && minY >= 52.0f && maxY < 62.0f) {
                        if (maxY > hangarSouthRunnerMaxY) hangarSouthRunnerMaxY = maxY;
                    }
                    if (t.mat == kMatTrim && minX >= -2.5f && maxX <= 2.5f && minY > 59.5f && minY < 62.0f) {
                        if (minY < hangarHubOuterMinY) hangarHubOuterMinY = minY;
                    }
                }
            }
            // Hero Dais top brass collar cap ring at z = 1.33 m around (0, 10.5)
            if (t.mat == kMatTrim && std::fabs(zAvg - 1.33f) < 0.005f &&
                minX >= -2.6f && maxX <= 2.6f && minY >= 7.8f && maxY <= 13.2f) {
                foundHeroRingCap = true;
            }
            // Rotunda Pedestal brass collar top cap at z = 0.56 m around (0, 36.0)
            if (t.mat == kMatTrim && std::fabs(zAvg - 0.56f) < 0.005f &&
                minX >= -2.1f && maxX <= 2.1f && minY >= 33.9f && maxY <= 38.1f) {
                foundRotundaCollarTop = true;
            }
            // Founders Commemorative Stele finial top at (5.4, 48.0), z = 3.05 m
            if (t.mat == kMatTrim && std::fabs(zAvg - 3.05f) < 0.01f &&
                minX >= 5.0f && maxX <= 5.8f && minY >= 47.6f && maxY <= 48.4f) {
                foundSteleTop = true;
            }
        }
        // Atrium South Wall East Panorama slate backing face at y = 20.345, x [6.785..15.115], z [1.025..2.415]
        if (t.mat == kMatPierBase && t.ny > 0.9f &&
            std::fabs(t.y[0] - 20.345f) < 0.003f &&
            minX >= 6.75f && maxX <= 15.15f && zMin >= 1.0f && zMax <= 2.45f) {
            foundMuralBacking = true;
        }
    }

    Need(floors.size() > 500u, "extracted floor triangles from real BuildGrandComplex");
    Need(foundHeroRingCap, "Hero Dais octagon brass collar has solid top ring cap (zero hollow moat)");
    Need(foundRotundaCollarTop, "Rotunda Pedestal brass collar has solid top cap (zero hollow slit)");
    Need(foundMuralBacking, "Atrium South Wall East mounts Panorama slate shadowbox backing at y = 20.345");
    Need(foundSteleTop, "Atrium NE heritage plinth (5.4, 48.0) hosts static Founders Commemorative Stele");
    Need(std::fabs(hangarHubOuterMinY - hangarSouthRunnerMaxY) < 0.002f,
         "Hangar south runner meets central octagon outer ring flat edge with zero gap");

    unsigned floorOverlaps = 0u;
    for (size_t a = 0; a < floors.size(); ++a) {
        const FloorTri &fa = floors[a];
        for (size_t b = a + 1u; b < floors.size(); ++b) {
            const FloorTri &fb = floors[b];
            if (fa.maxX <= fb.minX + 1e-4f || fb.maxX <= fa.minX + 1e-4f) continue;
            if (fa.maxY <= fb.minY + 1e-4f || fb.maxY <= fa.minY + 1e-4f) continue;
            const float dz = std::fabs(fa.zAvg - fb.zAvg);
            if (dz >= 0.015f) continue;
            const float area = TriOverlapArea2D(gal.tris[fa.idx], gal.tris[fb.idx]);
            if (area > 1e-4f) {
                if (floorOverlaps < 10u) {
                    const TestTri &ta = gal.tris[fa.idx];
                    const TestTri &tb = gal.tris[fb.idx];
                    std::fprintf(stderr,
                                 "FLOOR OVERLAP: area=%.5f m2 dz=%.4f m z=(%.4f,%.4f) mat=(%d,%d) box=(%.2f..%.2f, %.2f..%.2f)\n",
                                 area, dz, fa.zAvg, fb.zAvg, int(ta.mat), int(tb.mat),
                                 std::max(fa.minX, fb.minX), std::min(fa.maxX, fb.maxX),
                                 std::max(fa.minY, fb.minY), std::min(fa.maxY, fb.maxY));
                }
                ++floorOverlaps;
            }
        }
    }
    Need(floorOverlaps == 0u, "ZERO XY-overlapping floor triangles within 15 mm Z across entire Grand Museum");

    // 2. Verify all contact shadows clear floor inlays/trims underneath them by >= 6 mm.
    float minShadowZ = 1e9f;
    for (unsigned v = 0u; v < gal.shadowVertCount; ++v) {
        const float sz = -gal.shadowVerts[v].z;
        if (sz < minShadowZ) minShadowZ = sz;
    }
    Need(gal.shadowVertCount > 0u && minShadowZ >= 0.052f - 1e-4f,
         "all contact shadows sit at >= 0.052 m (>= 8 mm above 0.044 m floor trim)");

    // 3. Verify zero coplanar vertical overlaps on the fixed architectural hotspots
    //    (Forseti cross-beams, Muspell girders/buttresses, Atrium skylight cove & Panorama frame, exterior cornices).
    struct VertTri {
        size_t idx;
        bool isX;
        float plane;
        float minU, maxU, minZ, maxZ;
    };
    std::vector<VertTri> vHotspots;
    for (size_t i = 0; i < gal.tris.size(); ++i) {
        const TestTri &t = gal.tris[i];
        const bool isX = std::fabs(t.nx) > 0.95f && std::fabs(t.ny) < 0.05f && std::fabs(t.nz) < 0.05f;
        const bool isY = std::fabs(t.ny) > 0.95f && std::fabs(t.nx) < 0.05f && std::fabs(t.nz) < 0.05f;
        if (!isX && !isY) continue;
        const float minX = std::min({t.x[0], t.x[1], t.x[2]});
        const float maxX = std::max({t.x[0], t.x[1], t.x[2]});
        const float minY = std::min({t.y[0], t.y[1], t.y[2]});
        const float maxY = std::max({t.y[0], t.y[1], t.y[2]});
        const float minZ = std::min({t.z[0], t.z[1], t.z[2]});
        const float maxZ = std::max({t.z[0], t.z[1], t.z[2]});
        // Filter to Panorama South Wall East region [6.5..15.5, 20.25..20.6, 0.8..2.8]
        const bool inPanorama = (minX >= 6.5f && maxX <= 15.5f && minY >= 20.25f && maxY <= 20.60f && minZ >= 0.80f && maxZ <= 2.85f);
        // Filter to Screening Room west cornice x ~ 39.7..40.3, y ~ 7..10, z > 8.5
        const bool inScreenCornice = (minX >= 39.3f && maxX <= 40.35f && minY >= 7.0f && maxY <= 10.1f && maxZ >= 8.8f);
        if (!inPanorama && !inScreenCornice) continue;
        const float plane = isX ? t.x[0] : t.y[0];
        const float minU = isX ? minY : minX;
        const float maxU = isX ? maxY : maxX;
        if ((maxU - minU) < 1e-4f || (maxZ - minZ) < 1e-4f) continue;
        vHotspots.push_back({i, isX, plane, minU, maxU, minZ, maxZ});
    }
    unsigned vOverlaps = 0u;
    for (size_t a = 0; a < vHotspots.size(); ++a) {
        for (size_t b = a + 1u; b < vHotspots.size(); ++b) {
            if (vHotspots[a].isX != vHotspots[b].isX) continue;
            if (std::fabs(vHotspots[a].plane - vHotspots[b].plane) > 0.002f) continue;
            const float ou = std::min(vHotspots[a].maxU, vHotspots[b].maxU) - std::max(vHotspots[a].minU, vHotspots[b].minU);
            const float oz = std::min(vHotspots[a].maxZ, vHotspots[b].maxZ) - std::max(vHotspots[a].minZ, vHotspots[b].minZ);
            if (ou > 0.005f && oz > 0.005f) {
                // Verify triangles actually overlap in (u, z)
                TestTri ta = gal.tris[vHotspots[a].idx];
                TestTri tb = gal.tris[vHotspots[b].idx];
                for (int k = 0; k < 3; ++k) {
                    ta.x[k] = vHotspots[a].isX ? ta.y[k] : ta.x[k];
                    ta.y[k] = ta.z[k];
                    tb.x[k] = vHotspots[b].isX ? tb.y[k] : tb.x[k];
                    tb.y[k] = tb.z[k];
                }
                if (TriOverlapArea2D(ta, tb) > 1e-4f) ++vOverlaps;
            }
        }
    }
    Need(vOverlaps == 0u, "ZERO coplanar vertical overlaps in Panorama mural surround and Screening Room cornice");

    std::printf("floor_overlap_driver: verified %zu floor tris, 0 overlaps, 0 gaps, 0 hollow moats\n", floors.size());
    return 0;
}
"""


COASTAL_AND_PANORAMA_DRIVER = r"""
#include "ce_museum_textures.h"
#include "ce_museum_turntable.h"
#include "ce_museum_art.h"
#include "ce_museum_exhibition.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static void Need(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(2);
    }
}

int main() {
    // 1. Lost Toys Team Panorama seam order, aspect ratio, placement clearance, and zero art collision.
    {
        using namespace CeMuseumTurntable;
        Need(kPanoramaPanelCount == 5u, "5 retail panorama panels");
        Need(kPanoramaDisplayOrder[0] == 1 && kPanoramaDisplayOrder[1] == 2 &&
             kPanoramaDisplayOrder[2] == 3 && kPanoramaDisplayOrder[3] == 5 &&
             kPanoramaDisplayOrder[4] == 4, "true seamless order 01->02->03->05->04");
        const float perPanelAspect = (kPanoramaMuralWidth / float(kPanoramaPanelCount)) / kPanoramaMuralHeight;
        Need(std::fabs(perPanelAspect - 1.885f) <= 0.03f, "per-panel mural aspect matches retail 1.885:1");
        // Clears Portal 0 East column base (x = 6.52) and Portal 5 South column base (x = 15.40)
        Need(kPanoramaMuralMinX >= 6.80f && kPanoramaMuralMaxX <= 15.10f,
             "panorama mural sits comfortably between Portal 0 East and Portal 5 South columns");
        // Proud of slate mat (y = 20.345) by >= 20 mm
        Need(kPanoramaMuralY >= 20.365f && kPanoramaMuralY <= 20.400f,
             "panorama mural quad sits >= 20 mm proud of slate backing inside brass shadowbox");
        // Eye-level vertical span clears skirting (0.45) and dado frieze (6.00)
        const float zBot = kPanoramaMuralCenterZ - 0.5f * kPanoramaMuralHeight;
        const float zTop = kPanoramaMuralCenterZ + 0.5f * kPanoramaMuralHeight;
        Need(zBot >= 1.15f && zTop <= 2.35f, "panorama mural sits at comfortable eye level");
        // Zero collision with any framed art canvas in CeMuseumArt
        for (unsigned i = 0; i < CeMuseumArt::kManifestCount; ++i) {
            const auto &c = CeMuseumArt::kManifest[i];
            Need(c.wing != CeMuseumTour::kWingAtrium, "no CeMuseumArt canvas collides with Atrium panorama mural");
        }
        // Goodie 76 manifest is kStageMural in Atrium South East, with walkable viewing zone in front
        bool found76 = false;
        const auto graph = CeMuseumExhibition::Grand::MakeRoomGraph();
        for (unsigned i = 0; i < kManifestCount; ++i) {
            if (kManifest[i].goodieId != 76) continue;
            found76 = true;
            Need(kManifest[i].style == kStageMural, "goodie 76 uses kStageMural");
            Need(kManifest[i].wing == CeMuseumTour::kWingAtrium, "goodie 76 lives in Grand Atrium");
            Need(kManifest[i].localY < 22.0f, "goodie 76 moved off the old (5.4, 48.0) North Atrium plinth");
            // Open viewing promenade across full mural width at y = 24.0
            for (float vx = 7.0f; vx <= 14.5f; vx += 1.5f) {
                Need(CeMuseumExhibition::Grand::WalkAt(graph, CeMuseumExhibition::Vec2{vx, 24.0f}) ==
                     CeMuseumExhibition::kWalkOpen, "visitor can stand back across full panorama width");
                Need(FocusExhibit(vx, 24.0f, 0.0f, -1.0f, CeMuseumTour::kWingAtrium) == static_cast<int>(i),
                     "looking South at any panel focuses the Lost Toys Team Panorama");
            }
        }
        Need(found76, "goodie 76 present in turntable manifest");
    }

    // 2. Coastal Headland procedural terrain texture: determinism, seamless U-wrap, vertical stratification, full mips.
    {
        using namespace CeMuseumTextures;
        const size_t pxCount = size_t(kCoastalTexWidth) * size_t(kCoastalTexHeight);
        std::vector<unsigned int> a(pxCount, 0u), b(pxCount, 0u);
        BakeCoastalTerrainRgba(a.data());
        BakeCoastalTerrainRgba(b.data());
        Need(a == b, "coastal terrain texture bake is bit-for-bit deterministic");

        // Horizontal U-wrap continuity: x = 0 and x = W-1 must match smoothly across seam!
        double wrapDiff = 0.0;
        for (unsigned y = 0u; y < kCoastalTexHeight; ++y) {
            const uint32_t p0 = a[y * kCoastalTexWidth + 0u];
            const uint32_t p1 = a[y * kCoastalTexWidth + (kCoastalTexWidth - 1u)];
            for (unsigned sh = 0u; sh <= 24u; sh += 8u) {
                const int d = int((p0 >> sh) & 255u) - int((p1 >> sh) & 255u);
                wrapDiff += std::abs(d);
            }
        }
        const double meanWrapDiff = wrapDiff / double(kCoastalTexHeight * 4u);
        Need(meanWrapDiff < 10.0, "coastal terrain texture tiles seamlessly across U = 0 / 1");

        auto bandStats = [&](unsigned y0, unsigned y1, double &mA, double &mR, double &mG, double &mB) {
            double sA = 0, sR = 0, sG = 0, sB = 0;
            unsigned n = 0u;
            for (unsigned y = y0; y < y1; ++y) {
                for (unsigned x = 0u; x < kCoastalTexWidth; ++x) {
                    const uint32_t p = a[y * kCoastalTexWidth + x];
                    sA += double((p >> 24u) & 255u);
                    sR += double((p >> 16u) & 255u);
                    sG += double((p >> 8u) & 255u);
                    sB += double(p & 255u);
                    ++n;
                }
            }
            mA = sA / n; mR = sR / n; mG = sG / n; mB = sB / n;
        };

        double topA, topR, topG, topB;
        bandStats(0u, 6u, topA, topR, topG, topB);
        Need(topA < 35.0, "skyline top margin has feathered alpha silhouette");
        Need(topG > topR && topG > topB, "transparent skyline margin retains pine-green RGB to avoid dark filter halo");

        double pineA, pineR, pineG, pineB;
        bandStats(38u, 72u, pineA, pineR, pineG, pineB);
        Need(pineA > 250.0 && pineG > pineR + 8.0 && pineG > pineB + 8.0,
             "upper slope band renders solid evergreen coastal pine forest");

        double cliffA, cliffR, cliffG, cliffB;
        bandStats(120u, 195u, cliffA, cliffR, cliffG, cliffB);
        Need(cliffA > 250.0 && cliffR > pineR + 12.0,
             "mid coastal cliff band renders sunlit weathered limestone/granite rock strata");

        double tideA, tideR, tideG, tideB;
        bandStats(224u, 236u, tideA, tideR, tideG, tideB);
        Need(tideA > 250.0 && (tideR + tideG + tideB) < (cliffR + cliffG + cliffB) - 60.0,
             "intertidal band renders darker wet coastal basalt below dry cliffs");

        double surfA, surfR, surfG, surfB;
        bandStats(247u, 256u, surfA, surfR, surfG, surfB);
        Need(surfA > 250.0 && surfB > tideB + 40.0 && (surfR + surfG + surfB) > (tideR + tideG + tideB) + 120.0,
             "waterline band renders bright turquoise-and-white coastal surf");

        // Exercise full software mip chain all the way down to 1x1 (level 9) under ASan/UBSan.
        for (unsigned lvl = 1u; lvl <= 9u; ++lvl) {
            const unsigned dw = (kCoastalTexWidth >> lvl) > 0u ? (kCoastalTexWidth >> lvl) : 1u;
            const unsigned dh = (kCoastalTexHeight >> lvl) > 0u ? (kCoastalTexHeight >> lvl) : 1u;
            std::vector<unsigned int> mip(size_t(dw) * size_t(dh), 0u);
            DownsampleCoastalTerrainLevel(a.data(), lvl, mip.data());
            Need(mip[0] != 0u, "coastal terrain mip level downsamples cleanly");
        }
    }

    std::puts("coastal_and_panorama_driver: all panorama and coastal terrain checks passed");
    return 0;
}
"""


def run(cmd, expect=0):
    res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    return res.returncode == expect, res.stdout + res.stderr


def check_static_invariants(hall_src: str, tt_cpp: str, cinema_src: str):
    errors = []

    def need(ok, msg):
        if not ok:
            errors.append(msg)

    # 1. Zero opaque depth bias in PortCeMuseumHallDraw
    draw_sec = hall_src[hall_src.index("void PortCeMuseumHallDraw()"):]
    need("const float bias = 0.0f, slope = 0.0f;" in draw_sec and "isInlay" not in draw_sec,
         "opaque hall draw uses zero depth bias")
    need("const float shadowBias = 0.0f, shadowSlope = -0.5f;" in draw_sec,
         "contact shadow pass uses slope-only depth bias")

    # 2. Coastal headlands sorted strictly far-to-near, v in [0..1], dedicated coastal texture
    ocean_fn = extract_braced_function(hall_src, "static void EnsureOceanGpuBuffers(IDirect3DDevice9 *dev)")
    islands_m = re.search(r"static const IslandRidge kIslands\[\] = \{(.*?)\};", ocean_fn, re.S)
    need(bool(islands_m), "kIslands array present in EnsureOceanGpuBuffers")
    if islands_m:
        dists = [float(m.group(1)) for m in re.finditer(r"\{[^,]+,\s*([0-9.]+)f,", islands_m.group(1))]
        need(len(dists) >= 8 and all(dists[i] >= dists[i + 1] for i in range(len(dists) - 1)),
             f"kIslands sorted strictly far-to-near (found {dists})")
    need("2.0f};" not in ocean_fn and "0.996f - 0.992f * h" in ocean_fn,
         "headland vertical UV vCoord stays strictly inside [0..1]")
    backdrop_fn = extract_braced_function(hall_src, "extern \"C\" void PortCeMuseumAuthoredBackdrop()")
    need("CeMuseumTextures::GetCoastalTerrainTex()" in backdrop_fn
         and "CE_MUSEUM_TEX_LIMESTONE_WALL" not in backdrop_fn
         and "D3DTOP_BLENDDIFFUSEALPHA" in backdrop_fn,
         "backdrop binds dedicated coastal terrain texture (never limestone wall) with horizon mist blend")

    # 3. Panorama mural non-mirrored UV direction & explicit zero depth bias in ce_museum_turntable.cpp
    pano_fn = extract_braced_function(tt_cpp, "void DrawPanoramaMonument(IDirect3DDevice9 *dev, unsigned index, float floorZ)")
    need("wxMax - tL * kPanoramaMuralWidth" in pano_fn and "wxMax - tR * kPanoramaMuralWidth" in pano_fn,
         "panorama mural maps left-to-right from +X toward -X on +Y wall (non-mirrored)")
    need("D3DRS_DEPTHBIAS" in pano_fn and "D3DCULL_CCW" in pano_fn and "D3DTEXF_ANISOTROPIC" in pano_fn,
         "panorama mural sets explicit zero depth bias, CCW culling, and anisotropic filtering")
    need("PanoramaSlotForSection(" in tt_cpp and "ParsePanoramaSection(" in tt_cpp,
         "turntable runtime resolves panorama textures via true seam order helpers")

    # 4. Cinema projector pedestal base rises strictly above z = 0.035 m carpet
    need("box(pedX,kConsoleY,.24f,.56f,.020f,.045f,kSlate,kSlate);" in cinema_src
         and "box(pedX,kConsoleY,.21f,.52f,.065f,.190f,kSlate,kSlate);" in cinema_src,
         "cinema projector pedestal base clears z = 0.035 m aisle carpet")

    return errors


def main():
    failures = []

    def check(name, ok, detail=""):
        print(("ok   " if ok else "FAIL ") + name + ("" if ok else ("\n" + detail if detail else "")))
        if not ok:
            failures.append(name)

    hall_src = HALL_CPP.read_text()
    tt_h_src = TURNTABLE_H.read_text()
    tt_cpp_src = TURNTABLE_CPP.read_text()
    cinema_src = CINEMA_INC.read_text()

    # 1. Static invariants on hall, turntable, and cinema
    static_errs = check_static_invariants(hall_src, tt_cpp_src, cinema_src)
    check("static invariants (zero opaque depth bias, headland texture/sort/UV, panorama winding, cinema pedestal)",
          len(static_errs) == 0, "\n".join(static_errs))

    out = ROOT / "local-data" / "museum-floor-overlap-tests"
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        d = Path(tmp)
        flags = ["c++", "-std=c++14", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                 "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]

        # 2. Real BuildGrandComplex 3D floor overlap & geometry audit with ASan/UBSan
        floor_cpp = d / "floor_audit.cpp"
        floor_cpp.write_text(build_floor_audit_source(hall_src))
        ok, detail = run(flags + ["-I" + str(GAME), str(floor_cpp), "-o", str(d / "floor_audit")])
        check("real BuildGrandComplex floor overlap auditor builds with ASan/UBSan", ok, detail)
        if ok:
            ok, detail = run([str(d / "floor_audit")])
            check("Grand Museum has ZERO floor Z-fighting overlaps, gaps, hollow moats, or panorama frame overlaps", ok, detail)

        # 3. Coastal terrain baker + Panorama seam/aspect/walkability driver with ASan/UBSan
        cp_cpp = d / "coastal_pano.cpp"
        cp_cpp.write_text(COASTAL_AND_PANORAMA_DRIVER)
        ok, detail = run(flags + ["-DCE_MUSEUM_TEXTURES_HOST_TEST", "-I" + str(GAME),
                                  str(cp_cpp), str(TEXTURES_CPP), "-o", str(d / "coastal_pano")])
        check("coastal terrain & panorama driver builds with ASan/UBSan", ok, detail)
        if ok:
            ok, detail = run([str(d / "coastal_pano")])
            check("panorama seam order/aspect/placement and coastal terrain stratification/wrap hold", ok, detail)

        # 4. Real causal mutants proving both geometry and data checks bite
        # 4a. Floor overlap mutant: inject a stacked solid octagon at 0.038 m inside Hangar Hub
        anchor_hub = "LocalOctagonRing(0.0f, 65.0f, 3.15f, 4.75f, 0.038f, floorZ, kMatInlay, 0xffcfd6dc);"
        if hall_src.count(anchor_hub) == 1:
            mut_hall = hall_src.replace(
                anchor_hub,
                anchor_hub + "\n        LocalOctagonTier(0.0f, 65.0f, 4.75f, 0.02f, 0.038f, floorZ, kMatInlay, 0xffcfd6dc, true);",
                1,
            )
            mf = d / "mut_floor.cpp"
            mf.write_text(build_floor_audit_source(mut_hall))
            built, detail = run(["c++", "-std=c++14", "-O1", "-I" + str(GAME), str(mf), "-o", str(d / "mut_floor")])
            caught = built and run([str(d / "mut_floor")], 2)[0]
            check("mutant floor-overlap-regression caught by real BuildGrandComplex auditor", caught, detail if not built else "")
        else:
            check("mutant anchor floor-overlap-regression", False, "anchor not found once")

        # 4b. Panorama order & aspect mutants in ce_museum_turntable.h
        pano_mutants = [
            ("panorama-wrong-order",
             "static constexpr int kPanoramaDisplayOrder[kPanoramaPanelCount] = {1, 2, 3, 5, 4};",
             "static constexpr int kPanoramaDisplayOrder[kPanoramaPanelCount] = {1, 2, 3, 4, 5};"),
            ("panorama-1to1-stretch",
             "constexpr float kPanoramaPanelAspect = 1.885f;",
             "constexpr float kPanoramaPanelAspect = 1.000f;"),
        ]
        for label, old, new in pano_mutants:
            if tt_h_src.count(old) != 1:
                check("mutant anchor " + label, False, "not found once")
                continue
            md = d / label
            md.mkdir()
            (md / TURNTABLE_H.name).write_text(tt_h_src.replace(old, new, 1))
            built, detail = run(["c++", "-std=c++14", "-O1", "-DCE_MUSEUM_TEXTURES_HOST_TEST",
                                 "-I" + str(md), "-I" + str(GAME),
                                 str(cp_cpp), str(TEXTURES_CPP), "-o", str(md / "cp")])
            caught = built and run([str(md / "cp")], 2)[0]
            check("mutant " + label + " caught", caught, detail if not built else "")

        # 4c. Static invariant mutants (depth bias restored, limestone wall restored on headlands)
        mut_bias = hall_src.replace(
            "const float bias = 0.0f, slope = 0.0f;",
            "const bool isInlay = (m == kMatInlay); const float bias = isInlay ? -0.00002f : 0.0f, slope = 0.0f;",
            1,
        )
        check("mutant inlay-depth-bias-restored caught",
              len(check_static_invariants(mut_bias, tt_cpp_src, cinema_src)) > 0)

        mut_stone = hall_src.replace(
            "CeMuseumTextures::GetCoastalTerrainTex();",
            "CeMuseumTextures::Get(CE_MUSEUM_TEX_LIMESTONE_WALL);",
            1,
        )
        check("mutant headland-limestone-restored caught",
              len(check_static_invariants(mut_stone, tt_cpp_src, cinema_src)) > 0)

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
