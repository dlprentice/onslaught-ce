// SPDX-License-Identifier: GPL-3.0-only
// Play as a unit: 3D first-person world rendering (infantry weapons, vehicle barrel,
// artillery ballistic arc, and aircraft cockpit). Split from ce_playunit.cpp.
#ifdef CE_VERSION

#include "ce_playunit_internal.h"

using namespace ce_playunit;

namespace
{
struct CeWorldTriVert
{
	float x, y, z;
	DWORD color;
};

struct CeWeaponVert
{
	float x, y, z;
	DWORD color;
	float u, v;
};

struct CeUvQuad
{
	float u0, v0, u1, v1;
};

DWORD ScaleRgb(DWORD base, float rScale, float gScale, float bScale)
{
	const DWORD a = (base >> 24) & 0xffu;
	int r = int(float((base >> 16) & 0xffu) * rScale + 0.5f);
	int g = int(float((base >> 8) & 0xffu) * gScale + 0.5f);
	int b = int(float(base & 0xffu) * bScale + 0.5f);
	if (r < 0) r = 0; else if (r > 255) r = 255;
	if (g < 0) g = 0; else if (g > 255) g = 255;
	if (b < 0) b = 0; else if (b > 255) b = 255;
	return (a << 24) | (DWORD(r) << 16) | (DWORD(g) << 8) | DWORD(b);
}

// Directional sunlit + sky/ground hemisphere + subtle grazing rim lighting for 1P textured weapon geometry.
// Normal n, view-from-surface vector vDir, and camera-relative sunlight keyDir are in world space (Z down).
DWORD ShadeWeaponNormal(const FVector &n, const FVector &vDir, const FVector &keyDir, DWORD tint, float ao, bool emissive)
{
	if (emissive)
		return ScaleRgb(tint, 1.15f, 1.15f, 1.15f);
	const float ndl = n.X * keyDir.X + n.Y * keyDir.Y + n.Z * keyDir.Z;
	const float key = ndl > 0.f ? ndl : 0.f;
	// Bright outdoor hemisphere ambient so weapon blends naturally with sunlit BEA armor & terrain.
	const float upFrac = 0.5f - 0.5f * n.Z;
	const float hemiR = 0.56f + 0.24f * upFrac;
	const float hemiG = 0.58f + 0.25f * upFrac;
	const float hemiB = 0.62f + 0.26f * upFrac;
	// Subtle grazing metallic rim highlight from view vector.
	const float ndv = n.X * vDir.X + n.Y * vDir.Y + n.Z * vDir.Z;
	const float fresnel = (1.f - (ndv > 0.f ? ndv : 0.f));
	const float rim = fresnel * fresnel * 0.22f;
	// Blinn-Phong metallic glint along half-vector.
	FVector halfV(keyDir.X + vDir.X, keyDir.Y + vDir.Y, keyDir.Z + vDir.Z);
	const float hLen = sqrtf(halfV.X * halfV.X + halfV.Y * halfV.Y + halfV.Z * halfV.Z);
	float spec = 0.f;
	if (hLen > 1e-4f)
	{
		const float ndh = (n.X * halfV.X + n.Y * halfV.Y + n.Z * halfV.Z) / hLen;
		if (ndh > 0.f) { const float p2 = ndh * ndh; const float p4 = p2 * p2; spec = p4 * p4 * 0.34f; }
	}
	const float rL = (hemiR + key * 0.44f + rim + spec) * ao;
	const float gL = (hemiG + key * 0.43f + rim + spec) * ao;
	const float bL = (hemiB + key * 0.42f + rim * 1.12f + spec) * ao;
	return ScaleRgb(tint, rL, gL, bL);
}

void PushWeaponTri(CeWeaponVert *buf, int *count, int cap,
                   const FVector &a, const FVector &na, float ua, float va,
                   const FVector &b, const FVector &nb, float ub, float vb,
                   const FVector &c, const FVector &nc, float uc, float vc,
                   const FVector &vDir, const FVector &keyDir, DWORD tint, float ao, bool emissive)
{
	if (!buf || !count || *count + 3 > cap) return;
	const int idx = *count;
	buf[idx + 0] = {a.X, a.Y, a.Z, ShadeWeaponNormal(na, vDir, keyDir, tint, ao, emissive), ua, va};
	buf[idx + 1] = {b.X, b.Y, b.Z, ShadeWeaponNormal(nb, vDir, keyDir, tint, ao, emissive), ub, vb};
	buf[idx + 2] = {c.X, c.Y, c.Z, ShadeWeaponNormal(nc, vDir, keyDir, tint, ao, emissive), uc, vc};
	*count += 3;
}

// Emits a sleek tapered octagonal beveled hull (chamfered top & bottom shoulders, ZERO harsh cube corners)
// stretching from y0 (rear) to y1 (front) in weapon-local coordinates (lx right, ly forward, lz down).
void EmitSculptedHull(CeWeaponVert *buf, int *count, int cap,
                      const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                      const FVector &vDir, const FVector &keyDir,
                      float cx0, float cz0, float hx0, float hz0, float bev0, float y0,
                      float cx1, float cz1, float hx1, float hz1, float bev1, float y1,
                      const CeUvQuad &uv, DWORD tint, float ao, bool emissive = false)
{
	const float bx0 = hx0 * bev0, bz0 = hz0 * bev0;
	const float bx1 = hx1 * bev1, bz1 = hz1 * bev1;
	const float rx0[8] = {-hx0 + bx0,  hx0 - bx0,  hx0,        hx0,        hx0 - bx0, -hx0 + bx0, -hx0,       -hx0};
	const float rz0[8] = {-hz0,       -hz0,       -hz0 + bz0,  hz0 - bz0,  hz0,        hz0,        hz0 - bz0, -hz0 + bz0};
	const float rx1[8] = {-hx1 + bx1,  hx1 - bx1,  hx1,        hx1,        hx1 - bx1, -hx1 + bx1, -hx1,       -hx1};
	const float rz1[8] = {-hz1,       -hz1,       -hz1 + bz1,  hz1 - bz1,  hz1,        hz1,        hz1 - bz1, -hz1 + bz1};
	static const float nxL[8] = { 0.0f,  0.707f,  1.0f,  0.707f,  0.0f, -0.707f, -1.0f, -0.707f};
	static const float nzL[8] = {-1.0f, -0.707f,  0.0f,  0.707f,  1.0f,  0.707f,  0.0f, -0.707f};

	FVector p0[8], p1[8];
	for (int i = 0; i < 8; ++i)
	{
		p0[i] = origin + wr * (cx0 + rx0[i]) + wf * y0 + wd * (cz0 + rz0[i]);
		p1[i] = origin + wr * (cx1 + rx1[i]) + wf * y1 + wd * (cz1 + rz1[i]);
	}
	const float du = uv.u1 - uv.u0, dv = uv.v1 - uv.v0;
	(void)du;
	for (int i = 0; i < 8; ++i)
	{
		const int j = (i + 1) & 7;
		const FVector fn = wr * nxL[i] + wd * nzL[i];
		const float vA = uv.v0 + dv * (float(i) / 8.f);
		const float vB = uv.v0 + dv * (float(i + 1) / 8.f);
		PushWeaponTri(buf, count, cap, p0[i], fn, uv.u0, vA, p1[i], fn, uv.u1, vA, p1[j], fn, uv.u1, vB, vDir, keyDir, tint, ao, emissive);
		PushWeaponTri(buf, count, cap, p0[i], fn, uv.u0, vA, p1[j], fn, uv.u1, vB, p0[j], fn, uv.u0, vB, vDir, keyDir, tint, ao, emissive);
	}
	// Front & rear beveled end caps
	const FVector c0 = origin + wr * cx0 + wf * y0 + wd * cz0;
	const FVector c1 = origin + wr * cx1 + wf * y1 + wd * cz1;
	const FVector nBack = wf * -1.f;
	const float uc = 0.5f * (uv.u0 + uv.u1), vc = 0.5f * (uv.v0 + uv.v1);
	for (int i = 0; i < 8; ++i)
	{
		const int j = (i + 1) & 7;
		PushWeaponTri(buf, count, cap, c1, wf, uc, vc, p1[i], wf, uv.u1, vc, p1[j], wf, uv.u1, uv.v1, vDir, keyDir, tint, ao * 0.92f, emissive);
		PushWeaponTri(buf, count, cap, c0, nBack, uc, vc, p0[j], nBack, uv.u0, uv.v1, p0[i], nBack, uv.u0, vc, vDir, keyDir, tint, ao * 0.85f, emissive);
	}
}

// Emits a smooth-shaded tapered cylindrical barrel/tube with continuous radial UV wrap.
void EmitCylinderTube(CeWeaponVert *buf, int *count, int cap,
                      const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                      const FVector &vDir, const FVector &keyDir,
                      float cx, float cz, float y0, float y1, float r0, float r1, int segs,
                      const CeUvQuad &uv, DWORD tint, float ao, bool darkBoreCap, bool emissive = false)
{
	if (segs < 6) segs = 6;
	if (segs > 12) segs = 12;
	FVector p0[12], p1[12], nr[12];
	for (int i = 0; i < segs; ++i)
	{
		const float a = float(i) * (6.2831853f / float(segs));
		const float ca = cosf(a), sa = sinf(a);
		nr[i] = wr * ca + wd * sa;
		p0[i] = origin + wr * (cx + ca * r0) + wf * y0 + wd * (cz + sa * r0);
		p1[i] = origin + wr * (cx + ca * r1) + wf * y1 + wd * (cz + sa * r1);
	}
	const float dv = uv.v1 - uv.v0;
	for (int i = 0; i < segs; ++i)
	{
		const int j = (i + 1) % segs;
		const float vA = uv.v0 + dv * (float(i) / float(segs));
		const float vB = uv.v0 + dv * (float(i + 1) / float(segs));
		PushWeaponTri(buf, count, cap, p0[i], nr[i], uv.u0, vA, p1[i], nr[i], uv.u1, vA, p1[j], nr[j], uv.u1, vB, vDir, keyDir, tint, ao, emissive);
		PushWeaponTri(buf, count, cap, p0[i], nr[i], uv.u0, vA, p1[j], nr[j], uv.u1, vB, p0[j], nr[j], uv.u0, vB, vDir, keyDir, tint, ao, emissive);
	}
	const FVector c1 = origin + wr * cx + wf * y1 + wd * cz;
	const float capAo = darkBoreCap ? 0.25f : ao * 0.9f;
	const float uc = 0.5f * (uv.u0 + uv.u1), vc = 0.5f * (uv.v0 + uv.v1);
	for (int i = 0; i < segs; ++i)
	{
		const int j = (i + 1) % segs;
		PushWeaponTri(buf, count, cap, c1, wf, uc, vc, p1[i], wf, uv.u1, vc, p1[j], wf, uv.u1, uv.v1, vDir, keyDir, tint, capAo, emissive);
	}
}

// Emits a sleek diamond-section tapered bayonet blade for Muspell infantry.
void EmitBayonetBlade(CeWeaponVert *buf, int *count, int cap,
                      const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                      const FVector &vDir, const FVector &keyDir, float cx, float cz, float yBase, float yTip,
                      float halfThick, float halfHeight, const CeUvQuad &uv, DWORD tint)
{
	const FVector topB = origin + wr * cx + wf * yBase + wd * (cz - halfHeight);
	const FVector botB = origin + wr * cx + wf * yBase + wd * (cz + halfHeight);
	const FVector lftB = origin + wr * (cx - halfThick) + wf * yBase + wd * cz;
	const FVector rgtB = origin + wr * (cx + halfThick) + wf * yBase + wd * cz;
	const FVector tip  = origin + wr * cx + wf * yTip  + wd * (cz - halfHeight * 0.25f);
	const FVector nTL = (wr * -0.82f + wd * -0.57f);
	const FVector nBL = (wr * -0.82f + wd *  0.57f);
	const FVector nTR = (wr *  0.82f + wd * -0.57f);
	const FVector nBR = (wr *  0.82f + wd *  0.57f);
	const float vm = 0.5f * (uv.v0 + uv.v1);
	PushWeaponTri(buf, count, cap, topB, nTL, uv.u0, uv.v0, lftB, nTL, uv.u0, vm, tip, nTL, uv.u1, vm, vDir, keyDir, tint, 1.08f, false);
	PushWeaponTri(buf, count, cap, lftB, nBL, uv.u0, vm, botB, nBL, uv.u0, uv.v1, tip, nBL, uv.u1, vm, vDir, keyDir, tint, 0.92f, false);
	PushWeaponTri(buf, count, cap, topB, nTR, uv.u0, uv.v0, tip, nTR, uv.u1, vm, rgtB, nTR, uv.u0, vm, vDir, keyDir, tint, 1.05f, false);
	PushWeaponTri(buf, count, cap, rgtB, nBR, uv.u0, vm, tip, nBR, uv.u1, vm, botB, nBR, uv.u0, uv.v1, vDir, keyDir, tint, 0.88f, false);
}

// Emits a smooth UV-mapped spherical cap or orb band (phi in [phi0, phi1], 0 = top pole -wd, pi = bottom pole +wd).
void EmitSegmentedSphere(CeWeaponVert *buf, int *count, int cap,
                         const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                         const FVector &vDir, const FVector &keyDir,
                         float cx, float cy, float cz, float rx, float ry, float rz,
                         int rings, int segs, float phi0, float phi1,
                         const CeUvQuad &uv, DWORD tint, float ao, bool emissive = false)
{
	if (rings < 2) rings = 2;
	if (rings > 10) rings = 10;
	if (segs < 6) segs = 6;
	if (segs > 14) segs = 14;
	const float du = uv.u1 - uv.u0, dv = uv.v1 - uv.v0;
	const float invRx = rx > 1e-5f ? (1.f / rx) : 1.f;
	const float invRy = ry > 1e-5f ? (1.f / ry) : 1.f;
	const float invRz = rz > 1e-5f ? (1.f / rz) : 1.f;
	auto samplePt = [&](float phi, float th, FVector &posOut, FVector &nOut) {
		const float sp = sinf(phi), cp = cosf(phi);
		const float ct = cosf(th), st = sinf(th);
		const float lx = sp * ct, ly = sp * st, lz = -cp;
		posOut = origin + wr * (cx + lx * rx) + wf * (cy + ly * ry) + wd * (cz + lz * rz);
		FVector n = wr * (lx * invRx) + wf * (ly * invRy) + wd * (lz * invRz);
		const float nl = sqrtf(n.X * n.X + n.Y * n.Y + n.Z * n.Z);
		nOut = nl > 1e-5f ? (n * (1.f / nl)) : (wd * -1.f);
	};
	for (int r = 0; r < rings; ++r)
	{
		const float fr0 = float(r) / float(rings);
		const float fr1 = float(r + 1) / float(rings);
		const float pA = phi0 + (phi1 - phi0) * fr0;
		const float pB = phi0 + (phi1 - phi0) * fr1;
		const float vA = uv.v0 + dv * fr0;
		const float vB = uv.v0 + dv * fr1;
		for (int s = 0; s < segs; ++s)
		{
			const float fs0 = float(s) / float(segs);
			const float fs1 = float(s + 1) / float(segs);
			const float th0 = fs0 * 6.2831853f;
			const float th1 = fs1 * 6.2831853f;
			const float uA = uv.u0 + du * fs0;
			const float uB = uv.u0 + du * fs1;
			FVector q00, n00, q01, n01, q10, n10, q11, n11;
			samplePt(pA, th0, q00, n00);
			samplePt(pA, th1, q01, n01);
			samplePt(pB, th0, q10, n10);
			samplePt(pB, th1, q11, n11);
			PushWeaponTri(buf, count, cap, q00, n00, uA, vA, q10, n10, uA, vB, q11, n11, uB, vB, vDir, keyDir, tint, ao, emissive);
			PushWeaponTri(buf, count, cap, q00, n00, uA, vA, q11, n11, uB, vB, q01, n01, uB, vA, vDir, keyDir, tint, ao, emissive);
		}
	}
}

// Emits a forged-steel serrated melee blade with 3 crisp saw-tooth notches along the top edge and a swept tip.
void EmitSerratedBlade(CeWeaponVert *buf, int *count, int cap,
                       const FVector &origin, const FVector &wr, const FVector &wf, const FVector &wd,
                       const FVector &vDir, const FVector &keyDir,
                       float cx, float cz, float yBase, float yTip,
                       float halfThick, float halfHeight, const CeUvQuad &uv, DWORD tint)
{
	const float len = yTip - yBase;
	if (!(len > 1e-4f)) return;
	const FVector nTL = (wr * -0.82f + wd * -0.57f);
	const FVector nBL = (wr * -0.82f + wd *  0.57f);
	const FVector nTR = (wr *  0.82f + wd * -0.57f);
	const FVector nBR = (wr *  0.82f + wd *  0.57f);
	const float vm = 0.5f * (uv.v0 + uv.v1);
	const float du = uv.u1 - uv.u0;

	// 7 axial profile stations along [0..1]: base -> 3 serrated teeth (crest + notch) -> swept tip
	static const float tFrac[7] = {0.00f, 0.19f, 0.27f, 0.46f, 0.54f, 0.72f, 0.80f};
	static const float topSc[7] = {1.00f, 1.08f, 0.52f, 1.00f, 0.46f, 0.88f, 0.42f};
	static const float botSc[7] = {1.00f, 0.94f, 0.90f, 0.84f, 0.78f, 0.64f, 0.52f};
	static const float thkSc[7] = {1.00f, 0.96f, 0.90f, 0.86f, 0.80f, 0.72f, 0.62f};

	auto station = [&](int idx, FVector &top, FVector &bot, FVector &lft, FVector &rgt) {
		const float y = yBase + len * tFrac[idx];
		const float ht = halfThick * thkSc[idx];
		top = origin + wr * cx + wf * y + wd * (cz - halfHeight * topSc[idx]);
		bot = origin + wr * cx + wf * y + wd * (cz + halfHeight * botSc[idx]);
		lft = origin + wr * (cx - ht) + wf * y + wd * cz;
		rgt = origin + wr * (cx + ht) + wf * y + wd * cz;
	};
	for (int i = 0; i < 6; ++i)
	{
		FVector t0, b0, l0, r0, t1, b1, l1, r1;
		station(i, t0, b0, l0, r0);
		station(i + 1, t1, b1, l1, r1);
		const float uA = uv.u0 + du * tFrac[i];
		const float uB = uv.u0 + du * tFrac[i + 1];
		// Upper-left & upper-right gleaming bevels
		PushWeaponTri(buf, count, cap, t0, nTL, uA, uv.v0, l0, nTL, uA, vm, l1, nTL, uB, vm, vDir, keyDir, tint, 1.12f, false);
		PushWeaponTri(buf, count, cap, t0, nTL, uA, uv.v0, l1, nTL, uB, vm, t1, nTL, uB, uv.v0, vDir, keyDir, tint, 1.12f, false);
		PushWeaponTri(buf, count, cap, t0, nTR, uA, uv.v0, t1, nTR, uB, uv.v0, r1, nTR, uB, vm, vDir, keyDir, tint, 1.08f, false);
		PushWeaponTri(buf, count, cap, t0, nTR, uA, uv.v0, r1, nTR, uB, vm, r0, nTR, uA, vm, vDir, keyDir, tint, 1.08f, false);
		// Lower-left & lower-right fuller bevels
		PushWeaponTri(buf, count, cap, l0, nBL, uA, vm, b0, nBL, uA, uv.v1, b1, nBL, uB, uv.v1, vDir, keyDir, tint, 0.92f, false);
		PushWeaponTri(buf, count, cap, l0, nBL, uA, vm, b1, nBL, uB, uv.v1, l1, nBL, uB, vm, vDir, keyDir, tint, 0.92f, false);
		PushWeaponTri(buf, count, cap, r0, nBR, uA, vm, r1, nBR, uB, vm, b1, nBR, uB, uv.v1, vDir, keyDir, tint, 0.88f, false);
		PushWeaponTri(buf, count, cap, r0, nBR, uA, vm, b1, nBR, uB, uv.v1, b0, nBR, uA, uv.v1, vDir, keyDir, tint, 0.88f, false);
	}
	// Razor swept forward tip
	FVector tE, bE, lE, rE;
	station(6, tE, bE, lE, rE);
	const FVector tip = origin + wr * cx + wf * yTip + wd * (cz - halfHeight * 0.22f);
	const float uE = uv.u0 + du * tFrac[6];
	PushWeaponTri(buf, count, cap, tE, nTL, uE, uv.v0, lE, nTL, uE, vm, tip, nTL, uv.u1, vm, vDir, keyDir, tint, 1.15f, false);
	PushWeaponTri(buf, count, cap, lE, nBL, uE, vm, bE, nBL, uE, uv.v1, tip, nBL, uv.u1, vm, vDir, keyDir, tint, 0.95f, false);
	PushWeaponTri(buf, count, cap, tE, nTR, uE, uv.v0, tip, nTR, uv.u1, vm, rE, nTR, uE, vm, vDir, keyDir, tint, 1.10f, false);
	PushWeaponTri(buf, count, cap, rE, nBR, uE, vm, tip, nBR, uv.u1, vm, bE, nBR, uE, uv.v1, vDir, keyDir, tint, 0.90f, false);
}

void BuildWeaponFrame(const FVector &right, const FVector &fwd, const FVector &down,
                      float convRight, float convDown, float rollRad,
                      FVector &wr, FVector &wf, FVector &wd)
{
	const FVector wFwd = fwd + right * convRight + down * convDown;
	const float fLen = sqrtf(wFwd.X * wFwd.X + wFwd.Y * wFwd.Y + wFwd.Z * wFwd.Z);
	wf = fLen > 1e-4f ? (wFwd * (1.f / fLen)) : fwd;
	const FVector wrRaw(down.Y * wf.Z - down.Z * wf.Y, down.Z * wf.X - down.X * wf.Z, down.X * wf.Y - down.Y * wf.X);
	const float rLen = sqrtf(wrRaw.X * wrRaw.X + wrRaw.Y * wrRaw.Y + wrRaw.Z * wrRaw.Z);
	const FVector wr0 = rLen > 1e-4f ? (wrRaw * (-1.f / rLen)) : right;
	const FVector wd0(wr0.Y * wf.Z - wr0.Z * wf.Y, wr0.Z * wf.X - wr0.X * wf.Z, wr0.X * wf.Y - wr0.Y * wf.X);
	if (fabsf(rollRad) > 1e-5f)
	{
		const float cr = cosf(rollRad), sr = sinf(rollRad);
		wr = wr0 * cr + wd0 * sr;
		wd = wd0 * cr - wr0 * sr;
	}
	else
	{
		wr = wr0;
		wd = wd0;
	}
}

void RestoreWorldDrawState(LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!dev) return;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, (const D3DMATRIX *)&ENGINE.mWorldMatrices[viewpoint]);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetTexture(2, NULL);
	dev->SetTexture(3, NULL);
	dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
	dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
	dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	LT.InvalidateAllStates();
	LT.SetModulate(0);
	RENDERINFO.Apply();
}

