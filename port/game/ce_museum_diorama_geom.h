// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_museum_diorama_geom.h: D3D-free pure C++14 math, transform matrix,
// 3D ribbon frame, closed fallback miniature silhouettes, and static pedestal/lectern/
// terrain/water/magma/cloud/dome geometry builders shared identically by runtime
// rendering (ce_museum_diorama.cpp) and host verification (ce_museum_diorama_tests.py).
#ifndef CE_MUSEUM_DIORAMA_GEOM_H
#define CE_MUSEUM_DIORAMA_GEOM_H

#include "ce_museum_diorama.h"
#include "ce_museum_world.h"
#include <cmath>
#include <cstdint>
#include <cstring>

namespace CeMuseumDiorama {

struct Mat4 {
    float m[4][4];
};

struct MeshMetrics {
    float centerX, centerY, centerZ;
    float minZ, maxZ;
    float span;
    bool loadedRetail;
};

struct StageVertex {
    float x, y, z;
    float nx, ny, nz;
    uint32_t colour;
    float u, v;
};

struct DomeVertex {
    float x, y, z;
    float nx, ny, nz;
    uint32_t colour;
};

struct FallbackVertex {
    float x, y, z;
    float nx, ny, nz;
    uint32_t diffuse;
    float u, v;
};

struct DrawRange {
    unsigned firstIndex;
    unsigned triCount;
};

// Clamp AFTER float->int conversion so x87 FE_TONEAREST (255.0f + 0.5f -> 256) never wraps to 0!
inline unsigned ClampByteU(unsigned v) {
    return v > 255u ? 255u : v;
}

inline unsigned FloatToByte(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    const int iv = static_cast<int>(v + 0.5f);
    return iv <= 0 ? 0u : (iv >= 255 ? 255u : static_cast<unsigned>(iv));
}

inline uint32_t PackArgb(unsigned a, unsigned r, unsigned g, unsigned b) {
    return (ClampByteU(a) << 24) | (ClampByteU(r) << 16) | (ClampByteU(g) << 8) | ClampByteU(b);
}

inline uint32_t ScaleRgb(uint32_t col, float k) {
    const unsigned a = (col >> 24) & 255u;
    const unsigned r = FloatToByte(float((col >> 16) & 255u) * k);
    const unsigned g = FloatToByte(float((col >> 8) & 255u) * k);
    const unsigned b = FloatToByte(float(col & 255u) * k);
    return PackArgb(a, r, g, b);
}

inline uint32_t LerpArgb(uint32_t c0, uint32_t c1, float t) {
    t = Clamp01F(t);
    const float a0 = float((c0 >> 24) & 255u), a1 = float((c1 >> 24) & 255u);
    const float r0 = float((c0 >> 16) & 255u), r1 = float((c1 >> 16) & 255u);
    const float g0 = float((c0 >> 8) & 255u),  g1 = float((c1 >> 8) & 255u);
    const float b0 = float(c0 & 255u),         b1 = float(c1 & 255u);
    return PackArgb(FloatToByte(a0 + (a1 - a0) * t),
                    FloatToByte(r0 + (r1 - r0) * t),
                    FloatToByte(g0 + (g1 - g0) * t),
                    FloatToByte(b0 + (b1 - b0) * t));
}

// Build row-vector D3D9 world transform matching retail FMatrix::MakeRotationF(yaw, pitch, roll)^T.
// Applies meshYawOffsetRad FIRST in mesh-local space so corrected meshes (e.g. ft_pulse at +pi)
// still receive un-inverted ground slope pitch and roll, and chooses the physically appropriate
// vertical & horizontal pivot (COM for airborne, retail Z=0 waterline for ships/sub, model origin
// for sweeping turrets, and bottom maxZ for grounded armour/structures).
inline void BuildUnitWorldMatrix(const MeshMetrics &um, float wx, float wy, float baseWorldZ,
                                 float targetSpan, float yawRad, float pitchRad, float rollRad,
                                 float meshYawOffsetRad, bool centerPivotZ, bool waterlineAnchor,
                                 bool originPivotXY, Mat4 *out) {
    if (!out) return;
    const float span = um.span > 1e-4f ? um.span : 1.0f;
    float sc = targetSpan / span;
    if (sc < 0.0002f) sc = 0.0002f;
    if (sc > 2.5f) sc = 2.5f;

    const float cy = std::cos(yawRad),   sy = std::sin(yawRad);
    const float cp = std::cos(pitchRad), sp = std::sin(pitchRad);
    const float cr = std::cos(rollRad),  sr = std::sin(rollRad);

    // Row-vector composite R_unit = R_roll(Y) * R_pitch(X) * R_yaw(Z) == MakeRotationF(yaw, pitch, roll)^T
    const float u00 = cr * cy - sr * sp * sy;
    const float u01 = cr * sy + sr * sp * cy;
    const float u02 = -sr * cp;
    const float u10 = -cp * sy;
    const float u11 =  cp * cy;
    const float u12 =  sp;
    const float u20 = sr * cy + cr * sp * sy;
    const float u21 = sr * sy - cr * sp * cy;
    const float u22 = cr * cp;

    // Pre-multiply mesh-local Z yaw correction: R = R_meshOffset(Z) * R_unit
    float r00 = u00, r01 = u01, r02 = u02;
    float r10 = u10, r11 = u11, r12 = u12;
    const float r20 = u20, r21 = u21, r22 = u22;
    if (std::fabs(meshYawOffsetRad) > 1e-6f) {
        const float cm = std::cos(meshYawOffsetRad);
        const float sm = std::sin(meshYawOffsetRad);
        // Row-vector Z rotation: +X -> (cm, sm, 0), +Y -> (-sm, cm, 0)
        r00 =  cm * u00 + sm * u10;
        r01 =  cm * u01 + sm * u11;
        r02 =  cm * u02 + sm * u12;
        r10 = -sm * u00 + cm * u10;
        r11 = -sm * u01 + cm * u11;
        r12 = -sm * u02 + cm * u12;
    }

    // Horizontal pivot: turrets pivot cleanly around their authored model origin (0, 0) when near centre.
    const bool useOriginXY = originPivotXY &&
                             (std::sqrt(um.centerX * um.centerX + um.centerY * um.centerY) <= 0.45f * span);
    const float ox = useOriginXY ? 0.0f : -um.centerX;
    const float oy = useOriginXY ? 0.0f : -um.centerY;

    // Vertical pivot:
    //  - airborne units: bounding-box centerZ (eliminates lateral pendulum swing during banking/pitching)
    //  - waterline ships/submarine: retail Z=0 waterline when bounds straddle Z=0, else gentle 10% hull draft
    //  - grounded armour/structures: bottom maxZ (seated flush on terrain surface)
    float oz = -um.maxZ;
    if (centerPivotZ) {
        oz = -um.centerZ;
    } else if (waterlineAnchor) {
        oz = (um.minZ < 0.0f && um.maxZ >= -0.02f * span)
            ? 0.0f
            : (-um.maxZ + 0.10f * (um.maxZ - um.minZ));
    }

    std::memset(out, 0, sizeof(*out));
    out->m[0][0] = r00 * sc; out->m[0][1] = r01 * sc; out->m[0][2] = r02 * sc;
    out->m[1][0] = r10 * sc; out->m[1][1] = r11 * sc; out->m[1][2] = r12 * sc;
    out->m[2][0] = r20 * sc; out->m[2][1] = r21 * sc; out->m[2][2] = r22 * sc;
    out->m[3][0] = ox * out->m[0][0] + oy * out->m[1][0] + oz * out->m[2][0] + wx;
    out->m[3][1] = ox * out->m[0][1] + oy * out->m[1][1] + oz * out->m[2][1] + wy;
    out->m[3][2] = ox * out->m[0][2] + oy * out->m[1][2] + oz * out->m[2][2] + baseWorldZ;
    out->m[3][3] = 1.0f;
}

// Compute a true 3D orthonormal cross-section frame (U, V) of length r perpendicular to segment (dx, dy, dz)
// so steep AA/flak shots never collapse to a razor-thin sliver.
inline bool ComputeRibbonFrame(float dx, float dy, float dz, float r,
                               float *ux, float *uy, float *uz,
                               float *vx, float *vy, float *vz) {
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(len > 1e-5f)) return false;
    const float tx = dx / len, ty = dy / len, tz = dz / len;
    float rx = 0.0f, ry = 0.0f, rz = 1.0f;
    if (std::fabs(tz) > 0.85f) {
        rx = 1.0f; ry = 0.0f; rz = 0.0f;
    }
    float px = ty * rz - tz * ry;
    float py = tz * rx - tx * rz;
    float pz = tx * ry - ty * rx;
    const float pl = std::sqrt(px * px + py * py + pz * pz);
    if (!(pl > 1e-5f)) return false;
    const float invPl = 1.0f / pl;
    px *= invPl; py *= invPl; pz *= invPl;
    // q = T x p (unit vector perpendicular to both T and p)
    const float qx = ty * pz - tz * py;
    const float qy = tz * px - tx * pz;
    const float qz = tx * py - ty * px;
    if (ux) *ux = px * r;
    if (uy) *uy = py * r;
    if (uz) *uz = pz * r;
    if (vx) *vx = qx * r;
    if (vy) *vy = qy * r;
    if (vz) *vz = qz * r;
    return true;
}

