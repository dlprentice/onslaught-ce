#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Host tests and causal mutants for the 4 Grand Museum glass-domed living tabletop battle dioramas
(port/game/ce_museum_diorama.h, ce_museum_diorama_geom.h, ce_museum_diorama.cpp)."""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GAME = ROOT / "port/game"
HEADER = GAME / "ce_museum_diorama.h"
GEOM_HEADER = GAME / "ce_museum_diorama_geom.h"
CPP = GAME / "ce_museum_diorama.cpp"
HALL_CPP = GAME / "ce_museum_hall.cpp"
TEXTURES_CPP = GAME / "ce_museum_textures.cpp"
TURNTABLE_H = GAME / "ce_museum_turntable.h"
TURNTABLE_CPP = GAME / "ce_museum_turntable.cpp"
CINEMA_INC = GAME / "ce_museum_cinema.inc"

DRIVER = r"""
#include "ce_museum_diorama.h"
#include "ce_museum_diorama_geom.h"
#include "ce_museum_exhibition.h"
#include "ce_museum_turntable.h"
#include "ce_archive_scanner.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace CeMuseumDiorama;
namespace Grand = CeMuseumExhibition::Grand;

static void Need(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(2);
    }
}

static bool Near(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

static bool AsciiOnly(const char *s) {
    if (!s || !*s) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); *p; ++p)
        if (*p < 0x20u || *p > 0x7eu) return false;
    return true;
}

// Independent row-vector composition R_roll(Y) * R_pitch(X) * R_yaw(Z) from elementary axis rotations
// in native Z-down coordinates (+X East, +Y North, +Z Down):
//   - R_yaw(Z):   +Y -> (-sin y, cos y, 0),  +X -> (cos y, sin y, 0)
//   - R_pitch(X): +Y -> (0, cos p, sin p),   +Z -> (0, -sin p, cos p)  (negative pitch = nose UP -Z)
//   - R_roll(Y):  +X -> (cos r, 0, -sin r),  +Z -> (sin r, 0, cos r)   (positive roll = port wing lower +Z)
static void IndependentRowVectorRotation(float yaw, float pitch, float roll, float out[3][3]) {
    auto mul = [](const float a[3][3], const float b[3][3], float c[3][3]) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                c[i][j] = a[i][0]*b[0][j] + a[i][1]*b[1][j] + a[i][2]*b[2][j];
    };
    const float cy = std::cos(yaw),   sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cr = std::cos(roll),  sr = std::sin(roll);
    const float Rr[3][3] = {{cr, 0, -sr}, {0, 1, 0}, {sr, 0, cr}};
    const float Rp[3][3] = {{1, 0, 0}, {0, cp, sp}, {0, -sp, cp}};
    const float Ry[3][3] = {{cy, sy, 0}, {-sy, cy, 0}, {0, 0, 1}};
    float tmp[3][3] = {};
    mul(Rr, Rp, tmp);
    mul(tmp, Ry, out);
}