void DrawWeaponAdditiveTris(LPDIRECT3DDEVICE9 dev, int viewpoint, const CeWorldTriVert *fv, int nf)
{
	if (!dev || !fv || nf < 3) return;
	D3DVIEWPORT9 svp, wvp;
	dev->GetViewport(&svp);
	wvp = svp; wvp.MinZ = 0.0f; wvp.MaxZ = 0.06f;
	dev->SetViewport(&wvp);
	D3DMATRIX worldId = {};
	worldId._11 = worldId._22 = worldId._33 = worldId._44 = 1.f;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, &worldId);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
	dev->SetRenderState(D3DRS_ZENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, nf / 3, fv, sizeof(CeWorldTriVert));
	dev->SetViewport(&svp);
	RestoreWorldDrawState(dev, viewpoint);
}

void EmitMuzzleFlashCone(CeWorldTriVert *fv, int *nf, int cap,
                         const FVector &mPos, const FVector &wr, const FVector &wf, const FVector &wd,
                         float sc, float lenMult, DWORD coreCol, DWORD tipCol)
{
	if (!fv || !nf || *nf + 12 > cap) return;
	const FVector axes[2] = {wr, wd};
	for (int a = 0; a < 2; ++a)
	{
		const FVector side = axes[a] * sc;
		const FVector tip = mPos + wf * (sc * lenMult);
		const FVector tail = mPos - wf * (sc * 0.4f);
		fv[(*nf)++] = {tail.X, tail.Y, tail.Z, coreCol};
		fv[(*nf)++] = {mPos.X + side.X, mPos.Y + side.Y, mPos.Z + side.Z, coreCol};
		fv[(*nf)++] = {tip.X, tip.Y, tip.Z, tipCol};
		fv[(*nf)++] = {tail.X, tail.Y, tail.Z, coreCol};
		fv[(*nf)++] = {tip.X, tip.Y, tip.Z, tipCol};
		fv[(*nf)++] = {mPos.X - side.X, mPos.Y - side.Y, mPos.Z - side.Z, coreCol};
	}
}