// Build closed 6-face procedural miniature fallback geometry in native Z-down coordinates
// with outward CW winding for D3DCULL_CCW, ship underwater keels below Z=0, and exact AABB/span.
inline void BuildFallbackUnitGeometry(FallbackShape shape, bool isForseti,
                                      FallbackVertex *verts, unsigned vCap,
                                      uint16_t *indices, unsigned iCap,
                                      unsigned *outVertCount, unsigned *outIdxCount,
                                      MeshMetrics *outMetrics) {
    unsigned vAt = 0u, iAt = 0u;
    float minX = 1e30f, minY = 1e30f, minZ = 1e30f;
    float maxX = -1e30f, maxY = -1e30f, maxZ = -1e30f;

    auto expand = [&](float x, float y, float z) {
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
        if (z < minZ) minZ = z;
        if (z > maxZ) maxZ = z;
    };

    // Note: z0 >= z1 in native Z-down coordinates (z0 = bottom, z1 = top).
    auto pushBlock = [&](float x0, float y0, float z0, float x1, float y1, float z1, uint32_t col) {
        if (!verts || !indices || vAt + 24u > vCap || iAt + 36u > iCap) return;
        expand(x0, y0, z0);
        expand(x1, y1, z1);
        auto face = [&](float ax, float ay, float az, float bx, float by, float bz,
                        float cx, float cy, float cz, float dx, float dy, float dz,
                        float nx, float ny, float nz) {
            const uint16_t b = static_cast<uint16_t>(vAt);
            verts[vAt++] = {ax, ay, az, nx, ny, nz, col, 0.0f, 0.0f};
            verts[vAt++] = {bx, by, bz, nx, ny, nz, col, 1.0f, 0.0f};
            verts[vAt++] = {cx, cy, cz, nx, ny, nz, col, 1.0f, 1.0f};
            verts[vAt++] = {dx, dy, dz, nx, ny, nz, col, 0.0f, 1.0f};
            // Outward CW winding for D3DCULL_CCW in native Z-down space.
            indices[iAt++] = b + 0u; indices[iAt++] = b + 2u; indices[iAt++] = b + 1u;
            indices[iAt++] = b + 0u; indices[iAt++] = b + 3u; indices[iAt++] = b + 2u;
        };
        // Top (-Z), Bottom (+Z), South (-Y), East (+X), North (+Y), West (-X)
        face(x0,y0,z1, x1,y0,z1, x1,y1,z1, x0,y1,z1,  0, 0,-1);
        face(x0,y1,z0, x1,y1,z0, x1,y0,z0, x0,y0,z0,  0, 0, 1);
        face(x0,y0,z0, x1,y0,z0, x1,y0,z1, x0,y0,z1,  0,-1, 0);
        face(x1,y0,z0, x1,y1,z0, x1,y1,z1, x1,y0,z1,  1, 0, 0);
        face(x1,y1,z0, x0,y1,z0, x0,y1,z1, x1,y1,z1,  0, 1, 0);
        face(x0,y1,z0, x0,y0,z0, x0,y0,z1, x0,y1,z1, -1, 0, 0);
    };

    const uint32_t hull = isForseti ? 0xff4a88c4u : 0xffb84830u;
    const uint32_t trim = isForseti ? 0xffa8daf8u : 0xffe89c42u;

    switch (shape) {
    case kShapeJet:
        pushBlock(-0.18f, -0.55f,  0.00f,  0.18f,  0.55f, -0.22f, hull);
        pushBlock(-0.62f, -0.20f, -0.04f,  0.62f,  0.14f, -0.14f, trim);
        pushBlock(-0.10f, -0.48f, -0.22f,  0.10f, -0.22f, -0.36f, trim);
        break;
    case kShapeShip:
        // Underwater keel extends below Z=0 (+0.08f) so waterlineAnchor=true seats hull in water!
        pushBlock(-0.26f, -0.68f,  0.08f,  0.26f,  0.68f, -0.22f, hull);
        pushBlock(-0.16f, -0.18f, -0.22f,  0.16f,  0.24f, -0.50f, trim);
        break;
    case kShapeWalker:
        pushBlock(-0.26f, -0.22f,  0.00f, -0.08f,  0.22f, -0.45f, hull);
        pushBlock( 0.08f, -0.22f,  0.00f,  0.26f,  0.22f, -0.45f, hull);
        pushBlock(-0.32f, -0.28f, -0.42f,  0.32f,  0.32f, -0.78f, trim);
        break;
    case kShapeFortress:
        pushBlock(-0.52f, -0.52f,  0.00f,  0.52f,  0.52f, -0.38f, hull);
        pushBlock(-0.28f, -0.28f, -0.38f,  0.28f,  0.28f, -0.72f, trim);
        break;
    case kShapeSubmarine:
        pushBlock(-0.20f, -0.72f,  0.08f,  0.20f,  0.72f, -0.16f, 0xff3b4248u);
        pushBlock(-0.09f, -0.14f, -0.16f,  0.09f,  0.20f, -0.40f, trim);
        pushBlock(-0.32f, -0.58f, -0.04f,  0.32f, -0.42f, -0.10f, hull);
        break;
    case kShapeTank:
    default:
        pushBlock(-0.36f, -0.48f,  0.00f,  0.36f,  0.48f, -0.26f, hull);
        pushBlock(-0.20f, -0.18f, -0.26f,  0.20f,  0.20f, -0.46f, trim);
        pushBlock(-0.05f,  0.18f, -0.34f,  0.05f,  0.56f, -0.42f, trim);
        break;
    }

    if (outVertCount) *outVertCount = vAt;
    if (outIdxCount)  *outIdxCount = iAt;
    if (outMetrics) {
        const float dx = maxX - minX;
        const float dy = maxY - minY;
        const float dz = maxZ - minZ;
        const float diagXY = std::sqrt(dx * dx + dy * dy);
        outMetrics->centerX = 0.5f * (minX + maxX);
        outMetrics->centerY = 0.5f * (minY + maxY);
        outMetrics->centerZ = 0.5f * (minZ + maxZ);
        outMetrics->minZ = minZ;
        outMetrics->maxZ = maxZ;
        outMetrics->span = diagXY > dz ? diagXY : dz;
        outMetrics->loadedRetail = false;
    }
}

// =============================================================================
// Bounds-Checked Pure Static Stage & Dome Geometry Builders
// =============================================================================
struct StageBuilder {
    StageVertex *verts;
    uint32_t *indices;
    unsigned vCap, iCap, vUsed, iUsed;
    bool overflowed;