static float WrapPi(float a) {
    while (a >  kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

int main() {
    const Grand::RoomGraph graph = Grand::MakeRoomGraph();
    Need(kDioramaCount == 4, "four symmetrically placed glass-domed dioramas");
    Need(kStudRadius <= 0.18f && kStudRadius >= 0.10f, "tightened stud pick radius clear of table rim");

    // -------------------------------------------------------------------------
    // 0. Exact matrix parity with retail FMatrix::MakeRotationF transpose,
    //    meshYawOffsetRad independence from ground slope, pivot modes, and 3D ribbons.
    // -------------------------------------------------------------------------
    {
        const MeshMetrics unitBox = {0.0f, 0.0f, -0.5f, -1.0f, 0.0f, 1.0f, true};
        const float yaws[4]   = {0.0f, -0.5f * kPi, 0.73f, kPi};
        const float pitches[3]= {-0.28f, 0.0f, 0.31f};
        const float rolls[3]  = {-0.44f, 0.0f, 0.42f};
        for (float y : yaws) {
            for (float p : pitches) {
                for (float r : rolls) {
                    Mat4 w = {};
                    BuildUnitWorldMatrix(unitBox, 0.0f, 0.0f, 0.0f, 1.0f, y, p, r,
                                         0.0f, false, false, false, &w);
                    float ref[3][3] = {};
                    IndependentRowVectorRotation(y, p, r, ref);
                    for (int row = 0; row < 3; ++row)
                        for (int col = 0; col < 3; ++col)
                            Need(Near(w.m[row][col], ref[row][col], 1e-5f),
                                 "BuildUnitWorldMatrix matches independent elementary R_roll*R_pitch*R_yaw product");
                }
            }
        }
        // Verify giant 300m retail mesh (e.g. Fenrir/Warspite) scales accurately to targetSpan without floor bloat!
        {
            const MeshMetrics giant = {0.0f, 0.0f, -20.0f, -45.0f, 5.0f, 300.0f, true};
            Mat4 wBig = {};
            BuildUnitWorldMatrix(giant, 0.0f, 0.0f, 0.0f, 0.74f, 0.0f, 0.0f, 0.0f,
                                 0.0f, true, false, false, &wBig);
            const float effectiveScale = std::sqrt(wBig.m[0][0]*wBig.m[0][0] + wBig.m[0][1]*wBig.m[0][1]);
            Need(Near(effectiveScale * giant.span, 0.74f, 1e-4f),
                 "giant 300m retail hero scales cleanly down to exact targetSpan");
        }
        // Verify meshYawOffsetRad = kPi flips local -Y barrel to world forward WITHOUT inverting ground pitch/roll!
        {
            Mat4 w0 = {}, wPi = {};
            BuildUnitWorldMatrix(unitBox, 0.0f, 0.0f, 0.0f, 1.0f, 0.6f, -0.25f, 0.18f,
                                 0.0f, false, false, false, &w0);
            BuildUnitWorldMatrix(unitBox, 0.0f, 0.0f, 0.0f, 1.0f, 0.6f, -0.25f, 0.18f,
                                 kPi, false, false, false, &wPi);
            // Local -Y in wPi must equal local +Y in w0; local +Z up-axis must be identical!
            Need(Near(-wPi.m[1][0], w0.m[1][0], 1e-5f) &&
                 Near(-wPi.m[1][1], w0.m[1][1], 1e-5f) &&
                 Near(-wPi.m[1][2], w0.m[1][2], 1e-5f),
                 "meshYawOffsetRad=kPi aligns inverted -Y barrel to forward");
            Need(Near(wPi.m[2][0], w0.m[2][0], 1e-5f) &&
                 Near(wPi.m[2][1], w0.m[2][1], 1e-5f) &&
                 Near(wPi.m[2][2], w0.m[2][2], 1e-5f),
                 "meshYawOffsetRad=kPi preserves ground-aligned Z axis without inverting slope");
        }
        // Verify COM pivot keeps airborne centre fixed under 45-deg bank (zero lateral pendulum swing!)
        {
            const MeshMetrics jetBox = {0.0f, 0.0f, -0.25f, -0.50f, 0.0f, 1.0f, true};
            Mat4 wBank = {};
            BuildUnitWorldMatrix(jetBox, 2.0f, 3.0f, -1.5f, 1.0f, 0.0f, 0.0f, 0.75f,
                                 0.0f, true, false, false, &wBank);
            // Transform local COM (0, 0, -0.25): must land dead-on (2.0, 3.0, -1.5)!
            const float cx = jetBox.centerZ * wBank.m[2][0] + wBank.m[3][0];
            const float cy = jetBox.centerZ * wBank.m[2][1] + wBank.m[3][1];
            const float cz = jetBox.centerZ * wBank.m[2][2] + wBank.m[3][2];
            Need(Near(cx, 2.0f, 1e-5f) && Near(cy, 3.0f, 1e-5f) && Near(cz, -1.5f, 1e-5f),
                 "airborne COM pivot prevents lateral pendulum swing under bank");
        }
        // Verify waterline pivot anchors local Z=0 (not bottom keel maxZ!) at baseWorldZ!
        {
            const MeshMetrics shipBox = {0.0f, 0.0f, -0.15f, -0.50f, 0.20f, 1.0f, true};
            Mat4 wShip = {};
            BuildUnitWorldMatrix(shipBox, 1.0f, 2.0f, -1.092f, 1.0f, 0.0f, 0.0f, 0.0f,
                                 0.0f, false, true, false, &wShip);
            // Local waterline point (0, 0, 0) must land at z = -1.092; keel (0, 0, +0.20) lands deeper (+Z)!
            Need(Near(wShip.m[3][2], -1.092f, 1e-5f), "waterlineAnchor seats retail Z=0 at water surface");
            const float keelZ = shipBox.maxZ * wShip.m[2][2] + wShip.m[3][2];
            Need(keelZ > -1.092f + 0.15f, "ship keel sits submerged below water surface");
            // Also verify 10%-draft fallback when a ship mesh sits wholly above Z=0 (no sinking 50% into seabed!)
            const MeshMetrics flatHull = {0.0f, 0.0f, -0.35f, -0.60f, -0.10f, 1.0f, true};
            Mat4 wFlat = {};
            BuildUnitWorldMatrix(flatHull, 0.0f, 0.0f, -1.076f, 1.0f, 0.0f, 0.0f, 0.0f,
                                 0.0f, false, true, false, &wFlat);
            const float bottomWorldZ = flatHull.maxZ * wFlat.m[2][2] + wFlat.m[3][2];
            Need(Near(bottomWorldZ - (-1.076f), 0.05f, 1e-4f),
                 "waterlineAnchor above-Z=0 fallback submerges only gentle 10% hull draft");
        }
        // Verify turret origin pivot keeps (0, 0) stationary even when barrel shifts centerY forward
        {
            const MeshMetrics turBox = {0.0f, 0.25f, -0.20f, -0.40f, 0.0f, 1.0f, true};
            Mat4 wA = {}, wB = {};
            BuildUnitWorldMatrix(turBox, 5.0f, 6.0f, -1.2f, 1.0f, 0.0f, 0.0f, 0.0f,
                                 0.0f, false, false, true, &wA);
            BuildUnitWorldMatrix(turBox, 5.0f, 6.0f, -1.2f, 1.0f, 1.2f, 0.0f, 0.0f,
                                 0.0f, false, false, true, &wB);
            Need(Near(wA.m[3][0], 5.0f) && Near(wA.m[3][1], 6.0f) &&
                 Near(wB.m[3][0], 5.0f) && Near(wB.m[3][1], 6.0f),
                 "turret sweeps pivot cleanly around authored ring origin");
        }
        // Verify 3D orthonormal ribbon frame stays full width r even on purely vertical AA shots!
        {
            const float dirs[4][3] = {{1,0,0}, {0,1,0}, {0,0,-1}, {0.05f, -0.02f, -1.0f}};
            for (unsigned di = 0; di < 4u; ++di) {
                float ux, uy, uz, vx, vy, vz;
                Need(ComputeRibbonFrame(dirs[di][0], dirs[di][1], dirs[di][2], 0.02f,
                                        &ux, &uy, &uz, &vx, &vy, &vz),
                     "ComputeRibbonFrame succeeds for all directions including vertical");
                const float lu = std::sqrt(ux*ux + uy*uy + uz*uz);
                const float lv = std::sqrt(vx*vx + vy*vy + vz*vz);
                const float dotUV = ux*vx + uy*vy + uz*vz;
                const float dotTU = dirs[di][0]*ux + dirs[di][1]*uy + dirs[di][2]*uz;
                const float dotTV = dirs[di][0]*vx + dirs[di][1]*vy + dirs[di][2]*vz;
                Need(Near(lu, 0.02f, 1e-5f) && Near(lv, 0.02f, 1e-5f) &&
                     std::fabs(dotUV) < 1e-6f && std::fabs(dotTU) < 1e-6f && std::fabs(dotTV) < 1e-6f,
                     "3D ribbon frame is strictly orthonormal with full radius r");
            }
        }
        // Verify closed 6-face fallback meshes & underwater ship keels & exact recorded span
        for (int s = 0; s <= int(kShapeSubmarine); ++s) {
            FallbackVertex fv[144];
            uint16_t fi[288];
            unsigned vc = 0, ic = 0;
            MeshMetrics mm = {};
            BuildFallbackUnitGeometry(static_cast<FallbackShape>(s), true, fv, 144u, fi, 288u, &vc, &ic, &mm);
            Need(vc >= 48u && (vc % 24u) == 0u && ic == (vc / 24u) * 36u,
                 "every fallback block emits all 6 faces (24 verts / 36 indices)");
            bool hasBottomFace = false;
            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f, minZ = 1e9f, maxZ = -1e9f;
            for (unsigned v = 0; v < vc; ++v) {
                if (fv[v].nz > 0.5f) hasBottomFace = true;
                if (fv[v].x < minX) minX = fv[v].x;
                if (fv[v].x > maxX) maxX = fv[v].x;
                if (fv[v].y < minY) minY = fv[v].y;
                if (fv[v].y > maxY) maxY = fv[v].y;
                if (fv[v].z < minZ) minZ = fv[v].z;
                if (fv[v].z > maxZ) maxZ = fv[v].z;
            }
            Need(hasBottomFace, "fallback miniature silhouette has closed bottom +Z face");
            const float wantSpan = std::fmax(std::hypot(maxX - minX, maxY - minY), maxZ - minZ);
            Need(Near(mm.span, wantSpan, 1e-4f), "fallback mesh records exact AABB span");
            if (s == int(kShapeShip) || s == int(kShapeSubmarine)) {
                Need(mm.maxZ > 0.05f && mm.minZ < -0.15f, "fallback ship/sub includes underwater keel below Z=0");
            }
        }
    }

    // -------------------------------------------------------------------------
    // 1. Validate all 4 diorama specs, Atrium quadrant symmetry, collision & Lipschitz terrain.
    // -------------------------------------------------------------------------
    for (unsigned i = 0; i < kDioramaCount; ++i) {
        const DioramaSpec &d = kDioramas[i];
        Need(d.theme == static_cast<Theme>(i), "distinct diorama themes 0..3");
        Need(AsciiOnly(d.title) && AsciiOnly(d.subtitle) && AsciiOnly(d.caption), "ASCII diorama copy");
        Need(std::strlen(d.title) <= 95u && std::strlen(d.subtitle) <= 95u && std::strlen(d.caption) <= 95u,
             "diorama title, subtitle and caption fit CeMuseumLabel kChars=96 without truncation");
        char noteCheck[128] = {};
        std::snprintf(noteCheck, sizeof(noteCheck), "%s - aim at lectern to resume.", d.subtitle);
        Need(std::strlen(noteCheck) <= 95u, "non-lectern diorama note fits kChars=96 without truncation");
        Need(d.unitCount >= 12u && d.unitCount <= 16u && d.unitCount <= unsigned(kMaxUnitsPerDiorama),
             "hero-scaled 12..16 miniature unit roster");
        Need(d.tracerCount >= 12u && d.tracerCount <= unsigned(kMaxTracersPerDiorama),
             "lively multi-salvo combat tracers");
        Need(Grand::RoomAt(graph, CeMuseumExhibition::Vec2{d.localX, d.localY}) == Grand::kRoomAtrium,
             "diorama sits cleanly inside Grand Atrium");
        Need(Grand::WalkAt(graph, CeMuseumExhibition::Vec2{d.localX, d.localY}) == CeMuseumExhibition::kWalkBlocked,
             "diorama table blocks visitor");
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        StudPosition(i, &sx, &sy, &sz);
        Need(Near(sz, kTabletopZ, 0.002f), "stud jewel sits at tabletop height");
        const float ax = sx + d.studDirX * 1.15f;
        const float ay = sy + d.studDirY * 1.15f;
        Need(Grand::WalkAt(graph, CeMuseumExhibition::Vec2{ax, ay}) == CeMuseumExhibition::kWalkOpen,
             "visitor can stand comfortably in front of diorama lectern control");

        const float colX[2] = {-8.2f, 8.2f}, colY[2] = {28.2f, 43.8f};
        for (unsigned cx = 0; cx < 2u; ++cx)
            for (unsigned cy = 0; cy < 2u; ++cy)
                Need(std::hypot(d.localX - colX[cx], d.localY - colY[cy]) > kTableRadius + 0.55f + 1.0f,
                     "diorama clears Atrium skylight columns with wide aisle");
        Need(std::fabs(d.localX) - kTableRadius > 5.5f, "diorama clears Atrium N-S spine and Rotunda");
        Need(std::fabs(d.localY - 41.0f) - kTableRadius > 1.5f, "diorama clears Atrium E-W runners");
        Need(d.localY - kTableRadius > 26.5f, "diorama clears Atrium SE/SW art runners and portals");
        Need(d.localY + kTableRadius < 51.0f, "diorama clears Atrium North wall murals");
        Need(std::fabs(d.localX) + kTableRadius < 15.0f, "diorama clears Atrium West/East walls");
        for (unsigned j = i + 1u; j < kDioramaCount; ++j)
            Need(std::hypot(d.localX - kDioramas[j].localX, d.localY - kDioramas[j].localY) > 2.0f * kTableRadius + 4.0f,
                 "diorama tables stay widely separated");

        // Terrain height bounds AND Lipschitz continuity (|dh| <= 4*delta at delta=5mm catches vertical cliffs!).
        float maxH = 0.0f;
        const float delta = 0.005f;
        for (float rx = -1.90f; rx <= 1.901f; rx += 0.055f) {
            for (float ry = -1.90f; ry <= 1.901f; ry += 0.055f) {
                const float h = TerrainHeight(d.theme, rx, ry);
                Need(std::isfinite(h) && h >= 0.0f && h <= 0.54f, "bounded finite terrain elevation");
                if (h > maxH) maxH = h;
                if (std::hypot(rx, ry) >= kTerrainRadius)
                    Need(Near(h, 0.0f), "terrain flattens outside rim");
                if (std::hypot(rx, ry) < kTerrainRadius - 0.02f) {
                    const float hx = TerrainHeight(d.theme, rx + delta, ry);
                    const float hy = TerrainHeight(d.theme, rx, ry + delta);
                    Need(std::fabs(hx - h) <= 4.0f * delta && std::fabs(hy - h) <= 4.0f * delta,
                         "terrain height field is Lipschitz-continuous with zero sheer discontinuity cliffs");
                }
            }
        }
        if (d.theme != kThemeSkycarrier) {
            Need(maxH >= 0.42f, "land/reef dioramas have dramatic 0.42..0.52m sculpted relief");
        }
    }

    // Coastal bay faces the +X visitor lectern (low water at +X, fortified ridge at -X)!
    Need(UnfadedLandHeight(kThemeCoastal, 1.0f, -0.3f) == 0.0f &&
         UnfadedLandHeight(kThemeCoastal, -1.0f, 0.3f) >= 0.35f,
         "Coastal diorama opens turquoise bay toward +X lectern and rises to -X fortified ridge");

    // 1b. Canonical lore & mesh-specific fixes (ft_pulse +pi, deployed Muspell turrets frame 14, static radar).
    {
        bool sawVenturer = false, sawFenrir = false;
        const DioramaSpec &sky = kDioramas[kThemeSkycarrier];
        for (unsigned ui = 0; ui < sky.unitCount; ++ui) {
            if (std::strcmp(sky.units[ui].meshStem, "f_ventura") == 0) sawVenturer = true;
            if (std::strcmp(sky.units[ui].meshStem, "boss-fenrir") == 0) sawFenrir = true;
        }
        Need(sawVenturer && sawFenrir, "Skycarrier diorama stages ACX-1 Venturer vs Aircarrier Fenrir");

        bool sawGillM = false, sawSub = false, sawFtPulseFix = false;
        const DioramaSpec &naut = kDioramas[kThemeNautilus];
        Need(std::strstr(naut.title, "Nautilus") != 0 && std::strstr(naut.title, "Gill-M") != 0,
             "Diorama IV is titled Nautilus Gill-M Ambush");
        for (unsigned ui = 0; ui < naut.unitCount; ++ui) {
            const UnitSpec &u = naut.units[ui];
            if (std::strcmp(u.meshStem, "boss_gill-m") == 0) {
                sawGillM = true;
                Need(!u.waterlineAnchor && u.baseZ < 0.0f, "Gill-M is seabed-grounded wading out of lagoon");
            }
            if (std::strcmp(u.meshStem, "M_submarine") == 0) {
                sawSub = true;
                Need(u.waterlineAnchor, "M_submarine is seated at waterline");
            }
            if (std::strcmp(u.meshStem, "ft_pulse") == 0) {
                sawFtPulseFix = Near(u.meshYawOffsetRad, kPi, 1e-4f);
            }
        }
        Need(sawGillM && sawSub && sawFtPulseFix,
             "Nautilus stages Gill-M, M_submarine, and +kPi yaw-corrected ft_pulse");

        bool sawStaticRadar = false;
        unsigned deployedMuspTurrets = 0u;
        for (unsigned di = 0; di < kDioramaCount; ++di) {
            for (unsigned ui = 0; ui < kDioramas[di].unitCount; ++ui) {
                const UnitSpec &u = kDioramas[di].units[ui];
                if (std::strcmp(u.meshStem, "MB_radarstation") == 0) {
                    Need(u.motion == kMotionStatic && u.targetSpan >= 0.36f,
                         "MB_radarstation is static (never spins!) and scaled as a major structure");
                    sawStaticRadar = true;
                }
                if (std::strcmp(u.meshStem, "mt_laser") == 0 ||
                    std::strcmp(u.meshStem, "mt_artillery") == 0 ||
                    std::strcmp(u.meshStem, "mt_flak") == 0) {
                    Need(u.restFrame == 14u, "Muspell turrets load deployed open at frame 14");
                    ++deployedMuspTurrets;
                }
            }
        }
        Need(sawStaticRadar && deployedMuspTurrets == 4u, "static radar and all 4 deployed Muspell turrets verified");
    }

    // -------------------------------------------------------------------------
    // 2. Full 60s physics, orientation, slope-alignment, terrain-domain,
    //    ALL-PAIRS 3D collision sweep (INCLUDING ALL AIRCRAFT!), and VFX audit!
    // -------------------------------------------------------------------------
    for (unsigned di = 0; di < kDioramaCount; ++di) {
        const DioramaSpec &d = kDioramas[di];
        for (unsigned ui = 0; ui < d.unitCount; ++ui) {
            const UnitSpec &u = d.units[ui];
            Need(AsciiOnly(u.meshStem) && u.targetSpan > 0.15f && u.targetSpan < 0.80f, "valid miniature unit spec");

            UnitPose p0 = {};
            EvaluateUnitPose(d, ui, 0.0f, &p0);
            float maxMove = 0.0f, maxBank = 0.0f, maxYawSpan = 0.0f;
            float minDx = p0.dx, maxDx = p0.dx, minDy = p0.dy, maxDy = p0.dy;
            float minYawOff = 1e9f, maxYawOff = -1e9f;

            // Check static fortifications & turrets sit on gentle pads (< 12 deg = tan 0.2126)
            if (u.motion == kMotionStatic || u.motion == kMotionTurretSweep) {
                const float eps = 0.04f;
                const float gx = (TerrainHeight(d.theme, u.baseX + eps, u.baseY) - TerrainHeight(d.theme, u.baseX - eps, u.baseY)) / (2.0f * eps);
                const float gy = (TerrainHeight(d.theme, u.baseX, u.baseY + eps) - TerrainHeight(d.theme, u.baseX, u.baseY - eps)) / (2.0f * eps);
                Need(std::hypot(gx, gy) < 0.215f, "static fortification/turret stands on gentle plateau (< 12 deg)");
            }

            // For turrets, verify sweep centers squarely on aimUnit target bearing!
            float wantTurretCenterYaw = u.headingRad;
            if (u.aimUnit >= 0 && unsigned(u.aimUnit) < d.unitCount) {
                wantTurretCenterYaw = HeadingToRetailYaw(d.units[u.aimUnit].baseX - u.baseX,
                                                         d.units[u.aimUnit].baseY - u.baseY);
            }

            for (int step = 0; step <= 240; ++step) {
                const float t = float(step) * 0.25f; // 60s full sweep!
                UnitPose p = {};
                EvaluateUnitPose(d, ui, t, &p);
                Need(std::isfinite(p.dx) && std::isfinite(p.dy) && std::isfinite(p.dz) &&
                     std::isfinite(p.yawRad) && std::isfinite(p.pitchRad) && std::isfinite(p.rollRad),
                     "finite unit pose");
                const float r = std::hypot(p.dx, p.dy);
                const float domeR = DomeHorizontalRadius(p.dz + u.targetSpan * 0.35f);
                Need(p.dz >= -0.01f && p.dz < (kDomeTopZ - kTabletopZ - 0.15f), "unit vertically inside crystal dome");
                Need(r <= domeR - u.targetSpan * 0.50f - 0.04f, "unit radially contained inside crystal dome");

                const float mv = std::hypot(p.dx - p0.dx, p.dy - p0.dy);
                if (mv > maxMove) maxMove = mv;
                if (p.dx < minDx) minDx = p.dx;
                if (p.dx > maxDx) maxDx = p.dx;
                if (p.dy < minDy) minDy = p.dy;
                if (p.dy > maxDy) maxDy = p.dy;
                if (std::fabs(p.rollRad) > maxBank) maxBank = std::fabs(p.rollRad);
                const float yd = std::fabs(p.yawRad - p0.yawRad);
                if (yd > maxYawSpan) maxYawSpan = yd;

                // Build real runtime world matrix to verify 3D orientation physics!
                const MeshMetrics unitM = {0.0f, 0.0f, -0.25f, -0.50f, 0.0f, 1.0f, true};
                Mat4 W = {};
                BuildUnitWorldMatrix(unitM, p.dx, p.dy, -p.dz, 1.0f, p.yawRad, p.pitchRad, p.rollRad,
                                     0.0f, u.isAirborne, u.waterlineAnchor, u.motion == kMotionTurretSweep, &W);
                const float noseX = W.m[1][0], noseY = W.m[1][1], noseZ = W.m[1][2];
                const float starX = W.m[0][0], starY = W.m[0][1], starZ = W.m[0][2];
                const float upX = -W.m[2][0],  upY = -W.m[2][1],  upZ = -W.m[2][2]; // local -Z (up)

                if (u.motion == kMotionOrbit) {
                    // Numerical velocity over dt = 0.002s
                    UnitPose pNext = {};
                    EvaluateUnitPose(d, ui, t + 0.002f, &pNext);
                    const float vx = (pNext.dx - p.dx) / 0.002f;
                    const float vy = (pNext.dy - p.dy) / 0.002f;
                    const float vWorldZ = -(pNext.dz - p.dz) / 0.002f; // world Z is down!
                    const float vLen = std::sqrt(vx*vx + vy*vy + vWorldZ*vWorldZ);
                    const float dotVel = (noseX*vx + noseY*vy + noseZ*vWorldZ) / vLen;
                    // cos(3 deg) = 0.99863
                    Need(dotVel >= 0.9985f, "orbiting aircraft nose (+Y) aligns within 3 deg of 3D flight velocity");

                    // Climbing (vWorldZ < -0.01) => nose UP (noseZ < 0); diving => nose DOWN (noseZ > 0)
                    if (vWorldZ < -0.01f) Need(noseZ < -0.005f, "climbing aircraft noses UP (-Z)");
                    if (vWorldZ >  0.01f) Need(noseZ >  0.005f, "diving aircraft noses DOWN (+Z)");

                    // Inward bank check: the wing pointing toward orbit center MUST be lower (world +Z > 0)!
                    const float toCx = u.baseX - p.dx, toCy = u.baseY - p.dy;
                    const float starToCenter = starX * toCx + starY * toCy;
                    const float innerWingZ = (starToCenter > 0.0f) ? starZ : -starZ;
                    Need(innerWingZ > 0.15f, "orbiting aircraft banks INWARD (inner wing lower in +Z)");
                    Need(u.baseZ >= 0.55f && u.baseZ <= 1.00f, "aircraft altitude comfortable for visitor eye level");
                } else if (!u.isAirborne && !u.waterlineAnchor &&
                           (u.motion == kMotionStatic || u.motion == kMotionPatrol || u.motion == kMotionTurretSweep)) {
                    // Ground units must never float, never drive underwater, never enter lava, and conform to slope!
                    Need(u.baseZ <= 0.001f, "ground unit has zero floating hover gap");
                    const float th = TerrainHeight(d.theme, p.dx, p.dy);
                    if (d.theme == kThemeCoastal || d.theme == kThemeNautilus) {
                        Need(th >= WaterHeight(d.theme) + 0.015f, "ground unit stays strictly on dry land above water");
                    }
                    if (d.theme == kThemeVolcanic) {
                        Need(VolcanicLavaDistance(p.dx, p.dy) >= 0.25f, "Volcanic ground unit stays clear of lava channels");
                    }
                    // Verify terrain normal conformance (< 3 deg when terrain slope is within +/-0.35 rad!)
                    const float eps = 0.04f;
                    const float gx = (TerrainHeight(d.theme, p.dx + eps, p.dy) - TerrainHeight(d.theme, p.dx - eps, p.dy)) / (2.0f * eps);
                    const float gy = (TerrainHeight(d.theme, p.dx, p.dy + eps) - TerrainHeight(d.theme, p.dx, p.dy - eps)) / (2.0f * eps);
                    if (std::hypot(gx, gy) < 0.34f) {
                        const float nl = std::sqrt(gx*gx + gy*gy + 1.0f);
                        const float tnx = -gx / nl, tny = -gy / nl, tnz = -1.0f / nl;
                        const float dotN = upX*tnx + upY*tny + upZ*tnz;
                        Need(dotN >= 0.9986f, "ground unit conforms within 3 deg of terrain surface normal");
                    }
                    if (u.motion == kMotionPatrol) {
                        const float dYaw = std::fabs(WrapPi(p.yawRad - wantTurretCenterYaw));
                        Need(dYaw <= 0.25f, "patrolling ground unit stays focused toward combat target (no donuts!)");
                    }
                    if (u.motion == kMotionTurretSweep) {
                        const float yOff = WrapPi(p.yawRad - wantTurretCenterYaw);
                        if (yOff < minYawOff) minYawOff = yOff;
                        if (yOff > maxYawOff) maxYawOff = yOff;
                    }
                } else if (u.waterlineAnchor) {
                    // Waterline ships & submarine stay strictly in open water (never beached on land!)
                    if (d.theme == kThemeCoastal || d.theme == kThemeNautilus) {
                        Need(UnfadedLandHeight(d.theme, p.dx, p.dy) <= 0.005f,
                             "waterline warship/lander/submarine stays strictly in open water");
                    }
                }
            }
            const float spanTravel = std::hypot(maxDx - minDx, maxDy - minDy);
            if (u.motion == kMotionOrbit) {
                Need(maxMove > 0.8f, "orbiting aircraft flies around tabletop");
                Need(maxBank > 0.20f, "orbiting aircraft banks realistically");
            } else if (u.motion == kMotionPatrol) {
                Need(spanTravel >= 0.14f, "patrolling ground unit makes purposeful tactical advance");
            } else if (u.motion == kMotionTurretSweep) {
                Need(maxYawSpan > 0.25f, "sweeping turret tracks across field");
                const bool tracksOrbiter = (u.aimUnit >= 0 && unsigned(u.aimUnit) < d.unitCount &&
                                            d.units[u.aimUnit].motion == kMotionOrbit);
                if (!tracksOrbiter) {
                    Need(std::fabs(0.5f * (minYawOff + maxYawOff)) < 0.06f,
                         "ground turret sweep centers symmetrically on aimUnit target bearing");
                }
            }
        }

        // Verify counter-rotating air bands stay vertically separated by >= 0.24m + 2*kOrbitBobAmp!
        for (unsigned a = 0; a < d.unitCount; ++a) {
            if (d.units[a].motion != kMotionOrbit) continue;
            for (unsigned b = a + 1u; b < d.unitCount; ++b) {
                if (d.units[b].motion != kMotionOrbit) continue;
                const bool oppDir = (d.units[a].speedRad * d.units[b].speedRad) < 0.0f;
                const bool diffSpeed = std::fabs(d.units[a].speedRad - d.units[b].speedRad) > 1e-3f;
                if (oppDir || diffSpeed) {
                    Need(std::fabs(d.units[a].baseZ - d.units[b].baseZ) >= 0.24f + 2.0f * kOrbitBobAmp - 1e-4f,
                         "distinct-speed / counter-rotating air bands maintain strict vertical separation");
                }
            }
        }

        // ALL-PAIRS 3D collision sweep over FULL 60s INCLUDING ALL AIRCRAFT & SUPERSTRUCTURES!
        for (int step = 0; step <= 600; ++step) {
            const float t = float(step) * 0.10f;
            UnitPose poses[kMaxUnitsPerDiorama] = {};
            for (unsigned ui = 0; ui < d.unitCount; ++ui)
                EvaluateUnitPose(d, ui, t, &poses[ui]);
            for (unsigned a = 0; a < d.unitCount; ++a) {
                const UnitSpec &ua = d.units[a];
                const float ha = ApproxUnitHeight(ua);
                const float zaLo = ua.isAirborne ? (poses[a].dz - 0.5f * ha) : poses[a].dz;
                const float zaHi = ua.isAirborne ? (poses[a].dz + 0.5f * ha) : (poses[a].dz + ha);
                for (unsigned b = a + 1u; b < d.unitCount; ++b) {
                    const UnitSpec &ub = d.units[b];
                    const float hb = ApproxUnitHeight(ub);
                    const float zbLo = ub.isAirborne ? (poses[b].dz - 0.5f * hb) : poses[b].dz;
                    const float zbHi = ub.isAirborne ? (poses[b].dz + 0.5f * hb) : (poses[b].dz + hb);
                    // Vertical overlap check (with 0.03m safety buffer)
                    const bool zOverlap = (zaLo < zbHi + 0.03f) && (zbLo < zaHi + 0.03f);
                    if (!zOverlap) continue;
                    const float distXY = std::hypot(poses[a].dx - poses[b].dx, poses[a].dy - poses[b].dy);
                    const float minSep = 0.42f * (ua.targetSpan + ub.targetSpan);
                    if (distXY < minSep) {
                        std::fprintf(stderr, "3D COLLISION diorama=%u t=%.2f u%u(%s) vs u%u(%s) distXY=%.3f < %.3f zA=[%.2f,%.2f] zB=[%.2f,%.2f]\n",
                                     di, t, a, ua.meshStem, b, ub.meshStem, distXY, minSep, zaLo, zaHi, zbLo, zbHi);
                        std::exit(2);
                    }
                }
            }
        }

        // Iterative dome clamp: wide synthetic airborne AND grounded units clamp cleanly AND keep dz consistent!
        {
            UnitSpec wildAir = {"test_air", true, kShapeJet, kMotionOrbit, 5.0f, 5.0f, 0.90f, 3.0f,
                                1.0f, 0.0f, 0.0f, 0.3f, 0.30f, -1, false, true, 0.5f, 0.0f, 0u};
            UnitPose clamped = {};
            EvaluateUnitPose(d.theme, wildAir, 0.5f, &clamped);
            const float r = std::hypot(clamped.dx, clamped.dy);
            const float domeR = DomeHorizontalRadius(clamped.dz + wildAir.targetSpan * 0.35f);
            Need(r <= domeR - wildAir.targetSpan * 0.50f, "dome safety clamp catches wide airborne coordinates");

            UnitSpec wildGnd = {"test_gnd", true, kShapeTank, kMotionStatic, -4.0f, 1.0f, 0.0f, 0.0f,
                                0.0f, 0.0f, 0.0f, 0.0f, 0.25f, -1, false, false, 0.6f, 0.0f, 0u};
            UnitPose clampedG = {};
            EvaluateUnitPose(d.theme, wildGnd, 0.0f, &clampedG);
            const float rG = std::hypot(clampedG.dx, clampedG.dy);
            const float domeRG = DomeHorizontalRadius(clampedG.dz + wildGnd.targetSpan * 0.35f);
            Need(rG <= domeRG - wildGnd.targetSpan * 0.50f, "dome safety clamp catches wide ground unit");
            Need(Near(clampedG.dz, TerrainHeight(d.theme, clampedG.dx, clampedG.dy), 1e-4f),
                 "iterative dome clamp refreshes ground dz to exact clamped terrain elevation");
        }

        // Choreographed VFX audit across full 12s window: fire cone, arrival timing, curved dome-safe arcs!
        for (unsigned ti = 0; ti < d.tracerCount; ++ti) {
            const TracerSpec &tr = d.tracers[ti];
            Need(tr.fromUnit < d.unitCount && tr.toUnit < d.unitCount && tr.fromUnit != tr.toUnit, "valid tracer endpoints");
            bool sawBolt = false, sawImpact = false, sawSmoke = false, sawArc = (tr.arcHeight <= 0.0f);
            for (int step = 0; step < 360; ++step) {
                const float t = float(step) * (12.0f / 360.0f);
                TracerSegment seg = {};
                EvaluateTracer(d, tr, t, &seg);
                // Impact flash NEVER fires before arrival!
                const float arriveU = (tr.style == kTracerBeam) ? 0.20f : 0.72f;
                if (seg.cycleU < arriveU - 1e-4f) {
                    Need(seg.impactAlpha == 0.0f, "tracer impact flash never fires before bolt/beam arrival");
                }
                if (seg.active) {
                    sawBolt = true;
                    Need(std::isfinite(seg.ax) && std::isfinite(seg.bx) && std::isfinite(seg.bz), "finite tracer bolt");
                    // Verify parabola apex stays inside the crystal dome!
                    float apX, apY, apZ;
                    SampleTracerCurve(seg, 0.5f, &apX, &apY, &apZ);
                    const float apR = std::hypot(apX, apY);
                    Need(apZ < (kDomeTopZ - kTabletopZ - 0.05f) && apR < DomeHorizontalRadius(apZ) - 0.02f,
                         "tracer / artillery arc stays cleanly inside crystal dome");
                    if (tr.arcHeight > 0.0f) {
                        const float linearMidZ = 0.5f * (seg.srcZ + seg.dstZ);
                        if (apZ > linearMidZ + 0.01f) sawArc = true;
                    }
                    // INDEPENDENT fire-cone & target-lead verification (without reusing RigidShooterWithinFireCone!).
                    const UnitSpec &shooter = d.units[tr.fromUnit];
                    const float shifted = t + tr.phaseSec;
                    const float cycIdx = std::floor(shifted / tr.periodSec);
                    const float tLaunch = cycIdx * tr.periodSec - tr.phaseSec;
                    const float tArrive = tLaunch + 0.72f * tr.periodSec;
                    const float evalT = (tr.style == kTracerBeam) ? t : tLaunch;
                    UnitPose sPose = {};
                    EvaluateUnitPose(d, tr.fromUnit, evalT, &sPose);
                    if (tr.style != kTracerBeam && d.units[tr.toUnit].motion == kMotionOrbit) {
                        // Prove moving-target projectile leads to target's position at tArrive (NOT tLaunch!)
                        UnitPose dstArr = {};
                        EvaluateUnitPose(d, tr.toUnit, tArrive, &dstArr);
                        Need(Near(seg.dstX, dstArr.dx, 1e-4f) && Near(seg.dstY, dstArr.dy, 1e-4f),
                             "moving-target projectile leads cleanly to exact arrival pose at tArrive");
                    }
                    if (shooter.motion == kMotionOrbit) {
                        const float dx3 = seg.dstX - sPose.dx;
                        const float dy3 = seg.dstY - sPose.dy;
                        const float dz3 = -(seg.dstZ - UnitMuzzleZ(shooter, sPose));
                        const float l3 = std::sqrt(dx3*dx3 + dy3*dy3 + dz3*dz3);
                        const float cp = std::cos(sPose.pitchRad), sp = std::sin(sPose.pitchRad);
                        const float nx = -cp * std::sin(sPose.yawRad), ny = cp * std::cos(sPose.yawRad), nz = sp;
                        const float cos3 = (dx3*nx + dy3*ny + dz3*nz) / l3;
                        Need(cos3 >= 0.742f, "orbiting aircraft fires strictly inside independent 3D +/-42 deg cone");
                    } else if (shooter.motion == kMotionPatrol || shooter.motion == kMotionTurretSweep) {
                        const float dx2 = seg.dstX - sPose.dx, dy2 = seg.dstY - sPose.dy;
                        const float l2 = std::hypot(dx2, dy2);
                        const float fx = -std::sin(sPose.yawRad), fy = std::cos(sPose.yawRad);
                        const float cos2 = (dx2*fx + dy2*fy) / l2;
                        const float limit = (shooter.motion == kMotionTurretSweep) ? 0.950f : 0.742f;
                        Need(cos2 >= limit, "patrol unit (<=42 deg) and turret barrel (<=18 deg) fire strictly on-axis");
                    }
                }
                if (seg.impactAlpha > 0.05f) sawImpact = true;
                if (seg.smokeAlpha > 0.05f && seg.smokeRise > 0.02f) sawSmoke = true;
            }
            if (!(sawBolt && sawImpact && sawSmoke && sawArc)) {
                std::fprintf(stderr, "TRACER FAIL diorama=%u tracer=%u (%u->%u) bolt=%d imp=%d smoke=%d arc=%d\n",
                             di, ti, tr.fromUnit, tr.toUnit, sawBolt, sawImpact, sawSmoke, sawArc);
                std::exit(2);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 3. Build ALL static stage & dome geometry via REAL ce_museum_diorama_geom.h
    //    and prove pedestal grounding, shadow height, gap-free lectern, flush strata,
    //    closed bezel lip, unfaded water mask, floor-hugging magma & low clouds!
    // -------------------------------------------------------------------------
    {
        const float floorZ = 0.0f; // height above floor = floorZ - wz = -wz
        std::vector<StageVertex> sv(32000u);
        std::vector<uint32_t> si(128000u);
        StageBuilder sb = {sv.data(), si.data(), 32000u, 128000u, 0u, 0u, false};

        for (unsigned di = 0; di < kDioramaCount; ++di) {
            const DioramaSpec &ds = kDioramas[di];
            const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
            const float wcy = CeMuseumWorld::kEntranceY + ds.localY;

            // (a) Pedestal slate drum + lectern slate base (checked independently!)
            const unsigned vSlate0 = sb.vUsed;
            EmitDioramaPedestalSlate(sb, di, floorZ);
            float minDrumH = 1e9f, minLecternH = 1e9f;
            for (unsigned v = vSlate0; v < sb.vUsed; ++v) {
                const float h = floorZ - sv[v].z;
                const float rad = std::hypot(sv[v].x - wcx, sv[v].y - wcy);
                if (rad <= kTableRadius) {
                    if (h < minDrumH) minDrumH = h;
                } else {
                    if (h < minLecternH) minLecternH = h;
                }
            }
            Need(minDrumH <= 0.020f + 1e-4f, "circular pedestal drum grounds flush into 0.020m Atrium floor");
            Need(minLecternH <= 0.020f + 1e-4f, "curator lectern plinth grounds flush into 0.020m Atrium floor");

            // (b) Pedestal brass + basin containment curb + closed dome bezel + lectern brass
            const unsigned vBrass0 = sb.vUsed;
            EmitDioramaPedestalBrass(sb, di, floorZ);
            bool sawDeckInner = false, sawInnerBezelLip = false, sawUndersideCollar = false;
            float maxBasinCurbH = 0.0f;
            for (unsigned v = vBrass0; v < sb.vUsed; ++v) {
                const float h = floorZ - sv[v].z;
                const float rad = std::hypot(sv[v].x - wcx, sv[v].y - wcy);
                if (Near(h, 1.055f, 0.002f) && rad <= 1.842f && rad >= 1.830f) sawDeckInner = true;
                if (sv[v].nz < -0.9f && rad >= 1.832f && rad <= 1.872f && h > maxBasinCurbH) maxBasinCurbH = h;
                if (Near(rad, kDomeRadius - 0.020f, 0.003f) && sv[v].nx * (sv[v].x - wcx) + sv[v].ny * (sv[v].y - wcy) < -0.5f &&
                    h >= 1.054f && h <= 1.088f) sawInnerBezelLip = true;
                if (sv[v].nz > 0.9f && Near(h, 0.945f, 0.003f)) sawUndersideCollar = true;
            }
            Need(sawDeckInner, "brass deck annulus closes terrain trench (rIn <= 1.84m)");
            Need(maxBasinCurbH >= kTabletopZ + WaterHeight(kThemeCoastal) + 0.004f,
                 "stepped bronze basin containment curb rises strictly above WaterHeight (zero floating water edge!)");
            Need(sawInnerBezelLip, "dome bezel includes inward-facing inner vertical lip down to 1.055m");
            Need(sawUndersideCollar, "brass rim overhang is sealed with downward-facing underside collar");

            // (c) Terrain & cutaway strata rim (must sit flush <= kTabletopZ + 0.005m!)
            const unsigned vTerr0 = sb.vUsed;
            EmitDioramaTerrainAndStrata(sb, ds.theme, wcx, wcy, floorZ);
            float skyMinLum = 1e9f, skyMaxLum = -1e9f;
            float skyMaxSlopeN = 0.0f;
            for (unsigned v = vTerr0; v < sb.vUsed; ++v) {
                const float rx = sv[v].x - wcx, ry = sv[v].y - wcy;
                const float rad = std::hypot(rx, ry);
                const float hAboveTable = (floorZ - sv[v].z) - kTabletopZ;
                if (Near(rad, kTerrainRadius, 0.003f) && std::fabs(sv[v].nz) < 0.1f) {
                    Need(hAboveTable <= 0.005f, "cutaway strata rim sits flush below brass deck (zero 4cm lip!)");
                }
                if (ds.theme == kThemeNautilus && std::fabs(sv[v].nz) > 0.1f) {
                    // Every Nautilus island/reef vertex stays strictly inside the 1.836 m bronze stage rim!
                    if (hAboveTable > 0.005f) {
                        Need(rad < 1.79f, "Diorama IV island/reef vertex stays strictly inside bronze stage rim");
                        if (rx < 0.0f && ry > 0.0f) {
                            Need(rad < 1.72f, "Diorama IV NW left island stays tucked cleanly inside bronze border");
                        }
                    }
                    if (rad >= 1.83f) {
                        Need(hAboveTable <= 1e-4f, "Diorama IV outer rim ring stays flat lagoon water");
                    }
                }
                if (ds.theme == kThemeSkycarrier && std::fabs(sv[v].nz) > 0.1f) {
                    const float cr = float((sv[v].colour >> 16) & 255u);
                    const float cg = float((sv[v].colour >> 8) & 255u);
                    const float cb = float(sv[v].colour & 255u);
                    const float lum = 0.299f * cr + 0.587f * cg + 0.114f * cb;
                    if (lum < skyMinLum) skyMinLum = lum;
                    if (lum > skyMaxLum) skyMaxLum = lum;
                    const float horizN = std::hypot(sv[v].nx, sv[v].ny);
                    if (horizN > skyMaxSlopeN) skyMaxSlopeN = horizN;
                }
            }
            if (ds.theme == kThemeSkycarrier) {
                Need(skyMaxLum - skyMinLum >= 60.0f,
                     "Diorama III Skycarrier ocean exhibits rich trough/swell/whitecap contrast");
                Need(skyMaxSlopeN >= 0.10f,
                     "Diorama III Skycarrier ocean normals carry wave-chop slope for specular glints");
            }
            if (ds.theme == kThemeNautilus) {
                // Grounded units on Diorama IV keep exact StageTerrainHeight == TerrainHeight across 60s
                for (unsigned ui = 0; ui < ds.unitCount; ++ui) {
                    const UnitSpec &us = ds.units[ui];
                    if (us.isAirborne || us.waterlineAnchor) continue;
                    for (unsigned step = 0; step <= 60; ++step) {
                        UnitPose pose = {};
                        EvaluateUnitPose(ds, ui, float(step), &pose);
                        Need(Near(StageTerrainHeight(kThemeNautilus, pose.dx, pose.dy),
                                  TerrainHeight(kThemeNautilus, pose.dx, pose.dy), 1e-5f),
                             "Diorama IV island tuck never floats or sinks grounded units");
                    }
                }
            }
        }
        Need(!sb.overflowed && sb.vUsed < 32000u && sb.iUsed < 128000u,
             "all 4 stages fit comfortably inside static GPU stage buffer caps");

        // Lectern gap check: build single lectern slate and verify column top penetrates cradle bottom!
        {
            std::vector<StageVertex> lv(512u);
            std::vector<uint32_t> li(1024u);
            StageBuilder lb = {lv.data(), li.data(), 512u, 1024u, 0u, 0u, false};
            EmitCuratorLectern(lb, 0u, floorZ, false);
            // 5 OrientedBoxes x 24 verts = 120 verts, 180 indices (proves all 6 faces emitted!)
            Need(lb.vUsed == 120u && lb.iUsed == 180u, "lectern OrientedBoxes emit all 6 faces");
            // Box 1 = column (verts 24..47), Box 2 = angled underside cradle (verts 48..71)
            float colTop = -1e9f, cradleMaxBot = -1e9f;
            for (unsigned v = 24u; v < 48u; ++v) {
                const float h = floorZ - lv[v].z;
                if (h > colTop) colTop = h;
            }
            for (unsigned v = 48u; v < 72u; ++v) {
                // Cradle underside face has normal -du (nz > 0.5 in Z-down)
                if (lv[v].nz > 0.5f) {
                    const float h = floorZ - lv[v].z;
                    if (h > cradleMaxBot) cradleMaxBot = h;
                }
            }
            Need(colTop >= cradleMaxBot + 0.005f, "lectern column meets tilted desk cradle with zero air gap");
        }

        // Dome builder: floor shadows, unfaded water, floor-hugging magma, low clouds, glass domes
        std::vector<DomeVertex> dv(12288u);
        std::vector<uint16_t> diBuf(56000u);
        DomeBuilder db = {dv.data(), diBuf.data(), 12288u, 56000u, 0u, 0u, false};

        // Shadows
        const unsigned vSh0 = db.vUsed;
        for (unsigned i = 0; i < kDioramaCount; ++i) {
            EmitFloorContactShadow(db, CeMuseumWorld::kEntranceX + kDioramas[i].localX,
                                   CeMuseumWorld::kEntranceY + kDioramas[i].localY, floorZ);
        }
        for (unsigned v = vSh0; v < db.vUsed; ++v) {
            const float h = floorZ - dv[v].z;
            Need(h >= 0.021f && h <= 0.025f, "floor contact shadow sits 1..5mm above 0.020m Atrium floor");
        }

        // Unfaded water mask check (zero fake rim water/foam on dry land outer rim!)
        for (unsigned i = 0; i < kDioramaCount; ++i) {
            const DioramaSpec &ds = kDioramas[i];
            if (ds.theme != kThemeCoastal && ds.theme != kThemeNautilus) continue;
            const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
            const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
            const unsigned vW0 = db.vUsed;
            EmitDioramaWaterAndFoam(db, ds, wcx, wcy, floorZ);
            for (unsigned v = vW0; v < db.vUsed; ++v) {
                const float rx = dv[v].x - wcx, ry = dv[v].y - wcy;
                if (StageUnfadedLandHeight(ds.theme, rx, ry) >= 0.08f) {
                    Need(((dv[v].colour >> 24) & 255u) == 0u,
                         "unfaded water mask produces zero alpha on dry-land outer rim");
                }
            }
        }

        // Volcanic polar-grid magma check: EVERY magma vertex coincides with a 32x64 terrain polar vertex!
        {
            const DioramaSpec &ds = kDioramas[kThemeVolcanic];
            const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
            const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
            const unsigned vM0 = db.vUsed;
            EmitVolcanicMagmaRivers(db, wcx, wcy, floorZ);
            Need(db.vUsed > vM0, "Volcanic magma emits polar-grid channel shimmer geometry");
            for (unsigned v = vM0; v < db.vUsed; ++v) {
                const float rx = dv[v].x - wcx, ry = dv[v].y - wcy;
                const float hAboveTable = (floorZ - dv[v].z) - kTabletopZ;
                const float th = TerrainHeight(kThemeVolcanic, rx, ry);
                Need(Near(hAboveTable, th, 1e-4f), "polar magma vertex matches exact terrain vertex elevation (zero mismatch!)");
                // Verify radius lies on an exact kRings=32 ring step
                const float ringF = (std::hypot(rx, ry) / kTerrainRadius) * 32.0f;
                Need(std::fabs(ringF - std::round(ringF)) < 1e-3f, "magma lies on exact 32-ring polar terrain grid");
                if (std::hypot(rx, ry) >= kTerrainRadius * 0.94f) {
                    Need(((dv[v].colour >> 24) & 255u) == 0u, "magma fades cleanly to 0 alpha at outer rim");
                }
            }
        }

        // Skycarrier cloud decks stay strictly BELOW hovering transports (f_lifter / m_dropship)
        // and provide 2-layer volumetric contrast (darker cool underside + brighter sunlit crown)!
        {
            const DioramaSpec &ds = kDioramas[kThemeSkycarrier];
            const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
            const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
            const unsigned vC0 = db.vUsed;
            EmitSkycarrierClouds(db, wcx, wcy, floorZ);
            float maxCloudH = 0.0f;
            float minCloudLum = 1e9f, maxCloudLum = -1e9f;
            for (unsigned v = vC0; v < db.vUsed; ++v) {
                const float h = (floorZ - dv[v].z) - kTabletopZ;
                if (h > maxCloudH) maxCloudH = h;
                if (((dv[v].colour >> 24) & 255u) >= 32u) {
                    const float cr = float((dv[v].colour >> 16) & 255u);
                    const float cg = float((dv[v].colour >> 8) & 255u);
                    const float cb = float(dv[v].colour & 255u);
                    const float lum = 0.299f * cr + 0.587f * cg + 0.114f * cb;
                    if (lum < minCloudLum) minCloudLum = lum;
                    if (lum > maxCloudLum) maxCloudLum = lum;
                }
            }
            Need(maxCloudH <= 0.275f, "cloud decks stay strictly below hovering transports (zero hull slicing!)");
            Need(minCloudLum <= 145.0f && maxCloudLum >= 235.0f && (maxCloudLum - minCloudLum) >= 95.0f,
                 "Skycarrier clouds exhibit volumetric shadow-base to sunlit-crown luminance contrast");
        }

        // Glass domes
        for (unsigned i = 0; i < kDioramaCount; ++i) {
            EmitGlassDome(db, CeMuseumWorld::kEntranceX + kDioramas[i].localX,
                          CeMuseumWorld::kEntranceY + kDioramas[i].localY, floorZ);
        }
        Need(!db.overflowed && db.vUsed < 12288u && db.iUsed < 56000u,
             "all 4 dome/water/magma/cloud layers fit comfortably inside GPU dome buffer caps");
    }

    // -------------------------------------------------------------------------
    // 4. Simulation step, dt clamp, per-diorama pause toggle, and global game pause freeze.
    // -------------------------------------------------------------------------
    DioramaState st = {};
    Reset(&st);
    Need(st.initialized && !st.paused[0] && !st.paused[3], "dioramas start live and unpaused");
    const double t0 = st.simTime[0];
    Step(&st, 0.1f, false);
    Need(Near(st.simTime[0], t0 + 0.1), "live diorama advances by dt");
    const double tBeforeSpike = st.simTime[0];
    Step(&st, 5.0f, false);
    Need(Near(st.simTime[0], tBeforeSpike + 0.25), "large dt clamped to 0.25s");
    const double tBeforeGamePause = st.simTime[0];
    Step(&st, 0.2f, true);
    Need(Near(st.simTime[0], tBeforeGamePause), "game pause freezes all dioramas");
    TogglePause(&st, 0);
    Need(st.paused[0] && !st.paused[1], "toggle pauses only targeted diorama");
    const double t0Frozen = st.simTime[0], t1Before = st.simTime[1];
    Step(&st, 0.2f, false);
    Need(Near(st.simTime[0], t0Frozen) && Near(st.simTime[1], t1Before + 0.2),
         "paused diorama freezes while others keep battling");
    TogglePause(&st, 0);
    Need(!st.paused[0], "second toggle resumes diorama");
    TogglePause(&st, -1);
    TogglePause(&st, kDioramaCount);

    // -------------------------------------------------------------------------
    // 5. Brass lectern stud ray-pick and curator plaque focus (strictly Atrium-scoped).
    // -------------------------------------------------------------------------
    for (unsigned i = 0; i < kDioramaCount; ++i) {
        const DioramaSpec &d = kDioramas[i];
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        StudPosition(i, &sx, &sy, &sz);
        const float ex = sx + d.studDirX * 1.8f;
        const float ey = sy + d.studDirY * 1.8f;
        const float ez = 1.65f;
        Need(PickStud(ex, ey, ez, sx - ex, sy - ey, sz - ez, CeMuseumTour::kWingAtrium) == int(i),
             "direct aim picks exact diorama lectern stud");
        Need(PickStud(ex, ey, ez, sx - ex, sy - ey, sz - ez, CeMuseumTour::kWingCourtyard) == -1,
             "stud pick rejects non-Atrium wing");
        Need(PickStud(ex, ey, ez, d.studDirX, d.studDirY, 0.0f, CeMuseumTour::kWingAtrium) == -1,
             "looking away misses stud");
        Need(FocusDiorama(ex, ey, -d.studDirX, -d.studDirY, CeMuseumTour::kWingAtrium) == int(i),
             "facing diorama focuses its curator plaque");
        Need(FocusDiorama(ex, ey, -d.studDirX, -d.studDirY, CeMuseumTour::kWingForseti) == -1,
             "wrong wing clears diorama focus");
        Need(FocusDiorama(ex, ey, d.studDirX, d.studDirY, CeMuseumTour::kWingAtrium) == -1,
             "looking away clears diorama focus");
    }
    Need(PickStud(0.0f, 32.0f, 1.65f, 0.0f, 0.0f, 0.0f, CeMuseumTour::kWingAtrium) == -1, "zero aim misses stud");

    // -------------------------------------------------------------------------
    // 6. Verify CeArchiveScanner::ParseMeshFromArenaStream optional restFrame (frame 0 stowed vs frame 14 deployed).
    // -------------------------------------------------------------------------
    {
        auto putU16 = [](std::vector<unsigned char> &b, uint16_t v) {
            b.push_back(static_cast<unsigned char>(v & 0xffu));
            b.push_back(static_cast<unsigned char>((v >> 8) & 0xffu));
        };
        auto putU32 = [](std::vector<unsigned char> &b, uint32_t v) {
            b.push_back(static_cast<unsigned char>(v & 0xffu));
            b.push_back(static_cast<unsigned char>((v >> 8) & 0xffu));
            b.push_back(static_cast<unsigned char>((v >> 16) & 0xffu));
            b.push_back(static_cast<unsigned char>((v >> 24) & 0xffu));
        };
        auto putF32 = [&](std::vector<unsigned char> &b, float f) {
            uint32_t u = 0;
            std::memcpy(&u, &f, 4);
            putU32(b, u);
        };
        auto putChunk = [&](std::vector<unsigned char> &dst, const char tag[4], const std::vector<unsigned char> &pay) {
            dst.insert(dst.end(), tag, tag + 4);
            putU32(dst, static_cast<uint32_t>(pay.size()));
            dst.insert(dst.end(), pay.begin(), pay.end());
        };
        auto w32 = [](std::vector<unsigned char> &b, size_t off, uint32_t v) {
            b[off] = static_cast<unsigned char>(v & 0xffu);
            b[off + 1] = static_cast<unsigned char>((v >> 8) & 0xffu);
            b[off + 2] = static_cast<unsigned char>((v >> 16) & 0xffu);
            b[off + 3] = static_cast<unsigned char>((v >> 24) & 0xffu);
        };

        std::vector<unsigned char> stream;
        std::vector<unsigned char> cmsh(372u, 0);
        w32(cmsh, 0x04u, 0u);
        std::memcpy(cmsh.data() + 0x24u, "turret_test", 11u);
        w32(cmsh, 0x15Cu, 1u);
        putChunk(stream, "CMSH", cmsh);
        putChunk(stream, "CMST", std::vector<unsigned char>());

        std::vector<unsigned char> mesp;
        std::vector<unsigned char> cmsp(316u, 0);
        w32(cmsp, 0x8Cu, 1u);
        w32(cmsp, 0xB8u, 16u); // 16 visual frames
        w32(cmsp, 0xBCu, 2u);  // 2 hierarchy keyframes: 0 = stowed, 1 = deployed at frame 14+
        putChunk(mesp, "CMSP", cmsp);
        std::vector<unsigned char> vhfm(16u, 0u);
        vhfm[14] = 1u;
        vhfm[15] = 1u;
        putChunk(mesp, "VHFM", vhfm);
        std::vector<unsigned char> hori;
        const float id[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
        for (int k = 0; k < 2; ++k) for (float f : id) putF32(hori, f);
        putChunk(mesp, "HORI", hori);
        std::vector<unsigned char> hpos;
        putF32(hpos, 0.0f); putF32(hpos, 0.0f); putF32(hpos, 0.0f); putF32(hpos, 0.0f); // key 0 stowed
        putF32(hpos, 0.0f); putF32(hpos, 2.5f); putF32(hpos, -1.0f); putF32(hpos, 0.0f); // key 1 deployed
        putChunk(mesp, "HPOS", hpos);

        std::vector<unsigned char> pmvb;
        std::vector<unsigned char> cmvb(296u, 0);
        w32(cmvb, 0x108u, 1u);
        w32(cmvb, 0x114u, 36u);
        w32(cmvb, 0x11Cu, 3u); // triangle list
        putChunk(pmvb, "CMVB", cmvb);
        std::vector<unsigned char> vbuf;
        const float pts[3][3] = {{0,0,0}, {1,0,0}, {0,1,0}};
        for (int i = 0; i < 3; ++i) {
            putF32(vbuf, pts[i][0]); putF32(vbuf, pts[i][1]); putF32(vbuf, pts[i][2]);
            putF32(vbuf, 0.0f); putF32(vbuf, 0.0f); putF32(vbuf, -1.0f);
            putU32(vbuf, 0xffffffffu);
            putF32(vbuf, 0.0f); putF32(vbuf, 0.0f);
        }
        std::vector<unsigned char> mmpt;
        putU32(mmpt, static_cast<uint32_t>(vbuf.size()));
        putU32(mmpt, 6u); putU32(mmpt, 3u); putU32(mmpt, 3u); putU32(mmpt, 1u); putU32(mmpt, 1u);
        putChunk(pmvb, "MMPT", mmpt);
        std::vector<unsigned char> ibuf;
        putU16(ibuf, 0u); putU16(ibuf, 1u); putU16(ibuf, 2u);
        putChunk(pmvb, "IBUF", ibuf);
        putChunk(pmvb, "VBUF", vbuf);
        std::vector<unsigned char> texr(24u, 0xffu);
        putChunk(pmvb, "TEXR", texr);
        putChunk(mesp, "PMVB", pmvb);
        putChunk(stream, "MESP", mesp);

        CeArchiveScanner::SwapArena arena = {};
        Need(arena.Init(true), "scanner arena initializes for restFrame test");
        CeArchiveScanner::ParsedMesh pm0 = {}, pm14 = {};
        Need(CeArchiveScanner::ParseMeshFromArenaStream(stream.data(), stream.size(), &arena, &pm0) == CeArchiveScanner::kParseOk,
             "default restFrame=0 parses stowed frame");
        Need(Near(pm0.bounds.centerY, 0.5f, 1e-4f), "restFrame=0 stays at stowed keyframe 0");
        arena.Reset();
        Need(CeArchiveScanner::ParseMeshFromArenaStream(stream.data(), stream.size(), &arena, &pm14, 14u) == CeArchiveScanner::kParseOk,
             "restFrame=14 parses deployed frame");
        Need(Near(pm14.bounds.centerY, 3.0f, 1e-4f) && Near(pm14.bounds.minZ, -1.0f, 1e-4f),
             "restFrame=14 applies VHFM[14] deployed turret transform");

        // Also test HORI/HPOS fallback path when VHFM chunk is absent!
        std::vector<unsigned char> streamNoVhfm;
        putChunk(streamNoVhfm, "CMSH", cmsh);
        putChunk(streamNoVhfm, "CMST", std::vector<unsigned char>());
        std::vector<unsigned char> mesp2;
        std::vector<unsigned char> cmsp2(316u, 0);
        w32(cmsp2, 0x8Cu, 1u);
        w32(cmsp2, 0xB8u, 0u); // no VHFM
        w32(cmsp2, 0xBCu, 2u); // 2 HORI/HPOS frames
        putChunk(mesp2, "CMSP", cmsp2);
        putChunk(mesp2, "HORI", hori);
        putChunk(mesp2, "HPOS", hpos);
        putChunk(mesp2, "PMVB", pmvb);
        putChunk(streamNoVhfm, "MESP", mesp2);
        arena.Reset();
        CeArchiveScanner::ParsedMesh pmNoVhfm = {};
        Need(CeArchiveScanner::ParseMeshFromArenaStream(streamNoVhfm.data(), streamNoVhfm.size(), &arena, &pmNoVhfm, 14u) == CeArchiveScanner::kParseOk,
             "restFrame=14 without VHFM clamps cleanly to last HORI/HPOS frame");
        Need(Near(pmNoVhfm.bounds.centerY, 3.0f, 1e-4f), "non-VHFM fallback applies clamped deployed keyframe");
        arena.Shutdown();
    }

    // -------------------------------------------------------------------------
    // 7. Team Panorama wrap seam offset, eye-level placement, off-center lectern,
    //    and Founders Commemorative Stele RuntimeCue behavioral checks.
    // -------------------------------------------------------------------------
    {
        Need(CeMuseumTurntable::kPanoramaSeamPhase > 0.05f && CeMuseumTurntable::kPanoramaSeamPhase < 0.95f,
             "Team Panorama wrap seam phase offset moves seam cleanly off 0.0 face slice");
        Need(std::fabs(CeMuseumTurntable::kPanoramaSeamYawRad) > 0.30f,
             "Team Panorama wrap seam yaw offset is non-zero");
        const float perPanelAspect = (CeMuseumTurntable::kPanoramaMuralWidth /
                                      float(CeMuseumTurntable::kPanoramaPanelCount)) /
                                     CeMuseumTurntable::kPanoramaMuralHeight;
        Need(Near(perPanelAspect, 1.885f, 0.02f), "Team Panorama mural maintains exact 1.885:1 per-panel aspect");
        Need(CeMuseumTurntable::kPanoramaMuralCenterZ >= 1.85f && CeMuseumTurntable::kPanoramaMuralCenterZ <= 2.00f,
             "Team Panorama mural sits raised at comfortable gallery eye level");
        bool checked76 = false;
        for (unsigned i = 0; i < CeMuseumTurntable::kManifestCount; ++i) {
            const auto &sp = CeMuseumTurntable::kManifest[i];
            if (sp.goodieId != 76) continue;
            checked76 = true;
            Need(std::fabs(sp.localX - 10.95f) >= 2.0f,
                 "Team Panorama lectern stanchion stands off-center clear of the photograph center");
            Need(sp.plinthTopZ >= 1.32f,
                 "Team Panorama lower brass frame clears the lectern stanchion");
        }
        Need(checked76, "goodie 76 Team Panorama entry present in manifest");

        Grand::StaticMonumentCue stele = {};
        Need(Grand::FoundersSteleRuntimeCue(5.4f, 45.0f, 0.0f, 1.0f, Grand::kRoomAtrium, &stele),
             "facing Founders Commemorative Stele in Atrium triggers curator focus cue");
        Need(AsciiOnly(stele.title) && AsciiOnly(stele.category) && AsciiOnly(stele.caption),
             "Founders Stele cue strings are non-empty printable ASCII");
        Need(std::strstr(stele.title, "Founders") != nullptr && std::strstr(stele.caption, "Lost Toys") != nullptr,
             "Founders Stele cue names the Founders Stele and Lost Toys team");
        Need(!Grand::FoundersSteleRuntimeCue(5.4f, 45.0f, 0.0f, -1.0f, Grand::kRoomAtrium, &stele),
             "facing away clears Founders Stele cue");
        Need(!Grand::FoundersSteleRuntimeCue(5.4f, 45.0f, 0.0f, 1.0f, Grand::kRoomHangar, &stele),
             "wrong room clears Founders Stele cue");
        Need(!Grand::FoundersSteleRuntimeCue(5.4f, 35.0f, 0.0f, 1.0f, Grand::kRoomAtrium, &stele),
             "out of range clears Founders Stele cue");
        Need(!Grand::FoundersSteleRuntimeCue(5.4f, 45.0f, 0.0f, 0.0f, Grand::kRoomAtrium, &stele),
             "zero forward vector clears Founders Stele cue");
    }

    std::printf("ce_museum_diorama_tests: all physics, 60s 3D collision, terrain, VFX & geometry checks passed\n");
    return 0;
}
"""

HEADER_MUTANTS = [
    ("ignore-game-pause", "if (!s || !s->initialized || gamePaused || !(dtSeconds > 0.0f)) return;",
     "if (!s || !s->initialized || !(dtSeconds > 0.0f)) return;"),
    ("ignore-slot-pause", "if (!s->paused[i]) s->simTime[i] += double(dt);",
     "s->simTime[i] += double(dt);"),
    ("no-dt-clamp", "const float dt = dtSeconds > 0.25f ? 0.25f : dtSeconds;",
     "const float dt = dtSeconds;"),
    ("no-dome-clamp", "if (curR > safeR && curR > 1e-5f) {",
     "if (false && curR > safeR && curR > 1e-5f) {"),
    ("no-wing-filter-pick", "if (currentWing != CeMuseumTour::kWingAtrium) return -1;\n    const float alen",
     "const float alen"),
    ("no-wing-filter-focus", "if (currentWing != CeMuseumTour::kWingAtrium) return -1;\n    const float flen",
     "const float flen"),
    ("reverted-orbit-yaw-half-pi", "yaw = (dir > 0.0f) ? a : (a + kPi);",
     "yaw = a + dir * 1.5707963f;"),
    ("flipped-orbit-pitch-roll",
     "pitch = -dir * std::atan((2.0f * kOrbitBobAmp * std::cos(a * 2.0f)) / R);\n        roll = dir * u.bankRad;",
     "pitch = dir * std::atan((2.0f * kOrbitBobAmp * std::cos(a * 2.0f)) / R);\n        roll = -dir * u.bankRad;"),
    ("removed-ground-slope-align",
     "GroundAlign(theme, dx, dy, yaw, &pitch, &roll);",
     "(void)yaw;"),
    ("removed-c2-fissure-taper",
     "const float c2CapX = rx > -0.30f ? (rx + 0.30f) * 0.90f : 0.0f;",
     "const float c2CapX = rx > -0.10f ? 10.0f : 0.0f;"),
    ("early-impact-before-arrival",
     "if (u >= 0.72f && u <= 0.94f) {",
     "if (u >= 0.65f && u <= 0.94f) {"),
    ("broken-target-lead",
     "EvaluateUnitPose(d, tr.toUnit, tArrive, &dst);",
     "EvaluateUnitPose(d, tr.toUnit, tLaunch, &dst);"),
    ("loosened-fire-cone",
     "constexpr float kRigidFireConeCos = 0.7431448f;",
     "constexpr float kRigidFireConeCos = 0.1000000f;"),
    ("overlapping-orbiters",
     '{"muspfite",      false, kShapeJet,      kMotionOrbit,       0.06f, -0.04f,  0.700f, 1.100f,  1.12f,  0.00f,  0.66f, 0.40f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},',
     '{"muspfite",      false, kShapeJet,      kMotionOrbit,       0.06f, -0.04f,  0.700f, 1.100f, -1.12f,  0.00f,  0.66f, 0.40f, 0.18f,  -1, false, true,  0.50f, 0.0f,   0u},'),
]

GEOM_MUTANTS = [
    ("floating-pedestal-base",
     "sb.DrumTier(wcx, wcy, floorZ, 1.76f, 1.66f, 0.018f, 0.160f, 32u, 0xff46505cu, 0xff283038u, true,  0.55f);",
     "sb.DrumTier(wcx, wcy, floorZ, 1.76f, 1.66f, 0.040f, 0.160f, 32u, 0xff46505cu, 0xff283038u, true,  0.55f);"),
    ("floating-floor-shadow",
     "const float wz = floorZ - 0.023f;",
     "const float wz = floorZ - 0.046f;"),
    ("protruding-strata-lip",
     "const float wzRimTop = topBase - 0.002f;",
     "const float wzRimTop = topBase - 0.040f;"),
    ("bad-scale-floor",
     "if (sc < 0.0002f) sc = 0.0002f;",
     "if (sc < 0.004f) sc = 0.004f;"),
    ("water-above-basin-curb",
     "sb.AnnulusRing(wcx, wcy, floorZ - 1.082f, 1.836f, 1.870f, 48u, 0xffc49c4eu, 0xffe4c272u, 0.55f, -1.0f);",
     "sb.AnnulusRing(wcx, wcy, floorZ - 1.055f, 1.836f, 1.870f, 48u, 0xffc49c4eu, 0xffe4c272u, 0.55f, -1.0f);"),
    ("nautilus-island-spills-rim",
     "if (theme != kThemeNautilus) return 1.0f;",
     "if (theme != kThemeNautilus || true) return 1.0f;"),
]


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
    raise RuntimeError("Unmatched braces while extracting " + signature)


def build_hall_polish_driver(hall_src: str) -> str:
    mat_enum = extract_braced_function(hall_src, "enum Material") + ";\n"
    helpers_start = hall_src.index("void LocalBox(")
    helpers_end = hall_src.index("void BuildGrandComplex(float floorZ) {")
    helpers_src = hall_src[helpers_start:helpers_end]
    build_fn = extract_braced_function(hall_src, "void BuildGrandComplex(float floorZ)")
    return r"""
#include "ce_museum_exhibition.h"
#include "ce_museum_exhibition_host.h"
#include "ce_museum_tour.h"
#include "ce_museum_turntable.h"
#include "ce_museum_world.h"
#include "ce_museum_textures.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace CeMuseumTextures {
void BakeFoundersSteleRgba(unsigned int *outArgb);
}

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
    DWORD col;
};
struct TestVert {
    float x, y, z, nx, ny, nz;
    DWORD col;
};
struct FakeGallery {
    std::vector<TestVert> verts;
    std::vector<TestTri> tris;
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
                             Material /*mat*/, DWORD col = 0xffffffffu,
                             float /*uOverride*/ = -1.0f, float /*vOverride*/ = -1.0f) {
    uint32_t idx = static_cast<uint32_t>(gPtr->verts.size());
    gPtr->verts.push_back({x - CeMuseumWorld::kEntranceX, y - CeMuseumWorld::kEntranceY, -z, nx, ny, nz, col});
    return idx;
}
static void AddLitTriangle(uint32_t i0, uint32_t i1, uint32_t i2, Material mat) {
    const TestVert &a = gPtr->verts[i0], &b = gPtr->verts[i1], &c = gPtr->verts[i2];
    TestTri t = {{a.x, b.x, c.x}, {a.y, b.y, c.y}, {a.z, b.z, c.z},
                 (a.nx + b.nx + c.nx) / 3.0f, (a.ny + b.ny + c.ny) / 3.0f, (a.nz + b.nz + c.nz) / 3.0f,
                 mat, a.col};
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
""" + helpers_src + "\n" + build_fn + r"""

static void Need(bool ok, const char *why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(2); }
}

static bool PtInTri2D(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
    const float c1 = (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    const float c2 = (cx - bx) * (py - by) - (cy - by) * (px - bx);
    const float c3 = (ax - cx) * (py - cy) - (ay - cy) * (px - cx);
    const bool hasNeg = (c1 < -1e-4f) || (c2 < -1e-4f) || (c3 < -1e-4f);
    const bool hasPos = (c1 >  1e-4f) || (c2 >  1e-4f) || (c3 >  1e-4f);
    return !(hasNeg && hasPos);
}

int main() {
    FakeGallery gal;
    gPtr = &gal;
    gGrandGraph = CeMuseumExhibition::Grand::MakeRoomGraph();
    BuildGrandComplex(0.0f);

    // 1. Forseti Wing & Muspell Wing skylight/ceiling seal invariant (ZERO sky leak gaps!).
    auto coveredByCeiling = [&](float px, float py, float zTarget) -> bool {
        for (const TestTri &t : gal.tris) {
            if (t.mat != kMatCeiling) continue;
            const float zAvg = (t.z[0] + t.z[1] + t.z[2]) / 3.0f;
            if (std::fabs(zAvg - zTarget) > 0.05f) continue;
            if (PtInTri2D(px, py, t.x[0], t.y[0], t.x[1], t.y[1], t.x[2], t.y[2])) return true;
        }
        return false;
    };
    auto coveredByGlass = [&](float px, float py, float zTarget) -> bool {
        for (unsigned i = 0; i + 2u < gal.glassIdxCount; i += 3u) {
            const auto &a = gal.glassVerts[gal.glassIndices[i]];
            const auto &b = gal.glassVerts[gal.glassIndices[i + 1u]];
            const auto &c = gal.glassVerts[gal.glassIndices[i + 2u]];
            const float zAvg = (-a.z - b.z - c.z) / 3.0f;
            if (std::fabs(zAvg - zTarget) > 0.05f) continue;
            if (PtInTri2D(px, py,
                          a.x - CeMuseumWorld::kEntranceX, a.y - CeMuseumWorld::kEntranceY,
                          b.x - CeMuseumWorld::kEntranceX, b.y - CeMuseumWorld::kEntranceY,
                          c.x - CeMuseumWorld::kEntranceX, c.y - CeMuseumWorld::kEntranceY)) return true;
        }
        return false;
    };

    auto coveredByCurb = [&](float px, float py) -> bool {
        for (const TestTri &t : gal.tris) {
            if (t.mat != kMatPierCap || std::fabs(t.nz) < 0.85f) continue;
            const float zAvg = (t.z[0] + t.z[1] + t.z[2]) / 3.0f;
            if (zAvg < 10.20f || zAvg > 11.25f) continue;
            if (PtInTri2D(px, py, t.x[0], t.y[0], t.x[1], t.y[1], t.x[2], t.y[2])) return true;
        }
        return false;
    };

    // Every point inside Forseti [-43.75..-16.25] x [30.25..51.75] must be covered by solid ceiling, curb, or skylight glass!
    for (float x = -43.75f; x <= -16.24f; x += 0.25f) {
        for (float y = 30.25f; y <= 51.76f; y += 0.25f) {
            const bool sealed = coveredByCeiling(x, y, 10.5f) || coveredByCurb(x, y) || coveredByGlass(x, y, 10.95f);
            if (!sealed) {
                std::fprintf(stderr, "FORSETI CEILING GAP at (%.2f, %.2f)\n", x, y);
                Need(false, "Forseti Wing ceiling has zero open sky-leak slots");
            }
        }
    }
    // Former leak strips on West [-43.8..-42.6] and East [-16.9..-16.1] must be solid ceiling!
    for (float y = 39.5f; y <= 42.5f; y += 0.5f) {
        Need(coveredByCeiling(-43.25f, y, 10.5f), "Forseti West skylight end-cap closes [-44..-42.5]");
        Need(coveredByCeiling(-16.50f, y, 10.5f), "Forseti East skylight end-cap closes [-17..-16]");
    }
    // Verify all 4 Forseti skylight curb end-cap walls (West, East, South, North) span z [10.25..11.20]
    bool hasCurbS = false, hasCurbN = false, hasCurbW = false, hasCurbE = false;
    for (const TestTri &t : gal.tris) {
        if (t.mat != kMatPierCap) continue;
        const float minX = std::min({t.x[0], t.x[1], t.x[2]}), maxX = std::max({t.x[0], t.x[1], t.x[2]});
        const float minY = std::min({t.y[0], t.y[1], t.y[2]}), maxY = std::max({t.y[0], t.y[1], t.y[2]});
        const float minZ = std::min({t.z[0], t.z[1], t.z[2]}), maxZ = std::max({t.z[0], t.z[1], t.z[2]});
        if (minZ > 10.30f || maxZ < 11.15f) continue;
        if (minX <= -42.5f && maxX >= -17.0f && minY >= 39.0f && maxY <= 39.4f) hasCurbS = true;
        if (minX <= -42.5f && maxX >= -17.0f && minY >= 42.6f && maxY <= 43.0f) hasCurbN = true;
        if (minX >= -42.8f && maxX <= -42.3f && minY >= 39.2f && maxY <= 42.8f) hasCurbW = true;
        if (minX >= -17.2f && maxX <= -16.7f && minY >= 39.2f && maxY <= 42.8f) hasCurbE = true;
    }
    Need(hasCurbS && hasCurbN && hasCurbW && hasCurbE,
         "Forseti skylight lightwell is sealed on all 4 sides (South, North, West, East curbs)");

    // Muspell Wing ceiling covers full [16.5..43.5] x [30.5..51.5]
    for (float x = 16.5f; x <= 43.5f; x += 0.5f) {
        for (float y = 30.5f; y <= 51.5f; y += 0.5f) {
            Need(coveredByCeiling(x, y, 10.5f), "Muspell Wing ceiling is completely sealed");
        }
    }

    // 2. Team Panorama brass frame snugness & eye-level clearance from emitted BuildGrandComplex geometry.
    float frameOuterBot = 1e9f, frameInnerBot = -1e9f, frameInnerTop = 1e9f;
    for (const TestTri &t : gal.tris) {
        if (t.mat != kMatTrim) continue;
        const float minX = std::min({t.x[0], t.x[1], t.x[2]}), maxX = std::max({t.x[0], t.x[1], t.x[2]});
        const float minY = std::min({t.y[0], t.y[1], t.y[2]}), maxY = std::max({t.y[0], t.y[1], t.y[2]});
        const float minZ = std::min({t.z[0], t.z[1], t.z[2]}), maxZ = std::max({t.z[0], t.z[1], t.z[2]});
        if (minX < 6.75f || maxX > 15.15f || minY < 20.28f || maxY > 20.43f) continue;
        if (maxZ > 2.52f || minZ < 1.0f) continue;
        // Horizontal bottom/top bars span full width (> 7 m)
        if ((maxX - minX) > 7.0f) {
            if (maxZ < CeMuseumTurntable::kPanoramaMuralCenterZ) {
                if (minZ < frameOuterBot) frameOuterBot = minZ;
                if (maxZ > frameInnerBot) frameInnerBot = maxZ;
            } else if (minZ > CeMuseumTurntable::kPanoramaMuralCenterZ) {
                if (minZ < frameInnerTop) frameInnerTop = minZ;
            }
        }
    }
    Need(frameOuterBot >= 1.32f && frameOuterBot <= 1.45f,
         "Panorama brass frame raised to gallery eye level cleanly above 1.11m stanchion");
    const float innerFrameH = frameInnerTop - frameInnerBot;
    const float extraMatteH = innerFrameH - CeMuseumTurntable::kPanoramaMuralHeight;
    Need(extraMatteH >= 0.04f && extraMatteH <= 0.14f,
         "Panorama brass frame hugs mural snugly with crisp 4..7cm matte border (no bulky black letterbox)");

    // 3. Courtyard Return Arch lintel underside: NO unbaked full-bright kMatWarmGlow slab; shaded kMatPier coffer present!
    bool foundReturnArchGlow = false, foundReturnArchStoneSoffit = false;
    for (const TestTri &t : gal.tris) {
        const float minX = std::min({t.x[0], t.x[1], t.x[2]}), maxX = std::max({t.x[0], t.x[1], t.x[2]});
        const float minY = std::min({t.y[0], t.y[1], t.y[2]}), maxY = std::max({t.y[0], t.y[1], t.y[2]});
        const float minZ = std::min({t.z[0], t.z[1], t.z[2]}), maxZ = std::max({t.z[0], t.z[1], t.z[2]});
        if (minX >= -3.9f && maxX <= 3.9f && minY >= -6.0f && maxY <= -4.8f && minZ >= 4.55f && maxZ <= 5.45f) {
            if (t.mat == kMatWarmGlow) foundReturnArchGlow = true;
            if (t.mat == kMatPier && t.nz > 0.85f && minZ <= 4.65f) foundReturnArchStoneSoffit = true;
        }
    }
    Need(!foundReturnArchGlow, "Courtyard Return Arch lintel underside has no flat full-bright kMatWarmGlow slab");
    Need(foundReturnArchStoneSoffit, "Courtyard Return Arch lintel underside renders as shaded architectural stone coffer");

    // 4. Founders Commemorative Stele engraved 512x512 tablet texture verification.
    {
        constexpr unsigned kW = 512u, kH = 512u;
        std::vector<unsigned int> a(kW * kH, 0u), b(kW * kH, 0u);
        CeMuseumTextures::BakeFoundersSteleRgba(a.data());
        CeMuseumTextures::BakeFoundersSteleRgba(b.data());
        Need(a == b, "Founders Stele texture bake is deterministic");
        auto countGold = [&](unsigned y0, unsigned y1) -> unsigned {
            unsigned n = 0u;
            for (unsigned y = y0; y < y1; ++y) {
                for (unsigned x = 40u; x < kW - 40u; ++x) {
                    const uint32_t p = a[y * kW + x];
                    const unsigned r = (p >> 16) & 255u, g = (p >> 8) & 255u, bl = p & 255u;
                    if (r > 165u && g > 130u && r > bl + 55u) ++n;
                }
            }
            return n;
        };
        Need(countGold(40u, 130u) > 400u,  "Founders Stele texture renders engraved winged crest emblem");
        Need(countGold(150u, 370u) > 2500u, "Founders Stele texture renders engraved LOST TOYS / AQUILA lettering");
        Need(countGold(400u, 475u) > 600u,  "Founders Stele texture renders engraved dedication footer");
    }

    // 5. Coastal Headlands pine-tree skyline jaggedness (not a flat smooth grass dome!).
    {
        std::vector<unsigned int> coastal(CeMuseumTextures::kCoastalTexWidth * CeMuseumTextures::kCoastalTexHeight, 0u);
        CeMuseumTextures::BakeCoastalTerrainRgba(coastal.data());
        unsigned minCrownY = 999u, maxCrownY = 0u;
        unsigned jaggedTransitions = 0u;
        int prevY = -1;
        for (unsigned x = 0u; x < CeMuseumTextures::kCoastalTexWidth; ++x) {
            unsigned firstSolid = 255u;
            for (unsigned y = 0u; y < 60u; ++y) {
                const unsigned alpha = (coastal[y * CeMuseumTextures::kCoastalTexWidth + x] >> 24) & 255u;
                if (alpha >= 128u) { firstSolid = y; break; }
            }
            if (firstSolid < minCrownY) minCrownY = firstSolid;
            if (firstSolid > maxCrownY) maxCrownY = firstSolid;
            if (prevY >= 0 && std::abs(int(firstSolid) - prevY) >= 2) ++jaggedTransitions;
            prevY = int(firstSolid);
        }
        Need(maxCrownY > minCrownY && (maxCrownY - minCrownY) >= 16u,
             "Coastal Headlands skyline spans >= 16 px of tall conifer pine silhouettes");
        Need(jaggedTransitions >= 40u,
             "Coastal Headlands pine crown exhibits crisp jagged conifer spire silhouettes");
    }

    std::printf("hall_polish_driver: skylight seal, panorama frame, return arch soffit, founders stele & coastal pines passed\n");
    return 0;
}
"""


def run(cmd, expect=0):
    res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    return res.returncode == expect, res.stdout + res.stderr


def main():
    failures = []

    def check(name, ok, detail=""):
        print(("ok   " if ok else "FAIL ") + name + ("" if ok else ("\n" + detail if detail else "")))
        if not ok:
            failures.append(name)

    out = ROOT / "local-data" / "museum-diorama-tests"
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        d = Path(tmp)
        (d / "driver.cpp").write_text(DRIVER)
        flags = ["c++", "-std=c++14", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                 "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
        ok, detail = run(flags + ["-I" + str(GAME), str(d / "driver.cpp"), "-o", str(d / "driver")])
        check("diorama driver builds with ASan/UBSan", ok, detail)
        if ok:
            ok, detail = run([str(d / "driver")])
            check("all 4 glass-domed dioramas, retail matrix parity, 60s 3D collision sweep, terrain, VFX & stage geometry hold", ok, detail)

        hdr_src = HEADER.read_text()
        for label, old, new in HEADER_MUTANTS:
            if hdr_src.count(old) != 1:
                check("mutant anchor " + label, False, "not found once: " + old)
                continue
            m = d / label
            m.mkdir()
            (m / HEADER.name).write_text(hdr_src.replace(old, new, 1))
            built, detail = run(["c++", "-std=c++14", "-O1", "-I" + str(m), "-I" + str(GAME),
                                 str(d / "driver.cpp"), "-o", str(m / "driver")])
            if not built:
                check("mutant " + label + " caught", False, detail)
                continue
            caught, _ = run([str(m / "driver")], 2)
            check("mutant " + label + " caught", caught)

        geom_src = GEOM_HEADER.read_text()
        for label, old, new in GEOM_MUTANTS:
            if geom_src.count(old) != 1:
                check("geom mutant anchor " + label, False, "not found once: " + old)
                continue
            m = d / label
            m.mkdir()
            (m / GEOM_HEADER.name).write_text(geom_src.replace(old, new, 1))
            built, detail = run(["c++", "-std=c++14", "-O1", "-I" + str(m), "-I" + str(GAME),
                                 str(d / "driver.cpp"), "-o", str(m / "driver")])
            if not built:
                check("mutant " + label + " caught", False, detail)
                continue
            caught, _ = run([str(m / "driver")], 2)
            check("mutant " + label + " caught", caught)

        hall_src = HALL_CPP.read_text()
        polish_cpp = d / "hall_polish_driver.cpp"
        polish_cpp.write_text(build_hall_polish_driver(hall_src))
        ok, detail = run(flags + ["-DCE_MUSEUM_TEXTURES_HOST_TEST", "-I" + str(GAME),
                                  str(polish_cpp), str(TEXTURES_CPP), "-o", str(d / "hall_polish")])
        check("museum hall polish geometry & stele/coastal texture driver builds with ASan/UBSan", ok, detail)
        if ok:
            ok, detail = run([str(d / "hall_polish")])
            check("Forseti/Muspell skylight seal, Panorama snug frame, Return Arch soffit, Founders Stele & jagged coastal pines hold", ok, detail)

    hdr = HEADER.read_text()
    geom = GEOM_HEADER.read_text()
    cpp = CPP.read_text()
    hall_src = HALL_CPP.read_text()
    tt_cpp = TURNTABLE_CPP.read_text()
    combined = geom + "\n" + cpp
    check("SPDX GPL-3.0-only header present on all diorama files",
          all("SPDX-License-Identifier: GPL-3.0-only" in t for t in (hdr, geom, cpp)))
    check("diorama runtime caches tables, terrains and crystal domes in D3DPOOL_MANAGED VBs/IBs",
          "D3DPOOL_MANAGED" in cpp and "stageVb" in cpp and "domeVb" in cpp
          and "DrawIndexedPrimitive(D3DPT_TRIANGLELIST" in cpp)
    check("diorama runtime raises GPU/VFX buffer capacities with strict bounds checks",
          "kMaxStageVerts = 32000u" in cpp and "kMaxStageIdx = 128000u" in cpp
          and "kMaxDomeVerts = 12288u" in cpp and "kMaxDomeIdx = 56000u" in cpp
          and "kMaxVfxVerts = 8192u" in cpp and "HasSpace(" in geom)
    check("diorama runtime uses CeArchiveScanner SwapArena, passes restFrame, and shuts arena down after GPU upload",
          "SwapArena arena" in cpp and "arena.Init(" in cpp and "arena.Shutdown();" in cpp
          and "um.restFrame" in cpp)
    check("diorama runtime degrades gracefully to closed 6-face procedural silhouettes when retail files are absent",
          "BuildFallbackUnitMesh(" in cpp and "BuildFallbackUnitGeometry(" in cpp and "loadedRetail" in combined)
    check("diorama runtime releases all GPU VBs/IBs, textures, and heap state in RuntimeShutdown",
          "void RuntimeShutdown()" in cpp and "ReleaseStageBuffers(gDio);" in cpp
          and "ReleaseUnitAssets(gDio);" in cpp and "std::free(gDio);" in cpp
          and "terrainDetailTex->Release()" in cpp)
    check("diorama runtime uploads 256px full-mipmapped textures and skips rock MODULATE2X on Skycarrier sea",
          "kDioramaTexMaxEdge = 256u" in cpp and "D3DX_FILTER_BOX" in cpp
          and "D3DSAMP_MIPFILTER, D3DTEXF_LINEAR" in cpp and "D3DTOP_MODULATE2X" in cpp
          and "ds.theme != kThemeSkycarrier" in cpp and "CreateTerrainDetailTexture(" in cpp)
    check("diorama runtime separates Atrium pedestal lighting from per-diorama vitrine biome lighting",
          "SetupAtriumPedestalLights(dev);" in cpp and "SetupDioramaLights(dev, ds.theme);" in cpp
          and cpp.index("SetupAtriumPedestalLights(dev);") < cpp.index("SetupDioramaLights(dev, ds.theme);"))
    check("diorama runtime draws miniature units opaque alpha-tested (ALPHABLENDENABLE FALSE, ALPHAREF 128), avoids D3D9 ALPHAOP=DISABLE UB, and performs full D3D9 teardown",
          "dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);" in cpp
          and "dev->SetRenderState(D3DRS_ALPHAREF, 128);" in cpp
          and "0, D3DTSS_ALPHAOP, D3DTOP_DISABLE" not in cpp
          and "reinterpret_cast<const DWORD *>" not in cpp
          and "FloatBits(" in cpp
          and "SetupAtriumPedestalLights(dev);" in cpp
          and "dev->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(54, 52, 50));" in cpp
          and "dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);" in cpp
          and "dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);" in cpp)
    check("diorama runtime draws depth-buffered bevelled jewels, terrain-projected contact shadows before water/clouds, polar depth-biased magma & drifting clouds",
          "pushBevelledJewel" in cpp and "DrawDioramaContactShadows(dev, d, floorZ);" in cpp
          and cpp.index("DrawDioramaContactShadows(dev, d, floorZ);") < cpp.index("d->waterRange.firstIndex")
          and "dux * 0.015f" in cpp
          and "D3DRS_TEXTUREFACTOR, 0xffffffffu" in cpp and "cloudM" in cpp
          and "PortCeMuseumDioramaDeleteDeviceObjects(void) {}" in cpp)
    # Behavioral numeric validation of blown-glass dome specular calibration (eliminates white sunspot hotspot)
    m_pow = re.search(r"glassMat\.Power\s*=\s*([0-9]+(?:\.[0-9]+)?)f", cpp)
    m_spec = re.search(
        r"glassMat\.Specular\.r\s*=\s*([0-9.]+)f;\s*glassMat\.Specular\.g\s*=\s*([0-9.]+)f;\s*glassMat\.Specular\.b\s*=\s*([0-9.]+)f",
        cpp,
    )
    m_lt0 = re.search(
        r"setGlassLight\(\s*0\s*,\s*[-0-9.]+f\s*,\s*[-0-9.]+f\s*,\s*[-0-9.]+f\s*,\s*([0-9.]+)f\s*,\s*([0-9.]+)f\s*,\s*([0-9.]+)f\s*\)",
        cpp,
    )
    glass_pow = float(m_pow.group(1)) if m_pow else 0.0
    glass_spec = [float(m_spec.group(i)) for i in (1, 2, 3)] if m_spec else [1.0, 1.0, 1.0]
    lt0_spec = [float(m_lt0.group(i)) for i in (1, 2, 3)] if m_lt0 else [1.0, 1.0, 1.0]
    check("diorama glass dome specular keeps refined Power >= 120 and toned intensity <= 0.55 (no center hotspot)",
          120.0 <= glass_pow <= 256.0
          and all(0.20 <= c <= 0.55 for c in glass_spec)
          and all(0.20 <= c <= 0.55 for c in lt0_spec)
          and "D3DCULL_CW" in cpp and "D3DRS_SPECULARENABLE, TRUE" in cpp
          and "D3DRS_LOCALVIEWER, TRUE" in cpp,
          f"power={glass_pow} matSpec={glass_spec} lt0Spec={lt0_spec}")
    # Verify Team Panorama renderer applies the non-zero wrap seam offset and Founders Stele plaque + cue are wired
    check("Team Panorama renderer applies kPanoramaSeamYawRad so wrap seam clears developer faces",
          "yawRad + kPanoramaSeamYawRad" in tt_cpp)
    check("Founders Stele engraved plaque draw & RuntimeCue are wired into ce_museum_hall.cpp",
          "DrawFoundersStelePlaque(" in hall_src and "FoundersSteleRuntimeCue(" in hall_src)
    # Verify Coastal Headlands kIslands[] has diverse per-island silhouettes and waterline depth offsets
    islands_block = re.search(r"static const IslandRidge kIslands\[\]\s*=\s*\{(.*?)\};", hall_src, re.S)
    island_rows = re.findall(r"\{([^}]+)\}", islands_block.group(1)) if islands_block else []
    parsed_islands = [[float(x.replace("f", "").strip()) for x in row.split(",")] for row in island_rows]
    peak1_vals = {round(r[6], 3) for r in parsed_islands if len(r) >= 15}
    water_offs = {round(r[14], 3) for r in parsed_islands if len(r) >= 15}
    dists_desc = all(parsed_islands[i][1] > parsed_islands[i + 1][1] for i in range(len(parsed_islands) - 1))
    check("Coastal Headlands kIslands[] diversifies per-island peaks, flanks & waterline offsets (no mirrored clones)",
          len(parsed_islands) >= 10 and dists_desc and len(peak1_vals) >= 6 and len(water_offs) >= 6,
          f"count={len(parsed_islands)} desc={dists_desc} distinctPeaks={len(peak1_vals)} distinctWater={len(water_offs)}")
    check("diorama runtime renders curved artillery arcs, bevelled lectern jewels, and starbursts BEFORE glass dome",
          "DrawDioramaVfx(dev, d, floorZ);" in cpp
          and cpp.index("DrawDioramaVfx(dev, d, floorZ);") < cpp.index("d->domeGlassRange.firstIndex")
          and "D3DRS_ZWRITEENABLE, FALSE" in cpp and "pushStarburst" in cpp
          and "pushBevelledJewel" in cpp and "kArcSub" in cpp and "pushBox" not in cpp)
    check("diorama runtime clamps ARGB byte channels after float-to-int conversion (x87 FE_TONEAREST wrap guard)",
          "FloatToByte(" in geom and "ClampByteU(" in geom
          and "((r & 255u) << 16)" not in combined)
    check("diorama runtime keeps zero retail C++ new/delete or fopen calls",
          "new " not in combined and "delete " not in combined and "fopen(" not in combined)
    check("diorama inner bed drops to 1.020 m below terrain troughs",
          "0.99f, 1.020f" in geom and "1.02f, 1.048f" not in combined)
    check("diorama fallback unit mesh uses outward CW winding for D3DCULL_CCW",
          "indices[iAt++] = b + 2u; indices[iAt++] = b + 1u;" in geom
          and "indices[iAt++] = b + 3u; indices[iAt++] = b + 2u;" in geom)
    check("diorama VFX evaluates each tracer once per frame and caches standalone state block",
          cpp.count("EvaluateTracer(") == 1 and "d->stateBlock" in cpp)
    check("diorama player-facing strings stay free of forbidden technical jargon",
          not re.search(r'"[^"]*(?:prototype|experimental|ce\.ini)[^"]*"', hdr, re.I))
    check("diorama header stays free of non-canon Arctic/Kraken/XF-24/missing-mesh references",
          not re.search(r'"[^"]*(?:kraken|arctic|polar|iceberg|xf-24|dominion|boss_sub|thunderhead)[^"]*"', hdr, re.I))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
