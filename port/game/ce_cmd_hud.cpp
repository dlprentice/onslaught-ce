// SPDX-License-Identifier: GPL-3.0-only
// Commander Mode RTS HUD renderer: faction-symmetric translucent glass command bar
// with true 9-slice mirrored holographic capsule brackets, fixed-scale truncated card
// typography, crisp clickable button borders, and high-contrast Forseti/Muspell palettes.

#include "ce_cmd_hud.h"
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined(CE_VERSION) && !defined(CE_COMMANDER_CAMERA_INTEGRATION)
#define CE_CMD_HUD_USE_D3D9 1
#include "common.h"
#include "ltshell.h"
#include "renderinfo.h"
#endif

namespace
{
void SafeBox(const CeCmdHudDrawOps &draw, float x, float y, float w, float h, std::uint32_t colour)
{
	if (w > 0.f && h > 0.f) draw.box(x, y, w, h, colour);
}

void SafeOutline(const CeCmdHudDrawOps &draw, float x, float y, float w, float h, float t, std::uint32_t colour)
{
	if (w > 0.f && h > 0.f && t > 0.f) draw.outline(x, y, w, h, t, colour);
}

std::uint32_t WithAlpha(std::uint32_t colour, std::uint32_t alphaByte)
{
	return ((alphaByte & 0xffu) << 24) | (colour & 0x00ffffffu);
}

#ifdef CE_CMD_HUD_USE_D3D9
std::uint32_t ScaleAlpha(std::uint32_t colour, float factor)
{
	if (!(factor > 0.f)) return colour & 0x00ffffffu;
	if (factor > 1.f) factor = 1.f;
	std::uint32_t a = static_cast<std::uint32_t>(float((colour >> 24) & 0xffu) * factor + 0.5f);
	if (a > 255u) a = 255u;
	return (a << 24) | (colour & 0x00ffffffu);
}

std::uint32_t LerpColor(std::uint32_t c0, std::uint32_t c1, float t)
{
	if (!(t > 0.f)) return c0;
	if (t >= 1.f) return c1;
	const auto ch = [t](std::uint32_t a, std::uint32_t b) -> std::uint32_t {
		const float v = float(a) + (float(b) - float(a)) * t;
		const int iv = static_cast<int>(v + 0.5f);
		return iv <= 0 ? 0u : (iv >= 255 ? 255u : static_cast<std::uint32_t>(iv));
	};
	const std::uint32_t a = ch((c0 >> 24) & 0xffu, (c1 >> 24) & 0xffu);
	const std::uint32_t r = ch((c0 >> 16) & 0xffu, (c1 >> 16) & 0xffu);
	const std::uint32_t g = ch((c0 >> 8) & 0xffu, (c1 >> 8) & 0xffu);
	const std::uint32_t b = ch(c0 & 0xffu, c1 & 0xffu);
	return (a << 24) | (r << 16) | (g << 8) | b;
}

struct CeCmdHudVertex
{
	float x, y, z, rhw;
	DWORD color;
};

struct CeCmdHudTriBatch
{
	static constexpr int kMaxVerts = 3072;
	CeCmdHudVertex verts[kMaxVerts];
	int count = 0;

	void Flush(LPDIRECT3DDEVICE9 dev)
	{
		if (count >= 3 && dev)
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, count / 3, verts, sizeof(CeCmdHudVertex));
		count = 0;
	}

	void AddTri(LPDIRECT3DDEVICE9 dev, const CeCmdHudVertex &a, const CeCmdHudVertex &b, const CeCmdHudVertex &c)
	{
		if (count + 3 > kMaxVerts) Flush(dev);
		verts[count++] = a;
		verts[count++] = b;
		verts[count++] = c;
	}

	void AddFan(LPDIRECT3DDEVICE9 dev, const CeCmdHudVertex *fan, int n)
	{
		for (int i = 1; i + 1 < n; ++i)
			AddTri(dev, fan[0], fan[i], fan[i + 1]);
	}

	void AddStrip(LPDIRECT3DDEVICE9 dev, const CeCmdHudVertex *strip, int n)
	{
		for (int i = 0; i + 2 < n; ++i)
			AddTri(dev, strip[i], strip[i + 1], strip[i + 2]);
	}

	void AddRect(LPDIRECT3DDEVICE9 dev, float x, float y, float w, float h, float z, std::uint32_t col)
	{
		if (w <= 0.f || h <= 0.f) return;
		const CeCmdHudVertex v0 = {x,     y,     z, 1.f, col};
		const CeCmdHudVertex v1 = {x + w, y,     z, 1.f, col};
		const CeCmdHudVertex v2 = {x,     y + h, z, 1.f, col};
		const CeCmdHudVertex v3 = {x + w, y + h, z, 1.f, col};
		AddTri(dev, v0, v1, v2);
		AddTri(dev, v1, v3, v2);
	}
};

void BeginUntextured2D()
{
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	LT.SRS(D3DRS_LIGHTING, FALSE);
	LT.SRS(D3DRS_FOGENABLE, FALSE);
	LT.SRS(D3DRS_ALPHATESTENABLE, FALSE);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.SRS(D3DRS_ZENABLE, FALSE);
	LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_NONE);
	LT.SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
}

void EndUntextured2D()
{
	LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
	LT.SRS(D3DRS_ZENABLE, TRUE);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	LT.SetModulate(0);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ALPHAREF, 8);
}

// Emits a smooth 4-way symmetric rounded-capsule glass fill into batch.
void EmitRoundedGlassFillD3D(LPDIRECT3DDEVICE9 dev, CeCmdHudTriBatch &batch, const CeCmdHudNineSlice &ns, float inset,
                             std::uint32_t topCol, std::uint32_t botCol)
{
	static constexpr int kSegs = 8;
	const float rFill = ns.radius - inset > 1.f ? (ns.radius - inset) : 1.f;
	const float cx = ns.x + ns.w * 0.5f;
	const float cy = ns.y + ns.h * 0.5f;
	const float invH = ns.h > 1.f ? (1.f / ns.h) : 0.f;

	float tlx[kSegs + 1], tly[kSegs + 1];
	for (int k = 0; k <= kSegs; ++k)
	{
		const float th = 3.14159265f + (1.57079633f * float(k) / float(kSegs));
		tlx[k] = ns.leftCenterX + rFill * std::cos(th);
		tly[k] = ns.topCenterY + rFill * std::sin(th);
	}

	CeCmdHudVertex fan[1 + (kSegs + 1) * 4 + 1];
	int n = 0;
	fan[n++] = {cx, cy, 0.009f, 1.f, LerpColor(topCol, botCol, 0.5f)};
	auto emit = [&](float px, float py) {
		const float fy = (py - ns.y) * invH;
		fan[n++] = {px, py, 0.009f, 1.f, LerpColor(topCol, botCol, fy)};
	};
	for (int k = 0; k <= kSegs; ++k) emit(tlx[k], tly[k]);
	for (int k = kSegs; k >= 0; --k) emit(2.f * cx - tlx[k], tly[k]);
	for (int k = 0; k <= kSegs; ++k) emit(2.f * cx - tlx[k], 2.f * cy - tly[k]);
	for (int k = kSegs; k >= 0; --k) emit(tlx[k], 2.f * cy - tly[k]);
	fan[n++] = fan[1];

	batch.AddFan(dev, fan, n);
}