    bool HasSpace(unsigned addV, unsigned addI) {
        const bool ok = (vUsed + addV <= vCap) && (iUsed + addI <= iCap);
        if (!ok) overflowed = true;
        return ok;
    }
    uint32_t PushV(float wx, float wy, float wz, float nx, float ny, float nz,
                   uint32_t col, float u, float v) {
        if (vUsed >= vCap) { overflowed = true; return 0u; }
        const uint32_t idx = vUsed++;
        verts[idx] = {wx, wy, wz, nx, ny, nz, col, u, v};
        return idx;
    }
    void PushTri(uint32_t a, uint32_t b, uint32_t c) {
        if (iUsed + 3u > iCap || a >= vUsed || b >= vUsed || c >= vUsed) { overflowed = true; return; }
        indices[iUsed++] = a;
        indices[iUsed++] = b;
        indices[iUsed++] = c;
    }
    void PushQuadUv(float ax, float ay, float az, float au, float av,
                    float bx, float by, float bz, float bu, float bv,
                    float cx, float cy, float cz, float cu, float cv,
                    float dx, float dy, float dz, float du, float dv,
                    float nx, float ny, float nz, uint32_t colBot, uint32_t colTop) {
        if (!HasSpace(4u, 6u)) return;
        const uint32_t i0 = PushV(ax, ay, az, nx, ny, nz, colBot, au, av);
        const uint32_t i1 = PushV(bx, by, bz, nx, ny, nz, colBot, bu, bv);
        const uint32_t i2 = PushV(cx, cy, cz, nx, ny, nz, colTop, cu, cv);
        const uint32_t i3 = PushV(dx, dy, dz, nx, ny, nz, colTop, du, dv);
        PushTri(i0, i1, i2);
        PushTri(i0, i2, i3);
    }
    // Smooth circular sculpted drum tier with true smooth radial normals.
    void DrumTier(float wcx, float wcy, float floorZ, float rBot, float rTop,
                  float z0, float z1, unsigned segs, uint32_t topCol, uint32_t sideCol,
                  bool drawTop, float uvScale) {
        if (segs < 8u || segs > 64u) return;
        const float wz0 = floorZ - z0;
        const float wz1 = floorZ - z1;
        const float dr = rBot - rTop;
        const float dz = z1 - z0;
        const float sl = std::sqrt(dr * dr + dz * dz);
        const float nrScale = sl > 1e-5f ? (dz / sl) : 1.0f;
        const float nzSlope = sl > 1e-5f ? (-dr / sl) : 0.0f;

        if (drawTop && HasSpace(segs + 1u, segs * 3u)) {
            const uint32_t ctr = PushV(wcx, wcy, wz1, 0.0f, 0.0f, -1.0f, topCol, 0.0f, 0.0f);
            const uint32_t ringBase = vUsed;
            for (unsigned i = 0; i < segs; ++i) {
                const float a = float(i) * (2.0f * kPi / float(segs));
                const float ca = std::cos(a), sa = std::sin(a);
                PushV(wcx + ca * rTop, wcy + sa * rTop, wz1, 0.0f, 0.0f, -1.0f,
                      topCol, ca * rTop * uvScale, sa * rTop * uvScale);
            }
            for (unsigned i = 0; i < segs; ++i) {
                PushTri(ctr, ringBase + i, ringBase + ((i + 1u) % segs));
            }
        }
        if (HasSpace((segs + 1u) * 2u, segs * 6u)) {
            const uint32_t base = vUsed;
            const float vH = dz * uvScale;
            for (unsigned i = 0; i <= segs; ++i) {
                const float a = float(i % segs) * (2.0f * kPi / float(segs));
                const float ca = std::cos(a), sa = std::sin(a);
                const float u = (float(i) / float(segs)) * (2.0f * kPi * rTop * uvScale);
                const float nx = ca * nrScale, ny = sa * nrScale;
                PushV(wcx + ca * rBot, wcy + sa * rBot, wz0, nx, ny, nzSlope, sideCol, u, 0.0f);
                PushV(wcx + ca * rTop, wcy + sa * rTop, wz1, nx, ny, nzSlope, topCol,  u, vH);
            }
            for (unsigned i = 0; i < segs; ++i) {
                const uint32_t i0 = base + i * 2u;
                const uint32_t i1 = i0 + 2u;
                PushTri(i0, i1, i1 + 1u);
                PushTri(i0, i1 + 1u, i0 + 1u);
            }
        }
    }
    // Inward-facing vertical cylindrical wall (used to close the inner dome bezel lip down to the deck).
    void InnerDrumWall(float wcx, float wcy, float floorZ, float rad, float z0, float z1,
                       unsigned segs, uint32_t topCol, uint32_t botCol, float uvScale) {
        if (segs < 8u || segs > 64u) return;
        if (!HasSpace((segs + 1u) * 2u, segs * 6u)) return;
        const float wz0 = floorZ - z0;
        const float wz1 = floorZ - z1;
        const float vH = (z1 - z0) * uvScale;
        const uint32_t base = vUsed;
        for (unsigned i = 0; i <= segs; ++i) {
            const float a = float(i % segs) * (2.0f * kPi / float(segs));
            const float ca = std::cos(a), sa = std::sin(a);
            const float u = (float(i) / float(segs)) * (2.0f * kPi * rad * uvScale);
            PushV(wcx + ca * rad, wcy + sa * rad, wz0, -ca, -sa, 0.0f, botCol, u, 0.0f);
            PushV(wcx + ca * rad, wcy + sa * rad, wz1, -ca, -sa, 0.0f, topCol, u, vH);
        }
        for (unsigned i = 0; i < segs; ++i) {
            const uint32_t i0 = base + i * 2u;
            const uint32_t i1 = i0 + 2u;
            PushTri(i0, i1 + 1u, i1);
            PushTri(i0, i0 + 1u, i1 + 1u);
        }
    }
    // Smooth annular flat collar ring (normalZ = -1.0f for upward ledges, +1.0f for closed undersides).
    void AnnulusRing(float wcx, float wcy, float wz, float rIn, float rOut,
                     unsigned segs, uint32_t colIn, uint32_t colOut, float uvScale,
                     float normalZ = -1.0f) {
        if (segs < 8u || segs > 64u) return;
        if (!HasSpace((segs + 1u) * 2u, segs * 6u)) return;
        const uint32_t base = vUsed;
        for (unsigned i = 0; i <= segs; ++i) {
            const float a = float(i % segs) * (2.0f * kPi / float(segs));
            const float ca = std::cos(a), sa = std::sin(a);
            PushV(wcx + ca * rIn,  wcy + sa * rIn,  wz, 0.0f, 0.0f, normalZ, colIn,  ca * rIn * uvScale,  sa * rIn * uvScale);
            PushV(wcx + ca * rOut, wcy + sa * rOut, wz, 0.0f, 0.0f, normalZ, colOut, ca * rOut * uvScale, sa * rOut * uvScale);
        }
        for (unsigned i = 0; i < segs; ++i) {
            const uint32_t i0 = base + i * 2u;
            const uint32_t i1 = i0 + 2u;
            if (normalZ <= 0.0f) {
                PushTri(i0, i0 + 1u, i1 + 1u);
                PushTri(i0, i1 + 1u, i1);
            } else {
                PushTri(i0, i1 + 1u, i0 + 1u);
                PushTri(i0, i1, i1 + 1u);
            }
        }
    }
    // Complete closed 6-face 3D oriented box with true outward face normals (including bottom -u face!).
    void OrientedBox(float cx, float cy, float cz,
                     float fx, float fy, float fz,
                     float rx, float ry, float rz,
                     float ux, float uy, float uz,
                     float hf, float hr, float hu,
                     uint32_t colTop, uint32_t colSide, float uvScale) {
        if (!HasSpace(24u, 36u)) return;
        auto pt = [&](float sf, float sr, float su, float *ox, float *oy, float *oz) {
            *ox = cx + fx * sf * hf + rx * sr * hr + ux * su * hu;
            *oy = cy + fy * sf * hf + ry * sr * hr + uy * su * hu;
            *oz = cz + fz * sf * hf + rz * sr * hr + uz * su * hu;
        };
        auto emitFace = [&](float n0, float n1, float n2,
                            float af, float ar, float au,
                            float bf, float br, float bu,
                            float cf, float cr, float cu,
                            float df, float dr, float du,
                            uint32_t cBot, uint32_t cTop, float wu, float wv) {
            float ax, ay, az, bx, by, bz, cpx, cpy, cpz, dx, dy, dz;
            pt(af, ar, au, &ax, &ay, &az);
            pt(bf, br, bu, &bx, &by, &bz);
            pt(cf, cr, cu, &cpx, &cpy, &cpz);
            pt(df, dr, du, &dx, &dy, &dz);
            PushQuadUv(ax, ay, az, 0.0f, 0.0f,
                       bx, by, bz, wu * uvScale, 0.0f,
                       cpx, cpy, cpz, wu * uvScale, wv * uvScale,
                       dx, dy, dz, 0.0f, wv * uvScale,
                       n0, n1, n2, cBot, cTop);
        };
        // Top (+u), Bottom (-u), Front (+f), Back (-f), Right (+r), Left (-r)
        emitFace( ux,  uy,  uz, -1,-1, 1,  1,-1, 1,  1, 1, 1, -1, 1, 1, colTop,  colTop,  2.0f * hf, 2.0f * hr);
        emitFace(-ux, -uy, -uz, -1, 1,-1,  1, 1,-1,  1,-1,-1, -1,-1,-1, colSide, colSide, 2.0f * hf, 2.0f * hr);
        emitFace( fx,  fy,  fz,  1,-1,-1,  1, 1,-1,  1, 1, 1,  1,-1, 1, colSide, colTop,  2.0f * hr, 2.0f * hu);
        emitFace(-fx, -fy, -fz, -1, 1,-1, -1,-1,-1, -1,-1, 1, -1, 1, 1, colSide, colTop,  2.0f * hr, 2.0f * hu);
        emitFace( rx,  ry,  rz, -1, 1,-1,  1, 1,-1,  1, 1, 1, -1, 1, 1, colSide, colTop,  2.0f * hf, 2.0f * hu);
        emitFace(-rx, -ry, -rz,  1,-1,-1, -1,-1,-1, -1,-1, 1,  1,-1, 1, colSide, colTop,  2.0f * hf, 2.0f * hu);
    }
};

struct DomeBuilder {
    DomeVertex *verts;
    uint16_t *indices;
    unsigned vCap, iCap, vUsed, iUsed;
    bool overflowed;

    bool HasSpace(unsigned addV, unsigned addI) {
        const bool ok = (vUsed + addV <= vCap) && (vUsed + addV <= 65535u) && (iUsed + addI <= iCap);
        if (!ok) overflowed = true;
        return ok;
    }
    uint16_t PushV(float wx, float wy, float wz, float nx, float ny, float nz, uint32_t col) {
        if (vUsed >= vCap || vUsed >= 65535u) { overflowed = true; return 0u; }
        const uint16_t idx = static_cast<uint16_t>(vUsed++);
        verts[idx] = {wx, wy, wz, nx, ny, nz, col};
        return idx;
    }
    void PushTri(uint16_t a, uint16_t b, uint16_t c) {
        if (iUsed + 3u > iCap || a >= vUsed || b >= vUsed || c >= vUsed) { overflowed = true; return; }
        indices[iUsed++] = a;
        indices[iUsed++] = b;
        indices[iUsed++] = c;
    }
};

// Smooth outer-perimeter island tuck for Diorama IV (Nautilus) so the NW left island, NE mesa,
// and SE reef sit strictly inside the 1.836 m bronze containment curb with a clean turquoise lagoon
// border, while staying exact 1.0 over every grounded unit footprint and slope stencil (r <= 1.50 m NW, <= 1.55 m NE).
inline float StageTerrainRimTuck(Theme theme, float rx, float ry) {
    if (theme != kThemeNautilus) return 1.0f;
    const float r = std::sqrt(rx * rx + ry * ry);
    const float northW = SmoothStepF(-0.20f, 0.20f, ry);
    const float eastW  = SmoothStepF(-0.20f, 0.20f, rx);
    const float rStartNorth = 1.50f + 0.05f * eastW;
    const float rEndNorth   = 1.71f + 0.04f * eastW;
    const float rStart = 1.58f + (rStartNorth - 1.58f) * northW;
    const float rEnd   = 1.78f + (rEndNorth   - 1.78f) * northW;
    if (r <= rStart) return 1.0f;
    if (r >= rEnd)   return 0.0f;
    const float u = (r - rStart) / (rEnd - rStart);
    return 1.0f - u * u * (3.0f - 2.0f * u);
}

inline float StageUnfadedLandHeight(Theme theme, float rx, float ry) {
    return UnfadedLandHeight(theme, rx, ry) * StageTerrainRimTuck(theme, rx, ry);
}

inline float StageTerrainHeight(Theme theme, float rx, float ry) {
    return TerrainHeight(theme, rx, ry) * StageTerrainRimTuck(theme, rx, ry);
}

