// SPDX-License-Identifier: GPL-3.0-only
// Commander mode: paused-map layout, view/zoom/pan, 2D drawing primitives, terrain texture,
// paused map rendering, and strategic minimap. Split from ce_cmdmap.cpp.
#ifdef CE_VERSION

#include "ce_cmdmap_internal.h"

#if defined(CE_COMMANDER_TEST) && defined(__linux__)
// A test build keeps this file's own records in sections of their own, which the live view's footprint audit leaves out (ce_cmdview_audit.cpp).
#pragma clang section bss = "cecmdb" data = "cecmdd"
#endif

namespace ce_cmdmap
{

// ---- the layout and the terrain ----------------------------------------------------------------------------------------------------

float Px(float wx) { return L.mapX + (wx - gViewX) * L.k; }
float Py(float wy) { return L.mapY + (wy - gViewY) * L.k; }

void Lay()
{
	L.w = float(PLATFORM.GetWindowWidth());
	L.h = float(PLATFORM.GetWindowHeight());
	L.s = (L.w / 640.f < L.h / 480.f) ? L.w / 640.f : L.h / 480.f;
	const float margin = 12.f * L.s, top = 34.f * L.s, bottom = 44.f * L.s;
	L.panelW = 196.f * L.s;
	const float availW = L.w - L.panelW - 3.f * margin, availH = L.h - top - bottom;
	L.mapSide = floorf(availW < availH ? availW : availH);
	const float group = L.mapSide + margin + L.panelW;			// the map and its panel sit together in the middle of the window
	L.mapX = floorf((L.w - group) * 0.5f);
	L.mapY = floorf(top + (availH - L.mapSide) * 0.5f);
	L.panelX = L.mapX + L.mapSide + margin;
	L.k = gViewSpan > 0.f ? L.mapSide / gViewSpan : 1.f;
}

void World()
{
	int x0 = 0, y0 = 0, x1 = MAP.mGridWidth, y1 = MAP.mGridHeight;
	if (SExtents *e = MAP.GetExtents())
		if (e->mMaxX > e->mMinX && e->mMaxY > e->mMinY) { x0 = e->mMinX; y0 = e->mMinY; x1 = e->mMaxX; y1 = e->mMaxY; }
	gBoundsX0 = float(x0);
	gBoundsY0 = float(y0);
	gBoundsX1 = float(x1);
	gBoundsY1 = float(y1);
}

float FullSpan()
{
	const float w = gBoundsX1 - gBoundsX0, h = gBoundsY1 - gBoundsY0;
	return w > h ? w : h;
}

// The window onto the world is a square of this span, kept inside the world's own square.
// The live view (gLooseBounds) looks at a slant, so the near part of its square falls off the foot of the window: its centre may come to the world's edge
// and its span reach half again the world's, so that the island's near shore can be brought into sight; the sea beyond the edge is drawn.
void SetView(float centreX, float centreY, float span)
{
	// The live view stops zooming out where the ground still reads (past about 260 units the haze turns it into a dark plan: the R7 'map' again).
	const float full = FullSpan(), most = gLooseBounds ? (std::min)(full * 1.5f, 260.f) : full;
	if (span > most) span = most;
	const float least = gLooseBounds ? 16.f : 48.f;	// the live view may come closer than the paused map (its framing: kLiveOpenSpan)
	if (span < least) span = least;
	const float midX = (gBoundsX0 + gBoundsX1) * 0.5f, midY = (gBoundsY0 + gBoundsY1) * 0.5f;
	const float slack = (span < full ? (full - span) * 0.5f : 0.f) + (gLooseBounds ? (std::min)(span, full) * 0.5f : 0.f);
	if (centreX < midX - slack) centreX = midX - slack;
	if (centreX > midX + slack) centreX = midX + slack;
	if (centreY < midY - slack) centreY = midY - slack;
	if (centreY > midY + slack) centreY = midY + slack;
	gViewSpan = span;
	gViewX = centreX - span * 0.5f;
	gViewY = centreY - span * 0.5f;
	gTerrainDirty = true;
}

// In a Commander match, the rectangle round the commander's base (his side's live buildings): the view opens with it in sight.
bool MatchBase(float *x0, float *y0, float *x1, float *y1)
{
	if (!CeCmdMatch()) return false;
	CeCmdMatchState m;
	CeCmdMatchRead(&m);
	if (m.buildings[0] <= 0) return false;
	*x0 = m.baseX0; *y0 = m.baseY0; *x1 = m.baseX1; *y1 = m.baseY1;
	return true;
}

// The window on the action: the player's squads, the enemy squads within 160 units of them, the pilot when he is that
// near and, in a match, the player's base, biased onto the island's dry land when coastal squads hug one shore, never tighter than 128 units.
void FitView()
{
	float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
	float fx0 = 1e30f, fy0 = 1e30f, fx1 = -1e30f, fy1 = -1e30f;
	auto add = [&](float x, float y) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; };
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].friendly)
		{
			add(gSquads[i].x, gSquads[i].y);
			if (gSquads[i].x < fx0) fx0 = gSquads[i].x;
			if (gSquads[i].x > fx1) fx1 = gSquads[i].x;
			if (gSquads[i].y < fy0) fy0 = gSquads[i].y;
			if (gSquads[i].y > fy1) fy1 = gSquads[i].y;
		}
	if (x1 < x0)
	{
		for (int i = 0; i < gCount; ++i)
			if (gSquads[i].visible) add(gSquads[i].x, gSquads[i].y);
	}
	else
	{
		const float ax0 = x0 - 160.f, ay0 = y0 - 160.f, ax1 = x1 + 160.f, ay1 = y1 + 160.f;
		for (int i = 0; i < gCount; ++i)
			if (!gSquads[i].friendly && gSquads[i].visible && gSquads[i].x >= ax0 && gSquads[i].x <= ax1 && gSquads[i].y >= ay0 && gSquads[i].y <= ay1)
				add(gSquads[i].x, gSquads[i].y);
		if (CBattleEngine *engine = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL)
		{
			const float ex = engine->GetPos().X, ey = engine->GetPos().Y;
			if (ex >= ax0 && ex <= ax1 && ey >= ay0 && ey <= ay1) add(ex, ey);
		}
		float bx0, by0, bx1, by1;
		if (MatchBase(&bx0, &by0, &bx1, &by1)) { add(bx0, by0); add(bx1, by1); }
	}
	if (x1 < x0) { SetView((gBoundsX0 + gBoundsX1) * 0.5f, (gBoundsY0 + gBoundsY1) * 0.5f, FullSpan()); return; }
	float span = ((x1 - x0) > (y1 - y0) ? (x1 - x0) : (y1 - y0)) * 1.35f + 24.f;
	if (span < 128.f) span = 128.f;
	float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
	// Sample a 24 x 24 heightfield grid across world bounds (Z grows downward: h < water is dry land above sea level).
	const int kLandSamples = 24;
	float lx0 = 1e30f, ly0 = 1e30f, lx1 = -1e30f, ly1 = -1e30f;
	if (gBoundsX1 > gBoundsX0 && gBoundsY1 > gBoundsY0)
	{
		const float water = MAP.GetWaterLevel();
		const float cellX = (gBoundsX1 - gBoundsX0) / float(kLandSamples);
		const float cellY = (gBoundsY1 - gBoundsY0) / float(kLandSamples);
		for (int j = 0; j < kLandSamples; ++j)
		{
			const float wy = gBoundsY0 + (float(j) + 0.5f) * cellY;
			if (wy < 0.f || (MAP.mGridHeight > 1 && wy >= float(MAP.mGridHeight - 1))) continue;
			for (int i = 0; i < kLandSamples; ++i)
			{
				const float wx = gBoundsX0 + (float(i) + 0.5f) * cellX;
				if (wx < 0.f || (MAP.mGridWidth > 1 && wx >= float(MAP.mGridWidth - 1))) continue;
				const float h = MAP.Collide(FVector(wx, wy, 0.f));
				if (std::isfinite(h) && h < water)
				{
					if (wx < lx0) lx0 = wx;
					if (wx > lx1) lx1 = wx;
					if (wy < ly0) ly0 = wy;
					if (wy > ly1) ly1 = wy;
				}
			}
		}
	}
	if (lx0 <= lx1)
	{
		const float padX = (std::max)(24.f, (gBoundsX1 - gBoundsX0) / float(kLandSamples) * 0.6f);
		const float padY = (std::max)(24.f, (gBoundsY1 - gBoundsY0) / float(kLandSamples) * 0.6f);
		const float px0 = lx0 - padX, px1 = lx1 + padX;
		const float py0 = ly0 - padY, py1 = ly1 + padY;
		if (px1 - px0 <= span) cx = (px0 + px1) * 0.5f;
		else cx = (std::max)(px0 + span * 0.5f, (std::min)(px1 - span * 0.5f, cx));
		if (py1 - py0 <= span) cy = (py0 + py1) * 0.5f;
		else cy = (std::max)(py0 + span * 0.5f, (std::min)(py1 - span * 0.5f, cy));
		if (fx0 <= fx1)
		{
			const float keep = 0.38f * span;
			const float minCX = fx1 - keep, maxCX = fx0 + keep;
			const float minCY = fy1 - keep, maxCY = fy0 + keep;
			if (minCX <= maxCX) cx = (std::max)(minCX, (std::min)(maxCX, cx));
			if (minCY <= maxCY) cy = (std::max)(minCY, (std::min)(maxCY, cy));
		}
	}
	SetView(cx, cy, span);
}