// Emits a closed 4-way symmetric rounded border strip into batch.
void EmitRoundedBorderLoopD3D(LPDIRECT3DDEVICE9 dev, CeCmdHudTriBatch &batch, const CeCmdHudNineSlice &ns, float inset,
                              float thickness, std::uint32_t col)
{
	static constexpr int kSegs = 6;
	const float rOut = ns.radius - inset > 1.f ? (ns.radius - inset) : 1.f;
	const float rIn = rOut - thickness > 0.25f ? (rOut - thickness) : 0.25f;
	const float cx = ns.x + ns.w * 0.5f;
	const float cy = ns.y + ns.h * 0.5f;

	float ox[kSegs + 1], oy[kSegs + 1], ix[kSegs + 1], iy[kSegs + 1];
	for (int k = 0; k <= kSegs; ++k)
	{
		const float th = 3.14159265f + (1.57079633f * float(k) / float(kSegs));
		const float c = std::cos(th), s = std::sin(th);
		ox[k] = ns.leftCenterX + rOut * c;
		oy[k] = ns.topCenterY + rOut * s;
		ix[k] = ns.leftCenterX + rIn * c;
		iy[k] = ns.topCenterY + rIn * s;
	}

	CeCmdHudVertex strip[((kSegs + 1) * 4 + 1) * 2];
	int n = 0;
	auto emitPair = [&](float pxo, float pyo, float pxi, float pyi) {
		strip[n++] = {pxo, pyo, 0.0085f, 1.f, col};
		strip[n++] = {pxi, pyi, 0.0085f, 1.f, col};
	};
	for (int k = 0; k <= kSegs; ++k) emitPair(ox[k], oy[k], ix[k], iy[k]);
	for (int k = kSegs; k >= 0; --k) emitPair(2.f * cx - ox[k], oy[k], 2.f * cx - ix[k], iy[k]);
	for (int k = 0; k <= kSegs; ++k) emitPair(2.f * cx - ox[k], 2.f * cy - oy[k], 2.f * cx - ix[k], 2.f * cy - iy[k]);
	for (int k = kSegs; k >= 0; --k) emitPair(ox[k], 2.f * cy - oy[k], ix[k], 2.f * cy - iy[k]);
	strip[n++] = strip[0];
	strip[n++] = strip[1];

	batch.AddStrip(dev, strip, n);
}

// Emits one side (mirror == false -> left, mirror == true -> exact right mirror across cx)
// of a true 9-slice glowing curved capsule bracket into batch.
void EmitBracketSideD3D(LPDIRECT3DDEVICE9 dev, CeCmdHudTriBatch &batch, const CeCmdHudNineSlice &ns, bool mirrorRight,
                        float halfW, std::uint32_t col)
{
	static constexpr int kSegs = 8;
	const float cx = ns.x + ns.w * 0.5f;
	const float cy = ns.y + ns.h * 0.5f;
	const float coreHalf = ns.strokeWidth * 0.5f;
	const float rMid = ns.radius - ns.glowPad - coreHalf > 1.f ? (ns.radius - ns.glowPad - coreHalf) : 1.f;
	const float lipLen = ns.bodySpanW * 0.14f < ns.radius * 0.60f ? (ns.bodySpanW * 0.14f) : (ns.radius * 0.60f);

	struct SpinePt { float x, y, nx, ny, scaleW; };
	SpinePt pts[2 + (kSegs + 1) * 2];
	int count = 0;

	if (lipLen > 1.f)
		pts[count++] = {ns.leftCenterX + lipLen, ns.topCenterY - rMid, 0.f, -1.f, 0.35f};

	for (int k = kSegs; k >= 0; --k)
	{
		const float frac = float(k) / float(kSegs);
		const float th = 3.14159265f + 1.57079633f * frac;
		const float c = std::cos(th), s = std::sin(th);
		const float sw = 1.0f + 0.22f * std::sin(frac * 3.14159265f);
		pts[count++] = {ns.leftCenterX + rMid * c, ns.topCenterY + rMid * s, c, s, sw};
	}
	for (int k = 0; k <= kSegs; ++k)
	{
		const float frac = float(k) / float(kSegs);
		const float th = 3.14159265f + 1.57079633f * frac;
		const float c = std::cos(th), s = std::sin(th);
		const float sw = 1.0f + 0.22f * std::sin(frac * 3.14159265f);
		pts[count++] = {ns.leftCenterX + rMid * c, 2.f * cy - (ns.topCenterY + rMid * s), c, -s, sw};
	}
	if (lipLen > 1.f)
		pts[count++] = {ns.leftCenterX + lipLen, 2.f * cy - (ns.topCenterY - rMid), 0.f, 1.f, 0.35f};

	CeCmdHudVertex strip[(2 + (kSegs + 1) * 2) * 2];
	const float minX = ns.x, maxX = ns.x + ns.w;
	const float minY = ns.y, maxY = ns.y + ns.h;
	auto clampBox = [&](float &px, float &py) {
		if (px < minX) px = minX;
		if (px > maxX) px = maxX;
		if (py < minY) py = minY;
		if (py > maxY) py = maxY;
	};
	for (int i = 0; i < count; ++i)
	{
		float px = pts[i].x, py = pts[i].y;
		float nx = pts[i].nx, ny = pts[i].ny;
		if (mirrorRight) { px = 2.f * cx - px; nx = -nx; }
		const float hw = halfW * pts[i].scaleW;
		float ox = px + nx * hw, oy = py + ny * hw;
		float ix = px - nx * hw, iy = py - ny * hw;
		clampBox(ox, oy);
		clampBox(ix, iy);
		strip[i * 2 + 0] = {ox, oy, 0.008f, 1.f, col};
		strip[i * 2 + 1] = {ix, iy, 0.008f, 1.f, col};
	}
	batch.AddStrip(dev, strip, count * 2);
}