// Terrain vertex colour with baked crevice ambient occlusion & biome stratification.
inline uint32_t TerrainColour(Theme theme, float rx, float ry, float h, float slopeMag, float ao) {
    uint32_t base = 0xff606870u;
    switch (theme) {
    case kThemeCoastal: {
        const float rawH = StageUnfadedLandHeight(theme, rx, ry);
        if (rawH <= 0.005f) {
            const float shore = -rx * 0.78f + ry * 0.34f + 0.14f * std::sin(ry * 2.1f);
            const float depth = Clamp01F((-0.22f - shore) / 1.15f);
            base = LerpArgb(0xff2c8ca8u, 0xff114668u, depth);
        } else if (h < 0.105f) {
            base = LerpArgb(0xffdcc792u, 0xffc6ad72u, h / 0.105f); // sunlit beachhead sand above 2.6cm water
        } else if (h < 0.28f) {
            const float t = (h - 0.105f) / 0.175f;
            const uint32_t meadow = LerpArgb(0xff3e8446u, 0xff2e6b3eu, t);
            const uint32_t cliff  = 0xff6d685eu;
            base = LerpArgb(meadow, cliff, Clamp01F((slopeMag - 0.32f) * 2.4f));
        } else {
            const float t = Clamp01F((h - 0.28f) / 0.22f);
            base = LerpArgb(0xff5a6654u, 0xff7e7a70u, t); // fortified limestone crest
        }
        break;
    }
    case kThemeVolcanic: {
        const float r = std::sqrt(rx * rx + ry * ry);
        const float rr = r / kTerrainRadius;
        const float rimCool = 1.0f - SmoothStepF(0.80f, 0.96f, rr);
        const float lavaD = VolcanicLavaDistance(rx, ry);
        if (lavaD < 0.095f) {
            // Incandescent lava bed baked directly into the channel floor (cools cleanly near outer rim).
            const uint32_t hot = LerpArgb(0xffffdc4eu, 0xffff5812u, lavaD / 0.095f);
            return LerpArgb(0xff322424u, hot, rimCool);
        }
        if (lavaD < 0.175f) {
            const float f = (lavaD - 0.095f) / 0.080f;
            const uint32_t bank = LerpArgb(0xffc83c14u, 0xff3b2b2eu, f);
            base = LerpArgb(0xff32282bu, bank, rimCool);
        } else {
            const float t = Clamp01F(h / 0.50f);
            const uint32_t darkBasalt = LerpArgb(0xff2a262bu, 0xff4e4548u, t);
            const uint32_t ashCrest   = 0xff6a5c58u;
            base = LerpArgb(darkBasalt, ashCrest, Clamp01F((h - 0.34f) * 5.0f));
        }
        break;
    }
    case kThemeSkycarrier: {
        const float r = std::sqrt(rx * rx + ry * ry);
        const float edgeDepth = Clamp01F(r / kTerrainRadius);
        const float swell = Clamp01F(h / 0.044f);
        const float chopA = 0.5f + 0.5f * std::sin(rx * 7.8f + ry * 4.6f + 0.9f * std::cos(ry * 3.1f));
        const float chopB = 0.5f + 0.5f * std::cos(rx * 11.4f - ry * 8.2f);
        const float wave = Clamp01F(0.62f * swell + 0.26f * chopA + 0.12f * chopB);
        // Deep abyssal navy troughs rising to vivid sunlit cerulean swells
        const uint32_t trough = LerpArgb(0xff081e3cu, 0xff05142au, edgeDepth * 0.65f);
        const uint32_t midSea = LerpArgb(0xff145084u, 0xff287ebcu, wave);
        base = LerpArgb(trough, midSea, SmoothStepF(0.10f, 0.88f, wave));
        // Crisp sunlit sea-spray whitecap glints along high swell crests
        const float crest = SmoothStepF(0.76f, 0.96f, wave) * (1.0f - SmoothStepF(0.84f, 0.98f, edgeDepth));
        base = LerpArgb(base, 0xffa6e2f8u, crest * 0.72f);
        // Subtle ocean cloud-shadow depth beneath the 3 off-centre cloud decks
        const float sh0 = std::exp(-((rx + 0.52f) * (rx + 0.52f) / 0.42f + (ry - 0.46f) * (ry - 0.46f) / 0.22f));
        const float sh1 = std::exp(-((rx - 0.58f) * (rx - 0.58f) / 0.38f + (ry + 0.34f) * (ry + 0.34f) / 0.18f));
        const float sh2 = std::exp(-((rx + 0.14f) * (rx + 0.14f) / 0.32f + (ry + 0.68f) * (ry + 0.68f) / 0.15f));
        const float cloudShadow = Clamp01F(sh0 + sh1 + sh2);
        base = ScaleRgb(base, 1.0f - 0.30f * cloudShadow);
        break;
    }
    case kThemeNautilus: {
        const float rawH = StageUnfadedLandHeight(theme, rx, ry);
        if (rawH <= 0.005f) {
            const float r = std::sqrt(rx * rx + ry * ry);
            const float lagoon = Clamp01F(r / kTerrainRadius);
            base = LerpArgb(0xff147692u, 0xff0d4d72u, lagoon * 0.7f);
        } else if (h < 0.095f) {
            base = LerpArgb(0xffe6d4a4u, 0xffccb882u, h / 0.095f); // warm coral cove sand above 2.6cm water
        } else if (h < 0.26f) {
            const float t = (h - 0.095f) / 0.165f;
            const uint32_t jungle = LerpArgb(0xff389652u, 0xff2c7c48u, t);
            const uint32_t reefRock = 0xff686058u;
            base = LerpArgb(jungle, reefRock, Clamp01F((slopeMag - 0.34f) * 2.1f));
        } else {
            const float t = Clamp01F((h - 0.26f) / 0.24f);
            base = LerpArgb(0xff428452u, 0xff6f725eu, t * 0.65f); // flat volcanic-reef mesa top
        }
        break;
    }
    default:
        break;
    }
    return ScaleRgb(base, ao);
}

inline void EmitDioramaTerrainAndStrata(StageBuilder &sb, Theme theme, float wcx, float wcy, float floorZ) {
    // High-resolution polar disk grid: 32 concentric rings x 64 angular segments (4,096 tris/table).
    constexpr unsigned kRings = 32u;
    constexpr unsigned kSegs = 64u;
    const float topBase = floorZ - kTabletopZ;
    if (!sb.HasSpace(1u + kRings * kSegs + (kSegs + 1u) * 2u, (kSegs + (kRings - 1u) * kSegs * 2u + kSegs * 2u) * 3u))
        return;

    const uint32_t base = sb.vUsed;
    const float uvTile = 3.2f / kTerrainRadius;
    auto evalPoint = [&](float rx, float ry, float *outH, float *nx, float *ny, float *nz, float *slopeMag, float *ao) {
        const float h = StageTerrainHeight(theme, rx, ry);
        const float eps = 0.045f;
        const float hxp = StageTerrainHeight(theme, rx + eps, ry);
        const float hxm = StageTerrainHeight(theme, rx - eps, ry);
        const float hyp = StageTerrainHeight(theme, rx, ry + eps);
        const float hym = StageTerrainHeight(theme, rx, ry - eps);
        float gx = (hxp - hxm) / (2.0f * eps);
        float gy = (hyp - hym) / (2.0f * eps);
        if (theme == kThemeSkycarrier) {
            // Subtle secondary wave-chop normal perturbation so hardware sea specular sparkles cleanly
            gx += 0.14f * std::cos(rx * 7.8f + ry * 4.6f) - 0.09f * std::sin(rx * 11.4f - ry * 8.2f);
            gy += 0.09f * std::cos(rx * 7.8f + ry * 4.6f) + 0.07f * std::sin(rx * 11.4f - ry * 8.2f);
        }
        float tx = -gx, ty = -gy, tz = -1.0f;
        const float nl = std::sqrt(tx * tx + ty * ty + tz * tz);
        tx /= nl; ty /= nl; tz /= nl;
        const float avgNeigh = 0.25f * (hxp + hxm + hyp + hym);
        const float concavity = avgNeigh - h;
        const float localAo = Clamp01F(1.0f - (concavity > 0.0f ? concavity * 7.5f : 0.0f));
        *outH = h;
        *nx = tx; *ny = ty; *nz = tz;
        *slopeMag = std::sqrt(gx * gx + gy * gy);
        *ao = 0.66f + 0.34f * localAo;
    };

    float ch = 0.0f, cnx = 0.0f, cny = 0.0f, cnz = -1.0f, cslope = 0.0f, cao = 1.0f;
    evalPoint(0.0f, 0.0f, &ch, &cnx, &cny, &cnz, &cslope, &cao);
    sb.PushV(wcx, wcy, topBase - ch, cnx, cny, cnz,
             TerrainColour(theme, 0.0f, 0.0f, ch, cslope, cao), 0.0f, 0.0f);

    for (unsigned r = 1; r <= kRings; ++r) {
        const float rad = kTerrainRadius * (float(r) / float(kRings));
        for (unsigned s = 0; s < kSegs; ++s) {
            const float a = float(s) * (2.0f * kPi / float(kSegs));
            const float rx = std::cos(a) * rad;
            const float ry = std::sin(a) * rad;
            float h = 0.0f, nx = 0.0f, ny = 0.0f, nz = -1.0f, slope = 0.0f, ao = 1.0f;
            evalPoint(rx, ry, &h, &nx, &ny, &nz, &slope, &ao);
            sb.PushV(wcx + rx, wcy + ry, topBase - h, nx, ny, nz,
                     TerrainColour(theme, rx, ry, h, slope, ao),
                     rx * uvTile, ry * uvTile);
        }
    }
    for (unsigned s = 0; s < kSegs; ++s) {
        const uint32_t v1 = base + 1u + s;
        const uint32_t v2 = base + 1u + ((s + 1u) % kSegs);
        sb.PushTri(base, v1, v2);
    }
    for (unsigned r = 1; r < kRings; ++r) {
        const uint32_t r0 = base + 1u + (r - 1u) * kSegs;
        const uint32_t r1 = base + 1u + r * kSegs;
        for (unsigned s = 0; s < kSegs; ++s) {
            const unsigned sn = (s + 1u) % kSegs;
            sb.PushTri(r0 + s, r1 + s, r1 + sn);
            sb.PushTri(r0 + s, r1 + sn, r0 + sn);
        }
    }

    // Flush cutaway geological strata rim framing R = kTerrainRadius (1.84m), seated strictly
    // beneath the brass deck lip (zero 4cm protruding ridge!).
    const uint32_t strataTop = (theme == kThemeVolcanic) ? 0xff463a38u :
                               (theme == kThemeCoastal)  ? 0xff786b56u :
                               (theme == kThemeNautilus) ? 0xff5a6856u : 0xff284666u;
    const uint32_t strataBot = 0xff221f24u;
    const uint32_t rimBase = sb.vUsed;
    const float wzRimBot = topBase + 0.032f;
    const float wzRimTop = topBase - 0.002f;
    for (unsigned s = 0; s <= kSegs; ++s) {
        const float a = float(s % kSegs) * (2.0f * kPi / float(kSegs));
        const float ca = std::cos(a), sa = std::sin(a);
        const float u = float(s) * 0.25f;
        sb.PushV(wcx + ca * kTerrainRadius, wcy + sa * kTerrainRadius, wzRimBot, ca, sa, 0.0f, strataBot, u, 0.0f);
        sb.PushV(wcx + ca * kTerrainRadius, wcy + sa * kTerrainRadius, wzRimTop, ca, sa, 0.0f, strataTop, u, 0.15f);
    }
    for (unsigned s = 0; s < kSegs; ++s) {
        const uint32_t i0 = rimBase + s * 2u;
        const uint32_t i1 = i0 + 2u;
        sb.PushTri(i0, i1, i1 + 1u);
        sb.PushTri(i0, i1 + 1u, i0 + 1u);
    }
}