// Brings the picked squad into view (Tab can pick one off the edge or off the map): the view recentres on it when it is near or past the edge.
void Reveal(int ordinal)
{
	for (int i = 0; i < gCount; ++i)
		if (gSquads[i].ordinal == ordinal)
		{
			const float m = 0.12f * gViewSpan;
			if (gSquads[i].x < gViewX + m || gSquads[i].y < gViewY + m || gSquads[i].x > gViewX + gViewSpan - m || gSquads[i].y > gViewY + gViewSpan - m)
				SetView(gSquads[i].x, gSquads[i].y, gViewSpan);
			return;
		}
}

void ZoomAt(float factor, float px, float py)
{
	const float wx = gViewX + (px - L.mapX) / L.k, wy = gViewY + (py - L.mapY) / L.k;	// the world point under the pointer stays under it
	const float span = gViewSpan * factor;
	const float u = (px - L.mapX) / L.mapSide, v = (py - L.mapY) / L.mapSide;
	SetView(wx - u * span + span * 0.5f, wy - v * span + span * 0.5f, span);
}

void Pan(float dx, float dy) { SetView(gViewX + gViewSpan * 0.5f + dx * gViewSpan, gViewY + gViewSpan * 0.5f + dy * gViewSpan, gViewSpan); }


DWORD Mix(DWORD a, DWORD b, float t)
{
	if (t < 0.f) t = 0.f;
	if (t > 1.f) t = 1.f;
	DWORD out = 0xff000000;
	for (int shift = 0; shift <= 16; shift += 8)
	{
		const float ca = float((a >> shift) & 255), cb = float((b >> shift) & 255);
		int ch = int(ca + (cb - ca) * t + 0.5f);
		if (ch < 0) ch = 0;
		if (ch > 255) ch = 255;
		out |= DWORD(ch) << shift;
	}
	return out;
}

DWORD Shade(DWORD c, float f)
{
	DWORD out = 0xff000000;
	for (int shift = 0; shift <= 16; shift += 8)
	{
		int ch = int(float((c >> shift) & 255) * f);
		if (ch < 0) ch = 0;
		if (ch > 255) ch = 255;
		out |= DWORD(ch) << shift;
	}
	return out;
}

// The ground's colours from its heights over the view window, rebuilt when the view changes: water by depth, land by height, lit from the
// upper left. The map's z grows downward, so the surface of the water lies above every sample larger than its level.
void BuildTerrain()
{
	const float cell = gViewSpan / float(kGrid);
	static float height[kGrid * kGrid];
	static bool inside[kGrid * kGrid];
	float lo = 1e30f, hi = -1e30f;
	for (int j = 0; j < kGrid; ++j)
		for (int i = 0; i < kGrid; ++i)
		{
			const float wx = gViewX + (float(i) + 0.5f) * cell, wy = gViewY + (float(j) + 0.5f) * cell;
			const bool in = wx >= gBoundsX0 && wx < gBoundsX1 && wy >= gBoundsY0 && wy < gBoundsY1;
			inside[j * kGrid + i] = in;
			const float h = in ? MAP.Collide(FVector(wx, wy, 0.f)) : 0.f;
			height[j * kGrid + i] = h;
			if (in && h < lo) lo = h;
			if (in && h > hi) hi = h;
		}
	if (lo > hi) { lo = 0.f; hi = 1.f; }
	const float water = MAP.GetWaterLevel();
	const float toLand = water > lo ? water - lo : 1.f, toSea = hi > water ? hi - water : 1.f;
	for (int j = 0; j < kGrid; ++j)
		for (int i = 0; i < kGrid; ++i)
		{
			if (!inside[j * kGrid + i]) { gTerrain[j * kGrid + i] = 0xff0c1218; continue; }
			const float h = height[j * kGrid + i];
			const float west = height[j * kGrid + (i > 0 ? i - 1 : i)], east = height[j * kGrid + (i < kGrid - 1 ? i + 1 : i)];
			const float north = height[(j > 0 ? j - 1 : j) * kGrid + i], south = height[(j < kGrid - 1 ? j + 1 : j) * kGrid + i];
			// a slope that rises toward the light (upper left) is brighter: a smaller z is higher
			const float slope = ((east - west) + (south - north)) * 0.5f * (6.f / (cell > 0.5f ? cell : 0.5f));
			float light = 1.f + slope / (toLand * 0.18f);
			if (light < 0.7f) light = 0.7f;
			if (light > 1.3f) light = 1.3f;
			DWORD c;
			if (h > water)
				c = Mix(0xff2b5f86, 0xff0f2640, (h - water) / toSea);
			else
			{
				const float up = (water - h) / toLand;
				c = up < 0.5f ? Mix(0xff2f5a2c, 0xff77853f, up * 2.f) : Mix(0xff77853f, 0xffcdc7b4, (up - 0.5f) * 2.f);
				c = Shade(c, light);
			}
			gTerrain[j * kGrid + i] = c;
		}
	gTerrainDirty = false;
	gTerrainTexDirty = true;
}

// ---- drawing -----------------------------------------------------------------------------------------------------------------------

void Box(float x, float y, float w, float h, DWORD colour)
{
	if (w <= 0.f || h <= 0.f) return;
	CSPRITERENDERER::DrawColouredSprite(x, y, 0.001f, gWhite, colour, w / gWhite->GetRealWidth(), h / gWhite->GetRealHeight());
}

void Outline(float x, float y, float w, float h, float t, DWORD colour)
{
	Box(x, y, w, t, colour);
	Box(x, y + h - t, w, t, colour);
	Box(x, y, t, h, colour);
	Box(x + w - t, y, t, h, colour);
}

// The HUD's own capsule (the objective bar the radio messages and the museum's labels use): a dark translucent body between the curved end caps,
// drawn using HUD.mObjectiveLeft/Right/Inner* for both Forseti (native cyan) and Muspell (fiery amber/crimson). Lit draws a brighter body over it.
// Without the HUD's art (host unit-test drivers), falls back cleanly to shaded boxes.
void BeginDraw();

bool HasHudCapsuleArt()
{
	return HUD.mObjectiveLeft && HUD.mObjectiveRight && HUD.mObjectiveInnerLeft && HUD.mObjectiveInnerCentre && HUD.mObjectiveInnerRight;
}