void DrawWeaponMeshBuffer(LPDIRECT3DDEVICE9 dev, int viewpoint, IDirect3DTexture9 *tex,
                          const CeWeaponVert *verts, int nVerts, bool weaponDepthRange)
{
	if (!dev || !verts || nVerts < 3) return;

	D3DVIEWPORT9 savedVp;
	if (weaponDepthRange)
	{
		dev->GetViewport(&savedVp);
		D3DVIEWPORT9 weaponVp = savedVp;
		weaponVp.MinZ = 0.0f;
		weaponVp.MaxZ = 0.06f;
		dev->SetViewport(&weaponVp);
	}

	D3DMATRIX worldId = {};
	worldId._11 = worldId._22 = worldId._33 = worldId._44 = 1.f;
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTransform(D3DTS_WORLD, &worldId);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetTexture(0, tex);
	dev->SetTexture(1, NULL);
	dev->SetTexture(2, NULL);
	dev->SetTexture(3, NULL);
	dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
	dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	if (tex)
	{
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	}
	else
	{
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	}
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, nVerts / 3, verts, sizeof(CeWeaponVert));

	if (weaponDepthRange)
		dev->SetViewport(&savedVp);
	RestoreWorldDrawState(dev, viewpoint);
}

struct CeInfantryWeaponAtlas
{
	CeUvQuad uvShroud, uvBody, uvBarrel, uvGlow;
	DWORD tShroud, tBody, tBarrel, tGlow;
};

// 1 & 3. Forseti Beam Rifle (pulse carbine + reflex optic) and Muspell Assault Rifle (hooded sights + steel bayonet).
void EmitStandardInfantryRifle(CeWeaponVert *verts, int *nVerts, int cap,
                               const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                               const FVector &vDir, const FVector &keyDir, float s,
                               bool muspell, const CeInfantryWeaponAtlas &at)
{
	// Rear shoulder stock + main lower receiver
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.026f * s, 0.058f * s, 0.072f * s, 0.38f, -1.18f * s,
	                 0.00f * s,  0.014f * s, 0.052f * s, 0.062f * s, 0.38f, -0.26f * s,
	                 at.uvBody, at.tBody, 0.92f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.014f * s, 0.052f * s, 0.062f * s, 0.38f, -0.26f * s,
	                 0.00f * s, -0.002f * s, 0.044f * s, 0.048f * s, 0.38f,  0.26f * s,
	                 at.uvBody, at.tBody, 0.96f);
	// Rear cheek-rest cowling + main swept armored upper cowling + fore-end heat shroud
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.038f * s, 0.066f * s, 0.040f * s, 0.46f, -1.18f * s,
	                 0.00f * s, -0.036f * s, 0.058f * s, 0.036f * s, 0.46f, -0.26f * s,
	                 at.uvShroud, at.tShroud, 1.02f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.036f * s, 0.058f * s, 0.036f * s, 0.46f, -0.26f * s,
	                 0.00f * s, -0.034f * s, 0.042f * s, 0.028f * s, 0.46f,  0.30f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.012f * s, 0.044f * s, 0.036f * s, 0.44f,  0.22f * s,
	                 0.00f * s, -0.014f * s, 0.030f * s, 0.024f * s, 0.46f,  0.42f * s,
	                 at.uvShroud, at.tShroud, 1.04f);
	// Turned cylindrical primary barrel + stepped muzzle brake crown
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.016f * s, 0.36f * s, 0.62f * s, 0.022f * s, 0.018f * s, 10,
	                 at.uvBarrel, at.tBarrel, 1.08f, false);
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.016f * s, 0.60f * s, 0.67f * s, 0.027f * s, 0.024f * s, 10,
	                 at.uvBody, at.tBody, 0.94f, true);
	if (muspell)
	{
		// Underbarrel gas/thermal tube + signature forged-steel bayonet blade
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.024f * s, 0.22f * s, 0.54f * s, 0.016f * s, 0.014f * s, 8,
		                 at.uvBody, at.tBody, 0.94f, true);
		EmitBayonetBlade(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.036f * s, 0.48f * s, 0.78f * s, 0.007f * s, 0.020f * s,
		                 at.uvBarrel, at.tBarrel);
		// Hooded iron-sight arch + glowing amber thermal vent
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, -0.076f * s, 0.030f * s, 0.018f * s, 0.38f, -0.20f * s,
		                 0.00f * s, -0.072f * s, 0.024f * s, 0.014f * s, 0.40f,  0.02f * s,
		                 at.uvBody, at.tBody, 0.96f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 -0.052f * s, -0.014f * s, 0.010f * s, 0.014f * s, 0.28f, -0.18f * s,
		                 -0.044f * s, -0.014f * s, 0.010f * s, 0.012f * s, 0.28f,  0.22f * s,
		                 at.uvGlow, at.tGlow, 1.0f, true);
	}
	else
	{
		// Underbarrel pulse capacitor + glowing cyan accelerator emitter ring
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.026f * s, 0.20f * s, 0.48f * s, 0.020f * s, 0.017f * s, 10,
		                 at.uvBarrel, at.tBarrel, 1.04f, false);
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, 0.026f * s, 0.48f * s, 0.56f * s, 0.018f * s, 0.014f * s, 8,
		                 at.uvGlow, at.tGlow, 1.0f, false, true);
		// Tubular reflex optic + mounting bridge + glowing cyan pulse cell strip
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, -0.084f * s, -0.18f * s, 0.12f * s, 0.024f * s, 0.026f * s, 10,
		                 at.uvBody, at.tBody, 1.02f, true);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 0.00f * s, -0.068f * s, 0.016f * s, 0.014f * s, 0.30f, -0.14f * s,
		                 0.00f * s, -0.068f * s, 0.015f * s, 0.013f * s, 0.30f,  0.08f * s,
		                 at.uvShroud, at.tShroud, 0.98f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 -0.054f * s, -0.020f * s, 0.010f * s, 0.013f * s, 0.28f, -0.18f * s,
		                 -0.044f * s, -0.018f * s, 0.010f * s, 0.011f * s, 0.28f,  0.24f * s,
		                 at.uvGlow, at.tGlow, 1.0f, true);
	}
	// Contoured lower handguard & grip
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.064f * s, 0.028f * s, 0.038f * s, 0.36f, -0.16f * s,
	                 0.00f * s, 0.052f * s, 0.024f * s, 0.026f * s, 0.38f,  0.10f * s,
	                 at.uvBody, at.tBody, 0.88f);
}