// Sleek museum vitrine brass frame: 48-seg closed bezel (outer wall + top annulus + inner lip),
// 4 slender (1.7cm) normal-lit diagonal-cardinal arch mullions, and sculpted brass apex finial.
inline void EmitDioramaBrassFrame(StageBuilder &sb, float wcx, float wcy, float floorZ) {
    const float domeH = kDomeTopZ - kTabletopZ;
    const uint32_t brassBright = 0xffe4c272u;
    const uint32_t brassMid    = 0xffc49c4eu;
    const uint32_t brassDeep   = 0xff8c6c30u;

    // 1. Closed 48-segment circular brushed-brass dome bezel (outer face + top + inner vertical lip down to 1.055m).
    sb.DrumTier(wcx, wcy, floorZ, kDomeRadius + 0.040f, kDomeRadius + 0.025f,
                kTabletopZ - 0.01f, kTabletopZ + 0.036f, 48u, brassBright, brassDeep, false, 0.5f);
    sb.AnnulusRing(wcx, wcy, floorZ - (kTabletopZ + 0.036f),
                   kDomeRadius - 0.020f, kDomeRadius + 0.025f, 48u, brassMid, brassBright, 0.5f, -1.0f);
    sb.InnerDrumWall(wcx, wcy, floorZ, kDomeRadius - 0.020f,
                     1.055f, kTabletopZ + 0.036f, 48u, brassMid, brassDeep, 0.5f);

    // 2. Four ultra-slender (halfW = 0.0085m) 4-sided normal-lit arch mullions at 45/135/225/315 deg.
    constexpr unsigned kArches = 4u;
    constexpr unsigned kSteps = 24u;
    constexpr float kHalfW = 0.0085f;
    for (unsigned m = 0; m < kArches; ++m) {
        const float ang = (kPi * 0.25f) + float(m) * (0.5f * kPi);
        const float ca = std::cos(ang), sa = std::sin(ang);
        const float sx = -sa, sy = ca;
        for (unsigned s = 0; s < kSteps; ++s) {
            const float p0 = (float(s) / float(kSteps)) * (0.5f * kPi);
            const float p1 = (float(s + 1u) / float(kSteps)) * (0.5f * kPi);
            const float cp0 = std::cos(p0), sp0 = std::sin(p0);
            const float cp1 = std::cos(p1), sp1 = std::sin(p1);
            const float r0 = (kDomeRadius + 0.004f) * cp0;
            const float r1 = (kDomeRadius + 0.004f) * cp1;
            const float z0 = floorZ - (kTabletopZ + domeH * sp0);
            const float z1 = floorZ - (kTabletopZ + domeH * sp1);

            const float on0x = cp0 * ca, on0y = cp0 * sa, on0z = -sp0;
            const float on1x = cp1 * ca, on1y = cp1 * sa, on1z = -sp1;
            const float omx = 0.5f * (on0x + on1x), omy = 0.5f * (on0y + on1y), omz = 0.5f * (on0z + on1z);
            const float oml = std::sqrt(omx * omx + omy * omy + omz * omz);
            const float nxOut = oml > 1e-5f ? omx / oml : ca;
            const float nyOut = oml > 1e-5f ? omy / oml : sa;
            const float nzOut = oml > 1e-5f ? omz / oml : 0.0f;

            const float c0x = wcx + ca * r0, c0y = wcy + sa * r0;
            const float c1x = wcx + ca * r1, c1y = wcy + sa * r1;
            const float v0 = float(s) * 0.12f, v1 = float(s + 1u) * 0.12f;

            const float ol0x = c0x + on0x * kHalfW - sx * kHalfW, ol0y = c0y + on0y * kHalfW - sy * kHalfW, ol0z = z0 + on0z * kHalfW;
            const float or0x = c0x + on0x * kHalfW + sx * kHalfW, or0y = c0y + on0y * kHalfW + sy * kHalfW, or0z = z0 + on0z * kHalfW;
            const float ir0x = c0x - on0x * kHalfW + sx * kHalfW, ir0y = c0y - on0y * kHalfW + sy * kHalfW, ir0z = z0 - on0z * kHalfW;
            const float il0x = c0x - on0x * kHalfW - sx * kHalfW, il0y = c0y - on0y * kHalfW - sy * kHalfW, il0z = z0 - on0z * kHalfW;

            const float ol1x = c1x + on1x * kHalfW - sx * kHalfW, ol1y = c1y + on1y * kHalfW - sy * kHalfW, ol1z = z1 + on1z * kHalfW;
            const float or1x = c1x + on1x * kHalfW + sx * kHalfW, or1y = c1y + on1y * kHalfW + sy * kHalfW, or1z = z1 + on1z * kHalfW;
            const float ir1x = c1x - on1x * kHalfW + sx * kHalfW, ir1y = c1y - on1y * kHalfW + sy * kHalfW, ir1z = z1 - on1z * kHalfW;
            const float il1x = c1x - on1x * kHalfW - sx * kHalfW, il1y = c1y - on1y * kHalfW - sy * kHalfW, il1z = z1 - on1z * kHalfW;

            sb.PushQuadUv(ol0x, ol0y, ol0z, 0.0f, v0,  or0x, or0y, or0z, 0.1f, v0,
                          or1x, or1y, or1z, 0.1f, v1,  ol1x, ol1y, ol1z, 0.0f, v1,
                          nxOut, nyOut, nzOut, brassBright, brassBright);
            sb.PushQuadUv(or0x, or0y, or0z, 0.0f, v0,  ir0x, ir0y, ir0z, 0.1f, v0,
                          ir1x, ir1y, ir1z, 0.1f, v1,  or1x, or1y, or1z, 0.0f, v1,
                          sx, sy, 0.0f, brassMid, brassMid);
            sb.PushQuadUv(il0x, il0y, il0z, 0.0f, v0,  ol0x, ol0y, ol0z, 0.1f, v0,
                          ol1x, ol1y, ol1z, 0.1f, v1,  il1x, il1y, il1z, 0.0f, v1,
                          -sx, -sy, 0.0f, brassMid, brassMid);
            sb.PushQuadUv(ir0x, ir0y, ir0z, 0.0f, v0,  il0x, il0y, il0z, 0.1f, v0,
                          il1x, il1y, il1z, 0.1f, v1,  ir1x, ir1y, ir1z, 0.0f, v1,
                          -nxOut, -nyOut, -nzOut, brassDeep, brassDeep);
        }
    }

    // 3. Sculpted 24-segment brushed-brass apex finial collar + tapered crown cap.
    sb.DrumTier(wcx, wcy, floorZ, 0.125f, 0.085f, kDomeTopZ - 0.020f, kDomeTopZ + 0.025f, 24u, brassBright, brassDeep, true, 1.0f);
    sb.DrumTier(wcx, wcy, floorZ, 0.055f, 0.016f, kDomeTopZ + 0.025f, kDomeTopZ + 0.090f, 24u, 0xfff0d284u, brassMid, true, 1.0f);
}