void DrawTintedHudCap(float x, float y, CDXTexture *tex, float turn, DWORD colour, float scaleX, float scaleY)
{
	if (!tex) return;
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	LT.STS(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	LT.STS(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	CSPRITERENDERER::DrawSprite(x, y, 0.009f, tex, SA_CENTRE, SPT_NONE, 1.f, turn, colour, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
}

void DrawBeaCurvedPanel(float x, float y, float w, float h, float capMax, DWORD fill, DWORD capTint, bool nativeCyan, float alpha, bool withOuterCaps)
{
	if (w <= 0.f || h <= 0.f || alpha <= 0.f) return;
	const float aClamp = alpha > 1.f ? 1.f : alpha;
	const auto fade = [aClamp](DWORD c) {
		DWORD a = DWORD(float(c >> 24) * aClamp + 0.5f);
		if (a > 255u) a = 255u;
		return (a << 24) | (c & 0x00ffffffu);
	};
	if (!HasHudCapsuleArt())
	{
		const float bt = (std::max)(1.f, floorf(L.s));
		Box(x, y, w, h, fade(fill));
		Outline(x, y, w, h, bt, fade(capTint));
		return;
	}
	const float drawH = h < 10.f ? 10.f : h;
	const float capW = (capMax > 0.f && capMax < drawH) ? capMax : drawH;
	const float scaleX = capW * (1.f / 64.f);
	const float scaleY = drawH * (1.f / 64.f);
	const float bodyW = w > capW ? (w - capW) : 0.f;
	const float leftX = x + capW * 0.5f;
	const float rightX = leftX + bodyW;
	const float cy = y + h * 0.5f;

	HUD.SetOverlayRenderStates();
	LT.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
	RENDERINFO.Apply();

	if (aClamp >= 1.f || !withOuterCaps)
	{
		const DWORD bodyCol = fade(fill);
		CSPRITERENDERER::DrawSprite(leftX, cy, 0.009f, HUD.mObjectiveInnerLeft, (ESpriteAlignment)7, SPT_NONE, 1.f, 0.f, bodyCol, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
		CSPRITERENDERER::DrawSprite(rightX, cy, 0.009f, HUD.mObjectiveInnerRight, SA_8, SPT_NONE, 1.f, 0.f, bodyCol, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
		const float seg = scaleX * 64.f;
		if (seg > 0.5f && bodyW > 0.f)
		{
			float n = bodyW / seg;
			float px = leftX;
			while (n >= 1.f)
			{
				CSPRITERENDERER::DrawSprite(px, cy, 0.009f, HUD.mObjectiveInnerCentre, SA_8, SPT_NONE, 1.f, 0.f, bodyCol, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
				n -= 1.f;
				px += seg;
			}
			if (n > 0.f)
				CSPRITERENDERER::DrawSprite(px, cy, 0.009f, HUD.mObjectiveInnerCentre, SA_8, SPT_FILL_RIGHT, n, 0.f, bodyCol, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
		}
		if (withOuterCaps)
		{
			if (nativeCyan)
			{
				CSPRITERENDERER::DrawSprite(leftX, cy, 0.009f, HUD.mObjectiveLeft, SA_CENTRE, SPT_NONE, 1.f, 0.f, 0xffffffff, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
				CSPRITERENDERER::DrawSprite(rightX, cy, 0.009f, HUD.mObjectiveRight, SA_CENTRE, SPT_NONE, 1.f, 0.f, 0xffffffff, scaleX, scaleY, 0.f, 1.f, 0.f, 1.f);
			}
			else
			{
				const DWORD tint = fade(capTint);
				DrawTintedHudCap(leftX, cy, HUD.mObjectiveLeft, 0.f, tint, scaleX, scaleY);
				DrawTintedHudCap(rightX, cy, HUD.mObjectiveRight, 0.f, tint, scaleX, scaleY);
				// True SRCALPHA/ONE core glow (NOT HUD.SetAdditive ONE/ONE) so edges stay rich crimson-amber while core glows warm orange
				LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
				LT.SRS(D3DRS_DESTBLEND, D3DBLEND_ONE);
				const DWORD coreGlow = fade(0x4eff9c28);
				DrawTintedHudCap(leftX, cy, HUD.mObjectiveLeft, 0.f, coreGlow, scaleX, scaleY);
				DrawTintedHudCap(rightX, cy, HUD.mObjectiveRight, 0.f, coreGlow, scaleX, scaleY);
				LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			}
		}
	}
	else
	{
		const float open = 0.5f + 0.5f * aClamp;
		const float openSX = scaleX * open;
		const float openSY = scaleY * open;
		const float turn = 1.f - open;
		const float cx = x + w * 0.5f;
		if (nativeCyan)
		{
			const DWORD col = fade(0xffffffff);
			CSPRITERENDERER::DrawSprite(cx, cy, 0.009f, HUD.mObjectiveLeft, SA_CENTRE, SPT_NONE, 1.f, turn, col, openSX, openSY, 0.f, 1.f, 0.f, 1.f);
			CSPRITERENDERER::DrawSprite(cx, cy, 0.009f, HUD.mObjectiveRight, SA_CENTRE, SPT_NONE, 1.f, turn, col, openSX, openSY, 0.f, 1.f, 0.f, 1.f);
		}
		else
		{
			const DWORD col = fade(capTint);
			DrawTintedHudCap(cx, cy, HUD.mObjectiveLeft, turn, col, openSX, openSY);
			DrawTintedHudCap(cx, cy, HUD.mObjectiveRight, turn, col, openSX, openSY);
		}
	}
	BeginDraw();
}

void CapsuleBar(float x, float y, float w, float h, float alpha, bool lit, int allegiance)
{
	if (w <= 0.f || h <= 0.f || alpha <= 0.f) return;
	const float aClamp = alpha > 1.f ? 1.f : alpha;
	const auto fade = [aClamp](DWORD c) {
		int a = int(float(c >> 24) * aClamp + 0.5f);
		if (a < 0) a = 0;
		if (a > 255) a = 255;
		return (DWORD(a) << 24) | (c & 0xffffff);
	};
	if (HasHudCapsuleArt())
	{
		if (allegiance == 1)
		{
			DrawBeaCurvedPanel(x, y, w, h, 0.f, 0xb41a0b08, 0xffe64416, false, alpha, true);
		}
		else
		{
			HUD.RenderObjectiveBar(x + w * 0.5f, y + h * 0.5f, w > h ? w - h : 0.f, h, alpha >= 1.f ? 1.f : 0.5f + 0.5f * alpha);
			BeginDraw();
		}
	}
	else if (allegiance == 1)
	{
		const CeCmdHudPalette pal = CeCmdHudMuspellPalette();
		const float cap = (std::max)(2.f, 2.5f * L.s);
		const float bt = (std::max)(1.f, floorf(L.s));
		Box(x + cap, y, w - 2.f * cap, h, fade(pal.barFill));
		Outline(x + cap, y, w - 2.f * cap, h, bt, fade(pal.barBorder));
		Box(x + cap + bt, y + bt, w - 2.f * (cap + bt), bt, fade(pal.barTopBevel));
		Box(x, y + h * 0.12f, cap, h * 0.76f, fade(pal.cyanAccent));
		Box(x + w - cap, y + h * 0.12f, cap, h * 0.76f, fade(pal.cyanAccent));
	}
	else
	{
		const float cap = (std::max)(2.f, 2.f * L.s);
		Box(x + h * 0.25f, y, w - h * 0.5f, h, fade(kCapsuleBody));
		Box(x, y + h * 0.15f, cap, h * 0.7f, fade(kCapsuleCap));
		Box(x + w - cap, y + h * 0.15f, cap, h * 0.7f, fade(kCapsuleCap));
	}
	if (lit) Box(x + h * 0.5f, y + h * 0.18f, w - h, h * 0.64f, fade(allegiance == 1 ? 0x80ff8828 : kCapsuleLit));
}

// A solid line t pixels wide from one window point to another: the sprite renderer's quad, turned along the line (the map editor's line).
void Seg(float x0, float y0, float x1, float y1, float t, DWORD colour)
{
	const float dx = x1 - x0, dy = y1 - y0, length = sqrtf(dx * dx + dy * dy);
	if (length <= 0.f) return;
	CSPRITERENDERER::DrawColouredSprite((x0 + x1) * 0.5f - length * 0.5f, (y0 + y1) * 0.5f - t * 0.5f, 0.001f, gWhite, colour, length / gWhite->GetRealWidth(),
									   t / gWhite->GetRealHeight(), SA_TOP_LEFT, SPT_NONE, 1.f, atan2f(dy, dx));
}

// A dotted line from one point to another, square dots t wide every 2.5 t.
void Dots(float x0, float y0, float x1, float y1, float t, DWORD colour)
{
	const float dx = x1 - x0, dy = y1 - y0, length = sqrtf(dx * dx + dy * dy), step = t * 2.5f;
	const int n = int(length / step);
	for (int i = 0; i <= n; ++i)
	{
		const float f = n ? float(i) / float(n) : 0.f;
		Box(floorf(x0 + dx * f - t * 0.5f), floorf(y0 + dy * f - t * 0.5f), t, t, colour);
	}
}

unsigned Convert(const char *text, WCHAR *out, unsigned room)
{
	unsigned n = 0;
	for (const char *c = text; *c && n + 1 < room; ++c)
		out[n++] = gFont->CanDisplay(WCHAR((unsigned char)*c)) ? WCHAR((unsigned char)*c) : L'-';
	out[n] = 0;
	return n;
}

float TextWidth(const char *text, float scale)
{
	WCHAR w[160];
	Convert(text, w, 160);
	SIZE extent;
	gFont->GetTextExtent(w, &extent);
	return float(extent.cx) * scale;
}

// One line of the small font; wider than maxWidth (when given) it is narrowed to fit.
void Text(float x, float y, DWORD colour, const char *text, float maxWidth, bool centred, float baseScale)
{
	WCHAR w[160];
	Convert(text, w, 160);
	SIZE extent;
	gFont->GetTextExtent(w, &extent);
	float scale = baseScale > 0.f ? baseScale : L.s;
	if (maxWidth > 0.f && float(extent.cx) * scale > maxWidth && extent.cx > 0) scale = maxWidth / float(extent.cx);
	if (centred) x -= float(extent.cx) * scale * 0.5f;
	LT.STS(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	gFont->DrawTextWithShadow(x, y, colour, w, 0, 0.f, scale, scale);
	LT.SetModulate(0);
}

float LineHeight() { return float(gFont->GetHeight()) * L.s; }

void BeginDraw()
{
	RENDERINFO.SetFogEnabled(false);
	RENDERINFO.SetLightingEnabled(false);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	LT.SetModulate(0);
	LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
	LT.SRS(D3DRS_ALPHAREF, 8);
	LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
	LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
	LT.SRS(D3DRS_ZENABLE, FALSE);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
	RENDERINFO.Apply();
}

void EndDraw()
{
	LT.SetModulate(0);
	LT.SRS(D3DRS_ALPHATESTENABLE, FALSE);
	LT.SRS(D3DRS_ALPHABLENDENABLE, FALSE);
	LT.SRS(D3DRS_CULLMODE, D3DCULL_CCW);
	LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
	LT.SRS(D3DRS_ZENABLE, TRUE);
	RENDERINFO.Apply();
}

// The colours, each with one meaning (the interface guide's palette): the friendly side in the green and the enemy in the red the live picture marks
// their units with (ce_cmdview.cpp), white for content and for what is picked, yellow for the one thing under the pointer or armed (focus), grey for notes and for what cannot be used.
// An order's line and goal are one quiet white: the squad's card says which order it is.

float BoxHalf(const CeCmdSquad &s)
{
	float half = 5.f + sqrtf(float(s.members)) * 1.1f;
	return floorf(half * L.s + 0.5f);
}

DWORD OrderColour(int verb)
{
	return verb == CE_CMD_ADVANCE ? kAdvanceColour : verb == CE_CMD_FALLBACK ? kFallbackColour : verb ? kMoveColour : kQuiet;
}

// The letter a squad's box wears for its standing order.
const char *OrderLetter(int verb)
{
	switch (verb)
	{
	case CE_CMD_MOVE: return "M";
	case CE_CMD_ADVANCE: return "A";
	case CE_CMD_HOLD: return "H";
	case CE_CMD_FALLBACK: return "F";
	default: return NULL;
	}
}

bool OnMap(float px, float py) { return px >= L.mapX && py >= L.mapY && px < L.mapX + L.mapSide && py < L.mapY + L.mapSide; }
// A mark of half-size h centred on the point, all of it inside the map's square.
bool InsideMap(float px, float py, float h) { return px - h >= L.mapX && py - h >= L.mapY && px + h < L.mapX + L.mapSide && py + h < L.mapY + L.mapSide; }

// The part of a segment inside the map's square (Liang and Barsky); false when none of it is.
bool ClipToMap(float &x0, float &y0, float &x1, float &y1)
{
	const float left = L.mapX, right = L.mapX + L.mapSide, top = L.mapY, bottom = L.mapY + L.mapSide, dx = x1 - x0, dy = y1 - y0;
	float t0 = 0.f, t1 = 1.f;
	const float p[4] = {-dx, dx, -dy, dy}, q[4] = {x0 - left, right - x0, y0 - top, bottom - y0};
	for (int i = 0; i < 4; ++i)
	{
		if (p[i] == 0.f) { if (q[i] < 0.f) return false; continue; }
		const float r = q[i] / p[i];
		if (p[i] < 0.f) { if (r > t1) return false; if (r > t0) t0 = r; }
		else { if (r < t0) return false; if (r < t1) t1 = r; }
	}
	const float nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy, nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
	x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
	return true;
}

// One frame's terrain from the texture. False when it cannot be made or filled: the caller draws the cells.
IDirect3DTexture9 *gTerrainTexNative = NULL;
template <class T>
bool TerrainTextureIs32Bit(const T *t, decltype(t->mTexFormat) * = 0) { return t->mTexFormat == TEXFMT_A8R8G8B8; }
bool TerrainTextureIs32Bit(const void *) { return true; }

bool DrawTerrainFromTexture()
{
	// BEA_PORT_COMMANDER_TERRAIN=cells draws the cells one by one as before (a test switch, to compare the two on one build).
	static int cells = -1;
#ifdef CE_COMMANDER_TEST
	if (cells < 0) { const char *mode = getenv("BEA_PORT_COMMANDER_TERRAIN"); cells = mode && !strcmp(mode, "cells"); }
#else
	if (cells < 0) cells = 0;
#endif
	if (cells || gTerrainTextureFailed) return false;
	if (!gTerrainTexture)
	{
		CDXTexture *texture = new (MEMTYPE_TEXTURE) CDXTexture;
		texture->InitEmpty(kGrid, kGrid, TEXFMT_A8R8G8B8, 1, 0, 1);
		if (!texture->GetTexture() || texture->GetRealWidth() != kGrid || texture->GetRealHeight() != kGrid || !TerrainTextureIs32Bit(texture))
		{
			texture->Release();
			texture->ForceDelete();
			gTerrainTextureFailed = true;
			return false;
		}
		gTerrainTexture = texture;
		gTerrainTexNative = NULL;
		gTerrainTexDirty = true;
	}
	IDirect3DTexture9 *native = gTerrainTexture->GetTexture();
	if (!native || gTerrainTexture->GetRealWidth() != kGrid || gTerrainTexture->GetRealHeight() != kGrid || !TerrainTextureIs32Bit(gTerrainTexture))
		return false;
	if (native != gTerrainTexNative)
		gTerrainTexDirty = true;
	if (gTerrainTexDirty)
	{
		D3DLOCKED_RECT lr;
		if (FAILED(gTerrainTexture->GetTexture()->LockRect(0, &lr, NULL, D3DLOCK_NOSYSLOCK)))
			return false;
		if (!lr.pBits || lr.Pitch < int(sizeof(DWORD) * kGrid))
		{
			native->UnlockRect(0);
			return false;
		}
		for (int j = 0; j < kGrid; ++j)
		{
			memcpy((unsigned char *)lr.pBits + j * lr.Pitch, &gTerrain[j * kGrid], sizeof(DWORD) * kGrid);
		}
		gTerrainTexture->GetTexture()->UnlockRect(0);
		gTerrainTexNative = native;
		gTerrainTexDirty = false;
	}
	// Nearest-neighbour: the map is a grid of flat cells, not a smoothed picture.
	IDirect3DDevice9 *device = LT.GetDevice();
	DWORD magnify = D3DTEXF_LINEAR, minify = D3DTEXF_LINEAR;
	if (device)
	{
		device->GetSamplerState(0, D3DSAMP_MAGFILTER, &magnify);
		device->GetSamplerState(0, D3DSAMP_MINFILTER, &minify);
		device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
		device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
	}
	// The cells' edges are the floor of their positions. A quad covers the pixels whose centres it holds, but a pixel samples the texture at the position of its
	// corner, so the texel boundaries of a plain quad fall on the first pixel at or past them (the ceiling): every edge a pixel too far right and down (frame
	// by frame against the cells, 99,676 of 307,200 pixels differed). The quad stays on the map's pixels, and its texture coordinates start a hair under one
	// pixel along (0.999 of a pixel, in the units of the map's side) so that every boundary falls on the floor, as the cells' do.
	const float shiftU = 0.999f / L.mapSide, shiftV = 0.999f / L.mapSide;
	LT.SetModulate(0);
	CSPRITERENDERER::mBatch = TRUE;
	CSPRITERENDERER::DrawSprite(L.mapX, L.mapY, 0.001f, gTerrainTexture, SA_TOP_LEFT, SPT_NONE, 1.f, 0.f, 0xffffffff, L.mapSide / gTerrainTexture->GetRealWidth(),
								L.mapSide / gTerrainTexture->GetRealHeight(), shiftU, 1.f + shiftU, shiftV, 1.f + shiftV);
	FASTVB.Render();
	CSPRITERENDERER::mBatch = FALSE;
	if (device)
	{
		device->SetSamplerState(0, D3DSAMP_MAGFILTER, magnify);
		device->SetSamplerState(0, D3DSAMP_MINFILTER, minify);
	}
	return true;
}

void FreeTerrainTexture()
{
	if (gTerrainTexture)
	{
		gTerrainTexture->Release();
		gTerrainTexture->ForceDelete();
		gTerrainTexture = NULL;
	}
	gTerrainTexNative = NULL;
	gTerrainTextureFailed = false;
	gTerrainTexDirty = true;
}

// One batch through the game's fast vertex buffer, as the compass draws its markers (the buffer flushes itself when it fills).
void DrawTerrain()
{
	if (DrawTerrainFromTexture()) return;
	const float cell = L.mapSide / float(kGrid);
	LT.SetModulate(0);
	CSPRITERENDERER::mBatch = TRUE;
	for (int j = 0; j < kGrid; ++j)
	{
		const float y0 = floorf(L.mapY + float(j) * cell), y1 = floorf(L.mapY + float(j + 1) * cell);
		for (int i = 0; i < kGrid; ++i)
		{
			const float x0 = floorf(L.mapX + float(i) * cell), x1 = floorf(L.mapX + float(i + 1) * cell);
			Box(x0, y0, x1 - x0, y1 - y0, gTerrain[j * kGrid + i]);
		}
	}
	FASTVB.Render();
	CSPRITERENDERER::mBatch = FALSE;
}

void DrawGrid()
{
	// a line every 16, 32, 64 or 128 world units (about 40 pixels apart or more), and the frame
	const float t = floorf(L.s) > 1.f ? floorf(L.s) : 1.f;
	float step = 16.f;
	while (step * L.k < 40.f * L.s && step < 256.f) step *= 2.f;
	for (float wx = ceilf(gViewX / step) * step; wx < gViewX + gViewSpan; wx += step) Box(floorf(Px(wx)), L.mapY, t, L.mapSide, 0x30ffffff);
	for (float wy = ceilf(gViewY / step) * step; wy < gViewY + gViewSpan; wy += step) Box(L.mapX, floorf(Py(wy)), L.mapSide, t, 0x30ffffff);
	Outline(L.mapX - t, L.mapY - t, L.mapSide + 2.f * t, L.mapSide + 2.f * t, t, 0xff7a8794);
}

std::uint64_t MapPulseStartNs();

void DrawSquads()
{
	const float t = floorf(L.s) > 1.f ? floorf(L.s) : 1.f;
	float pulse = 0.f;
	const std::uint64_t pulseStart = MapPulseStartNs();
	if (pulseStart != 0 && gSelected < 0)
	{
		const double elapsed = SecondsBetween(pulseStart, Ns());
		if (elapsed < 1.5)
		{
			const float fade = 1.f - float(elapsed / 1.5);
			const float wave = 0.5f - 0.5f * cosf(float(elapsed) * (4.f * 3.14159265f / 1.5f));
			pulse = wave * fade;
		}
	}
	// the enemy squads, below everything of ours
	for (int i = 0; i < gCount; ++i)
	{
		const CeCmdSquad &s = gSquads[i];
		const float h = floorf(2.5f * L.s + 0.5f + sqrtf(float(s.members)) * 0.5f * L.s);
		if (s.friendly || !s.visible || !InsideMap(Px(s.x), Py(s.y), h)) continue;
		Box(floorf(Px(s.x) - h), floorf(Py(s.y) - h), 2.f * h, 2.f * h, kEnemy);
		Outline(floorf(Px(s.x) - h), floorf(Py(s.y) - h), 2.f * h, 2.f * h, t, 0xff3a0e0e);
	}
	// the standing orders: a dotted line to the goal and a mark on it, clipped to the map
	for (int i = 0; i < gCount; ++i)
	{
		const CeCmdSquad &s = gSquads[i];
		if (!s.friendly || (s.verb != CE_CMD_MOVE && s.verb != CE_CMD_ADVANCE && s.verb != CE_CMD_FALLBACK)) continue;
		const DWORD colour = OrderColour(s.verb);
		const float gx = Px(s.gx), gy = Py(s.gy), m = 5.f * L.s;
		float x0 = Px(s.x), y0 = Py(s.y), x1 = gx, y1 = gy;
		if (!s.arrived && ClipToMap(x0, y0, x1, y1)) Dots(x0, y0, x1, y1, t * 1.5f, colour);
		if (OnMap(gx, gy))
		{
			Box(floorf(gx - m), floorf(gy - t), 2.f * m, 2.f * t, colour);
			Box(floorf(gx - t), floorf(gy - m), 2.f * t, 2.f * m, colour);
		}
	}
	// our squads: the boxes, then their counts, so a neighbour's box never hides a count
	for (int i = 0; i < gCount; ++i)
	{
		const CeCmdSquad &s = gSquads[i];
		if (!s.friendly || !InsideMap(Px(s.x), Py(s.y), BoxHalf(s) + 3.f * t)) continue;
		const float h = BoxHalf(s), x = floorf(Px(s.x)), y = floorf(Py(s.y));
		const DWORD colour = s.commandable ? kFriend : kFriendDim;
		const DWORD edge = (s.commandable && pulse > 0.f) ? Mix(colour, 0xffd8ffd8, 0.55f * pulse) : colour;
		if (s.commandable) Box(x - h, y - h, 2.f * h, 2.f * h, Shade(colour, 0.55f + 0.25f * pulse));
		Outline(x - h, y - h, 2.f * h, 2.f * h, 2.f * t, edge);
		if (s.commandable && pulse > 0.01f)
		{
			DWORD alpha = DWORD(pulse * 150.f + 0.5f);
			if (alpha > 255u) alpha = 255u;
			const DWORD halo = (alpha << 24) | (kFriend & 0x00ffffffu);
			Outline(x - h - 2.f * t, y - h - 2.f * t, 2.f * (h + 2.f * t), 2.f * (h + 2.f * t), t, halo);
		}
		if (const char *letter = OrderLetter(s.verb)) Text(x, y - LineHeight() * 0.5f, OrderColour(s.verb), letter, 0.f, true);
		else if (s.vehicles) Box(x - h * 0.45f, y - t, h * 0.9f, 2.f * t, edge);	// a bar across a vehicle squad, a dot for infantry
		else Box(x - t, y - t, 2.f * t, 2.f * t, edge);
		if (s.selected) Outline(x - h - 3.f * t, y - h - 3.f * t, 2.f * (h + 3.f * t), 2.f * (h + 3.f * t), 2.f * t, kPick);		// every picked squad, not the lead alone
		if (s.ordinal == gHover) Outline(x - h - 5.f * t, y - h - 5.f * t, 2.f * (h + 5.f * t), 2.f * (h + 5.f * t), t, kFocus);
	}
	// the counts, each where it covers neither a box nor another count (the places are tried in the order below)
	struct Rect { float x0, y0, x1, y1; } taken[2 * kMaxSquads];
	int nTaken = 0;
	for (int i = 0; i < gCount; ++i)
	{
		const CeCmdSquad &s = gSquads[i];
		if (!s.friendly || !InsideMap(Px(s.x), Py(s.y), BoxHalf(s) + 3.f * t) || nTaken >= 2 * kMaxSquads - 2) continue;
		const float h = BoxHalf(s) + 3.f * t, x = floorf(Px(s.x)), y = floorf(Py(s.y));
		taken[nTaken++] = {x - h, y - h, x + h, y + h};
	}
	for (int i = 0; i < gCount; ++i)
	{
		const CeCmdSquad &s = gSquads[i];
		if (!s.friendly || !InsideMap(Px(s.x), Py(s.y), BoxHalf(s) + 3.f * t)) continue;
		char count[16];
		snprintf(count, sizeof(count), "%d", s.members);
		const float tw = TextWidth(count, L.s), th = LineHeight(), h = BoxHalf(s), x = floorf(Px(s.x)), y = floorf(Py(s.y)), gap = 2.f * t;
		// below, right, above and left of the box, then its four corners, then a line further out; the first that is clear, else the one that covers least
		const float spots[12][2] = {
			{x - tw * 0.5f, y + h + gap}, {x + h + gap + t, y - th * 0.5f}, {x - tw * 0.5f, y - h - gap - th}, {x - h - gap - t - tw, y - th * 0.5f},
			{x + h + gap, y + h + gap}, {x + h + gap, y - h - gap - th}, {x - h - gap - tw, y - h - gap - th}, {x - h - gap - tw, y + h + gap},
			{x - tw * 0.5f, y + h + gap + th}, {x - tw * 0.5f, y - h - gap - 2.f * th}, {x + h + gap + t + tw * 0.25f, y + th * 0.5f}, {x - h - gap - t - tw * 1.25f, y + th * 0.5f}};
		int pick = -1, fallback = 0;
		float least = 1e30f;
		for (int c = 0; c < 12; ++c)
		{
			float covered = 0.f;
			for (int k = 0; k < nTaken; ++k)
			{
				const float w = fminf(spots[c][0] + tw, taken[k].x1) - fmaxf(spots[c][0], taken[k].x0), v = fminf(spots[c][1] + th, taken[k].y1) - fmaxf(spots[c][1], taken[k].y0);
				if (w > 0.f && v > 0.f) covered += w * v;
			}
			if (covered == 0.f) { pick = c; break; }
			if (covered < least) { least = covered; fallback = c; }
		}
		if (pick < 0) pick = fallback;
		if (nTaken < 2 * kMaxSquads) taken[nTaken++] = {spots[pick][0], spots[pick][1], spots[pick][0] + tw, spots[pick][1] + th};
		Text(spots[pick][0], spots[pick][1], s.commandable ? kText : kQuiet, count);
	}
	// the pilot's engine
	if (CBattleEngine *engine = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL)
	{
		const float x = floorf(Px(engine->GetPos().X)), y = floorf(Py(engine->GetPos().Y)), m = 6.f * L.s;
		if (OnMap(x, y))
		{
			Box(x - m, y - t, 2.f * m, 2.f * t, kPilot);
			Box(x - t, y - m, 2.f * t, 2.f * m, kPilot);
			Outline(x - m * 0.6f, y - m * 0.6f, m * 1.2f, m * 1.2f, t, kPilot);
		}
	}
}

void DrawPanel()
{
	const float x = L.panelX, pad = 8.f * L.s, line = LineHeight() + 3.f * L.s;
	float y = L.mapY;
	Box(x, y, L.panelW, L.mapSide, kPanel);
	Outline(x, y, L.panelW, L.mapSide, floorf(L.s) > 1.f ? floorf(L.s) : 1.f, kEdge);
	y += pad;
	const float room = L.panelW - 2.f * pad;
	const CeCmdSquad *s = ByOrdinal(gSelected);
	char text[96];
	if (!s)
	{
		Text(x + pad, y, kText, "No Squad Picked", room);
		y += line * 1.5f;
		snprintf(text, sizeof(text), "%d squads take orders.", CommandableCount());
		Text(x + pad, y, kQuiet, text, room);
		y += line * 1.5f;
		Text(x + pad, y, kQuiet, "Click a squad of yours,", room);
		y += line;
		Text(x + pad, y, kQuiet, "or press Tab.", room);
		y += line * 2.f;
		if (const CeCmdSquad *h = ByOrdinal(gHover))
		{
			Text(x + pad, y, kText, h->unit[0] ? h->unit : (h->vehicles ? "Vehicles" : "Infantry"), room);
			y += line;
			snprintf(text, sizeof(text), "%d unit%s%s", h->members, h->members == 1 ? "" : "s", h->commandable ? "" : ", no orders");
			Text(x + pad, y, h->commandable ? kQuiet : kEnemy, text, room);
		}
		return;
	}
	// the picked squads: how many, then the lead's card (the squads ordered together are the selection, as in the live view)
	if (gSel.n > 1)
	{
		snprintf(text, sizeof(text), "%d squads picked", gSel.n);
		Text(x + pad, y, kText, text, room);
		y += line * 1.4f;
	}
	Text(x + pad, y, kText, s->unit[0] ? s->unit : (s->vehicles ? "Vehicles" : "Infantry"), room);
	y += line;
	if (s->peak > s->members) snprintf(text, sizeof(text), "%s, %d of %d units", s->vehicles ? "Vehicles" : "Infantry", s->members, s->peak);
	else snprintf(text, sizeof(text), "%s, %d unit%s", s->vehicles ? "Vehicles" : "Infantry", s->members, s->members == 1 ? "" : "s");
	Text(x + pad, y, kQuiet, text, room);
	y += line * 1.4f;
	snprintf(text, sizeof(text), "Order: %s", OrderName(*s));
	Text(x + pad, y, kText, text, room);
	y += line;
	if (s->deploys) Text(x + pad, y, kQuiet, "Hold only", room);
}

void DrawLegend()
{
	const float t = floorf(L.s) > 1.f ? floorf(L.s) : 1.f, line = LineHeight() + 3.f * L.s, x = L.panelX + 8.f * L.s, room = L.panelW - 16.f * L.s;
	float y = L.mapY + L.mapSide - 8.f * line - 8.f * L.s;
	const float m = 4.f * L.s;
	if (gUntracked > 0)		// the order layer's table is full: say so rather than leave squads off the map without a word
	{
		char text[48];
		snprintf(text, sizeof(text), "%d more squads are not shown", gUntracked);
		Text(x, y - line * 1.4f, kEnemy, text, room);
	}
	Outline(x, y + 1.f, 2.f * m, 2.f * m, t, kFriend);
	Text(x + 3.f * m, y, kQuiet, "your squad, units", room - 3.f * m);
	y += line;
	// what a box without an order wears (a bar for a vehicle squad, a dot for infantry), and what the letters in the others mean
	const float x2 = x + room * 0.5f;
	Outline(x, y + 1.f, 2.f * m, 2.f * m, t, kFriend);
	Box(x + m * 0.3f, y + 1.f + m - t, m * 1.4f, 2.f * t, kFriend);
	Text(x + 3.f * m, y, kQuiet, "vehicles", room * 0.5f - 3.f * m);
	Outline(x2, y + 1.f, 2.f * m, 2.f * m, t, kFriend);
	Box(x2 + m - t, y + 1.f + m - t, 2.f * t, 2.f * t, kFriend);
	Text(x2 + 3.f * m, y, kQuiet, "infantry", room * 0.5f - 3.f * m);
	y += line;
	Text(x, y, kQuiet, "M move  A advance", room);
	y += line;
	Text(x, y, kQuiet, "H hold  F fall back", room);
	y += line;
	Box(x, y + 1.f, 2.f * m, 2.f * m, kEnemy);
	Text(x + 3.f * m, y, kQuiet, "enemy squad", room - 3.f * m);
	y += line;
	Box(x, y + m, 2.f * m, t, kPilot);
	Box(x + m - t * 0.5f, y + 1.f, t, 2.f * m, kPilot);
	Text(x + 3.f * m, y, kQuiet, "you", room - 3.f * m);
	y += line;
	Dots(x, y + m, x + 2.f * m, y + m, t * 1.5f, kMoveColour);
	Text(x + 3.f * m, y, kQuiet, "a squad's standing order", room - 3.f * m);
}

void DrawHints()
{
	const float line = LineHeight() + 2.f * L.s, y = L.h - 40.f * L.s;
	const float room = L.w - 24.f * L.s;
	// A tester's page (TacticalMapAllowed): the same orders and keys as the live view, listed in full.
	Text(12.f * L.s, y, kQuiet, "Right click: advance, fights   Ctrl right click: move   A, then click: advance   H, X: hold, fires   B: fall back   Delete: release   V: live view", room);
	Text(12.f * L.s, y + line, kQuiet, "Click, Shift click: pick   Ctrl A: all   Ctrl 1 to 9: keep a group   Tab: next   Wheel, Q, E, arrows: zoom, pan   Space: to you   Esc, M: close", room);
}

// The last thing the map told the player, in the title bar, to the right.
void DrawNote()
{
	if (!gNote[0] || PortPresentCount() >= gNoteUntil) return;
	const float room = L.w * 0.5f, w = TextWidth(gNote, L.s) < room ? TextWidth(gNote, L.s) : room;		// half the width: the title bar's text ends at 43 percent of it at 640 x 480
	Text(L.w - 12.f * L.s - w, 8.f * L.s, kPick, gNote, room);
}

// The pointer: an arrow whose tip is the point a click acts on, white with a dark edge, yellow while an order waits for its click. (The game's own ship pointer is a
// sprite; the live view draws only through the device, so its shape is drawn here in rows, as a sprite of it would be.)
bool StrategicLive();			// the live view is open (below)
bool UnitHasArmedTarget();		// per-unit order waiting for a target click (below)
DWORD StrategicCursorOverride();	// red when hovering a hostile target, cyan when patrol is armed, else 0
int gHudFollowSquad = -1;
void DrawCursor()
{
	if (StrategicLive() && !gLiveShown) return;		// the live view's pointer shows once the mouse has moved (after a reopen it would sit in a corner)
	const float p = L.s > 1.f ? L.s : 1.f, x = float(MOUSE_X), y = float(MOUSE_Y);
	const DWORD customCol = StrategicLive() ? StrategicCursorOverride() : 0u;
	const DWORD fill = customCol ? customCol : ((gArmed || UnitHasArmedTarget()) ? kFocus : 0xffffffff);
	const int rows = 14;
	for (int r = 0; r < rows; ++r)
	{
		const float w = r < 10 ? float(r) * 0.6f : float(rows - r) * 1.2f + 1.f;		// widening to the shoulder, then the notch towards the tail
		Box(x - p, y + float(r) * p - p, (w + 2.f) * p, 3.f * p, 0xc0000000);
	}
	for (int r = 1; r < rows - 1; ++r)
	{
		const float w = r < 10 ? float(r) * 0.6f : float(rows - r) * 1.2f + 1.f;
		Box(x, y + float(r) * p, w * p, p, fill);
	}
	Box(x + 3.f * p, y + 10.f * p, 2.f * p, 7.f * p, 0xc0000000);		// the tail
	Box(x + 3.5f * p, y + 10.f * p, p, 6.f * p, fill);
}


// CE_STRATEGIC_SLICE_5A_BEGIN
void BuildMinimapTerrain() {
    const int level = GAME.GetCurrentLevel();
    const std::uint64_t sampleHash = MinimapTerrainSampleHash();
    if (gMinimapTerrainLevel == level &&
        gMinimapTerrainHash == sampleHash &&
        fabsf(gMinimapBoundsX0 - gBoundsX0) < 0.5f && fabsf(gMinimapBoundsY0 - gBoundsY0) < 0.5f &&
        fabsf(gMinimapBoundsX1 - gBoundsX1) < 0.5f && fabsf(gMinimapBoundsY1 - gBoundsY1) < 0.5f)
        return;
    const float spanX = gBoundsX1 - gBoundsX0, spanY = gBoundsY1 - gBoundsY0;
    if (!(spanX > 0.f) || !(spanY > 0.f)) return;
    static float mh[kCeMinimapGrid * kCeMinimapGrid];
    static bool mValid[kCeMinimapGrid * kCeMinimapGrid];
    float lo = 1e30f, hi = -1e30f;
    const float cellX = spanX / float(kCeMinimapGrid);
    const float cellY = spanY / float(kCeMinimapGrid);
    const float maxMapX = MAP.mGridWidth > 1 ? (float(MAP.mGridWidth - 1) - 1e-3f) : 0.f;
    const float maxMapY = MAP.mGridHeight > 1 ? (float(MAP.mGridHeight - 1) - 1e-3f) : 0.f;
    for (int j = 0; j < kCeMinimapGrid; ++j) {
        const float rawY = gBoundsY0 + (float(j) + 0.5f) * cellY;
        const float wy = (rawY >= gBoundsY0 && rawY <= gBoundsY1 && rawY >= maxMapY && maxMapY > 0.f) ? maxMapY : rawY;
        for (int i = 0; i < kCeMinimapGrid; ++i) {
            const float rawX = gBoundsX0 + (float(i) + 0.5f) * cellX;
            const float wx = (rawX >= gBoundsX0 && rawX <= gBoundsX1 && rawX >= maxMapX && maxMapX > 0.f) ? maxMapX : rawX;
            float h = 0.f;
            const bool ok = StrategicHeight(wx, wy, &h);
            mValid[j * kCeMinimapGrid + i] = ok;
            mh[j * kCeMinimapGrid + i] = ok ? h : 0.f;
            if (ok) {
                if (h < lo) lo = h;
                if (h > hi) hi = h;
            }
        }
    }
    if (lo > hi) { lo = 0.f; hi = 1.f; }
    const float water = MAP.GetWaterLevel();
    const float toLand = water > lo ? (water - lo) : 1.f;
    const float toSea = hi > water ? (hi - water) : 1.f;
    auto mmMix = [](uint32_t a, uint32_t b, float f) -> uint32_t {
        if (f < 0.f) f = 0.f;
        if (f > 1.f) f = 1.f;
        uint32_t out = 0xff000000u;
        for (int sh = 0; sh <= 16; sh += 8) {
            const float ca = float((a >> sh) & 255u), cb = float((b >> sh) & 255u);
            int ch = int(ca + (cb - ca) * f + 0.5f);
            if (ch < 0) ch = 0;
            if (ch > 255) ch = 255;
            out |= uint32_t(ch) << sh;
        }
        return out;
    };
    auto mmShade = [](uint32_t c, float f) -> uint32_t {
        uint32_t out = 0xff000000u;
        for (int sh = 0; sh <= 16; sh += 8) {
            int ch = int(float((c >> sh) & 255u) * f);
            if (ch < 0) ch = 0;
            if (ch > 255) ch = 255;
            out |= uint32_t(ch) << sh;
        }
        return out;
    };
    const float cellAvg = (cellX + cellY) * 0.5f;
    for (int j = 0; j < kCeMinimapGrid; ++j) {
        for (int i = 0; i < kCeMinimapGrid; ++i) {
            const int idx = j * kCeMinimapGrid + i;
            if (!mValid[idx]) {
                gMinimapTerrain[idx] = 0xff0c1218u;
                continue;
            }
            const float h = mh[idx];
            const int wi = (i > 0 && mValid[j * kCeMinimapGrid + i - 1]) ? (i - 1) : i;
            const int ei = (i + 1 < kCeMinimapGrid && mValid[j * kCeMinimapGrid + i + 1]) ? (i + 1) : i;
            const int nj = (j > 0 && mValid[(j - 1) * kCeMinimapGrid + i]) ? (j - 1) : j;
            const int sj = (j + 1 < kCeMinimapGrid && mValid[(j + 1) * kCeMinimapGrid + i]) ? (j + 1) : j;
            const float west = mh[j * kCeMinimapGrid + wi];
            const float east = mh[j * kCeMinimapGrid + ei];
            const float north = mh[nj * kCeMinimapGrid + i];
            const float south = mh[sj * kCeMinimapGrid + i];
            const float slope = ((east - west) + (south - north)) * 0.5f * (6.f / (cellAvg > 0.5f ? cellAvg : 0.5f));
            float light = 1.f + slope / (toLand * 0.22f);
            if (light < 0.72f) light = 0.72f;
            if (light > 1.28f) light = 1.28f;
            uint32_t c;
            if (h > water)
                c = mmMix(0xff1e4b6eu, 0xff0a1c30u, (h - water) / toSea);
            else {
                const float up = (water - h) / toLand;
                c = up < 0.5f ? mmMix(0xff284e28u, 0xff627236u, up * 2.f) : mmMix(0xff627236u, 0xffb8b29eu, (up - 0.5f) * 2.f);
                c = mmShade(c, light);
            }
            gMinimapTerrain[idx] = c;
        }
    }
    gMinimapTerrainLevel = level;
    gMinimapTerrainHash = sampleHash;
    gMinimapBoundsX0 = gBoundsX0; gMinimapBoundsY0 = gBoundsY0;
    gMinimapBoundsX1 = gBoundsX1; gMinimapBoundsY1 = gBoundsY1;
}

void ComputeMinimapFrustum(const CeWorldViewSample& view, bool haveView, CeCmdMinimapData& data) {
    data.hasFrustum = false;
    data.camFocusX = gViewX + gViewSpan * 0.5f;
    data.camFocusY = gViewY + gViewSpan * 0.5f;
    if (haveView) {
        const float corners[4][2] = {{0.f, 0.f}, {L.w, 0.f}, {L.w, L.h}, {0.f, L.h}};
        bool allOk = true;
        for (int k = 0; k < 4; ++k) {
            CeViewPoint nearPt = {}, farPt = {};
            if (!CeViewRay(view.view, view.projection, view.viewport, corners[k][0], corners[k][1], &nearPt, &farPt)) {
                allOk = false; break;
            }
            const float dz = farPt.z - nearPt.z;
            if (fabsf(dz) < 1e-4f) { allOk = false; break; }
            float t = (gStrategicFocusZ - nearPt.z) / dz;
            if (t < 0.f) t = 1.f;
            if (t > 1.f) t = 1.f;
            float wx = nearPt.x + (farPt.x - nearPt.x) * t;
            float wy = nearPt.y + (farPt.y - nearPt.y) * t;
            // Clamp huge horizon rays smoothly to visible span radius around camera focus.
            const float maxRad = gViewSpan * 1.8f;
            const float dx = wx - data.camFocusX, dy = wy - data.camFocusY;
            const float dist = sqrtf(dx * dx + dy * dy);
            if (dist > maxRad && dist > 1e-3f) {
                wx = data.camFocusX + (dx / dist) * maxRad;
                wy = data.camFocusY + (dy / dist) * maxRad;
            }
            data.frustumX[k] = wx;
            data.frustumY[k] = wy;
        }
        if (allOk) { data.hasFrustum = true; return; }
    }
    const float half = gViewSpan * 0.5f;
    data.frustumX[0] = data.camFocusX - half; data.frustumY[0] = data.camFocusY - half;
    data.frustumX[1] = data.camFocusX + half; data.frustumY[1] = data.camFocusY - half;
    data.frustumX[2] = data.camFocusX + half; data.frustumY[2] = data.camFocusY + half;
    data.frustumX[3] = data.camFocusX - half; data.frustumY[3] = data.camFocusY + half;
    data.hasFrustum = true;
}

void DrawStrategicMinimap(const CeWorldViewSample& view, bool haveView, int hudAllegiance) {
    if (!gMinimapVisible || gDown[DIK_F1]) { gMinimapLayout = CeCmdMinimapLayout{}; return; }
    gMinimapLayout = CeCmdMinimapComputeLayout(gHudLayout, gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1);
    if (!gMinimapLayout.valid) return;
    BuildMinimapTerrain();
    CeCmdMinimapBlip blips[kCeMinimapMaxBlips];
    int nBlips = 0;
    // Highest-priority markers first so they are never evicted by the blip cap:
    // 1. Pilot Battle Engine crosshair
    if (CBattleEngine* be = GAME.GetPlayer(0) ? GAME.GetPlayer(0)->GetBattleEngine() : NULL) {
        if (be->GetLife() > 0.f && nBlips < kCeMinimapMaxBlips)
            blips[nBlips++] = {be->GetPos().X, be->GetPos().Y, CE_MM_PILOT};
    }
    // 2. Friendly production structures & rally points
    CeCmdStructureView structs[kCeMaxStructures];
    const int nStructs = CeCmdStructureList(structs, kCeMaxStructures);
    for (int i = 0; i < nStructs && nBlips < kCeMinimapMaxBlips; ++i) {
        blips[nBlips++] = {structs[i].x, structs[i].y, CE_MM_FRIEND_STRUCT};
        if (structs[i].hasRally && nBlips < kCeMinimapMaxBlips)
            blips[nBlips++] = {structs[i].rallyX, structs[i].rallyY, CE_MM_RALLY};
    }
    // 3. Selected friendly squads & squadless units
    for (int i = 0; i < gCount && nBlips < kCeMinimapMaxBlips; ++i) {
        const CeCmdSquad& sq = gSquads[i];
        if (sq.members <= 0 || !sq.friendly || !sq.selected) continue;
        blips[nBlips++] = {sq.x, sq.y, CE_MM_FRIEND_SELECTED};
    }
    for (int i = 0; i < gUnitNativeCount && nBlips < kCeMinimapMaxBlips; ++i) {
        if (!gUnitNative[i].friendly || gUnitNative[i].ordinal >= 0 || !gUnitUi.IsSelected(gUnitNative[i].key)) continue;
        blips[nBlips++] = {gUnitNative[i].position[0], gUnitNative[i].position[1], CE_MM_FRIEND_SELECTED};
    }
    // 4. Unselected friendly squads & squadless units
    for (int i = 0; i < gCount && nBlips < kCeMinimapMaxBlips; ++i) {
        const CeCmdSquad& sq = gSquads[i];
        if (sq.members <= 0 || !sq.friendly || sq.selected) continue;
        blips[nBlips++] = {sq.x, sq.y, CE_MM_FRIEND_UNIT};
    }
    for (int i = 0; i < gUnitNativeCount && nBlips < kCeMinimapMaxBlips; ++i) {
        if (!gUnitNative[i].friendly || gUnitNative[i].ordinal >= 0 || gUnitUi.IsSelected(gUnitNative[i].key)) continue;
        blips[nBlips++] = {gUnitNative[i].position[0], gUnitNative[i].position[1], CE_MM_FRIEND_UNIT};
    }
    // 5. Hostile buildings & visible hostile units (use gHostiles when available to avoid double-counting with gSquads)
    if (gHostileCount > 0) {
        for (int i = 0; i < gHostileCount && nBlips < kCeMinimapMaxBlips; ++i) {
            if (!gHostiles[i].visible || !gHostiles[i].building) continue;
            blips[nBlips++] = {gHostiles[i].x, gHostiles[i].y, CE_MM_ENEMY_STRUCT};
        }
        for (int i = 0; i < gHostileCount && nBlips < kCeMinimapMaxBlips; ++i) {
            if (!gHostiles[i].visible || gHostiles[i].building) continue;
            blips[nBlips++] = {gHostiles[i].x, gHostiles[i].y, CE_MM_ENEMY_UNIT};
        }
    } else {
        for (int i = 0; i < gCount && nBlips < kCeMinimapMaxBlips; ++i) {
            const CeCmdSquad& sq = gSquads[i];
            if (sq.members <= 0 || sq.friendly || !sq.visible) continue;
            blips[nBlips++] = {sq.x, sq.y, CE_MM_ENEMY_UNIT};
        }
    }
    // Optional Living Sandbox capture nodes (weak hook, links cleanly with or without sandbox!)
    CeCmdMinimapNode nodes[kCeMinimapMaxNodes];
    int nNodes = 0;
    if (PortCeLivingSandboxNodeInfo) {
        for (int idx = 0; idx < kCeMinimapMaxNodes; ++idx) {
            float nx = 0.f, ny = 0.f, ctrl = 0.f;
            int owner = -1;
            const char* nname = NULL;
            if (!PortCeLivingSandboxNodeInfo(idx, &nx, &ny, &ctrl, &owner, &nname)) break;
            CeCmdMinimapNode& nd = nodes[nNodes++];
            nd = CeCmdMinimapNode{};
            nd.wx = nx; nd.wy = ny; nd.control = ctrl; nd.owner = owner;
            CeCmdHudSanitizeText(nname ? nname : "Node", nd.name, sizeof(nd.name));
        }
    }
    CeCmdMinimapData mmData = {};
    mmData.terrainPixels = gMinimapTerrain;
    mmData.terrainGrid = kCeMinimapGrid;
    mmData.blips = blips;
    mmData.blipCount = nBlips;
    mmData.nodes = nodes;
    mmData.nodeCount = nNodes;
    ComputeMinimapFrustum(view, haveView, mmData);
    const CeCmdHudDrawOps ops = {RtsHudBox, RtsHudOutline, RtsHudText, RtsHudTextWidth, RtsHudLineHeight, RtsHudCurvedPanel};
    CeCmdHudDrawMinimap(ops, gMinimapLayout, mmData, L.s, hudAllegiance);
}

bool StrategicMinimapPointerDown(WORD key, float px, float py, bool shift, bool ctrl) {
    if (!gMinimapVisible || gDown[DIK_F1]) return false;
    const CeCmdHudLayout lay = gHudLayout.valid ? gHudLayout
        : CeCmdHudComputeLayout(L.w, L.h, L.s, StrategicUiBottom(), gHudPlacardCount, gHudPage);
    const CeCmdMinimapLayout mm = CeCmdMinimapComputeLayout(lay, gBoundsX0, gBoundsY0, gBoundsX1, gBoundsY1);
    if (!CeCmdMinimapHitTest(mm, px, py)) return false;
    float wx = 0.f, wy = 0.f;
    if (!CeCmdMinimapScreenToWorld(mm, px, py, &wx, &wy)) return true;
    if (key == 0 || key == 2) {
        if (gRallyArmed) {
            gRallyArmed = false;
            CeCmdStructureView selStruct = {};
            if (CeCmdStructureSelected(&selStruct) && CeCmdStructureSetRally(selStruct.thingNumber, wx, wy)) {
                CeCmdVoicePlay(CE_VOICE_MOVE, Ns());
                Note("Factory rally point set.");
            } else {
                Note("Select a factory first.");
            }
            return true;
        }
        if (gPatrolArmed) {
            RtsIssuePatrol(wx, wy);
            return true;
        }
        if (gArmed) {
            RtsIssuePointOrder(gStrategicClickOrder, wx, wy, shift);
            return true;
        }
    }
    if (key == 0) {
        gMinimapDragging = true;
        gFocusTrip.squad = -1;
        gFocusTrip.squadHandle = kCeEntityHandleInvalid;
        SetView(wx, wy, gViewSpan);
        return true;
    }
    if (key == 2) {
        CeCmdStructureView selStruct = {};
        if (CeCmdStructureSelected(&selStruct)) {
            if (CeCmdStructureSetRally(selStruct.thingNumber, wx, wy)) {
                CeCmdVoicePlay(CE_VOICE_MOVE, Ns());
                Note("Factory rally point set.");
            }
            return true;
        }
        RtsIssuePointOrder(ctrl ? CE_CMD_MOVE : CE_CMD_ADVANCE, wx, wy, shift);
        return true;
    }
    return true;
}

// CE_STRATEGIC_SLICE_5A_END

}  // namespace ce_cmdmap

#endif