// 2. Forseti Plasma Grenade Thrown: sculpted Forseti armored forearm/gauntlet hand cradling a glowing
//    cyan-cored segmented Plasma Grenade ready to throw, with wind-up/throw animation.
void EmitForsetiPlasmaGrenade(CeWeaponVert *verts, int *nVerts, int cap,
                              const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                              const FVector &vDir, const FVector &keyDir, float s,
                              const CeInfantryWeaponAtlas &at, FVector &orbCenterOut)
{
	// Armored Forseti forearm vambrace entering smoothly off bottom-right edge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.06f * s,  0.22f * s, 0.088f * s, 0.072f * s, 0.44f, -1.16f * s,
	                 0.02f * s,  0.13f * s, 0.072f * s, 0.058f * s, 0.44f, -0.24f * s,
	                 at.uvShroud, at.tShroud, 1.02f);
	// Glowing cyan wrist seal collar & dark armored wrist joint
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.02f * s,  0.125f * s, 0.076f * s, 0.061f * s, 0.45f, -0.26f * s,
	                 0.015f * s, 0.118f * s, 0.074f * s, 0.058f * s, 0.45f, -0.20f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.015f * s, 0.118f * s, 0.064f * s, 0.052f * s, 0.42f, -0.20f * s,
	                 0.00f * s,  0.095f * s, 0.066f * s, 0.048f * s, 0.40f, -0.02f * s,
	                 at.uvBody, at.tBody, 0.94f);
	// Armored gloved palm cupping beneath the grenade
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.095f * s, 0.076f * s, 0.040f * s, 0.42f, -0.04f * s,
	                 0.00f * s,  0.082f * s, 0.086f * s, 0.032f * s, 0.42f,  0.18f * s,
	                 at.uvBody, at.tBody, 0.96f);
	// Opposing armored thumb curving up the left/camera-facing flank of the orb
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.072f * s, 0.065f * s, 0.024f * s, 0.024f * s, 0.42f, -0.02f * s,
	                 -0.118f * s, -0.015f * s, 0.020f * s, 0.020f * s, 0.42f,  0.14f * s,
	                 at.uvShroud, at.tShroud, 1.04f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.118f * s, -0.015f * s, 0.020f * s, 0.019f * s, 0.42f,  0.13f * s,
	                 -0.096f * s, -0.065f * s, 0.017f * s, 0.016f * s, 0.42f,  0.24f * s,
	                 at.uvBody, at.tBody, 0.98f);
	// Three sculpted armored fingers wrapping under & up the right/front of the orb
	for (int fi = 0; fi < 3; ++fi)
	{
		const float fy = (0.07f + float(fi) * 0.062f) * s;
		const float fx = (0.088f - float(fi) * 0.018f) * s;
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 fx,          0.065f * s, 0.020f * s, 0.020f * s, 0.42f, fy,
		                 fx * 1.18f, -0.025f * s, 0.018f * s, 0.018f * s, 0.42f, fy + 0.075f * s,
		                 at.uvShroud, at.tShroud, 1.02f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 fx * 1.18f, -0.025f * s, 0.017f * s, 0.017f * s, 0.42f, fy + 0.070f * s,
		                 fx * 0.88f, -0.078f * s, 0.014f * s, 0.014f * s, 0.42f, fy + 0.135f * s,
		                 at.uvBody, at.tBody, 0.96f);
	}

	// Segmented Glowing Plasma Grenade Orb nestled prominently in the palm
	const float gx = -0.008f * s, gy = 0.145f * s, gz = -0.048f * s;
	const float gr = 0.118f * s;
	orbCenterOut = base + wr * gx + wf * gy + wd * gz;
	// Inner glowing cyan plasma core sphere (visible across the wide equatorial containment band)
	EmitSegmentedSphere(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                    gx, gy, gz, gr, gr, gr, 6, 12, 0.0f, 3.14159265f,
	                    at.uvGlow, at.tGlow, 1.0f, true);
	// Upper & lower armored Forseti ceramic polar shells framing the glowing cyan equatorial core
	EmitSegmentedSphere(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                    gx, gy, gz, gr * 1.08f, gr * 1.08f, gr * 1.08f, 3, 12, 0.0f, 1.08f,
	                    at.uvShroud, at.tShroud, 1.08f, false);
	EmitSegmentedSphere(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                    gx, gy, gz, gr * 1.08f, gr * 1.08f, gr * 1.08f, 3, 12, 2.06f, 3.14159265f,
	                    at.uvShroud, at.tShroud, 0.96f, false);
	// Four vertical containment cage ribs arching across the glowing equator
	for (int rib = 0; rib < 4; ++rib)
	{
		const float th = float(rib) * 1.5707963f + 0.42f;
		const float ct = cosf(th), st = sinf(th);
		const float rRib = gr * 1.11f;
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 gx + ct * rRib, gz - gr * 0.56f, 0.013f * s, 0.048f * s, 0.36f, gy + st * rRib - 0.013f * s,
		                 gx + ct * rRib, gz + gr * 0.56f, 0.013f * s, 0.048f * s, 0.36f, gy + st * rRib + 0.013f * s,
		                 at.uvBody, at.tBody, 0.98f);
	}
	// Top armed primer cap + glowing cyan trigger ring (oriented upright along -wd)
	const FVector upAxis = wd * -1.f;
	EmitCylinderTube(verts, nVerts, cap, orbCenterOut, wr, upAxis, wf, vDir, keyDir,
	                 0.f, 0.f, gr * 0.92f, gr * 1.24f, 0.044f * s, 0.036f * s, 10,
	                 at.uvBarrel, at.tBarrel, 1.08f, false);
	EmitCylinderTube(verts, nVerts, cap, orbCenterOut, wr, upAxis, wf, vDir, keyDir,
	                 0.f, 0.f, gr * 1.22f, gr * 1.36f, 0.028f * s, 0.022f * s, 8,
	                 at.uvGlow, at.tGlow, 1.0f, false, true);
}

// 4. Muspell Wrist Blade: armored dark-iron Muspell gauntlet with twin serrated forged-steel wrist blades.
void EmitMuspellWristBlade(CeWeaponVert *verts, int *nVerts, int cap,
                           const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                           const FVector &vDir, const FVector &keyDir, float s,
                           const CeInfantryWeaponAtlas &at, FVector &bladeMidOut)
{
	// Heavy dark-iron armored forearm vambrace extending cleanly off bottom-right edge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.04f * s,  0.08f * s, 0.086f * s, 0.072f * s, 0.42f, -1.18f * s,
	                 0.01f * s,  0.04f * s, 0.074f * s, 0.062f * s, 0.42f, -0.16f * s,
	                 at.uvBody, at.tBody, 0.94f);
	// Burnished crimson-iron outer gauntlet armor plate + riveted dorsal guard
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.035f * s, 0.015f * s, 0.094f * s, 0.044f * s, 0.44f, -1.16f * s,
	                 0.010f * s, -0.005f * s, 0.082f * s, 0.038f * s, 0.44f, -0.08f * s,
	                 at.uvShroud, at.tShroud, 1.04f);
	// Clenched dark-iron gauntlet fist + crimson knuckle-guard ridge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.038f * s, 0.068f * s, 0.056f * s, 0.42f, -0.16f * s,
	                 -0.01f * s, 0.032f * s, 0.060f * s, 0.048f * s, 0.42f,  0.14f * s,
	                 at.uvBody, at.tBody, 0.96f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.01f * s, -0.012f * s, 0.064f * s, 0.022f * s, 0.36f, -0.02f * s,
	                 -0.01f * s, -0.016f * s, 0.056f * s, 0.018f * s, 0.38f,  0.18f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	// Twin-blade forged housing clamp + glowing molten-amber forge-vent slots
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.042f * s, 0.062f * s, 0.024f * s, 0.36f, -0.22f * s,
	                 0.00f * s, -0.040f * s, 0.054f * s, 0.022f * s, 0.36f,  0.26f * s,
	                 at.uvBody, at.tBody, 0.98f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.056f * s, 0.014f * s, 0.010f * s, 0.28f, -0.14f * s,
	                 0.00f * s, -0.054f * s, 0.012f * s, 0.009f * s, 0.28f,  0.22f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	// Twin parallel serrated forged-steel wrist blades (staggered twin fang tips!)
	const DWORD steelTint = ScaleRgb(at.tBarrel, 1.08f, 1.10f, 1.14f);
	EmitSerratedBlade(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                  -0.030f * s, -0.044f * s, 0.16f * s, 0.96f * s,
	                  0.010f * s, 0.036f * s, at.uvBarrel, steelTint);
	EmitSerratedBlade(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                  0.034f * s, -0.034f * s, 0.16f * s, 0.86f * s,
	                  0.010f * s, 0.032f * s, at.uvBarrel, steelTint);
	bladeMidOut = base + wf * (0.68f * s) + wd * (-0.040f * s);
}

