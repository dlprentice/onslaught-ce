// SPDX-License-Identifier: GPL-3.0-only
// Pure C++14 header for the test-kit-only Blank Controlled Unit Test Bench
// (CE_MODE_TEST_BENCH). Zero engine headers and zero heap allocations so both
// the game adapter (port/game/ce_test_bench.cpp, compiled only under --test-kit)
// and standalone ASan/UBSan host tests (port/tools/ce_test_bench_tests.py)
// share identical arena generation, world serialization, and shot-miss math.
#ifndef PORT_CE_TEST_BENCH_H
#define PORT_CE_TEST_BENCH_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace CeTestBench {

enum {
	kDefaultDonorLevel = 100,
	kBaseWorldId = 978,
	kMapId = 978,
	kWorldVersion = 50,
	kGridShift = 9,
	kCells = 1 << kGridShift,           // 512 x 512 m flat calibration plane
	kPatchCells = 8,
	kPatchSamples = kPatchCells + 1,    // 9 x 9 seam-duplicated patch vertices
	kPatches = kCells / kPatchCells,    // 64 x 64 terrain patches
	kHeightSamples = kPatches * kPatches * kPatchSamples * kPatchSamples,
	kMaxWorldBodyBytes = 4096,
	kNameLimit = 127,
	kOidUnit = 8,                       // matches OID_CUnit in src/oids.h
	kOidStart = 15,                     // matches OID_CStart in src/oids.h
	kAllegianceForseti = 0,             // matches kForsetiAllegiance
	kAllegianceMuspell = 1,             // matches kMuspellAllegiance
	kAllegianceNeutral = 2,
	kMinorGridStep = 10,                // 10 m minor distance-calibration grid
	kMajorGridStep = 50,                // 50 m major distance-calibration grid
	kTexFmtA1R5G5B5 = 1,
	kTexFmtA4R4G4B4 = 2,
	kTexFmtA8R8G8B8 = 4,
};

// BEA world coordinates: X east, Y north, Z down.
constexpr float kHeightScale = 1.0f / 512.0f;
constexpr float kFlatGroundZ = 0.0f;
constexpr float kWaterLevel = 96.0f;    // 96 m below flat Z=0 ground plane
constexpr float kNavalWaterLevel = 0.0f;
constexpr float kNavalSeabedZ = 30.0f;  // 30 m deep flat ocean basin for naval/submarine tests
constexpr float kNavalPadZ = -2.0f;     // 2 m above water so Player 1 BE never drowns in naval bench
constexpr float kNavalStartX = 56.0f;   // Far SW corner dry pad: keeps central (256, 256..450) naval range pure open ocean
constexpr float kNavalStartY = 56.0f;
constexpr float kNavalPadInnerR = 16.0f;
constexpr float kNavalPadOuterR = 26.0f;
constexpr float kStartX = 256.0f;
constexpr float kStartY = 256.0f;
constexpr float kStartZ = 0.0f;
constexpr const char *kPlayerConfig = "Standard";