// 3D-lit angled brass-and-slate curator lectern with solid grounded plinth (z=0.018m),
// zero air gap between column/collar/cradle/tilted desk, and 6-face closed OrientedBoxes.
inline void EmitCuratorLectern(StageBuilder &sb, unsigned di, float floorZ, bool brassPass) {
    const DioramaSpec &ds = kDioramas[di < kDioramaCount ? di : 0u];
    const float dist = kTableRadius + 0.14f;
    const float wx = CeMuseumWorld::kEntranceX + ds.localX + ds.studDirX * dist;
    const float wy = CeMuseumWorld::kEntranceY + ds.localY + ds.studDirY * dist;
    const float fx = ds.studDirX, fy = ds.studDirY;
    const float rx = -fy, ry = fx;

    const float ct = std::cos(kLecternTiltRad), st = std::sin(kLecternTiltRad);
    const float dfx = ct * fx, dfy = ct * fy, dfz = st;
    const float dux = st * fx, duy = st * fy, duz = -ct;
    const float deskZ = floorZ - kLecternDeskH;

    if (!brassPass) {
        // Grounded dark-slate stepped base (z = 0.018..0.092m, flush into 0.020m Atrium marble floor)
        sb.OrientedBox(wx, wy, floorZ - 0.055f, fx, fy, 0.0f, rx, ry, 0.0f, 0.0f, 0.0f, -1.0f,
                       0.145f, 0.165f, 0.037f, 0xff3b444eu, 0xff242b32u, 2.0f);
        // Solid slate column extending cleanly up into the desk underside cradle (z = 0.092..0.982m, ZERO gap!)
        sb.OrientedBox(wx, wy, floorZ - 0.537f, fx, fy, 0.0f, rx, ry, 0.0f, 0.0f, 0.0f, -1.0f,
                       0.048f, 0.068f, 0.445f, 0xff323b44u, 0xff222830u, 1.5f);
        // Angled underside cradle saddle bridging column top into tilted desk (du in [-0.080, -0.010])
        sb.OrientedBox(wx - dux * 0.045f, wy - duy * 0.045f, deskZ - duz * 0.045f,
                       dfx, dfy, dfz, rx, ry, 0.0f, dux, duy, duz,
                       0.068f, 0.088f, 0.035f, 0xff283038u, 0xff1c2228u, 2.0f);
        // Angled dark-slate desk core
        sb.OrientedBox(wx, wy, deskZ, dfx, dfy, dfz, rx, ry, 0.0f, dux, duy, duz,
                       0.135f, 0.195f, 0.022f, 0xff283038u, 0xff1c2228u, 2.5f);
        // Raised dark-bronze curator nameplate flush atop desk
        sb.OrientedBox(wx + dux * 0.024f, wy + duy * 0.024f, deskZ + duz * 0.024f,
                       dfx, dfy, dfz, rx, ry, 0.0f, dux, duy, duz,
                       0.095f, 0.155f, 0.008f, 0xff4c3d2au, 0xff322618u, 3.0f);
    } else {
        // Lower brass plinth collar (z = 0.088..0.118m)
        sb.OrientedBox(wx, wy, floorZ - 0.103f, fx, fy, 0.0f, rx, ry, 0.0f, 0.0f, 0.0f, -1.0f,
                       0.125f, 0.145f, 0.015f, 0xffdcb668u, 0xff9a7838u, 2.0f);
        // Upper brass neck collar meeting the underside cradle cleanly (z = 0.916..0.960m)
        sb.OrientedBox(wx, wy, floorZ - 0.938f, fx, fy, 0.0f, rx, ry, 0.0f, 0.0f, 0.0f, -1.0f,
                       0.064f, 0.082f, 0.022f, 0xffdcb668u, 0xff9a7838u, 2.0f);
        // Angled brushed-brass frame bevel around lectern desk
        sb.OrientedBox(wx + dux * 0.008f, wy + duy * 0.008f, deskZ + duz * 0.008f,
                       dfx, dfy, dfz, rx, ry, 0.0f, dux, duy, duz,
                       0.145f, 0.205f, 0.012f, 0xffe4c272u, 0xffa6823eu, 2.5f);
        // Brass bezel socket centred on exact status jewel position
        const float jx = wx + dux * 0.032f + dfx * kLecternJewelDf;
        const float jy = wy + duy * 0.032f + dfy * kLecternJewelDf;
        const float jz = deskZ + duz * 0.032f + dfz * kLecternJewelDf;
        sb.OrientedBox(jx, jy, jz, dfx, dfy, dfz, rx, ry, 0.0f, dux, duy, duz,
                       0.030f, 0.030f, 0.010f, 0xfff0d284u, 0xffa8843eu, 4.0f);
    }
}

// Grounded circular 32-seg slate drum pedestal (starts at z0 = 0.018m flush into 0.020m floor,
// stepped architectural profile with closed underside overhangs) + lectern body.
inline void EmitDioramaPedestalSlate(StageBuilder &sb, unsigned di, float floorZ) {
    const DioramaSpec &ds = kDioramas[di < kDioramaCount ? di : 0u];
    const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
    const float wcy = CeMuseumWorld::kEntranceY + ds.localY;
    const uint32_t accent = (ds.theme == kThemeCoastal)    ? 0xff46d4f4u :
                            (ds.theme == kThemeVolcanic)   ? 0xffff7828u :
                            (ds.theme == kThemeSkycarrier) ? 0xff62c8ffu : 0xff28e0d0u;

    // Grounded stepped plinth (z0 = 0.018m embeds 2mm cleanly into 0.020m Atrium floor!)
    sb.DrumTier(wcx, wcy, floorZ, 1.76f, 1.66f, 0.018f, 0.160f, 32u, 0xff46505cu, 0xff283038u, true,  0.55f);
    // Dignified broad waist drum (reduces exaggerated mushroom overhang)
    sb.DrumTier(wcx, wcy, floorZ, 1.48f, 1.44f, 0.160f, 0.740f, 32u, 0xff36404au, 0xff20262eu, false, 0.55f);
    // Graceful sculpted capital corbel rising cleanly to the accent ring
    sb.DrumTier(wcx, wcy, floorZ, 1.44f, 1.94f, 0.740f, 0.895f, 32u, 0xff4c5864u, 0xff2c343eu, false, 0.55f);
    // Closed downward-facing underside collar sealing 1.94 -> 2.00m step at z = 0.895m
    sb.AnnulusRing(wcx, wcy, floorZ - 0.895f, 1.94f, 2.00f, 32u, 0xff20262eu, 0xff2c343eu, 0.50f, +1.0f);
    // Subtle theme accent inlay ring
    sb.DrumTier(wcx, wcy, floorZ, 2.00f, 2.00f, 0.895f, 0.945f, 32u, accent,      accent,      false, 0.40f);
    // Recessed dark inner bed cleanly beneath terrain dish troughs (0.99..1.020m)
    sb.DrumTier(wcx, wcy, floorZ, 1.88f, 1.88f, 0.99f, 1.020f, 48u, 0xff1c2228u, 0xff161b20u, true, 0.50f);
    EmitCuratorLectern(sb, di, floorZ, false);
}

// Brushed-brass table rim (with closed underside collar at z=0.945m and tight rIn=1.836m top
// annulus closing the terrain trench), dome bezel/arches/finial, and lectern brass trim.
inline void EmitDioramaPedestalBrass(StageBuilder &sb, unsigned di, float floorZ) {
    const DioramaSpec &ds = kDioramas[di < kDioramaCount ? di : 0u];
    const float wcx = CeMuseumWorld::kEntranceX + ds.localX;
    const float wcy = CeMuseumWorld::kEntranceY + ds.localY;

    // Closed downward-facing underside collar sealing 2.00 -> 2.05m brass rim overhang at z = 0.945m
    sb.AnnulusRing(wcx, wcy, floorZ - 0.945f, 2.00f, 2.05f, 48u, 0xff705424u, 0xff9a7838u, 0.55f, +1.0f);
    sb.DrumTier(wcx, wcy, floorZ, 2.05f, 2.02f, 0.945f, 1.055f, 48u, 0xffe2be6eu, 0xff9a7838u, false, 0.60f);
    // Tight top deck annulus (rIn = 1.836f overlaps kTerrainRadius = 1.84f cleanly: zero trench!)
    sb.AnnulusRing(wcx, wcy, floorZ - 1.055f, 1.836f, 2.02f, 48u, 0xffc49c4eu, 0xffe6c474u, 0.60f, -1.0f);
    // Stepped bronze basin containment curb (1.055 -> 1.082m at r=1.836..1.878m) sealing the 1.076m
    // water surface cleanly inside a solid recessed vitrine rim (zero floating open water edge!).
    sb.DrumTier(wcx, wcy, floorZ, 1.878f, 1.870f, 1.055f, 1.082f, 48u, 0xffe4c272u, 0xffb48e44u, false, 0.55f);
    sb.AnnulusRing(wcx, wcy, floorZ - 1.082f, 1.836f, 1.870f, 48u, 0xffc49c4eu, 0xffe4c272u, 0.55f, -1.0f);
    sb.InnerDrumWall(wcx, wcy, floorZ, 1.836f, 1.045f, 1.082f, 48u, 0xffb89248u, 0xff7c5e28u, 0.55f);
    EmitDioramaBrassFrame(sb, wcx, wcy, floorZ);
    EmitCuratorLectern(sb, di, floorZ, true);
}

// Soft radial floor contact shadow hugging the grounded pedestal base (z = 0.023m, 3mm above 0.020m floor).
inline void EmitFloorContactShadow(DomeBuilder &db, float wcx, float wcy, float floorZ) {
    const float wz = floorZ - 0.023f;
    constexpr unsigned kShSegs = 32u;
    if (!db.HasSpace(kShSegs * 3u, kShSegs * 12u)) return;
    const uint16_t sb0 = static_cast<uint16_t>(db.vUsed);
    for (unsigned s = 0; s < kShSegs; ++s) {
        const float a = float(s) * (2.0f * kPi / float(kShSegs));
        const float ca = std::cos(a), sa = std::sin(a);
        db.PushV(wcx + ca * 1.75f, wcy + sa * 1.75f, wz, 0.0f, 0.0f, -1.0f, 0x6c060a10u);
        db.PushV(wcx + ca * 2.08f, wcy + sa * 2.08f, wz, 0.0f, 0.0f, -1.0f, 0x34060a10u);
        db.PushV(wcx + ca * 2.48f, wcy + sa * 2.48f, wz, 0.0f, 0.0f, -1.0f, 0x00060a10u);
    }
    for (unsigned s = 0; s < kShSegs; ++s) {
        const unsigned sn = (s + 1u) % kShSegs;
        const uint16_t a0 = static_cast<uint16_t>(sb0 + s * 3u);
        const uint16_t b0 = static_cast<uint16_t>(sb0 + sn * 3u);
        db.PushTri(a0, a0 + 1u, b0 + 1u); db.PushTri(a0, b0 + 1u, b0);
        db.PushTri(a0 + 1u, a0 + 2u, b0 + 2u); db.PushTri(a0 + 1u, b0 + 2u, b0 + 1u);
    }
}