// 5. Muspell Warrior Laser: heavy industrial twin-coil thermal/laser projector with wide armored
//    cowling, dual side-by-side cooling sleeves, and bright molten-amber emitter prongs.
void EmitMuspellWarriorLaser(CeWeaponVert *verts, int *nVerts, int cap,
                             const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                             const FVector &vDir, const FVector &keyDir, float s,
                             const CeInfantryWeaponAtlas &at, FVector &muzzleOut)
{
	// Heavy rear industrial power chassis extending off bottom-right edge
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s,  0.032f * s, 0.082f * s, 0.080f * s, 0.34f, -1.20f * s,
	                 0.00f * s,  0.022f * s, 0.078f * s, 0.072f * s, 0.34f,  0.22f * s,
	                 at.uvBody, at.tBody, 0.92f);
	// Broad heavy armored crimson-iron twin-shoulder cowling (unmistakably wider than Assault Rifle)
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.036f * s, 0.098f * s, 0.046f * s, 0.42f, -1.18f * s,
	                 0.00f * s, -0.036f * s, 0.092f * s, 0.042f * s, 0.42f, -0.18f * s,
	                 at.uvShroud, at.tShroud, 1.02f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.036f * s, 0.092f * s, 0.042f * s, 0.42f, -0.18f * s,
	                 0.00f * s, -0.032f * s, 0.082f * s, 0.036f * s, 0.42f,  0.26f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	// Stepped dorsal heatsink bridge & top molten-amber charge core
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.078f * s, 0.046f * s, 0.018f * s, 0.36f, -0.24f * s,
	                 0.00f * s, -0.072f * s, 0.038f * s, 0.015f * s, 0.38f,  0.20f * s,
	                 at.uvBody, at.tBody, 0.98f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.092f * s, 0.020f * s, 0.010f * s, 0.30f, -0.16f * s,
	                 0.00f * s, -0.088f * s, 0.018f * s, 0.009f * s, 0.30f,  0.16f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	// Dual side-by-side ribbed cylindrical cooling sleeves + dark-iron cooling collars
	const float sideOff[2] = {-0.048f * s, 0.048f * s};
	for (int k = 0; k < 2; ++k)
	{
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 sideOff[k], -0.014f * s, 0.16f * s, 0.62f * s, 0.029f * s, 0.026f * s, 10,
		                 at.uvBarrel, at.tBarrel, 1.06f, true);
		// Ribbed heat collars around each sleeve
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 sideOff[k], -0.014f * s, 0.30f * s, 0.36f * s, 0.036f * s, 0.036f * s, 10,
		                 at.uvShroud, at.tShroud, 1.02f, false);
		EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 sideOff[k], -0.014f * s, 0.48f * s, 0.54f * s, 0.035f * s, 0.035f * s, 10,
		                 at.uvBody, at.tBody, 0.96f, false);
	}
	// Glowing molten-amber central thermal core rail + left & right exposed accelerator coils
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.014f * s, 0.14f * s, 0.58f * s, 0.019f * s, 0.016f * s, 8,
	                 at.uvGlow, at.tGlow, 1.0f, false, true);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -0.088f * s, -0.014f * s, 0.013f * s, 0.016f * s, 0.28f, -0.20f * s,
	                 -0.080f * s, -0.014f * s, 0.012f * s, 0.014f * s, 0.28f,  0.24f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	// Tri-prong bright molten-amber emitter prongs extending past the twin sleeves
	const float prongX[3] = {-0.048f * s, 0.048f * s, 0.00f * s};
	const float prongZ[3] = {-0.034f * s, -0.034f * s, 0.032f * s};
	for (int p = 0; p < 3; ++p)
	{
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 prongX[p],          prongZ[p],          0.016f * s, 0.014f * s, 0.34f, 0.54f * s,
		                 prongX[p] * 0.72f,  prongZ[p] * 0.72f,  0.011f * s, 0.010f * s, 0.34f, 0.74f * s,
		                 at.uvBody, at.tBody, 0.96f);
		EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
		                 prongX[p] * 0.74f,  prongZ[p] * 0.74f,  0.012f * s, 0.011f * s, 0.34f, 0.70f * s,
		                 prongX[p] * 0.60f,  prongZ[p] * 0.60f,  0.009f * s, 0.008f * s, 0.34f, 0.80f * s,
		                 at.uvGlow, at.tGlow, 1.0f, true);
	}
	// Heavy underbarrel drum battery cell
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.068f * s, -0.10f * s, 0.36f * s, 0.036f * s, 0.034f * s, 10,
	                 at.uvBody, at.tBody, 0.90f, false);
	muzzleOut = base + wf * (0.76f * s) + wd * (-0.012f * s);
}

// 6. Muspell Commando Twin Assault Pistols: compact blaster helper emitted symmetrically in BOTH hands!
void EmitCompactMuspellPistol(CeWeaponVert *verts, int *nVerts, int cap,
                              const FVector &base, const FVector &wr, const FVector &wf, const FVector &wd,
                              const FVector &vDir, const FVector &keyDir, float s,
                              bool isLeft, const CeInfantryWeaponAtlas &at, FVector &muzzleOut)
{
	const float sideSign = isLeft ? 1.f : -1.f;	// +1 = inner flank facing camera
	// Armored Commando forearm gauntlet & gloved pistol grip entering cleanly off bottom corner
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 -sideSign * 0.045f * s, 0.25f * s, 0.062f * s, 0.056f * s, 0.42f, -0.96f * s,
	                 -sideSign * 0.010f * s, 0.14f * s, 0.048f * s, 0.048f * s, 0.40f, -0.18f * s,
	                 at.uvBody, at.tBody, 0.92f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.115f * s, 0.032f * s, 0.058f * s, 0.36f, -0.20f * s,
	                 0.00f * s, 0.058f * s, 0.030f * s, 0.042f * s, 0.36f, -0.02f * s,
	                 at.uvBody, at.tBody, 0.90f);
	// Compact lower blaster frame & forward under-rail
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, 0.018f * s, 0.034f * s, 0.036f * s, 0.38f, -0.22f * s,
	                 0.00f * s, 0.012f * s, 0.028f * s, 0.030f * s, 0.38f,  0.28f * s,
	                 at.uvBody, at.tBody, 0.96f);
	// Burnished crimson-iron beveled pistol slide
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.026f * s, 0.038f * s, 0.028f * s, 0.44f, -0.26f * s,
	                 0.00f * s, -0.024f * s, 0.032f * s, 0.024f * s, 0.44f,  0.34f * s,
	                 at.uvShroud, at.tShroud, 1.06f);
	// Rear & front iron sight blocks on top of slide
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.058f * s, 0.022f * s, 0.011f * s, 0.32f, -0.23f * s,
	                 0.00f * s, -0.056f * s, 0.018f * s, 0.010f * s, 0.32f, -0.15f * s,
	                 at.uvBody, at.tBody, 0.98f);
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.056f * s, 0.010f * s, 0.012f * s, 0.30f,  0.26f * s,
	                 0.00f * s, -0.055f * s, 0.009f * s, 0.011f * s, 0.30f,  0.32f * s,
	                 at.uvBody, at.tBody, 1.00f);
	// Stubby turned steel barrel + ported compensator muzzle crown
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.018f * s, 0.28f * s, 0.48f * s, 0.019f * s, 0.017f * s, 10,
	                 at.uvBarrel, at.tBarrel, 1.08f, false);
	EmitCylinderTube(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 0.00f * s, -0.018f * s, 0.45f * s, 0.53f * s, 0.024f * s, 0.021f * s, 10,
	                 at.uvBody, at.tBody, 0.94f, true);
	// Glowing amber thermal slide-rail indicator on camera-facing inner flank
	EmitSculptedHull(verts, nVerts, cap, base, wr, wf, wd, vDir, keyDir,
	                 sideSign * 0.037f * s, -0.016f * s, 0.008f * s, 0.010f * s, 0.28f, -0.14f * s,
	                 sideSign * 0.033f * s, -0.016f * s, 0.008f * s, 0.009f * s, 0.28f,  0.24f * s,
	                 at.uvGlow, at.tGlow, 1.0f, true);
	muzzleOut = base + wf * (0.58f * s) + wd * (-0.018f * s);
}