inline int AsciiLower(int c) {
	return (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
}

inline bool StrEqualsIgnoreCase(const char *a, const char *b) {
	if (!a || !b) return false;
	while (*a && *b) {
		if (AsciiLower(static_cast<unsigned char>(*a)) !=
		    AsciiLower(static_cast<unsigned char>(*b)))
			return false;
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

inline bool ValidPrintableName(const char *text, unsigned *outLen = nullptr) {
	if (!text) return false;
	unsigned n = 0u;
	while (n <= kNameLimit && text[n]) {
		const unsigned char c = static_cast<unsigned char>(text[n]);
		if (c < 32u || c >= 127u) return false;
		++n;
	}
	if (n == 0u || n > kNameLimit) return false;
	if (outLen) *outLen = n;
	return true;
}

inline bool VecFinite3(const float *v) {
	return v && isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}

inline int SanitizeDonorLevel(int donorLevel) {
	return (donorLevel >= 1 && donorLevel <= 999) ? donorLevel : kDefaultDonorLevel;
}

inline bool DonorArchivePath(int donorLevel, char *outPath, size_t outCap) {
	if (!outPath || outCap < 32u) return false;
	const int lvl = SanitizeDonorLevel(donorLevel);
	const int n = snprintf(outPath, outCap, "data\\resources\\%d_res_PC.aya", lvl);
	return n > 0 && static_cast<size_t>(n) < outCap;
}

// Flat Z = 0.0f heightfield across all 64x64 patches (9x9 vertices each).
inline float HeightAt(float, float) {
	return kFlatGroundZ;
}

inline void FillFlatHeightSamples(int16_t *outSamples) {
	if (!outSamples) return;
	memset(outSamples, 0, static_cast<size_t>(kHeightSamples) * sizeof(int16_t));
}

inline float NavalBasinHeightAt(float x, float y) {
	const float dx = x - kNavalStartX;
	const float dy = y - kNavalStartY;
	const float r = sqrtf(dx * dx + dy * dy);
	if (r <= kNavalPadInnerR) return kNavalPadZ;
	if (r >= kNavalPadOuterR) return kNavalSeabedZ;
	const float t = (r - kNavalPadInnerR) / (kNavalPadOuterR - kNavalPadInnerR);
	const float s = t * t * (3.0f - 2.0f * t);
	return kNavalPadZ + (kNavalSeabedZ - kNavalPadZ) * s;
}

inline void FillNavalBasinHeightSamples(int16_t *outSamples) {
	if (!outSamples) return;
	for (int py = 0; py < kPatches; ++py) {
		for (int px = 0; px < kPatches; ++px) {
			const int baseIdx = (py * kPatches + px) * (kPatchSamples * kPatchSamples);
			for (int ly = 0; ly < kPatchSamples; ++ly) {
				const float wy = static_cast<float>(py * kPatchCells + ly);
				for (int lx = 0; lx < kPatchSamples; ++lx) {
					const float wx = static_cast<float>(px * kPatchCells + lx);
					const float z = NavalBasinHeightAt(wx, wy);
					const float scaled = z / kHeightScale;
					const int iv = static_cast<int>(scaled >= 0.0f ? (scaled + 0.5f) : (scaled - 0.5f));
					outSamples[baseIdx + ly * kPatchSamples + lx] = static_cast<int16_t>(iv);
				}
			}
		}
	}
}

// Procedural 10 m / 50 m distance-calibration grid centered on (256, 256) painted
// into MIXERMAP.mMap lightmap values in [16..58] (safe within BEA's [0..63] table).
inline uint8_t CalibrationGridLight(int x, int y) {
	if (x < 0) x = 0;
	if (x >= kCells) x = kCells - 1;
	if (y < 0) y = 0;
	if (y >= kCells) y = kCells - 1;

	const int dx = x >= 256 ? (x - 256) : (256 - x);
	const int dy = y >= 256 ? (y - 256) : (256 - y);

	// Primary axes through player origin (256, 256)
	if (dx == 0 || dy == 0) return 16u;
	// 50 m major grid lines (2 m crisp band on the outer side of 0/50/100...)
	if ((dx % kMajorGridStep) == 0 || (dy % kMajorGridStep) == 0) return 22u;
	// 10 m minor grid lines
	if ((dx % kMinorGridStep) == 0 || (dy % kMinorGridStep) == 0) return 38u;

	// Subtle 50 m quadrant checker so range bands stay legible from any altitude.
	const int qx = (x >= 256) ? ((x - 256) / kMajorGridStep) : (-1 - (255 - x) / kMajorGridStep);
	const int qy = (y >= 256) ? ((y - 256) / kMajorGridStep) : (-1 - (255 - y) / kMajorGridStep);
	return ((qx + qy) & 1) == 0 ? 58u : 52u;
}

inline void FillCalibrationMixerLight(uint8_t *outMap) {
	if (!outMap) return;
	for (int y = 0; y < kCells; ++y) {
		uint8_t *row = outMap + static_cast<size_t>(y) * static_cast<size_t>(kCells);
		for (int x = 0; x < kCells; ++x) {
			row[x] = CalibrationGridLight(x, y);
		}
	}
}

// ---------------------------------------------------------------------------
// Minimal blank version-50 world body (.wrd):
//   - 0 mission scripts
//   - 0 trees
//   - 0 AI units / squads
//   - Player 1 CStart at (startX, startY, startZ) when real == true
// ---------------------------------------------------------------------------
struct FlatWriter {
	uint8_t *buf;
	unsigned cap;
	unsigned pos;
	bool overflow;

	void u8(uint8_t v) {
		if (pos + 1u > cap) { overflow = true; return; }
		buf[pos++] = v;
	}
	void u16(uint16_t v) {
		u8(static_cast<uint8_t>(v & 0xffu));
		u8(static_cast<uint8_t>((v >> 8) & 0xffu));
	}
	void u32(uint32_t v) {
		u8(static_cast<uint8_t>(v & 0xffu));
		u8(static_cast<uint8_t>((v >> 8) & 0xffu));
		u8(static_cast<uint8_t>((v >> 16) & 0xffu));
		u8(static_cast<uint8_t>((v >> 24) & 0xffu));
	}
	void f32(float v) {
		uint32_t bits = 0u;
		memcpy(&bits, &v, sizeof(bits));
		u32(bits);
	}
	void vec3(const float *v) {
		f32(v[0]); f32(v[1]); f32(v[2]);
	}
	void shortName(const char *s) {
		const unsigned n = static_cast<unsigned>(strlen(s));
		if (n > 255u || pos + 1u + n > cap) { overflow = true; return; }
		u8(static_cast<uint8_t>(n));
		memcpy(buf + pos, s, n);
		pos += n;
	}
	void zstr(const char *s) {
		const unsigned n = static_cast<unsigned>(strlen(s)) + 1u;
		if (pos + n > cap) { overflow = true; return; }
		memcpy(buf + pos, s, n);
		pos += n;
	}
};

inline bool BuildBlankWorldBody(bool real, uint8_t *outBuf, unsigned outCap, unsigned *outSize,
                                float startX = kStartX, float startY = kStartY,
                                float startZ = kStartZ, float startYaw = 0.0f) {
	if (!outBuf || !outSize || outCap < 256u) return false;
	*outSize = 0u;
	if (!isfinite(startX) || !isfinite(startY) || !isfinite(startZ) || !isfinite(startYaw))
		return false;
	if (startX < 0.0f || startX > 512.0f || startY < 0.0f || startY > 512.0f ||
	    startZ < -256.0f || startZ > 256.0f)
		return false;

	FlatWriter w = {outBuf, outCap, 0u, false};
	w.u16(kWorldVersion);
	w.u32(3u); w.u32(0u); w.u32(0u);                 // header + unused fields
	w.u32(1u); w.shortName(kPlayerConfig);           // 1 player BE config
	w.u32(0u); w.u32(0u); w.u32(0u); w.u32(0u);      // ordinary single-player world
	w.u32(real ? static_cast<uint32_t>(kBaseWorldId) : 0xffffffffu);
	w.u32(0u);                                       // 0 mission scripts
	w.u32(static_cast<uint32_t>(kMapId));
	w.u32(0u);                                       // 0 named meshes

	const uint16_t thingCount = real ? 1u : 0u;
	w.u16(thingCount);
	if (real) {
		const float pos[3] = {startX, startY, startZ};
		const float ori[3] = {startYaw, 0.0f, 0.0f};
		w.u32(kOidStart);
		w.vec3(pos);
		w.vec3(ori);
		w.u32(0u);                                   // mMeshNo
		w.u32(static_cast<uint32_t>(kAllegianceForseti));
		w.u32(0xffffffffu);                          // mTarget (none)
		w.zstr("");                                  // mScript (none)
		w.zstr("ce.bench.player1");                  // mName
		w.zstr("");                                  // mSpawnScript (none)
		w.u32(1u);                                   // mActive = TRUE
		w.u32(0u);                                   // mAttachScriptsToUnits = FALSE
		w.u32(0u);                                   // mPlaneMode = FALSE (walker)
		w.u32(1u);                                   // mPlayerNumber = 1
	}

	w.u16(0u); w.u32(0u);                            // 0 tree groups & 0 tree types
	w.u16(1u); w.u32(0u); w.u32(0u);                 // empty influence map
	w.u16(0u);                                       // 0 waypoint paths
	for (unsigned i = 0; i < 5u; ++i) w.f32(0.0f);   // grading times
	w.u32(0u); w.u32(0u);                            // grading counts
	for (unsigned i = 0; i < 4u; ++i) w.f32(0.0f);   // trailing floats
	for (unsigned i = 0; i < 3u; ++i) w.u32(0u);     // 0 occupancy grids
	w.f32(0.0f);                                     // start time

	if (w.overflow || w.pos == 0u || w.pos > kMaxWorldBodyBytes) return false;
	*outSize = w.pos;
	return true;
}

struct BlankWorldSummary {
	uint16_t version;
	int32_t baseLevel;
	uint32_t scriptCount;
	uint32_t mapNumber;
	uint16_t thingCount;
	uint16_t startCount;
	uint16_t unitCount;
	uint16_t treeGroupCount;
	uint32_t treeTypeCount;
	float startPos[3];
	float startOri[3];
};

struct FlatReader {
	const uint8_t *buf;
	unsigned len;
	unsigned pos;
	bool err;

	uint8_t u8() {
		if (pos + 1u > len) { err = true; return 0u; }
		return buf[pos++];
	}
	uint16_t u16() {
		const uint16_t lo = u8();
		const uint16_t hi = u8();
		return static_cast<uint16_t>(lo | (hi << 8));
	}
	uint32_t u32() {
		const uint32_t b0 = u8(), b1 = u8(), b2 = u8(), b3 = u8();
		return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
	}
	float f32() {
		const uint32_t bits = u32();
		float v = 0.0f;
		memcpy(&v, &bits, sizeof(v));
		return v;
	}
	void skip(unsigned n) {
		if (n > len - pos) { err = true; pos = len; return; }
		pos += n;
	}
	bool readShortName(char *out, unsigned outCap) {
		const unsigned n = u8();
		if (err || n >= outCap || n > len - pos) { err = true; return false; }
		memcpy(out, buf + pos, n);
		out[n] = '\0';
		pos += n;
		return true;
	}
	bool skipZStr() {
		while (pos < len) {
			if (buf[pos++] == 0u) return true;
		}
		err = true;
		return false;
	}
};

inline bool VerifyBlankWorldBody(const uint8_t *buf, unsigned len, BlankWorldSummary *out) {
	if (!buf || len < 64u || !out) return false;
	memset(out, 0, sizeof(*out));
	FlatReader r = {buf, len, 0u, false};
	out->version = r.u16();
	if (out->version != kWorldVersion) return false;
	if (r.u32() != 3u) return false;
	r.skip(8u);
	if (r.u32() != 1u) return false;
	char cfg[132] = {};
	if (!r.readShortName(cfg, sizeof(cfg))) return false;
	r.skip(16u);
	out->baseLevel = static_cast<int32_t>(r.u32());
	out->scriptCount = r.u32();
	out->mapNumber = r.u32();
	const uint32_t namedMeshes = r.u32();
	if (out->scriptCount != 0u || namedMeshes != 0u) return false;
	out->thingCount = r.u16();
	for (uint16_t i = 0; i < out->thingCount; ++i) {
		const uint32_t oid = r.u32();
		const float px = r.f32(), py = r.f32(), pz = r.f32();
		const float ox = r.f32(), oy = r.f32(), oz = r.f32();
		r.skip(12u); // meshNo, allegiance, target
		if (!r.skipZStr() || !r.skipZStr() || !r.skipZStr()) return false;
		r.skip(8u);  // active, attachScripts
		if (oid == kOidStart) {
			r.skip(8u); // planeMode, playerNumber
			if (out->startCount == 0u) {
				out->startPos[0] = px; out->startPos[1] = py; out->startPos[2] = pz;
				out->startOri[0] = ox; out->startOri[1] = oy; out->startOri[2] = oz;
			}
			++out->startCount;
		} else if (oid == kOidUnit) {
			char def[132] = {};
			if (!r.readShortName(def, sizeof(def))) return false;
			r.skip(4u);
			++out->unitCount;
		} else {
			return false;
		}
	}
	out->treeGroupCount = r.u16();
	out->treeTypeCount = r.u32();
	// Remaining version-50 tail: 2+4+4 + 2 + 20 + 8 + 16 + 12 + 4 = 72 bytes.
	r.skip(72u);
	return !r.err && r.pos == r.len && out->treeGroupCount == 0u && out->treeTypeCount == 0u;
}

// Synthesizes the 325-byte PMSH/PMS2 chunk header consumed by CMesh::Deserialize
// before it opens data\resources\meshes\m_<meshName>.aya.
inline bool BuildMeshStubChunk(const char *meshName, int32_t runtimeId, bool keepBuckets,
                               uint8_t *outBuf, unsigned outCap, unsigned *outSize) {
	if (!outBuf || !outSize || outCap < 325u || !ValidPrintableName(meshName)) return false;
	const unsigned nameLen = static_cast<unsigned>(strlen(meshName));
	if (nameLen >= 300u) return false;
	memset(outBuf, 0, 325u);
	outBuf[0] = 'P'; outBuf[1] = 'M'; outBuf[2] = 'S'; outBuf[3] = 'H';
	const uint32_t outerSize = 317u;
	memcpy(outBuf + 4, &outerSize, 4);
	outBuf[8] = 'P'; outBuf[9] = 'M'; outBuf[10] = 'S'; outBuf[11] = '2';
	const uint32_t innerSize = 309u;
	memcpy(outBuf + 12, &innerSize, 4);
	memcpy(outBuf + 16, meshName, nameLen);
	memcpy(outBuf + 316, &runtimeId, 4);
	const int32_t optionalFlag = 0;
	memcpy(outBuf + 320, &optionalFlag, 4);
	outBuf[324] = keepBuckets ? 1u : 0u;
	*outSize = 325u;
	return true;
}

inline void InferMeshTextureFormat(const char *texName, int *outFmtEnum, const char **outSuffix) {
	int fmt = kTexFmtA1R5G5B5;
	const char *suffix = "A1R5G5B5";
	if (texName) {
		const char *base = texName;
		for (const char *p = texName; *p; ++p) {
			if (*p == '\\' || *p == '/') base = p + 1;
		}
		if (base[0] && base[1] && AsciiLower(static_cast<unsigned char>(base[0])) == 'a') {
			if (base[1] == '8') {
				fmt = kTexFmtA8R8G8B8;
				suffix = "A8R8G8B8";
			} else if (base[1] == '4') {
				fmt = kTexFmtA4R4G4B4;
				suffix = "A4R4G4B4";
			}
		}
	}
	if (outFmtEnum) *outFmtEnum = fmt;
	if (outSuffix) *outSuffix = suffix;
}

inline bool BuildTextureDiskPath(const char *texName, char *outPath, size_t outCap) {
	if (!texName || !texName[0] || !outPath || outCap < 64u) return false;
	const char *suffix = "A1R5G5B5";
	InferMeshTextureFormat(texName, nullptr, &suffix);
	char mangled[160] = {};
	size_t i = 0u;
	for (; texName[i] && i + 1u < sizeof(mangled); ++i) {
		mangled[i] = (texName[i] == '\\' || texName[i] == '/') ? '%' : texName[i];
	}
	mangled[i] = '\0';
	const int n = snprintf(outPath, outCap, "data\\resources\\dxtntextures\\%s(0)%s.aya", mangled, suffix);
	return n > 0 && static_cast<size_t>(n) < outCap;
}

inline bool ParseSideToken(const char *tok, int *outAllegiance) {
	if (!tok || !tok[0] || !outAllegiance) return false;
	if (StrEqualsIgnoreCase(tok, "0") || StrEqualsIgnoreCase(tok, "forseti") ||
	    StrEqualsIgnoreCase(tok, "friendly") || StrEqualsIgnoreCase(tok, "blue")) {
		*outAllegiance = kAllegianceForseti;
		return true;
	}
	if (StrEqualsIgnoreCase(tok, "1") || StrEqualsIgnoreCase(tok, "muspell") ||
	    StrEqualsIgnoreCase(tok, "enemy") || StrEqualsIgnoreCase(tok, "red")) {
		*outAllegiance = kAllegianceMuspell;
		return true;
	}
	if (StrEqualsIgnoreCase(tok, "2") || StrEqualsIgnoreCase(tok, "neutral")) {
		*outAllegiance = kAllegianceNeutral;
		return true;
	}
	return false;
}

// BEA yaw/pitch angles to look from `from` directly at `to`:
//   forward = (-sin(yaw)*cos(pitch), cos(yaw)*cos(pitch), sin(pitch))  (+Z down).
inline bool ComputeAimYawPitch(const float from[3], const float to[3],
                               float *outYawRad, float *outPitchRad) {
	if (!VecFinite3(from) || !VecFinite3(to) || !outYawRad || !outPitchRad) return false;
	const float dx = to[0] - from[0];
	const float dy = to[1] - from[1];
	const float dz = to[2] - from[2];
	const float horiz = sqrtf(dx * dx + dy * dy);
	const float len = sqrtf(horiz * horiz + dz * dz);
	if (!(len > 1e-4f)) return false;
	*outYawRad = horiz > 1e-5f ? atan2f(-dx, dy) : 0.0f;
	*outPitchRad = atan2f(dz, horiz);
	return isfinite(*outYawRad) && isfinite(*outPitchRad);
}

// Shot-accuracy measurement between predicted reticle aim point and observed impact,
// including signed range error (+ overshoot / - undershoot) and signed horizontal deflection
// error (+ right / - left relative to muzzle -> reticle) when muzzlePt is provided.
struct ShotMetrics {
	float miss3dMeters;
	float missHorizMeters;
	float missVertMeters;
	float barrelAimDeltaMeters;
	float signedRangeErrMeters;
	float signedDeflectionErrMeters;
};

inline bool ComputeShotMetrics(const float reticlePt[3], const float barrelPt[3],
                               const float impactPt[3], ShotMetrics *out,
                               const float muzzlePt[3] = nullptr) {
	if (!out || !VecFinite3(reticlePt) || !VecFinite3(impactPt)) return false;
	const float dx = impactPt[0] - reticlePt[0];
	const float dy = impactPt[1] - reticlePt[1];
	const float dz = impactPt[2] - reticlePt[2];
	out->miss3dMeters = sqrtf(dx * dx + dy * dy + dz * dz);
	out->missHorizMeters = sqrtf(dx * dx + dy * dy);
	out->missVertMeters = fabsf(dz);
	if (VecFinite3(barrelPt)) {
		const float bx = barrelPt[0] - reticlePt[0];
		const float by = barrelPt[1] - reticlePt[1];
		const float bz = barrelPt[2] - reticlePt[2];
		out->barrelAimDeltaMeters = sqrtf(bx * bx + by * by + bz * bz);
	} else {
		out->barrelAimDeltaMeters = -1.0f;
	}
	out->signedRangeErrMeters = 0.0f;
	out->signedDeflectionErrMeters = 0.0f;
	if (VecFinite3(muzzlePt)) {
		const float fx = reticlePt[0] - muzzlePt[0];
		const float fy = reticlePt[1] - muzzlePt[1];
		const float flen = sqrtf(fx * fx + fy * fy);
		if (flen > 1e-4f) {
			const float ux = fx / flen, uy = fy / flen;
			// BEA horizontal right-perpendicular of (ux, uy): (+uy, -ux)
			const float rx = uy, ry = -ux;
			out->signedRangeErrMeters = dx * ux + dy * uy;
			out->signedDeflectionErrMeters = dx * rx + dy * ry;
		}
	}
	return isfinite(out->miss3dMeters) && isfinite(out->missHorizMeters);
}

} // namespace CeTestBench

#endif