// Translucent water plane + shoreline surf foam + heading-aligned ship wakes seated inside the 1.082m
// bronze containment curb. Uses UnfadedLandHeight BEFORE rimFade so dry land never sprouts rim foam!
inline void EmitDioramaWaterAndFoam(DomeBuilder &db, const DioramaSpec &ds, float wcx, float wcy, float floorZ) {
    const Theme theme = ds.theme;
    const float waterH = WaterHeight(theme);
    const float wz = floorZ - (kTabletopZ + waterH);
    constexpr unsigned kRings = 16u;
    constexpr unsigned kSegs = 48u;
    if (!db.HasSpace(1u + kRings * kSegs, (kSegs + (kRings - 1u) * kSegs * 2u) * 3u)) return;

    const float dryCutoff = waterH + 0.014f; // strictly cuts off foam above waterline (zero dry-land rim foam!)
    auto waterColAt = [&](float rx, float ry) -> uint32_t {
        const float rawH = StageUnfadedLandHeight(theme, rx, ry);
        if (rawH >= dryCutoff) return 0x00167896u;
        if (rawH > 0.004f) {
            const float f = 1.0f - std::fabs(rawH - waterH) / 0.022f;
            const float foam = Clamp01F(f);
            const uint32_t shallow = (theme == kThemeCoastal) ? 0x8422a0bcu : 0x8218b8c4u;
            return LerpArgb(shallow, 0xd8eefaffu, foam * 0.82f);
        }
        const float r = std::sqrt(rx * rx + ry * ry);
        const float edge = Clamp01F(r / kTerrainRadius);
        return (theme == kThemeCoastal)
            ? LerpArgb(0x901880a4u, 0x980f567cu, edge * 0.85f)
            : LerpArgb(0x88169cb4u, 0x920e6888u, edge * 0.85f);
    };

    const uint16_t base = db.PushV(wcx, wcy, wz, 0.0f, 0.0f, -1.0f, waterColAt(0.0f, 0.0f));
    for (unsigned r = 1; r <= kRings; ++r) {
        // Tuck outer water ring cleanly inside the 1.836m bronze basin curb wall (zero open edge!)
        const float rad = (kTerrainRadius - 0.002f) * (float(r) / float(kRings));
        for (unsigned s = 0; s < kSegs; ++s) {
            const float a = float(s) * (2.0f * kPi / float(kSegs));
            const float rx = std::cos(a) * rad;
            const float ry = std::sin(a) * rad;
            db.PushV(wcx + rx, wcy + ry, wz, 0.0f, 0.0f, -1.0f, waterColAt(rx, ry));
        }
    }
    for (unsigned s = 0; s < kSegs; ++s) {
        const uint16_t v1 = static_cast<uint16_t>(base + 1u + s);
        const uint16_t v2 = static_cast<uint16_t>(base + 1u + ((s + 1u) % kSegs));
        db.PushTri(base, v1, v2);
    }
    for (unsigned r = 1; r < kRings; ++r) {
        const uint16_t r0 = static_cast<uint16_t>(base + 1u + (r - 1u) * kSegs);
        const uint16_t r1 = static_cast<uint16_t>(base + 1u + r * kSegs);
        for (unsigned s = 0; s < kSegs; ++s) {
            const unsigned sn = (s + 1u) % kSegs;
            db.PushTri(static_cast<uint16_t>(r0 + s), static_cast<uint16_t>(r1 + s), static_cast<uint16_t>(r1 + sn));
            db.PushTri(static_cast<uint16_t>(r0 + s), static_cast<uint16_t>(r1 + sn), static_cast<uint16_t>(r0 + sn));
        }
    }

    // Derive elongated heading-aligned ship wakes (or churning circular surge for wading Gill-M),
    // strictly masked to open water inside the bronze basin curb.
    auto emitUnitWake = [&](float fx, float fy, float fwdX, float fwdY,
                            float lenIn, float lenOut, float widIn, float widOut,
                            float sternShift, uint32_t cPeak) {
        constexpr unsigned kFSegs = 24u;
        if (!db.HasSpace(kFSegs * 3u, kFSegs * 12u)) return;
        const float rX = fwdY, rY = -fwdX; // starboard axis perpendicular to heading
        const float cx = fx - fwdX * sternShift;
        const float cy = fy - fwdY * sternShift;
        const float lenMid = 0.5f * (lenIn + lenOut);
        const float widMid = 0.5f * (widIn + widOut);
        const float fwz = wz - 0.002f;
        const uint16_t fb = static_cast<uint16_t>(db.vUsed);
        const uint32_t cEdge = cPeak & 0x00ffffffu;
        auto maskWater = [&](float rx, float ry, uint32_t c) -> uint32_t {
            if (rx * rx + ry * ry >= (kTerrainRadius - 0.04f) * (kTerrainRadius - 0.04f)) return c & 0x00ffffffu;
            const float land = StageUnfadedLandHeight(theme, rx, ry);
            if (land > 0.012f) return c & 0x00ffffffu;
            const float keep = 1.0f - SmoothStepF(0.002f, 0.012f, land);
            const unsigned a = FloatToByte(float((c >> 24) & 255u) * keep);
            return (a << 24) | (c & 0x00ffffffu);
        };
        for (unsigned s = 0; s < kFSegs; ++s) {
            const float a = float(s) * (2.0f * kPi / float(kFSegs));
            const float ca = std::cos(a), sa = std::sin(a);
            const float ix = cx + fwdX * (ca * lenIn)  + rX * (sa * widIn);
            const float iy = cy + fwdY * (ca * lenIn)  + rY * (sa * widIn);
            const float mx = cx + fwdX * (ca * lenMid) + rX * (sa * widMid);
            const float my = cy + fwdY * (ca * lenMid) + rY * (sa * widMid);
            const float ox = cx + fwdX * (ca * lenOut) + rX * (sa * widOut);
            const float oy = cy + fwdY * (ca * lenOut) + rY * (sa * widOut);
            db.PushV(wcx + ix, wcy + iy, fwz, 0.0f, 0.0f, -1.0f, cEdge);
            db.PushV(wcx + mx, wcy + my, fwz, 0.0f, 0.0f, -1.0f, maskWater(mx, my, cPeak));
            db.PushV(wcx + ox, wcy + oy, fwz, 0.0f, 0.0f, -1.0f, cEdge);
        }
        for (unsigned s = 0; s < kFSegs; ++s) {
            const unsigned sn = (s + 1u) % kFSegs;
            const uint16_t a0 = static_cast<uint16_t>(fb + s * 3u);
            const uint16_t b0 = static_cast<uint16_t>(fb + sn * 3u);
            db.PushTri(a0, a0 + 1u, b0 + 1u); db.PushTri(a0, b0 + 1u, b0);
            db.PushTri(a0 + 1u, a0 + 2u, b0 + 2u); db.PushTri(a0 + 1u, b0 + 2u, b0 + 1u);
        }
    };

    for (unsigned ui = 0; ui < ds.unitCount && ui < kMaxUnitsPerDiorama; ++ui) {
        const UnitSpec &u = ds.units[ui];
        const bool wadingHero = (theme == kThemeNautilus && !u.isAirborne && !u.waterlineAnchor &&
                                 u.motion == kMotionHoverShip);
        if (!u.waterlineAnchor && !wadingHero) continue;
        if (UnfadedLandHeight(theme, u.baseX, u.baseY) > 0.01f) continue;
        const float fwdX = -std::sin(u.headingRad);
        const float fwdY =  std::cos(u.headingRad);
        if (wadingHero) {
            emitUnitWake(u.baseX, u.baseY, fwdX, fwdY,
                         u.targetSpan * 0.28f, u.targetSpan * 0.56f,
                         u.targetSpan * 0.28f, u.targetSpan * 0.56f, 0.0f, 0xa8eafcffu);
        } else {
            // Elongated teardrop ship wake trailing astern along vessel course
            emitUnitWake(u.baseX, u.baseY, fwdX, fwdY,
                         u.targetSpan * 0.36f, u.targetSpan * 0.68f,
                         u.targetSpan * 0.16f, u.targetSpan * 0.34f,
                         u.targetSpan * 0.12f, 0x7ce0f6ffu);
        }
    }
}