void DrawFirstPersonInfantryWeapon(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev) return;
	// Advance walk-bob, recoil, and weapon-switch raise animation smoothly in rendered time.
	const unsigned long long now = ViewNs();
	const float dt = gWeaponViewNs && now > gWeaponViewNs ? float(double(now - gWeaponViewNs) * 1.0e-9) : 0.016f;
	gWeaponViewNs = now;
	const FVector vel = u->GetVelocity();
	const float speedUps = sqrtf(vel.X * vel.X + vel.Y * vel.Y) * 20.f;
	const float yawDelta = CePlayUnitWrap(gLookYaw - gLastWeaponViewYaw);
	gLastWeaponViewYaw = gLookYaw;
	CePlayUnitWeaponViewStep(&gWeaponView, GAME.IsPaused() ? 0.f : dt, speedUps, yawDelta, false);

	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector eye = cam->GetPos();
	const FMatrix ori = cam->GetOrientation();
	const FVector right = ori.GetColumnX();
	const FVector fwd = ori.GetColumnY();
	const FVector down = ori.GetColumnZ();
	const FVector vDir = fwd * -1.f;
	// Camera-relative overhead/left-shoulder sunlight so receiver bevels and barrels always read crisply at every heading.
	const FVector keyRaw = (right * -0.45f - fwd * 0.34f - down * 0.82f);
	const float kLen = sqrtf(keyRaw.X * keyRaw.X + keyRaw.Y * keyRaw.Y + keyRaw.Z * keyRaw.Z);
	const FVector keyDir = kLen > 1e-4f ? (keyRaw * (1.f / kLen)) : FVector(0.f, 0.f, -1.f);

	CWeapon *activeW = SelectInfantryWeapon(u, false);
	const char *weaponName = (activeW && activeW->mData && activeW->mData->mName) ? activeW->mData->mName : "";
	const char *unitName = (u->GetUnitData() && u->GetUnitData()->mName) ? u->GetUnitData()->mName : "";
	const bool muspell = u->GetAllegiance() == 1;
	const CePlayUnitInfantryViewModel vm = CePlayUnitClassifyInfantryWeapon(muspell, weaponName, unitName);
	const bool useMuspellAtlas = (vm == CE_INF_VM_MUSPELL_ASSAULT_RIFLE ||
	                              vm == CE_INF_VM_MUSPELL_WRIST_BLADE ||
	                              vm == CE_INF_VM_MUSPELL_WARRIOR_LASER ||
	                              vm == CE_INF_VM_MUSPELL_TWIN_PISTOLS);
	IDirect3DTexture9 *tex = CePlayUnitTextures::Ensure(dev, useMuspellAtlas ? CE_PLAYUNIT_TEX_MUSPELL_RIFLE : CE_PLAYUNIT_TEX_FORSETI_RIFLE);

	// Atlas UV quadrants (inset 0.02 inside each quadrant to eliminate linear-filter border bleed)
	CeInfantryWeaponAtlas at;
	at.uvShroud = {0.02f, 0.02f, 0.48f, 0.48f};
	at.uvBody   = {0.52f, 0.02f, 0.98f, 0.48f};
	at.uvBarrel = {0.02f, 0.52f, 0.48f, 0.98f};
	at.uvGlow   = {0.52f, 0.52f, 0.98f, 0.98f};
	at.tShroud  = tex ? 0xfffafcff : (useMuspellAtlas ? 0xffa8422c : 0xff8eaad0);
	at.tBody    = tex ? 0xfff0f4f8 : (useMuspellAtlas ? 0xff4c3e3a : 0xff465a70);
	at.tBarrel  = tex ? 0xfffcfdff : (useMuspellAtlas ? 0xff9a928a : 0xffa6bcd2);
	at.tGlow    = tex ? 0xffffffff : (useMuspellAtlas ? 0xffff9a28 : 0xff54f0ff);

	// Compact ~48% scale tucked cleanly clear of center crosshair; smooth raise drop during weapon switch.
	const float s = 0.48f;
	const float switchDrop = gWeaponView.switchAnim * gWeaponView.switchAnim * 0.22f;
	const float bobX = (cosf(gWeaponView.bobPhase) * 0.012f * gWeaponView.bobAmp + gWeaponView.swayX) * s;
	const float bobZ = (gWeaponView.swayY) * s;

	static CeWeaponVert verts[4096];
	int nVerts = 0;
	CeWorldTriVert fv[48];
	int nf = 0;

	switch (vm)
	{
	case CE_INF_VM_FORSETI_PLASMA_GRENADE:
	{
		// Wind-up & forward throw recoil arc on fire
		const float r = gWeaponView.recoil;
		const float throwArc = sinf(r * 3.14159265f);
		const float pullBack = r > 0.55f ? -0.16f * ((r - 0.55f) / 0.45f) : (0.28f * throwArc);
		const float liftUp = -0.10f * throwArc;
		const FVector base = eye + right * (0.29f + bobX - 0.05f * throwArc)
		                         + fwd * (0.76f + pullBack * s)
		                         + down * (0.29f + bobZ + liftUp * s + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.14f, -0.04f + 0.18f * throwArc, -0.12f, wr, wf, wd);
		FVector orbCenter = base;
		EmitForsetiPlasmaGrenade(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, at, orbCenter);
		// Soft pulsing cyan plasma aura around the grenade core (brighter when throwing)
		const float pulse = 0.72f + 0.28f * sinf(gWeaponView.bobPhase * 2.2f) + 0.65f * gWeaponView.flash;
		const float auraSc = (0.048f + 0.022f * pulse) * s;
		const DWORD coreCol = gWeaponView.flash > 0.15f ? 0xffd0ffff : 0xff46c8e8;
		const DWORD tipCol  = 0x001090ff;
		EmitMuzzleFlashCone(fv, &nf, 48, orbCenter, wr, wf, wd, auraSc, 1.35f, coreCol, tipCol);
		EmitMuzzleFlashCone(fv, &nf, 48, orbCenter, wr, wf * -1.f, wd, auraSc, 1.35f, coreCol, tipCol);
		break;
	}
	case CE_INF_VM_MUSPELL_WRIST_BLADE:
	{
		// Crisp diagonal melee lunge & slash animation when firing
		const float slash = sinf(gWeaponView.recoil * 3.14159265f);
		const FVector base = eye + right * (0.29f + bobX - 0.22f * s * slash)
		                         + fwd * (0.77f + 0.34f * s * slash)
		                         + down * (0.27f + bobZ - 0.08f * s * slash + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.26f - 0.22f * slash, -0.05f + 0.10f * slash, -0.28f - 0.35f * slash, wr, wf, wd);
		FVector bladeMid = base;
		EmitMuspellWristBlade(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, at, bladeMid);
		if (gWeaponView.flash > 0.08f)
		{
			const float sc = (0.042f + 0.055f * gWeaponView.flash) * s;
			EmitMuzzleFlashCone(fv, &nf, 48, bladeMid, wr, wf, wd, sc, 3.2f, 0xffffe090, 0x00ff4408);
		}
		break;
	}
	case CE_INF_VM_MUSPELL_WARRIOR_LASER:
	{
		const float bobY = (-gWeaponView.recoil * 0.095f) * s;
		const float recZ = (gWeaponView.recoil * 0.018f) * s;
		const FVector base = eye + right * (0.32f + bobX)
		                         + fwd * (0.84f + bobY)
		                         + down * (0.30f + bobZ + recZ + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.12f, -0.065f - 0.04f * gWeaponView.recoil, 0.f, wr, wf, wd);
		FVector muzzle = base;
		EmitMuspellWarriorLaser(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, at, muzzle);
		if (gWeaponView.flash > 0.08f)
		{
			const float sc = (0.065f + 0.090f * gWeaponView.flash) * s;
			EmitMuzzleFlashCone(fv, &nf, 48, muzzle, wr, wf, wd, sc, 3.6f, 0xfffff6b4, 0x00ff6208);
		}
		break;
	}
	case CE_INF_VM_MUSPELL_TWIN_PISTOLS:
	{
		// Right-hand compact blaster (lower-right corner converging toward center)
		{
			const float rR = gWeaponView.recoilRight;
			const FVector baseR = eye + right * (0.31f + bobX)
			                          + fwd * (0.80f - rR * 0.11f * s)
			                          + down * (0.28f + bobZ - rR * 0.025f * s + switchDrop);
			FVector wrR, wfR, wdR;
			BuildWeaponFrame(right, fwd, down, -0.155f, -0.065f - rR * 0.14f, 0.06f, wrR, wfR, wdR);
			FVector muzzleR = baseR;
			EmitCompactMuspellPistol(verts, &nVerts, 4096, baseR, wrR, wfR, wdR, vDir, keyDir, s, false, at, muzzleR);
			if (gWeaponView.flashRight > 0.08f)
			{
				const float sc = (0.040f + 0.055f * gWeaponView.flashRight) * s;
				EmitMuzzleFlashCone(fv, &nf, 48, muzzleR, wrR, wfR, wdR, sc, 2.7f, 0xfffff0a0, 0x00ff5810);
			}
		}
		// Left-hand compact blaster (lower-left corner converging toward center, alternating recoil!)
		{
			const float rL = gWeaponView.recoilLeft;
			const FVector baseL = eye + right * (-0.31f + bobX)
			                          + fwd * (0.80f - rL * 0.11f * s)
			                          + down * (0.28f - bobZ * 0.6f - rL * 0.025f * s + switchDrop);
			FVector wrL, wfL, wdL;
			BuildWeaponFrame(right, fwd, down, 0.155f, -0.065f - rL * 0.14f, -0.06f, wrL, wfL, wdL);
			FVector muzzleL = baseL;
			EmitCompactMuspellPistol(verts, &nVerts, 4096, baseL, wrL, wfL, wdL, vDir, keyDir, s, true, at, muzzleL);
			if (gWeaponView.flashLeft > 0.08f)
			{
				const float sc = (0.040f + 0.055f * gWeaponView.flashLeft) * s;
				EmitMuzzleFlashCone(fv, &nf, 48, muzzleL, wrL, wfL, wdL, sc, 2.7f, 0xfffff0a0, 0x00ff5810);
			}
		}
		break;
	}
	case CE_INF_VM_MUSPELL_ASSAULT_RIFLE:
	case CE_INF_VM_FORSETI_BEAM_RIFLE:
	default:
	{
		const bool isMuspellRifle = (vm == CE_INF_VM_MUSPELL_ASSAULT_RIFLE);
		const float bobY = (-gWeaponView.recoil * 0.085f) * s;
		const float recZ = (gWeaponView.recoil * 0.014f) * s;
		const FVector base = eye + right * (0.31f + bobX)
		                         + fwd * (0.86f + bobY)
		                         + down * (0.29f + bobZ + recZ + switchDrop);
		FVector wr, wf, wd;
		BuildWeaponFrame(right, fwd, down, -0.115f, -0.065f, 0.f, wr, wf, wd);
		EmitStandardInfantryRifle(verts, &nVerts, 4096, base, wr, wf, wd, vDir, keyDir, s, isMuspellRifle, at);
		if (gWeaponView.flash > 0.08f)
		{
			const float sc = (0.045f + 0.065f * gWeaponView.flash) * s;
			const FVector mPos = base + wf * (0.75f * s) + wd * (-0.018f * s);
			const DWORD coreCol = isMuspellRifle ? 0xfffff0a0 : 0xffd8ffff;
			const DWORD tipCol  = isMuspellRifle ? 0x00ff5810 : 0x0020b8ff;
			EmitMuzzleFlashCone(fv, &nf, 48, mPos, wr, wf, wd, sc, 2.8f, coreCol, tipCol);
		}
		break;
	}
	}

	DrawWeaponMeshBuffer(dev, viewpoint, tex, verts, nVerts, true);
	if (nf >= 3)
		DrawWeaponAdditiveTris(dev, viewpoint, fv, nf);
}