bool DrawNineSlicePanelD3D(float x, float y, float w, float h, float desiredR, float u, float border,
                           std::uint32_t fill, std::uint32_t accent, bool isForseti,
                           float alpha, bool withOuterCaps, bool emphasized,
                           bool withTopHighlight = false, float highlightInset = 0.f)
{
	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	if (!dev) return false;
	const CeCmdHudNineSlice ns = CeCmdHudComputeNineSlice(x, y, w, h, desiredR, u);
	if (!ns.valid) return false;

	CeCmdHudTriBatch batch;
	BeginUntextured2D();
	const std::uint32_t topFill = ScaleAlpha(LerpColor(fill, accent, 0.08f), alpha);
	const std::uint32_t botFill = ScaleAlpha(fill, alpha);
	const float fillInset = withOuterCaps ? (ns.glowPad + ns.strokeWidth * 0.45f) : 0.5f;
	EmitRoundedGlassFillD3D(dev, batch, ns, fillInset, topFill, botFill);

	if (withOuterCaps)
	{
		const std::uint32_t haloCol = ScaleAlpha(WithAlpha(isForseti ? 0x0028d4ffu : 0x00ff4414u, 0x4cu), alpha);
		const std::uint32_t bodyCol = ScaleAlpha(WithAlpha(isForseti ? 0x003ce4ffu : 0x00f04e1au, 0xf2u), alpha);
		const std::uint32_t coreCol = ScaleAlpha(WithAlpha(isForseti ? 0x00ccf8ffu : 0x00ffc464u, 0xffu), alpha);
		const float coreHalf = ns.strokeWidth * 0.5f;
		EmitBracketSideD3D(dev, batch, ns, false, coreHalf + ns.glowPad, haloCol);
		EmitBracketSideD3D(dev, batch, ns, true,  coreHalf + ns.glowPad, haloCol);
		EmitBracketSideD3D(dev, batch, ns, false, coreHalf, bodyCol);
		EmitBracketSideD3D(dev, batch, ns, true,  coreHalf, bodyCol);
		EmitBracketSideD3D(dev, batch, ns, false, coreHalf * 0.44f, coreCol);
		EmitBracketSideD3D(dev, batch, ns, true,  coreHalf * 0.44f, coreCol);
	}
	else
	{
		const std::uint32_t edgeAlpha = emphasized ? 0xe8u : 0xbcu;
		const float stroke = emphasized ? (border > 1.f ? border * 1.35f : 1.75f) : border;
		EmitRoundedBorderLoopD3D(dev, batch, ns, 0.5f, stroke, ScaleAlpha(WithAlpha(accent, edgeAlpha), alpha));
	}
	if (withTopHighlight)
	{
		const float spanW = w - 2.f * highlightInset;
		if (spanW > 4.f)
		{
			const float topH = emphasized ? (border > 1.f ? border * 1.4f : 2.f) : border;
			batch.AddRect(dev, x + highlightInset, y + border * 0.5f, spanW, topH, 0.008f,
			              WithAlpha(accent, emphasized ? 0xe8u : 0x8cu));
		}
	}
	batch.Flush(dev);
	EndUntextured2D();
	return true;
}
#endif

void DrawPanel(const CeCmdHudDrawOps &draw, float x, float y, float w, float h, float capMax,
               float u, float border, std::uint32_t fill, std::uint32_t capTint, bool nativeCyan,
               float alpha = 1.f, bool withOuterCaps = false, bool emphasized = false)
{
	if (w <= 0.f || h <= 0.f) return;
#ifdef CE_CMD_HUD_USE_D3D9
	if (draw.curvedPanel && DrawNineSlicePanelD3D(x, y, w, h, capMax, u, border, fill, capTint, nativeCyan, alpha, withOuterCaps, emphasized))
		return;
#else
	(void)capMax;
	(void)u;
	(void)nativeCyan;
	(void)alpha;
	(void)withOuterCaps;
	(void)emphasized;
#endif
	SafeBox(draw, x, y, w, h, fill);
	SafeOutline(draw, x, y, w, h, border, capTint);
}

void DrawInnerGlassPill(const CeCmdHudDrawOps &draw, float x, float y, float w, float h, float capMax,
                        float u, float border, std::uint32_t fill, std::uint32_t accent, float alpha = 1.f,
                        bool emphasized = false)
{
	if (w <= 0.f || h <= 0.f) return;
	const float pillR = capMax < std::floor(6.f * u) ? capMax : std::floor(6.f * u);
	const float inset = pillR > 3.f ? (pillR * 0.55f) : 2.f;
#ifdef CE_CMD_HUD_USE_D3D9
	if (draw.curvedPanel && DrawNineSlicePanelD3D(x, y, w, h, pillR, u, border, fill, accent, false, alpha, false, emphasized, true, inset))
		return;
#endif
	DrawPanel(draw, x, y, w, h, pillR, u, border, fill, accent, false, alpha, false, emphasized);
	const float spanW = w - 2.f * inset;
	if (spanW > 4.f)
	{
		const float topH = emphasized ? (border > 1.f ? border * 1.4f : 2.f) : border;
		SafeBox(draw, x + inset, y + border * 0.5f, spanW, topH,
		        WithAlpha(accent, emphasized ? 0xe8u : 0x8cu));
	}
}

// Draws text at a strictly FIXED font scale (stopping jarring per-card shrink-to-fit!)
// and applies clean "..." truncation only when the string exceeds maxWidth at that fixed scale,
// preserving any trailing squad rank number (" 1", " 2") so cards never collapse to duplicates.
void DrawFixedTextTruncated(const CeCmdHudDrawOps &draw, float x, float y, std::uint32_t colour,
                            const char *text, float maxWidth, float fixedScale)
{
	if (!text || !text[0] || maxWidth <= 2.f) return;
	if (draw.textWidth(text, fixedScale) <= maxWidth + 0.5f)
	{
		draw.text(x, y, colour, text, 0.f, false, fixedScale);
		return;
	}
	char buf[96];
	std::snprintf(buf, sizeof(buf), "%s", text);
	std::size_t len = std::strlen(buf);
	const float dotsW = draw.textWidth("...", fixedScale);
	if (dotsW >= maxWidth)
	{
		buf[1] = 0;
		draw.text(x, y, colour, buf, maxWidth, false, fixedScale);
		return;
	}
	const char *numSuffix = NULL;
	std::size_t stemLen = len;
	if (len >= 3)
	{
		std::size_t d = len;
		while (d > 1 && buf[d - 1] >= '0' && buf[d - 1] <= '9') --d;
		if (d < len && (len - d) <= 2 && buf[d - 1] == ' ')
		{
			numSuffix = text + (d - 1);
			stemLen = d - 1;
		}
	}
	if (numSuffix)
	{
		char suffixProbe[16];
		std::snprintf(suffixProbe, sizeof(suffixProbe), "...%s", numSuffix);
		if (draw.textWidth(suffixProbe, fixedScale) < maxWidth - 4.f)
		{
			std::size_t slen = stemLen;
			buf[slen] = 0;
			while (slen > 1)
			{
				--slen;
				while (slen > 1 && buf[slen - 1] == ' ') --slen;
				buf[slen] = 0;
				char trial[108];
				std::snprintf(trial, sizeof(trial), "%s...%s", buf, numSuffix);
				if (draw.textWidth(trial, fixedScale) <= maxWidth + 0.5f)
				{
					draw.text(x, y, colour, trial, 0.f, false, fixedScale);
					return;
				}
			}
		}
	}
	std::snprintf(buf, sizeof(buf), "%s", text);
	len = std::strlen(buf);
	while (len > 1)
	{
		--len;
		while (len > 1 && buf[len - 1] == ' ') --len;
		buf[len] = 0;
		char trial[100];
		std::snprintf(trial, sizeof(trial), "%s...", buf);
		if (draw.textWidth(trial, fixedScale) <= maxWidth + 0.5f)
		{
			draw.text(x, y, colour, trial, 0.f, false, fixedScale);
			return;
		}
	}
	draw.text(x, y, colour, buf, maxWidth, false, fixedScale);
}

std::uint32_t BadgeColor(CeCmdOrderTone tone, const CeCmdHudPalette &p)
{
	switch (tone)
	{
	case CE_TONE_ACTIVE: return p.textCyan;
	case CE_TONE_HOLD: return p.armourGood;
	case CE_TONE_ALERT: return p.textAlert;
	default: return p.textMuted;
	}
}