// Polar-grid additive molten magma shimmer emitted on the EXACT SAME 32x64 polar vertices as
// EmitDioramaTerrainAndStrata so triangulation agrees to 0.0mm everywhere (rendered with depth bias!).
inline void EmitVolcanicMagmaRivers(DomeBuilder &db, float wcx, float wcy, float floorZ) {
    constexpr unsigned kRings = 32u;
    constexpr unsigned kSegs = 64u;
    const float topBase = floorZ - kTabletopZ;

    auto lavaCol = [](float rx, float ry) -> uint32_t {
        const float d = VolcanicLavaDistance(rx, ry);
        if (d >= 0.135f) return 0x00ff3c08u;
        const float r = std::sqrt(rx * rx + ry * ry);
        const float rr = r / kTerrainRadius;
        const float rim = 1.0f - SmoothStepF(0.76f, 0.94f, rr);
        const float core = Clamp01F(1.0f - d / 0.135f);
        const unsigned a = FloatToByte(core * core * rim * 205.0f);
        const uint32_t rgb = LerpArgb(0xffff4808u, 0xffffe260u, core * core);
        return (a << 24) | (rgb & 0x00ffffffu);
    };

    auto polarPt = [](unsigned r, unsigned s, float *rx, float *ry) {
        const float rad = kTerrainRadius * (float(r) / float(kRings));
        const float a = float(s % kSegs) * (2.0f * kPi / float(kSegs));
        *rx = std::cos(a) * rad;
        *ry = std::sin(a) * rad;
    };

    // Emit only polar quads (or centre triangles) touching the carved magma channels,
    // using the EXACT terrain vertex positions (rx, ry, topBase - TerrainHeight).
    for (unsigned s = 0; s < kSegs; ++s) {
        float x1, y1, x2, y2;
        polarPt(1u, s, &x1, &y1);
        polarPt(1u, s + 1u, &x2, &y2);
        if (VolcanicLavaDistance(0.0f, 0.0f) >= 0.135f &&
            VolcanicLavaDistance(x1, y1) >= 0.135f &&
            VolcanicLavaDistance(x2, y2) >= 0.135f) continue;
        if (!db.HasSpace(3u, 3u)) return;
        const uint16_t i0 = db.PushV(wcx, wcy, topBase - TerrainHeight(kThemeVolcanic, 0.0f, 0.0f), 0, 0, -1, lavaCol(0.0f, 0.0f));
        const uint16_t i1 = db.PushV(wcx + x1, wcy + y1, topBase - TerrainHeight(kThemeVolcanic, x1, y1), 0, 0, -1, lavaCol(x1, y1));
        const uint16_t i2 = db.PushV(wcx + x2, wcy + y2, topBase - TerrainHeight(kThemeVolcanic, x2, y2), 0, 0, -1, lavaCol(x2, y2));
        db.PushTri(i0, i1, i2);
    }
    for (unsigned r = 1u; r < kRings; ++r) {
        for (unsigned s = 0; s < kSegs; ++s) {
            float x00, y00, x10, y10, x11, y11, x01, y01;
            polarPt(r,      s,      &x00, &y00);
            polarPt(r + 1u, s,      &x10, &y10);
            polarPt(r + 1u, s + 1u, &x11, &y11);
            polarPt(r,      s + 1u, &x01, &y01);
            if (VolcanicLavaDistance(x00, y00) >= 0.135f &&
                VolcanicLavaDistance(x10, y10) >= 0.135f &&
                VolcanicLavaDistance(x11, y11) >= 0.135f &&
                VolcanicLavaDistance(x01, y01) >= 0.135f) continue;
            if (!db.HasSpace(4u, 6u)) return;
            const uint16_t i0 = db.PushV(wcx + x00, wcy + y00, topBase - TerrainHeight(kThemeVolcanic, x00, y00), 0, 0, -1, lavaCol(x00, y00));
            const uint16_t i1 = db.PushV(wcx + x10, wcy + y10, topBase - TerrainHeight(kThemeVolcanic, x10, y10), 0, 0, -1, lavaCol(x10, y10));
            const uint16_t i2 = db.PushV(wcx + x11, wcy + y11, topBase - TerrainHeight(kThemeVolcanic, x11, y11), 0, 0, -1, lavaCol(x11, y11));
            const uint16_t i3 = db.PushV(wcx + x01, wcy + y01, topBase - TerrainHeight(kThemeVolcanic, x01, y01), 0, 0, -1, lavaCol(x01, y01));
            db.PushTri(i0, i1, i2);
            db.PushTri(i0, i2, i3);
        }
    }
}

// Three asymmetrical off-centre volumetric 2-layer cloud banks (cool-slate underside + sunlit
// ivory cumulus crown) strictly BELOW hovering transports (0.39 m) & Skycarriers.
inline void EmitSkycarrierClouds(DomeBuilder &db, float wcx, float wcy, float floorZ) {
    constexpr unsigned kSegs = 28u;
    struct CloudBank { float ox, oy, zH, rx, ry, rot; uint32_t colBase, colCrown; };
    const CloudBank banks[3] = {
        {-0.52f,  0.46f, 0.145f, 0.72f, 0.44f,  0.42f, 0x5c6482a6u, 0x82f0f6ffu},
        { 0.58f, -0.34f, 0.195f, 0.68f, 0.40f, -0.68f, 0x566c8aaeu, 0x7af5faffu},
        {-0.14f, -0.68f, 0.240f, 0.62f, 0.36f,  0.22f, 0x4e7492b4u, 0x72faffffu},
    };
    const float maxR = kTerrainRadius - 0.10f;
    auto emitStratum = [&](unsigned b, const CloudBank &cb, float zH, float scaleXY,
                           float puffAmp, uint32_t colCtr, uint32_t colMidTint, float domeLift) {
        if (!db.HasSpace(1u + kSegs * 2u, kSegs * 9u)) return;
        const float cz = floorZ - (kTabletopZ + zH);
        const float cr = std::cos(cb.rot), sr = std::sin(cb.rot);
        const uint32_t cZero = colMidTint & 0x00ffffffu;
        const uint32_t cMid  = LerpArgb(colMidTint, cZero, 0.32f);
        auto clampPt = [&](float lx, float ly, float *ox, float *oy) {
            const float rr = std::sqrt(lx * lx + ly * ly);
            if (rr > maxR && rr > 1e-5f) { lx *= maxR / rr; ly *= maxR / rr; }
            *ox = wcx + lx;
            *oy = wcy + ly;
        };
        float cxW, cyW;
        clampPt(cb.ox, cb.oy, &cxW, &cyW);
        const uint16_t ctr = db.PushV(cxW, cyW, cz - domeLift, 0.0f, 0.0f, -1.0f, colCtr);
        const uint16_t ringBase = static_cast<uint16_t>(db.vUsed);
        for (unsigned s = 0; s < kSegs; ++s) {
            const float a = float(s) * (2.0f * kPi / float(kSegs));
            const float ca = std::cos(a), sa = std::sin(a);
            const float puff = 1.0f + puffAmp * std::sin(a * 3.0f + float(b) * 1.7f)
                             + (puffAmp * 0.58f) * std::cos(a * 5.0f - float(b) * 1.1f);
            const float ex = ca * cb.rx * scaleXY * puff, ey = sa * cb.ry * scaleXY * puff;
            const float rxOut = cb.ox + (ex * cr - ey * sr);
            const float ryOut = cb.oy + (ex * sr + ey * cr);
            const float rxMid = cb.ox + 0.58f * (ex * cr - ey * sr);
            const float ryMid = cb.oy + 0.58f * (ex * sr + ey * cr);
            float mxW, myW, oxW, oyW;
            clampPt(rxMid, ryMid, &mxW, &myW);
            clampPt(rxOut, ryOut, &oxW, &oyW);
            const float zRip = 0.007f * std::sin(a * 4.0f + float(b) * 2.0f);
            db.PushV(mxW, myW, cz - zRip * 0.45f, 0.0f, 0.0f, -1.0f, cMid);
            db.PushV(oxW, oyW, cz + zRip,         0.0f, 0.0f, -1.0f, cZero);
        }
        for (unsigned s = 0; s < kSegs; ++s) {
            const unsigned sn = (s + 1u) % kSegs;
            const uint16_t m0 = static_cast<uint16_t>(ringBase + s * 2u);
            const uint16_t m1 = static_cast<uint16_t>(ringBase + sn * 2u);
            db.PushTri(ctr, m0, m1);
            db.PushTri(m0, m0 + 1u, m1 + 1u);
            db.PushTri(m0, m1 + 1u, m1);
        }
    };
    for (unsigned b = 0; b < 3u; ++b) {
        const CloudBank &cb = banks[b];
        // Darker cool-slate cloud-base underside 2.2 cm beneath sunlit cumulus crown for volumetric relief
        emitStratum(b, cb, cb.zH - 0.022f, 1.04f, 0.14f, cb.colBase, cb.colBase, 0.004f);
        emitStratum(b, cb, cb.zH,          0.86f, 0.18f, cb.colCrown, LerpArgb(cb.colBase, cb.colCrown, 0.72f), 0.014f);
    }
}

// Smooth-normal 48x16 optical blown-glass hemisphere (front-face CCW -> D3DCULL_CW).
inline void EmitGlassDome(DomeBuilder &db, float wcx, float wcy, float floorZ) {
    constexpr unsigned kDomeSegs = 48u;
    constexpr unsigned kDomeRings = 16u;
    const float domeH = kDomeTopZ - kTabletopZ;
    if (!db.HasSpace((kDomeRings + 1u) * kDomeSegs, kDomeRings * kDomeSegs * 6u)) return;

    const uint16_t base = static_cast<uint16_t>(db.vUsed);
    for (unsigned r = 0; r <= kDomeRings; ++r) {
        const float t = float(r) / float(kDomeRings);
        const float phi = t * (0.5f * kPi);
        const float cp = std::cos(phi), sp = std::sin(phi);
        const float rad = kDomeRadius * cp;
        const float wz = floorZ - (kTabletopZ + domeH * sp);
        const float aVal = (t < 0.35f)
            ? (20.0f - (t / 0.35f) * 10.0f)
            : (10.0f + ((t - 0.35f) / 0.65f) * 4.0f);
        const unsigned alpha = FloatToByte(aVal);
        const uint32_t col = PackArgb(alpha, 206u, 232u, 248u);
        for (unsigned s = 0; s < kDomeSegs; ++s) {
            const float a = float(s) * (2.0f * kPi / float(kDomeSegs));
            const float ca = std::cos(a), sa = std::sin(a);
            db.PushV(wcx + ca * rad, wcy + sa * rad, wz, cp * ca, cp * sa, -sp, col);
        }
    }
    for (unsigned r = 0; r < kDomeRings; ++r) {
        const uint16_t r0 = static_cast<uint16_t>(base + r * kDomeSegs);
        const uint16_t r1 = static_cast<uint16_t>(base + (r + 1u) * kDomeSegs);
        for (unsigned s = 0; s < kDomeSegs; ++s) {
            const unsigned sn = (s + 1u) % kDomeSegs;
            db.PushTri(static_cast<uint16_t>(r0 + s), static_cast<uint16_t>(r0 + sn), static_cast<uint16_t>(r1 + sn));
            db.PushTri(static_cast<uint16_t>(r0 + s), static_cast<uint16_t>(r1 + sn), static_cast<uint16_t>(r1 + s));
        }
    }
}

} // namespace CeMuseumDiorama

#endif