void DrawFirstPersonVehicleBarrel(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev) return;
	// First attempt: render the unit's REAL animated, textured turret barrel sub-meshes via patch 0356.
	CRenderThing *rtBase = u->GetRenderThing();
	gFirstPersonBarrelDrawn = 0;
	if (rtBase && rtBase->GetRTMesh())
	{
		CRTMesh *rtm = (CRTMesh *)rtBase;
		FVector offset = ZERO_FVECTOR;
		FMatrix ori = ID_FMATRIX;
		gFirstPersonBarrelPass = true;
		gFirstPersonBarrelThing = (const void *)(const IRenderableThing *)u;
		RENDERINFO.SetLightingEnabled(TRUE);
		RENDERINFO.Apply();
		CMeshRenderer::Render(&offset, &ori, rtm->mMesh, u, rtm, rtm->mUnknown24, false, 0);
		RENDERQUEUE.Render();
		RENDERINFO.SetLightingEnabled(FALSE);
		RENDERINFO.Apply();
		gFirstPersonBarrelPass = false;
		gFirstPersonBarrelThing = NULL;
		RestoreWorldDrawState(dev, viewpoint);
	}
	if (gFirstPersonBarrelDrawn > 0) return;

	// Textured beveled & cylindrical gun hood fallback only for vehicles whose mesh lacks separate named barrel parts.
	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector eye = cam->GetPos();
	const FMatrix ori = cam->GetOrientation();
	const FVector right = ori.GetColumnX(), fwd = ori.GetColumnY(), down = ori.GetColumnZ();
	const FVector vDir = fwd * -1.f;
	const FVector keyRaw = (right * -0.42f - fwd * 0.36f - down * 0.83f);
	const float kLen = sqrtf(keyRaw.X * keyRaw.X + keyRaw.Y * keyRaw.Y + keyRaw.Z * keyRaw.Z);
	const FVector keyDir = kLen > 1e-4f ? (keyRaw * (1.f / kLen)) : FVector(0.f, 0.f, -1.f);
	const bool muspell = u->GetAllegiance() == 1;
	IDirect3DTexture9 *tex = CePlayUnitTextures::Ensure(dev, muspell ? CE_PLAYUNIT_TEX_MUSPELL_RIFLE : CE_PLAYUNIT_TEX_FORSETI_RIFLE);
	const CeUvQuad uvShroud = {0.02f, 0.02f, 0.48f, 0.48f};
	const CeUvQuad uvBarrel = {0.02f, 0.52f, 0.48f, 0.98f};
	const CeUvQuad uvGlow   = {0.52f, 0.52f, 0.98f, 0.98f};
	const DWORD tShroud = tex ? 0xfffafcff : (muspell ? 0xffa8422c : 0xff8eaad0);
	const DWORD tBarrel = tex ? 0xfffcfdff : (muspell ? 0xff9a928a : 0xffa6bcd2);
	const DWORD tGlow   = tex ? 0xffffffff : (muspell ? 0xffff9a28 : 0xff54f0ff);
	const FVector base = eye + fwd * 1.80f + down * 0.44f;
	CeWeaponVert verts[640];
	int nVerts = 0;
	EmitSculptedHull(verts, &nVerts, 640, base, right, fwd, down, vDir, keyDir,
	                 0.0f, 0.00f, 0.16f, 0.09f, 0.40f, -0.50f,
	                 0.0f, 0.01f, 0.12f, 0.07f, 0.42f,  0.48f, uvShroud, tShroud, 0.96f);
	EmitCylinderTube(verts, &nVerts, 640, base, right, fwd, down, vDir, keyDir,
	                 0.0f, 0.01f, 0.42f, 1.38f, 0.072f, 0.058f, 10, uvBarrel, tBarrel, 1.04f, true);
	EmitSculptedHull(verts, &nVerts, 640, base, right, fwd, down, vDir, keyDir,
	                 0.0f, -0.095f, 0.045f, 0.016f, 0.30f, -0.08f,
	                 0.0f, -0.090f, 0.038f, 0.014f, 0.30f,  0.34f, uvGlow, tGlow, 1.0f, true);
	DrawWeaponMeshBuffer(dev, viewpoint, tex, verts, nVerts, false);
}

void DrawBallisticArcWorld(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev || !gBallisticArc.valid || gBallisticArc.count < 2) return;
	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector camPos = cam->GetPos();
	const CePlayUnitHudPalette pal = CePlayUnitHudPaletteFor((int)u->GetAllegiance());

	dev->SetTransform(D3DTS_WORLD, (const D3DMATRIX *)&ENGINE.mWorldMatrices[viewpoint]);
	dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&ENGINE.mViewMatrices[viewpoint]);
	dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&ENGINE.mProjectionMatrices[viewpoint]);
	dev->SetVertexShader(NULL);
	dev->SetPixelShader(NULL);
	dev->SetTexture(0, NULL);
	dev->SetTexture(1, NULL);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
	dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	dev->SetRenderState(D3DRS_ZENABLE, TRUE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);

	// 1. Glowing camera-facing 3D ballistic trajectory ribbon from muzzle to predicted impact.
	CeWorldTriVert ribbon[kCePlayUnitArcMaxPoints * 2];
	const int n = gBallisticArc.count;
	for (int i = 0; i < n; ++i)
	{
		const CePlayUnitBallisticPoint &pt = gBallisticArc.pts[i];
		const CePlayUnitBallisticPoint &p0 = gBallisticArc.pts[i > 0 ? i - 1 : 0];
		const CePlayUnitBallisticPoint &p1 = gBallisticArc.pts[i + 1 < n ? i + 1 : n - 1];
		const FVector tang(p1.x - p0.x, p1.y - p0.y, p1.z - p0.z);
		const FVector toCam(camPos.X - pt.x, camPos.Y - pt.y, camPos.Z - pt.z);
		// Side vector = tangent x toCam
		FVector side(tang.Y * toCam.Z - tang.Z * toCam.Y,
		             tang.Z * toCam.X - tang.X * toCam.Z,
		             tang.X * toCam.Y - tang.Y * toCam.X);
		const float sl = sqrtf(side.X * side.X + side.Y * side.Y + side.Z * side.Z);
		const float dist = sqrtf(toCam.X * toCam.X + toCam.Y * toCam.Y + toCam.Z * toCam.Z);
		const float frac = float(i) / float(n - 1);
		const float muzzleTaper = 0.38f + 0.62f * (frac < 0.25f ? (frac / 0.25f) : 1.0f);
		const float halfW = (0.19f + (dist > 22.f ? (dist - 22.f) * 0.0038f : 0.f)) * muzzleTaper;
		if (sl > 1e-4f) side = side * (halfW / sl);
		else side = FVector(halfW, 0.f, 0.f);
		const DWORD baseRgb = (frac > 0.80f) ? (pal.arcImpact & 0x00ffffffu) : (pal.arcMain & 0x00ffffffu);
		const DWORD alpha = (frac < 0.12f) ? 0x38u : (frac < 0.28f ? 0x7cu : (frac > 0.85f ? 0xdcu : 0xb4u));
		const DWORD col = (alpha << 24) | baseRgb;
		ribbon[i * 2 + 0] = {pt.x - side.X, pt.y - side.Y, pt.z - side.Z, col};
		ribbon[i * 2 + 1] = {pt.x + side.X, pt.y + side.Y, pt.z + side.Z, col};
	}
	dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, (n - 1) * 2, ribbon, sizeof(CeWorldTriVert));

	// 2. Terrain-hugging 3D impact target ring + cross ticks at predicted landing point.
	if (gBallisticArc.hitsGround)
	{
		const float ix = gBallisticArc.impact[0], iy = gBallisticArc.impact[1];
		const float waterZ = MAP.GetWaterLevel();
		const int segs = 28;
		const float radii[2] = {6.0f, 2.2f};
		const float widths[2] = {0.55f, 0.35f};
		const DWORD cols[2] = {(0xd8u << 24) | (pal.arcImpact & 0x00ffffffu), (0xe8u << 24) | (pal.arcMain & 0x00ffffffu)};
		for (int ring = 0; ring < 2; ++ring)
		{
			CeWorldTriVert rv[(28 + 1) * 2];
			const float rIn = radii[ring] - widths[ring];
			const float rOut = radii[ring] + widths[ring];
			for (int k = 0; k <= segs; ++k)
			{
				const float a = float(k) * (6.2831853f / float(segs));
				const float ca = cosf(a), sa = sinf(a);
				const float x0 = ix + ca * rIn,  y0 = iy + sa * rIn;
				const float x1 = ix + ca * rOut, y1 = iy + sa * rOut;
				float g0 = TerrainHeight(NULL, x0, y0); if (waterZ < g0) g0 = waterZ;
				float g1 = TerrainHeight(NULL, x1, y1); if (waterZ < g1) g1 = waterZ;
				rv[k * 2 + 0] = {x0, y0, g0 - 0.38f, cols[ring]};
				rv[k * 2 + 1] = {x1, y1, g1 - 0.38f, cols[ring]};
			}
			dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, segs * 2, rv, sizeof(CeWorldTriVert));
		}
	}

	RestoreWorldDrawState(dev, viewpoint);
}