void DrawArmourBar(const CeCmdHudDrawOps &draw, float x, float y, float w, float h, float ratio,
                   float border, const CeCmdHudPalette &p)
{
	if (w <= 2.f || h <= 1.f) return;
	SafeBox(draw, x, y, w, h, WithAlpha(p.armourTrack, 0xaa));
	SafeBox(draw, x, y, w, border > 1.f ? 1.f : border, WithAlpha(p.wellBorder, 0x90));
	const float clamped = ratio < 0.f ? 0.f : (ratio > 1.f ? 1.f : ratio);
	const float pad = border > 1.f ? 1.f : border;
	const float innerW = (w - 2.f * pad) * clamped;
	const float innerH = h - 2.f * pad;
	if (innerW > 0.5f && innerH > 0.5f)
		SafeBox(draw, x + pad, y + pad, innerW, innerH, CeCmdHudArmourColor(clamped, p));
}
}

void CeCmdHudDrawBar(const CeCmdHudDrawOps &draw, const CeCmdHudLayout &layout,
                     const CeCmdPlacard *placards, int placardCount,
                     const CeCmdCardModel &card, const char *forcesSummary,
                     float mouseX, float mouseY, const std::uint64_t *buttonFlashNs,
                     std::uint64_t nowNs, int allegiance)
{
	if (!layout.valid || !draw.box || !draw.outline || !draw.text || !draw.textWidth || !draw.lineHeight)
		return;

	const CeCmdHudPalette p = CeCmdHudPaletteForAllegiance(allegiance);
	const bool isForseti = allegiance != 1;
	const float u = layout.scale;
	const float t = std::floor(u) > 1.f ? std::floor(u) : 1.f;
	const CeCmdHudHit hover = CeCmdHudHitTest(layout, mouseX, mouseY, placardCount);

	// ---- Outer true 9-slice mirrored holographic dock ----
	const CeCmdHudRect &bar = layout.barRect;
	const float outerRadius = std::floor(16.f * u);
	const std::uint32_t dockCapCol = isForseti ? p.cyanAccent : 0xfff04e1au;
	DrawPanel(draw, bar.x, bar.y, bar.w, bar.h, outerRadius, u, t, WithAlpha(p.barFill, 0xf0), dockCapCol, isForseti, 1.f, true, false);
	// Subtle translucent top/bottom rim connecting the left and right 9-slice corner arcs
	const float rimInset = outerRadius + std::floor(4.f * u);
	if (bar.w > 2.f * rimInset + 4.f)
	{
		SafeBox(draw, bar.x + rimInset, bar.y + t * 1.5f, bar.w - 2.f * rimInset, t, WithAlpha(p.barTopBevel, 0x6cu));
		SafeBox(draw, bar.x + rimInset, bar.y + bar.h - t * 2.5f, bar.w - 2.f * rimInset, t, WithAlpha(p.barBorder, 0x5cu));
	}

	// Soft glowing divider between Placard Tray and Command Card
	SafeBox(draw, layout.dividerRect.x, layout.dividerRect.y + std::floor(4.f * u),
	        layout.dividerRect.w, layout.dividerRect.h - std::floor(8.f * u), WithAlpha(p.cyanAccent, 0x84u));

	// ---- Left/Center Dock: Placard Tray Header ----
	const float hdrScale = u * 0.84f;
	const float smallScale = u * 0.78f;
	const float cardNameScale = u * 0.65f;	// uniform fixed card title scale (fits "Broadsword 1" & "Sabre Tank 2" untruncated)
	const float labelScale = u * 0.84f;
	const float hdrH = draw.lineHeight(hdrScale);
	const float hdrTextY = layout.trayHeaderRect.y + (layout.trayHeaderRect.h - hdrH) * 0.5f;

	draw.text(layout.trayHeaderRect.x + 2.f * u, hdrTextY, p.textCyan, "FORCES", 56.f * u, false, hdrScale);
	const float summaryX = layout.trayHeaderRect.x + draw.textWidth("FORCES  ", hdrScale) + 2.f * u;
	const float summaryRight = layout.showPaging ? (layout.prevPageRect.x - 6.f * u) : (layout.trayHeaderRect.x + layout.trayHeaderRect.w);
	if (forcesSummary && forcesSummary[0] && summaryRight > summaryX + 20.f * u)
		DrawFixedTextTruncated(draw, summaryX, hdrTextY, p.textMuted, forcesSummary, summaryRight - summaryX, smallScale);

	if (layout.showPaging)
	{
		const bool prevHov = hover.kind == CE_HUD_HIT_PREV_PAGE;
		const bool nextHov = hover.kind == CE_HUD_HIT_NEXT_PAGE;
		const bool canPrev = layout.pageIndex > 0;
		const bool canNext = layout.pageIndex + 1 < layout.totalPages;
		const float navCap = std::floor(5.f * u);
		DrawInnerGlassPill(draw, layout.prevPageRect.x, layout.prevPageRect.y, layout.prevPageRect.w, layout.prevPageRect.h, navCap, u, t,
		                   canPrev ? (prevHov ? p.buttonHover : p.buttonFill) : p.buttonDisabled,
		                   canPrev ? (prevHov ? p.goldAccent : p.buttonBorder) : p.wellBorder, canPrev ? 0.95f : 0.65f, prevHov && canPrev);
		draw.text(layout.prevPageRect.x + layout.prevPageRect.w * 0.5f, hdrTextY,
		          canPrev ? (prevHov ? p.textGold : p.textBright) : p.textDisabled, "<", layout.prevPageRect.w - 2.f * u, true, hdrScale);

		char pageBuf[16];
		std::snprintf(pageBuf, sizeof(pageBuf), "%d/%d", layout.pageIndex + 1, layout.totalPages);
		const float midX = (layout.prevPageRect.x + layout.prevPageRect.w + layout.nextPageRect.x) * 0.5f;
		draw.text(midX, hdrTextY, p.textMuted, pageBuf, layout.nextPageRect.x - (layout.prevPageRect.x + layout.prevPageRect.w), true, smallScale);

		DrawInnerGlassPill(draw, layout.nextPageRect.x, layout.nextPageRect.y, layout.nextPageRect.w, layout.nextPageRect.h, navCap, u, t,
		                   canNext ? (nextHov ? p.buttonHover : p.buttonFill) : p.buttonDisabled,
		                   canNext ? (nextHov ? p.goldAccent : p.buttonBorder) : p.wellBorder, canNext ? 0.95f : 0.65f, nextHov && canNext);
		draw.text(layout.nextPageRect.x + layout.nextPageRect.w * 0.5f, hdrTextY,
		          canNext ? (nextHov ? p.textGold : p.textBright) : p.textDisabled, ">", layout.nextPageRect.w - 2.f * u, true, hdrScale);
	}

	// ---- Unit, Squad & Structure Placards ----
	if (layout.visibleCount <= 0)
	{
		const CeCmdHudRect &slot0 = layout.placardRects[0];
		const float wellW = layout.trayRect.w;
		DrawInnerGlassPill(draw, slot0.x, slot0.y, wellW, slot0.h, std::floor(6.f * u), u, t,
		                   WithAlpha(p.wellFill, 0xb0), p.wellBorder, 0.92f, false);
		draw.text(slot0.x + wellW * 0.5f, slot0.y + (slot0.h - draw.lineHeight(labelScale)) * 0.5f,
		          p.textMuted, "No friendly forces in sector", wellW - 16.f * u, true, labelScale);
	}
	else
	{
		for (int s = 0; s < layout.visibleCount; ++s)
		{
			const int idx = layout.visibleStart + s;
			if (idx < 0 || idx >= placardCount) break;
			const CeCmdPlacard &pl = placards[idx];
			const CeCmdHudRect &r = layout.placardRects[s];
			const bool hovered = hover.kind == CE_HUD_HIT_PLACARD && hover.index == idx;

			const std::uint32_t fill = pl.selected ? WithAlpha(p.placardSelected, 0xf0) :
			                           (hovered ? WithAlpha(p.placardHover, 0xe0) : WithAlpha(p.placardFill, 0xc8));
			const std::uint32_t stripe = pl.selected ? p.placardSelectedBorder :
			                             (hovered ? p.cyanAccent :
			                              (pl.kind == CE_PLACARD_STRUCTURE ? p.placardStructStripe :
			                               (pl.commandable ? p.buttonBorder : p.placardDimStripe)));

			const float plCap = std::floor(6.f * u);
			DrawInnerGlassPill(draw, r.x, r.y, r.w, r.h, plCap, u, t, fill, stripe, 1.f, pl.selected || hovered);

			const float stripeH = (2.f * u) > 2.f ? std::floor(2.f * u) : 2.f;
			const float padX = std::floor(5.f * u);
			const float lineH = draw.lineHeight(cardNameScale);
			const float armourH = (5.f * u) > 4.f ? std::floor(5.f * u) : 4.f;
			const float statusScale = u * 0.72f;
			const float statusH = draw.lineHeight(statusScale);
			const float bottomReserve = (pl.isBuilding && pl.buildPercent > 0) ? std::floor(6.f * u) : std::floor(2.f * u);
			const float availH = r.h - stripeH - bottomReserve;
			const float contentH = lineH + armourH + statusH;
			const float rowGap = availH > contentH + 6.f * u
				? std::floor((availH - contentH) / 3.f)
				: std::floor(2.5f * u);
			const float nameY = r.y + stripeH + (rowGap > 2.f ? rowGap : 2.f);

			// Row 1: Full-width squad / unit / structure title (zero top-row badge crowding!)
			const float nameRoom = r.w - 2.f * padX;
			if (nameRoom > 12.f * u)
			{
				const std::uint32_t nameCol = pl.selected ? p.textBright :
					(pl.commandable || pl.kind == CE_PLACARD_STRUCTURE ? p.textBright : p.textMuted);
				DrawFixedTextTruncated(draw, r.x + padX, nameY, nameCol,
				                       pl.shortName[0] ? pl.shortName : pl.name, nameRoom, cardNameScale);
			}

			// Row 2: Live Armour Bar
			const float barTop = nameY + lineH + (rowGap > 2.f ? rowGap : 2.f);
			DrawArmourBar(draw, r.x + padX, barTop, r.w - 2.f * padX, armourH, pl.armourRatio, t, p);

			// Row 3: Order / Build Status on left + count/kind badge & control-group pill on right
			const float statusY = barTop + armourH + (rowGap > 2.f ? rowGap : 2.f);
			const float fullStatusW = r.w - 2.f * padX;
			if (pl.isBuilding && pl.buildPercent > 0)
			{
				const float progH = (3.f * u) > 2.f ? std::floor(3.f * u) : 2.f;
				const float progY = r.y + r.h - progH - std::floor(2.f * u);
				SafeBox(draw, r.x + padX, progY, fullStatusW, progH, p.armourTrack);
				const float fillW = fullStatusW * (float(pl.buildPercent) / 100.f);
				if (fillW > 0.5f) SafeBox(draw, r.x + padX, progY, fillW, progH, p.cyanAccent);
			}

			float statusRight = r.x + r.w - padX;
			char badge[12] = "";
			if (pl.kind == CE_PLACARD_STRUCTURE) std::snprintf(badge, sizeof(badge), "FAC");
			else if (pl.kind == CE_PLACARD_UNIT) std::snprintf(badge, sizeof(badge), "UNIT");
			else if (pl.count > 0) std::snprintf(badge, sizeof(badge), "x%d", pl.count);
			if (badge[0])
			{
				const float badgeScale = u * 0.68f;
				const float bw = draw.textWidth(badge, badgeScale);
				const float bx = statusRight - bw;
				if (bx > r.x + padX + 20.f * u)
				{
					draw.text(bx, statusY + std::floor(0.5f * u), pl.kind == CE_PLACARD_STRUCTURE ? p.textGold : p.textCyan,
					          badge, 0.f, false, badgeScale);
					statusRight = bx - std::floor(4.f * u);
				}
			}
			if (pl.groupTag >= 0 && pl.groupTag <= 9)
			{
				char grp[4];
				std::snprintf(grp, sizeof(grp), "%d", pl.groupTag);
				const float pillW = std::floor(12.f * u);
				const float pillH = std::floor(11.f * u);
				const float pillX = statusRight - pillW;
				if (pillX > r.x + padX + 18.f * u)
				{
					DrawInnerGlassPill(draw, pillX, statusY - 1.f, pillW, pillH, std::floor(3.f * u), u, t,
					                   0xd82b2208, p.goldAccent, 1.f, true);
					draw.text(pillX + pillW * 0.5f, statusY, p.textGold, grp, pillW - 2.f, true, u * 0.70f);
					statusRight = pillX - std::floor(3.f * u);
				}
			}

			const float statusRoom = statusRight - (r.x + padX);
			const char *orderText = pl.orderBadge[0] ? pl.orderBadge : (pl.kind == CE_PLACARD_STRUCTURE ? "IDLE" : "AI");
			if (statusRoom > 8.f * u)
				DrawFixedTextTruncated(draw, r.x + padX, statusY, BadgeColor(pl.orderTone, p), orderText, statusRoom, statusScale);
		}
	}

	// ---- Right Dock: Sleek Rounded Glass Command Card ----
	const CeCmdHudRect &cHdr = layout.cardHeaderRect;
	const std::uint32_t hdrCap = card.hasSelection ? (card.isStructure ? p.placardStructStripe : p.buttonBorder) : p.wellBorder;
	DrawInnerGlassPill(draw, cHdr.x, cHdr.y, cHdr.w, cHdr.h, std::floor(6.f * u), u, t,
	                   WithAlpha(p.wellFill, 0xc8), hdrCap, 1.f, card.hasSelection);

	const float cPad = std::floor(7.f * u);
	const float cardTitleScale = u * 0.72f;
	const float cardSubScale = u * 0.62f;
	const float titleLineH = draw.lineHeight(cardTitleScale);
	const float subLineH = draw.lineHeight(cardSubScale);
	const float titleY = cHdr.y + std::floor(2.f * u);
	float rightEdge = cHdr.x + cHdr.w - cPad;
	if (card.hasSelection && card.hasArmour)
	{
		char hpBuf[16];
		const float safeRatio = std::isfinite(card.armourRatio) ? (card.armourRatio < 0.f ? 0.f : (card.armourRatio > 1.f ? 1.f : card.armourRatio)) : 0.f;
		const int hpPct = int(safeRatio * 100.f + 0.5f);
		std::snprintf(hpBuf, sizeof(hpBuf), "%d%%", hpPct);
		const float hpW = draw.textWidth(hpBuf, u * 0.68f);
		const float miniW = std::floor(38.f * u);
		const float miniH = std::floor(5.f * u);
		const float hpX = rightEdge - hpW;
		const float miniX = hpX - miniW - std::floor(4.f * u);
		draw.text(hpX, titleY, CeCmdHudArmourColor(card.armourRatio, p), hpBuf, 0.f, false, u * 0.68f);
		DrawArmourBar(draw, miniX, titleY + std::floor((titleLineH - miniH) * 0.5f), miniW, miniH, card.armourRatio, t, p);
		rightEdge = miniX - std::floor(5.f * u);
	}
	if (card.hasSelection && card.countBadge[0])
	{
		char cleanBadge[16];
		CeCmdHudSanitizeText(card.countBadge, cleanBadge, sizeof(cleanBadge));
		if (cleanBadge[0])
		{
			const float badgeScale = u * 0.70f;
			const float badgeW = draw.textWidth(cleanBadge, badgeScale);
			const float badgeX = rightEdge - badgeW;
			if (badgeX > cHdr.x + cPad + 16.f * u)
			{
				draw.text(badgeX, titleY, p.textGold, cleanBadge, 0.f, false, badgeScale);
				rightEdge = badgeX - std::floor(5.f * u);
			}
		}
	}
	const float titleRoom = rightEdge - (cHdr.x + cPad);
	if (titleRoom > 16.f * u)
		DrawFixedTextTruncated(draw, cHdr.x + cPad, titleY,
		                       card.hasSelection ? (card.isStructure ? p.textGold : p.textBright) : p.textMuted,
		                       card.title[0] ? card.title : "Tactical Command", titleRoom, cardTitleScale);

	// Guarantee strict non-overlapping separation between card title and subtitle/order line.
	const float subMinY = titleY + std::floor(titleLineH) + std::floor(1.5f * u);
	float subY = cHdr.y + cHdr.h - subLineH - std::floor(2.f * u);
	if (subY < subMinY) subY = subMinY;
	if (card.showProgress)
	{
		const CeCmdHudRect &pr = layout.cardProgressRect;
		const float barX = pr.x + cPad;
		const float barW = pr.w - 2.f * cPad;
		const float progBarH = (2.f * u) > 2.f ? std::floor(2.f * u) : 2.f;
		const float progBarY = cHdr.y + cHdr.h - progBarH - std::floor(2.f * u);
		if (card.progressLabel[0])
			DrawFixedTextTruncated(draw, barX, subY - std::floor(1.5f * u), p.textCyan, card.progressLabel, barW, u * 0.60f);
		SafeBox(draw, barX, progBarY, barW, progBarH, p.armourTrack);
		const float pct = card.progressPercent < 0 ? 0.f : (card.progressPercent > 100 ? 100.f : float(card.progressPercent));
		const float fillW = barW * (pct / 100.f);
		if (fillW > 0.5f) SafeBox(draw, barX, progBarY, fillW, progBarH, p.cyanAccent);
	}
	else if (card.subtitle[0])
	{
		// High-contrast secondary text: warm pale cream on Muspell, crisp pale cyan on Forseti.
		DrawFixedTextTruncated(draw, cHdr.x + cPad, subY, card.hasSelection ? p.textCyan : p.textMuted,
		                       card.subtitle, cHdr.w - 2.f * cPad, cardSubScale);
	}

	// 2x3 Crisp Clickable Command Button Grid (clearly bordered glass buttons + legible >=10-11px hotkeys at 720p)
	const float btnCap = std::floor(5.f * u);
	for (int i = 0; i < kCeHudCardButtons; ++i)
	{
		const CeCmdCardButton &btn = card.buttons[i];
		const CeCmdHudRect &br = layout.buttonRects[i];
		const bool hovered = hover.kind == CE_HUD_HIT_CARD_BUTTON && hover.index == i;
		const bool flashing = buttonFlashNs && nowNs >= buttonFlashNs[i] && (nowNs - buttonFlashNs[i]) < 220000000ull;
		const bool lit = btn.enabled && (btn.active || flashing);
		const bool inProgress = !btn.enabled && btn.active;

		if (btn.action == CE_CARD_NONE || !btn.label[0])
		{
			DrawInnerGlassPill(draw, br.x, br.y, br.w, br.h, btnCap, u, t, WithAlpha(p.wellFill, 0x84), p.wellBorder, 0.72f, false);
			continue;
		}

		const std::uint32_t bg = inProgress ? p.buttonArmed : (!btn.enabled ? WithAlpha(p.buttonDisabled, 0xa8) : (lit ? p.buttonArmed : (hovered ? p.buttonHover : WithAlpha(p.buttonFill, 0xd8))));
		const std::uint32_t edge = inProgress ? p.cyanAccent : (!btn.enabled ? p.wellBorder : (lit ? p.goldAccent : (hovered ? p.cyanAccent : p.buttonBorder)));
		DrawInnerGlassPill(draw, br.x, br.y, br.w, br.h, btnCap, u, t, bg, edge, (btn.enabled || inProgress) ? 1.f : 0.80f, lit || hovered || inProgress);

		const float keyScale = u * 0.70f;	// >= 11px legible hotkeys at 1280x720
		const float lblScale = u * 0.72f;
		const float btnPad = std::floor(5.f * u);
		const float keyH = draw.lineHeight(keyScale);
		const float lblH = draw.lineHeight(lblScale);
		float hotkeyReserve = 0.f;
		if (btn.hotkey[0])
		{
			const float kw = draw.textWidth(btn.hotkey, keyScale);
			// Keep disabled hotkeys in a distinct dim cyan/amber tint so "Follow BE" and "Spc"
			// never blur together into a single grey phrase when no unit is selected.
			const std::uint32_t dimHkCol = isForseti ? 0xff4eb0d0u : 0xffd89a62u;
			const std::uint32_t hkCol = inProgress ? p.textCyan : (btn.enabled ? (lit || hovered ? p.textGold : p.textCyan) : dimHkCol);
			const float keyY = br.y + std::floor((br.h - keyH) * 0.5f);
			draw.text(br.x + br.w - btnPad - kw, keyY,
			          hkCol, btn.hotkey, 0.f, false, keyScale);
			hotkeyReserve = kw + std::floor(4.f * u);
		}
		const float lblY = br.y + std::floor((br.h - lblH) * 0.5f);
		const float lblRoom = (br.w - 2.f * btnPad - hotkeyReserve) > 12.f * u ? (br.w - 2.f * btnPad - hotkeyReserve) : (br.w - 2.f * btnPad);
		const std::uint32_t lblCol = inProgress ? p.textCyan : (!btn.enabled ? p.textDisabled : (lit ? p.textGold : p.textBright));
		DrawFixedTextTruncated(draw, br.x + btnPad, lblY, lblCol, btn.label, lblRoom, lblScale);
		if (btn.badgeCount > 0)
		{
			char qbuf[8];
			std::snprintf(qbuf, sizeof(qbuf), "x%d", btn.badgeCount);
			const float bScale = u * 0.62f;
			const float bw = draw.textWidth(qbuf, bScale);
			const float bh = draw.lineHeight(bScale);
			const float bx = br.x + br.w - bw - std::floor(3.f * u);
			const float by = br.y + std::floor(1.5f * u);
			SafeBox(draw, bx - std::floor(2.f * u), by, bw + std::floor(4.f * u), bh, 0xd80b1826u);
			draw.text(bx, by, p.textGold, qbuf, 0.f, false, bScale);
		}
	}

	// ---- Optional 5-Slot Factory Build Queue Strip (directly above Command Card) ----
	if (card.isStructure && card.queueCount > 0)
	{
		const CeCmdHudQueueLayout ql = CeCmdHudComputeQueueLayout(layout, card.queueCount);
		if (ql.valid)
		{
			const int qHover = CeCmdHudQueueHitTest(ql, mouseX, mouseY, card.queueCount);
			DrawInnerGlassPill(draw, ql.stripRect.x, ql.stripRect.y, ql.stripRect.w, ql.stripRect.h,
			                   std::floor(5.f * u), u, t, WithAlpha(p.barFill, 0xe8u), p.placardStructStripe, 1.f, false);
			const float qHdrScale = u * 0.64f;
			const float qHdrY = ql.stripRect.y + (ql.stripRect.h - draw.lineHeight(qHdrScale)) * 0.5f;
			draw.text(ql.stripRect.x + std::floor(5.f * u), qHdrY, p.textGold, "QUEUE", std::floor(32.f * u), false, qHdrScale);
			const int n = card.queueCount < kCeHudQueueSlots ? card.queueCount : kCeHudQueueSlots;
			for (int i = 0; i < kCeHudQueueSlots; ++i)
			{
				const CeCmdHudRect &sr = ql.slotRects[i];
				if (i >= n)
				{
					SafeBox(draw, sr.x, sr.y, sr.w, sr.h, WithAlpha(p.wellFill, 0x80u));
					SafeOutline(draw, sr.x, sr.y, sr.w, sr.h, t, p.wellBorder);
					continue;
				}
				const bool hov = (qHover == i);
				const std::uint32_t bg = hov ? 0xe8481818u : (i == 0 ? p.buttonArmed : p.buttonFill);
				const std::uint32_t edge = hov ? p.textAlert : (i == 0 ? p.cyanAccent : p.buttonBorder);
				DrawInnerGlassPill(draw, sr.x, sr.y, sr.w, sr.h, std::floor(3.f * u), u, t, bg, edge, 1.f, i == 0 || hov);
				const float slotScale = u * 0.58f;
				const float sy = sr.y + (sr.h - draw.lineHeight(slotScale)) * 0.5f;
				const char *lbl = hov ? "X" : (card.queueLabels[i][0] ? card.queueLabels[i] : "Unit");
				if (hov)
					draw.text(sr.x + sr.w * 0.5f, sy, p.textAlert, lbl, sr.w - 2.f, true, slotScale);
				else
					DrawFixedTextTruncated(draw, sr.x + std::floor(3.f * u), sy, i == 0 ? p.textCyan : p.textBright, lbl, sr.w - std::floor(6.f * u), slotScale);
			}
		}
	}
}

#ifdef CE_CMD_HUD_USE_D3D9
namespace
{
void AddThickLine(LPDIRECT3DDEVICE9 dev, CeCmdHudTriBatch &batch, float x0, float y0, float x1, float y1,
                  float thickness, float z, std::uint32_t col)
{
	const float dx = x1 - x0, dy = y1 - y0;
	const float len = std::sqrt(dx * dx + dy * dy);
	if (!(len > 0.25f)) return;
	const float nx = (-dy / len) * (thickness * 0.5f);
	const float ny = (dx / len) * (thickness * 0.5f);
	const CeCmdHudVertex v0 = {x0 + nx, y0 + ny, z, 1.f, col};
	const CeCmdHudVertex v1 = {x0 - nx, y0 - ny, z, 1.f, col};
	const CeCmdHudVertex v2 = {x1 + nx, y1 + ny, z, 1.f, col};
	const CeCmdHudVertex v3 = {x1 - nx, y1 - ny, z, 1.f, col};
	batch.AddTri(dev, v0, v1, v2);
	batch.AddTri(dev, v1, v3, v2);
}

void AddDiamond(LPDIRECT3DDEVICE9 dev, CeCmdHudTriBatch &batch, float cx, float cy, float r, float z, std::uint32_t col)
{
	const CeCmdHudVertex top = {cx, cy - r, z, 1.f, col};
	const CeCmdHudVertex right = {cx + r, cy, z, 1.f, col};
	const CeCmdHudVertex bot = {cx, cy + r, z, 1.f, col};
	const CeCmdHudVertex left = {cx - r, cy, z, 1.f, col};
	batch.AddTri(dev, top, right, bot);
	batch.AddTri(dev, top, bot, left);
}
} // namespace
#endif