void DrawFirstPersonAircraftCockpit(CUnit *u, LPDIRECT3DDEVICE9 dev, int viewpoint)
{
	if (!u || !dev) return;
	const unsigned long long now = ViewNs();
	const float dt = gWeaponViewNs && now > gWeaponViewNs ? float(double(now - gWeaponViewNs) * 1.0e-9) : 0.016f;
	gWeaponViewNs = now;
	const float yawDelta = CePlayUnitWrap(gLookYaw - gLastWeaponViewYaw);
	gLastWeaponViewYaw = gLookYaw;
	CePlayUnitWeaponViewStep(&gWeaponView, GAME.IsPaused() ? 0.f : dt, 0.f, yawDelta, false);

	CCamera *cam = ENGINE.GetCamera();
	if (!cam) return;
	const FVector eye = cam->GetPos();
	const FMatrix ori = cam->GetOrientation();
	const FVector right = ori.GetColumnX();
	const FVector fwd = ori.GetColumnY();
	const FVector down = ori.GetColumnZ();
	const FVector vDir = fwd * -1.f;
	const FVector keyRaw = (right * -0.38f - fwd * 0.36f - down * 0.85f);
	const float kLen = sqrtf(keyRaw.X * keyRaw.X + keyRaw.Y * keyRaw.Y + keyRaw.Z * keyRaw.Z);
	const FVector keyDir = kLen > 1e-4f ? (keyRaw * (1.f / kLen)) : FVector(0.f, 0.f, -1.f);

	const bool muspell = u->GetAllegiance() == 1;
	IDirect3DTexture9 *tex = CePlayUnitTextures::Ensure(dev, muspell ? CE_PLAYUNIT_TEX_MUSPELL_RIFLE : CE_PLAYUNIT_TEX_FORSETI_RIFLE);
	const CeUvQuad uvShroud = {0.02f, 0.02f, 0.48f, 0.48f};
	const CeUvQuad uvBody   = {0.52f, 0.02f, 0.98f, 0.48f};
	const CeUvQuad uvBarrel = {0.02f, 0.52f, 0.48f, 0.98f};
	const CeUvQuad uvGlow   = {0.52f, 0.52f, 0.98f, 0.98f};
	const DWORD tShroud = tex ? 0xfffafcff : (muspell ? 0xffa8422c : 0xff8eaad0);
	const DWORD tBody   = tex ? 0xfff0f4f8 : (muspell ? 0xff4c3e3a : 0xff465a70);
	const DWORD tBarrel = tex ? 0xfffcfdff : (muspell ? 0xff9a928a : 0xffa6bcd2);
	const DWORD tGlow   = tex ? 0xffffffff : (muspell ? 0xffff9a28 : 0xff54f0ff);

	static CeWeaponVert verts[2048];
	int nVerts = 0;
	CeWorldTriVert fv[32];
	int nf = 0;

	const float swayX = gWeaponView.swayX * 0.45f;
	const FVector noseBase = eye + right * swayX + fwd * 1.32f + down * 0.42f;
	// Forward armored nose cowling & anti-glare instrument coaming below the open sightline.
	EmitSculptedHull(verts, &nVerts, 2048, noseBase, right, fwd, down, vDir, keyDir,
	                 0.0f,  0.05f, 0.46f, 0.11f, 0.42f, -0.46f,
	                 0.0f,  0.08f, 0.24f, 0.08f, 0.44f,  0.96f, uvBody, tBody, 0.94f);
	EmitSculptedHull(verts, &nVerts, 2048, noseBase, right, fwd, down, vDir, keyDir,
	                 0.0f, -0.02f, 0.34f, 0.045f, 0.44f, -0.36f,
	                 0.0f,  0.02f, 0.16f, 0.035f, 0.46f,  0.92f, uvShroud, tShroud, 1.04f);
	// Illuminated HUD collimator sight lip along top of coaming (well clear of centre crosshair).
	EmitSculptedHull(verts, &nVerts, 2048, noseBase, right, fwd, down, vDir, keyDir,
	                 0.0f, -0.062f, 0.13f, 0.012f, 0.32f, -0.18f,
	                 0.0f, -0.048f, 0.09f, 0.010f, 0.32f,  0.16f, uvGlow, tGlow, 1.0f, true);

	// Left and right swept canopy frame struts framing the peripheral cockpit glass.
	for (int side = 0; side < 2; ++side)
	{
		const float sgn = side == 0 ? -1.f : 1.f;
		EmitSculptedHull(verts, &nVerts, 2048, eye + right * swayX, right, fwd, down, vDir, keyDir,
		                 sgn * 0.72f, -0.46f, 0.026f, 0.032f, 0.36f, 0.78f,
		                 sgn * 0.44f,  0.38f, 0.032f, 0.036f, 0.38f, 1.24f, uvBody, tBody, 0.92f);
		EmitSculptedHull(verts, &nVerts, 2048, eye + right * swayX, right, fwd, down, vDir, keyDir,
		                 sgn * 0.695f, -0.44f, 0.008f, 0.012f, 0.30f, 0.80f,
		                 sgn * 0.425f,  0.36f, 0.009f, 0.014f, 0.30f, 1.22f, uvGlow, tGlow, 1.0f, true);
	}

	// Twin forward-converging nose/wing-root autocannons on armed aircraft (omitted on unarmed dropships).
	if (FireWeapon(u, false) != NULL)
	{
		const float rec = gWeaponView.recoil * 0.11f;
		for (int side = 0; side < 2; ++side)
		{
			const float sgn = side == 0 ? -1.f : 1.f;
			const FVector gunBase = eye + right * (sgn * 0.44f + swayX)
			                            + fwd * (1.24f - rec)
			                            + down * 0.33f;
			FVector wr, wf, wd;
			BuildWeaponFrame(right, fwd, down, -sgn * 0.045f, -0.025f, 0.f, wr, wf, wd);
			EmitSculptedHull(verts, &nVerts, 2048, gunBase, wr, wf, wd, vDir, keyDir,
			                 0.0f, 0.00f, 0.068f, 0.052f, 0.40f, -0.34f,
			                 0.0f, 0.00f, 0.054f, 0.044f, 0.42f,  0.32f, uvShroud, tShroud, 1.02f);
			EmitCylinderTube(verts, &nVerts, 2048, gunBase, wr, wf, wd, vDir, keyDir,
			                 0.0f, 0.00f, 0.26f, 0.94f, 0.032f, 0.026f, 10, uvBarrel, tBarrel, 1.08f, true);
			EmitSculptedHull(verts, &nVerts, 2048, gunBase, wr, wf, wd, vDir, keyDir,
			                 -sgn * 0.048f, -0.012f, 0.010f, 0.010f, 0.30f, -0.10f,
			                 -sgn * 0.042f, -0.010f, 0.009f, 0.009f, 0.30f,  0.26f, uvGlow, tGlow, 1.0f, true);
			if (gWeaponView.flash > 0.08f)
			{
				const float sc = 0.038f + 0.052f * gWeaponView.flash;
				const FVector mPos = gunBase + wf * 0.98f;
				const DWORD coreCol = muspell ? 0xfffff0a0 : 0xffd8ffff;
				const DWORD tipCol  = muspell ? 0x00ff5810 : 0x0020b8ff;
				EmitMuzzleFlashCone(fv, &nf, 32, mPos, wr, wf, wd, sc, 2.9f, coreCol, tipCol);
			}
		}
	}

	DrawWeaponMeshBuffer(dev, viewpoint, tex, verts, nVerts, true);
	if (nf >= 3)
		DrawWeaponAdditiveTris(dev, viewpoint, fv, nf);
}
}

extern "C" void PortCePlayUnitDrawWorld(int viewpoint)
{
	if (viewpoint != 0 || gMirrorPass || !gDriving || !gCamera || GAME.GetCamera(0) != gCamera || GAME.GetCurrentLevel() != gLevel || !Allowed(true))
		return;
	if (PortCePhotoOn() || GAME.GetGameState() != GAME_STATE_PLAYING)
		return;
	CUnit *u = Held();
	if (!u || u != gUnit || u->IsDying()) return;
	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	if (!dev) return;

	if (gBallisticArc.valid && gBallisticArc.count >= 2)
		DrawBallisticArcWorld(u, dev, viewpoint);

	const bool inFirstPerson = gFootFirstPerson || !gUnitViewMade || !gUnitViewRig.valid || gUnitViewState.rail > 1.f;
	if (UnitViewHidesBody() && inFirstPerson && !gSpotter.enabled)
	{
		if (gOnFoot)
			DrawFirstPersonInfantryWeapon(u, dev, viewpoint);
		else if (gDrivenClass == CE_PLAYUNIT_CLASS_AIRCRAFT)
			DrawFirstPersonAircraftCockpit(u, dev, viewpoint);
		else
			DrawFirstPersonVehicleBarrel(u, dev, viewpoint);
	}
}


#endif