void CeCmdHudDrawMinimap(const CeCmdHudDrawOps &draw, const CeCmdMinimapLayout &ml,
                         const CeCmdMinimapData &data, float uiScale, int allegiance)
{
	if (!ml.valid || !draw.box || !draw.outline || !draw.text || !draw.textWidth || !draw.lineHeight)
		return;
	const CeCmdHudPalette p = CeCmdHudPaletteForAllegiance(allegiance);
	const bool isForseti = allegiance != 1;
	const float u = uiScale > 0.25f ? uiScale : 1.f;
	const float t = std::floor(u) > 1.f ? std::floor(u) : 1.f;
	const CeCmdHudRect &fr = ml.frameRect;
	const CeCmdHudRect &mr = ml.mapRect;

	// Glass tactical frame & header
	DrawPanel(draw, fr.x, fr.y, fr.w, fr.h, std::floor(8.f * u), u, t,
	          WithAlpha(p.barFill, 0xeau), isForseti ? p.cyanAccent : 0xfff04e1au, isForseti, 1.f, false, true);
	const float hdrScale = u * 0.66f;
	const float hdrY = ml.headerRect.y + (ml.headerRect.h - draw.lineHeight(hdrScale)) * 0.5f;
	draw.text(ml.headerRect.x + std::floor(2.f * u), hdrY, p.textCyan, "TACTICAL", ml.headerRect.w - 20.f * u, false, hdrScale);
	const float nKeyW = draw.textWidth("N", hdrScale);
	draw.text(ml.headerRect.x + ml.headerRect.w - nKeyW - std::floor(2.f * u), hdrY, p.textMuted, "N", 0.f, false, hdrScale);

	// Terrain + nodes + blips + camera frustum
#ifdef CE_CMD_HUD_USE_D3D9
	LPDIRECT3DDEVICE9 dev = LT.GetDevice();
	if (dev)
	{
		CeCmdHudTriBatch batch;
		BeginUntextured2D();
		batch.AddRect(dev, mr.x, mr.y, mr.w, mr.h, 0.0085f, 0xff0b131du);
		if (data.terrainPixels && data.terrainGrid > 0)
		{
			const int g = data.terrainGrid;
			const float cw = mr.w / float(g);
			const float ch = mr.h / float(g);
			for (int j = 0; j < g; ++j)
			{
				const float py = mr.y + float(j) * ch;
				const float ph = (j + 1 == g) ? (mr.y + mr.h - py) : (ch + 0.35f);
				int i = 0;
				while (i < g)
				{
					const std::uint32_t col = data.terrainPixels[j * g + i];
					int runEnd = i + 1;
					while (runEnd < g && data.terrainPixels[j * g + runEnd] == col) ++runEnd;
					const float px = mr.x + float(i) * cw;
					const float pw = (runEnd == g) ? (mr.x + mr.w - px) : (float(runEnd - i) * cw + 0.35f);
					batch.AddRect(dev, px, py, pw, ph, 0.008f, col);
					i = runEnd;
				}
			}
		}

		// Living Sandbox capture nodes
		for (int i = 0; i < data.nodeCount && data.nodes; ++i)
		{
			float sx = 0.f, sy = 0.f;
			if (!CeCmdMinimapWorldToScreen(ml, data.nodes[i].wx, data.nodes[i].wy, &sx, &sy)) continue;
			const std::uint32_t nodeCol = data.nodes[i].owner == 0 ? 0xff40d4ffu :
			                              data.nodes[i].owner == 1 ? 0xffff5840u : 0xffe0e6eeu;
			const float outerR = (std::floor(5.5f * u) > 4.f) ? std::floor(5.5f * u) : 4.f;
			AddDiamond(dev, batch, sx, sy, outerR, 0.0072f, WithAlpha(nodeCol, 0x70u));
			AddDiamond(dev, batch, sx, sy, outerR * 0.55f, 0.0070f, nodeCol);
		}

		// Friendly, enemy, structure, rally, and Battle Engine blips
		for (int i = 0; i < data.blipCount && data.blips; ++i)
		{
			float sx = 0.f, sy = 0.f;
			if (!CeCmdMinimapWorldToScreen(ml, data.blips[i].wx, data.blips[i].wy, &sx, &sy)) continue;
			const CeCmdMinimapBlipKind k = data.blips[i].kind;
			if (k == CE_MM_PILOT)
			{
				const float arm = (std::floor(4.f * u) > 3.f) ? std::floor(4.f * u) : 3.f;
				const float th = t > 1.f ? t : 1.2f;
				batch.AddRect(dev, sx - arm, sy - th * 0.5f, arm * 2.f, th, 0.0060f, 0xfff8dc4cu);
				batch.AddRect(dev, sx - th * 0.5f, sy - arm, th, arm * 2.f, 0.0060f, 0xfff8dc4cu);
			}
			else if (k == CE_MM_RALLY)
			{
				const float rr = (std::floor(3.5f * u) > 2.5f) ? std::floor(3.5f * u) : 2.5f;
				AddDiamond(dev, batch, sx, sy, rr, 0.0062f, 0xff48f0ffu);
			}
			else if (k == CE_MM_FRIEND_STRUCT || k == CE_MM_ENEMY_STRUCT)
			{
				const float sz = (std::floor(4.5f * u) > 3.5f) ? std::floor(4.5f * u) : 3.5f;
				const std::uint32_t col = k == CE_MM_FRIEND_STRUCT ? 0xff48e878u : 0xffff4a3eu;
				batch.AddRect(dev, sx - sz * 0.5f, sy - sz * 0.5f, sz, sz, 0.0066f, col);
			}
			else
			{
				const float sz = k == CE_MM_FRIEND_SELECTED ? ((std::floor(3.5f * u) > 3.f) ? std::floor(3.5f * u) : 3.f)
				                                            : ((std::floor(2.6f * u) > 2.f) ? std::floor(2.6f * u) : 2.f);
				const std::uint32_t col = k == CE_MM_FRIEND_SELECTED ? 0xffffffffu :
				                          k == CE_MM_FRIEND_UNIT ? 0xff3ce470u : 0xffff4438u;
				batch.AddRect(dev, sx - sz * 0.5f, sy - sz * 0.5f, sz, sz, 0.0065f, col);
			}
		}

		// 3D camera viewport trapezoid clipped cleanly against the minimap bounds
		if (data.hasFrustum)
		{
			float fx[4], fy[4];
			bool ok = true;
			for (int k = 0; k < 4; ++k)
				if (!CeCmdMinimapWorldToScreenUnclamped(ml, data.frustumX[k], data.frustumY[k], &fx[k], &fy[k])) ok = false;
			if (ok)
			{
				const float lineW = t > 1.f ? t : 1.25f;
				for (int k = 0; k < 4; ++k)
				{
					float ax = fx[k], ay = fy[k];
					float bx = fx[(k + 1) & 3], by = fy[(k + 1) & 3];
					if (CeCmdMinimapClipSegment(mr, ax, ay, bx, by))
						AddThickLine(dev, batch, ax, ay, bx, by, lineW, 0.0058f, 0xeeffffffu);
				}
			}
		}

		batch.Flush(dev);
		EndUntextured2D();
		SafeOutline(draw, mr.x, mr.y, mr.w, mr.h, t, p.wellBorder);
		return;
	}
#endif
	// Clean non-D3D9 fallback (host tests or missing device)
	SafeBox(draw, mr.x, mr.y, mr.w, mr.h, 0xd80b131du);
	for (int i = 0; i < data.nodeCount && data.nodes; ++i)
	{
		float sx = 0.f, sy = 0.f;
		if (!CeCmdMinimapWorldToScreen(ml, data.nodes[i].wx, data.nodes[i].wy, &sx, &sy)) continue;
		const std::uint32_t col = data.nodes[i].owner == 0 ? 0xff40d4ffu : data.nodes[i].owner == 1 ? 0xffff5840u : 0xffe0e6eeu;
		SafeBox(draw, sx - 3.f, sy - 3.f, 6.f, 6.f, col);
	}
	for (int i = 0; i < data.blipCount && data.blips; ++i)
	{
		float sx = 0.f, sy = 0.f;
		if (!CeCmdMinimapWorldToScreen(ml, data.blips[i].wx, data.blips[i].wy, &sx, &sy)) continue;
		const std::uint32_t col = data.blips[i].kind == CE_MM_PILOT ? 0xfff8dc4cu :
		                          data.blips[i].kind == CE_MM_RALLY ? 0xff48f0ffu :
		                          (data.blips[i].kind == CE_MM_ENEMY_UNIT || data.blips[i].kind == CE_MM_ENEMY_STRUCT) ? 0xffff4438u : 0xff48e878u;
		SafeBox(draw, sx - 1.5f, sy - 1.5f, 3.f, 3.f, col);
	}
	SafeOutline(draw, mr.x, mr.y, mr.w, mr.h, t, p.wellBorder);
}
