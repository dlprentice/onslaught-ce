// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_test_bench.cpp: Engine adapter for the Blank Controlled Unit
// Test Bench (CE_MODE_TEST_BENCH). Excluded by port/build.py unless --test-kit
// is set, so production builds carry zero code, data, or runtime footprint
// while keeping production object files byte-identical to --test-kit twins.
#ifdef CE_VERSION

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "common.h"
#include "Career.h"
#include "membuffer.h"
#include "chunker.h"
#include "world.h"
#include "map.h"
#include "mixermap.h"
#include "Texture.h"
#include "mesh.h"
#include "ltshell.h"
#include "engine.h"
#include "WorldPhysicsManager.h"
#include "weapon.h"
#include "oids.h"
#include "game.h"
#include "ce_test_bench.h"
#include "ce_modes.h"
#include "../platform/common/portlog.h"

extern "C" {
int uncompress(unsigned char *dest, unsigned long *destLen,
               const unsigned char *source, unsigned long sourceLen);
}

static_assert(CeTestBench::kOidUnit == OID_CUnit, "OID_CUnit mismatch");
static_assert(CeTestBench::kOidStart == OID_CStart, "OID_CStart mismatch");
static_assert(CeTestBench::kAllegianceForseti == kForsetiAllegiance, "Forseti allegiance mismatch");
static_assert(CeTestBench::kAllegianceMuspell == kMuspellAllegiance, "Muspell allegiance mismatch");

namespace {

const unsigned long kAyaPackBuffer = 0x102927ul;
const unsigned long kAyaUnpackBlock = 0x100000ul;

struct TestBenchState {
	bool active;
	bool ready;
	bool failed;
	bool arenaInstalled;
	bool navalBasin;
	int donorLevel;
	char donorPath[128];
	uint8_t baseBytes[CeTestBench::kMaxWorldBodyBytes];
	unsigned baseLen;
	uint8_t realBytes[CeTestBench::kMaxWorldBodyBytes];
	unsigned realLen;
	int32_t nextMeshRuntimeId;
};

TestBenchState gBench = {false, false, false, false, false, CeTestBench::kDefaultDonorLevel, {}, {}, 0u, {}, 0u, 1400};

bool ContainsIgnoreCase(const char *haystack, const char *needle) {
	if (!haystack || !needle || !needle[0]) return false;
	const size_t nlen = std::strlen(needle);
	for (const char *p = haystack; *p; ++p) {
		size_t i = 0u;
		while (i < nlen && p[i] &&
		       CeTestBench::AsciiLower(static_cast<unsigned char>(p[i])) ==
		       CeTestBench::AsciiLower(static_cast<unsigned char>(needle[i]))) {
			++i;
		}
		if (i == nlen) return true;
	}
	return false;
}

void CanonicalizePath(const char *src, char *dst, size_t dstSize) {
	if (!dst || dstSize == 0u) return;
	dst[0] = '\0';
	if (!src) return;
	size_t i = 0u;
	for (; src[i] && i + 1u < dstSize; ++i) {
		char c = src[i];
		if (c == '\\') c = '/';
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
		dst[i] = c;
	}
	dst[i] = '\0';
}

// Validates that a packed retail .aya file exists and decompresses cleanly
// without ever triggering CONSOLE.FatalFileError.
bool VerifyPackedAyaFile(const char *gameRelPath, bool *outExists) {
	if (outExists) *outExists = false;
	if (!gameRelPath || !gameRelPath[0]) return false;

	HANDLE fh = CreateFile(gameRelPath, GENERIC_READ, FILE_SHARE_READ, NULL,
	                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (fh == INVALID_HANDLE_VALUE) return false;
	if (outExists) *outExists = true;

	unsigned char *packed = static_cast<unsigned char *>(std::malloc(kAyaPackBuffer));
	unsigned char *unpacked = static_cast<unsigned char *>(std::malloc(kAyaPackBuffer));
	if (!packed || !unpacked) {
		std::free(packed);
		std::free(unpacked);
		CloseHandle(fh);
		return false;
	}

	bool ok = true;
	unsigned blocks = 0u;
	for (;;) {
		unsigned char head[4] = {};
		DWORD got = 0;
		if (!ReadFile(fh, head, 4, &got, NULL)) {
			ok = false;
			break;
		}
		if (got == 0) break;
		if (got != 4) { ok = false; break; }
		const unsigned long length =
			static_cast<unsigned long>(head[0]) |
			(static_cast<unsigned long>(head[1]) << 8) |
			(static_cast<unsigned long>(head[2]) << 16) |
			(static_cast<unsigned long>(head[3]) << 24);
		if (length == 0ul || length > kAyaPackBuffer) { ok = false; break; }
		DWORD bodyGot = 0;
		if (!ReadFile(fh, packed, static_cast<DWORD>(length), &bodyGot, NULL) ||
		    bodyGot != static_cast<DWORD>(length)) {
			ok = false;
			break;
		}
		if (blocks == 0u) {
			unsigned long dstLen = kAyaPackBuffer;
			if (uncompress(unpacked, &dstLen, packed, length) != 0 ||
			    dstLen == 0ul || dstLen > kAyaUnpackBlock) {
				ok = false;
				break;
			}
		} else {
			if (length < 2ul || (packed[0] & 0x0fu) != 8u ||
			    ((((unsigned)packed[0] << 8) | (unsigned)packed[1]) % 31u) != 0u) {
				ok = false;
				break;
			}
		}
		++blocks;
	}

	std::free(packed);
	std::free(unpacked);
	CloseHandle(fh);
	return ok && blocks > 0u;
}

bool PreloadRetailMeshTexture(const char *texName) {
	if (!texName || !texName[0] || !LT.GetDevice()) return false;
	int fmtVal = CeTestBench::kTexFmtA1R5G5B5;
	CeTestBench::InferMeshTextureFormat(texName, &fmtVal, nullptr);
	const ETextureFormat fmt = static_cast<ETextureFormat>(fmtVal);

	for (CDXTexture *o = CDXTexture::mFirst; o; o = o->CTexture::mNext) {
		if (stricmp(o->GetName(), texName) == 0 && o->mFormat == fmt &&
		    o->mLevels == -1 && o->mTextures[0] != NULL) {
			return true;
		}
	}

	char diskPath[256] = {};
	bool exists = false;
	if (!CeTestBench::BuildTextureDiskPath(texName, diskPath, sizeof(diskPath)) ||
	    !VerifyPackedAyaFile(diskPath, &exists) || !exists) {
		return false;
	}

	CDXTexture *t = new(MEMTYPE_TEXTURE) CDXTexture;
	if (!t) return false;
	std::snprintf(t->mName, sizeof(t->mName), "%s", texName);
	t->mMode = 0;
	t->mOffsetU = 0.0f;
	t->mOffsetV = 0.0f;
	t->mScaleU = 1.0f;
	t->mScaleV = 1.0f;
	t->mUnknown94 = -1;
	t->mRefCount = 0;
	t->mFormat = fmt;
	t->mTexFormat = fmt;
	t->mWidth = 0;
	t->mHeight = 0;
	t->mLossShift = 0;
	t->mMipFilter = 1;
	t->mLevels = -1;
	t->mResourceLevels = 0;
	t->mNumFrames = 1;
	t->mPool = D3DPOOL_MANAGED;
	t->mCompressible = 1;
	t->mDisplayFormat = 0;
	t->mFlags155 = 0;
	t->mUnknown155b = 1;
	t->mLit = ContainsIgnoreCase(texName, "_lit") ? TRUE : FALSE;
	const HRESULT hr = t->LoadFrame(0);
	if (FAILED(hr) || !t->mTextures[0]) {
		t->ForceDelete();
		return false;
	}
	D3DSURFACE_DESC desc;
	std::memset(&desc, 0, sizeof(desc));
	if (SUCCEEDED(t->mTextures[0]->GetLevelDesc(0, &desc))) {
		t->mWidth = static_cast<SINT>(desc.Width);
		t->mHeight = static_cast<SWORD>(desc.Height);
	}
	return true;
}

// Pre-scans a standalone retail mesh archive (m_<meshName>.aya) for texture names
// matching CMesh::Deserialize (src/mesh.cpp:1671-1728) and uploads any missing
// textures before CMesh::Deserialize calls CMesh::FindTexture.
void PreloadTexturesReferencedByMeshAya(const char *meshPath) {
	if (!meshPath || !meshPath[0] || !LT.GetDevice()) return;
	CChunkReader data;
	if (!data.Open(const_cast<char *>(meshPath))) return;

	alignas(CMesh) unsigned char rawMesh[sizeof(CMesh)] = {};
	data.GetNext();
	data.Read(rawMesh, sizeof(CMesh), 1);
	const SINT numTextures = reinterpret_cast<const CMesh *>(rawMesh)->mNumTextures;
	if (numTextures > 0 && numTextures <= 256) {
		const size_t rawBytes = static_cast<size_t>(numTextures) * sizeof(CMeshTexture);
		unsigned char *rawTex = static_cast<unsigned char *>(std::malloc(rawBytes));
		if (rawTex) {
			std::memset(rawTex, 0, rawBytes);
			data.GetNext();
			data.Read(rawTex, sizeof(CMeshTexture), numTextures);
			for (SINT i = 0; i < numTextures; ++i) {
				const CMeshTexture *mt = reinterpret_cast<const CMeshTexture *>(
					rawTex + static_cast<size_t>(i) * sizeof(CMeshTexture));
				const SINT frames = mt->mFrames;
				if (frames < 0 || frames > 4096) break;
				data.GetNext();
				data.GetNext();
				if (frames > 0) {
					const size_t skipBytes = static_cast<size_t>(frames) * 20u;
					unsigned char *skip = static_cast<unsigned char *>(std::malloc(skipBytes));
					if (!skip) break;
					data.Read(skip, 4, frames * 5);
					std::free(skip);
				}
				char texName[128] = {};
				data.Read(texName, 128, 1);
				texName[127] = '\0';
				if (texName[0]) {
					PreloadRetailMeshTexture(texName);
				}
			}
			std::free(rawTex);
		}
	}
	data.Close();
}

bool LoadRetailMeshFromStandaloneAya(const char *meshName) {
	if (!meshName || !meshName[0]) return false;
	if (CMesh::FindLoadedUnique(meshName) != NULL) return true;

	char meshPath[192] = {};
	bool exists = false;
	std::snprintf(meshPath, sizeof(meshPath), "data\\resources\\meshes\\m_%s.aya", meshName);
	if (!VerifyPackedAyaFile(meshPath, &exists) || !exists)
		return false;

	PreloadTexturesReferencedByMeshAya(meshPath);

	int32_t safeId = gBench.nextMeshRuntimeId;
	while (CMesh::GetMeshByResourceID(safeId) != NULL && safeId < gBench.nextMeshRuntimeId + 4096) {
		++safeId;
	}
	gBench.nextMeshRuntimeId = safeId + 1;

	uint8_t stub[336] = {};
	unsigned stubLen = 0u;
	if (!CeTestBench::BuildMeshStubChunk(meshName, safeId, true, stub, sizeof(stub), &stubLen))
		return false;

	CDXMemBuffer mem;
	if (!mem.InitOwnedRead(stub, stubLen, MEMTYPE_MEMBUFFER))
		return false;
	CChunkReader reader;
	reader.Open(&mem);
	CMesh *loaded = CMesh::Deserialize(&reader);
	reader.Close();
	return loaded != NULL || CMesh::FindLoadedUnique(meshName) != NULL;
}

void PreloadUnitDataMeshesRecursive(const CUnitData *data, int depth) {
	if (!data || depth > 4) return;
	if (data->mUnknown2c && data->mUnknown2c[0])
		LoadRetailMeshFromStandaloneAya(data->mUnknown2c);
	if (data->mUnknown30 && data->mUnknown30[0])
		LoadRetailMeshFromStandaloneAya(data->mUnknown30);

	// Preload attached component meshes (e.g. carrier turrets, Warspite dome, Thunderhead arms).
	{
		SPtrSet<CUnitComponentReference> &comps = const_cast<SPtrSet<CUnitComponentReference> &>(data->mComponents);
		ListIterator<CUnitComponentReference> it(&comps);
		for (CUnitComponentReference *ref = it.First(); ref; ref = it.Next()) {
			const CUnitData *compData = UPhysicsManager::GetComponentData(ref->mIndex);
			if (compData) PreloadUnitDataMeshesRecursive(compData, depth + 1);
		}
	}

	// Preload weapon projectile meshes so rounds never render as missing-mesh markers.
	{
		SPtrSet<CUnitWeapon> &weps = const_cast<SPtrSet<CUnitWeapon> &>(data->mWeapons);
		ListIterator<CUnitWeapon> wit(&weps);
		for (CUnitWeapon *uw = wit.First(); uw; uw = wit.Next()) {
			CWeaponData *wd = UPhysicsManager::GetWeaponData(uw->mIndex);
			if (!wd) continue;
			for (int c = 0; c < 5; ++c) {
				if (wd->mChargeModes[c] < 0) continue;
				CWeaponModeData *md = CWeapon::GetWeaponMode(wd->mChargeModes[c]);
				if (md && md->mRound && md->mRound->mUnknown0c && md->mRound->mUnknown0c[0]) {
					LoadRetailMeshFromStandaloneAya(md->mRound->mUnknown0c);
				}
			}
		}
	}
}

// Recomputes retail's sun-clamp + 2x color-table scaling identically to CHeightField::Load.
void FinalizeHeightFieldLighting() {
	MAP.Unknown47e8e0();

	const DWORD ambient = MAP.mHFP.Ambient;
	const SINT ar = (ambient >> 16) & 0xff;
	const SINT ag = (ambient >> 8) & 0xff;
	const SINT ab = ambient & 0xff;
	const DWORD sun = MAP.mHFP.Sun;
	SINT r = ((sun >> 16) & 0xff) + ar;
	SINT g = ((sun >> 8) & 0xff) + ag;
	SINT b = (sun & 0xff) + ab;
	SINT m = r;
	if (b > m) m = b;
	if (g > m) m = g;
	if (m > 255) {
		r = (r * 255) / m;
		g = (g * 255) / m;
		b = (b * 255) / m;
	}
	MAP.mHFP.Sun = ((r - ar) << 16) | ((g - ag) << 8) | (b - ab) | 0xff000000u;

	for (int i = 0; i < 65; ++i) {
		MAP.mColors[i].red <<= 1;
		if (DWORD(MAP.mColors[i].red) > 0xf80000u) MAP.mColors[i].red = 0xf80000;
		MAP.mColors[i].red &= 0xf80000;
		MAP.mColors[i].green <<= 1;
		if (DWORD(MAP.mColors[i].green) > 0x7e000u) MAP.mColors[i].green = 0x7e000;
		MAP.mColors[i].green &= 0x7e000;
		MAP.mColors[i].blue <<= 1;
		if (DWORD(MAP.mColors[i].blue) > 0x1f00u) MAP.mColors[i].blue = 0x1f00;
		MAP.mColors[i].blue &= 0x1f00;
	}
}

void InstallFullFlatMapExtents() {
	SExtents ext = {};
	ext.mMinX = 0;
	ext.mMinY = 0;
	ext.mMaxX = CeTestBench::kCells - 1;
	ext.mMaxY = CeTestBench::kCells - 1;
	ext.mWaterLevel = MAP.mWaterLevel;
	static_assert(sizeof(ext) == sizeof(MAP.mUnknown000), "SExtents size mismatch");
	std::memcpy(MAP.mUnknown000, &ext, sizeof(ext));
}

bool BuildCalibrationMixerMap() {
	MIXERMAP.Destroy();
	MIXERMAP.mSlots = new(MEMTYPE_MIXERMAP) SMixerSlot[MIXER_MAP_SLOTS];
	MIXERMAP.mMap = new(MEMTYPE_MIXERMAP) UBYTE[MIXER_MAP_SIZE];
	if (!MIXERMAP.mSlots || !MIXERMAP.mMap) {
		MIXERMAP.Destroy();
		return false;
	}
	CeTestBench::FillCalibrationMixerLight(MIXERMAP.mMap);
	for (int i = 0; i < MIXER_MAP_SLOTS; ++i) {
		MIXERMAP.mSlots[i].mCount = 0;
		MIXERMAP.mSlots[i].mData = NULL;
		std::memset(MIXERMAP.mSlots[i].mTextures, 0, sizeof(MIXERMAP.mSlots[i].mTextures));
	}
	return true;
}

} // namespace

extern "C" bool PortCeTestBenchActive(void) {
	return gBench.active;
}

extern "C" const char *PortCeTestBenchDonorArchivePath(void) {
	if (!gBench.active) return NULL;
	if (!gBench.donorPath[0]) {
		CeTestBench::DonorArchivePath(gBench.donorLevel, gBench.donorPath, sizeof(gBench.donorPath));
	}
	return gBench.donorPath;
}

extern "C" bool PortCeTestBenchStartMode(int donorLevel, bool navalBasin) {
	gBench.navalBasin = navalBasin;
	gBench.donorLevel = CeTestBench::SanitizeDonorLevel(donorLevel);
	CeTestBench::DonorArchivePath(gBench.donorLevel, gBench.donorPath, sizeof(gBench.donorPath));

	bool exists = false;
	if (!VerifyPackedAyaFile(gBench.donorPath, &exists) || !exists) {
		PortSessionLog(PORT_SESSION_GAME, true,
		               "test bench donor archive missing or invalid: %s", gBench.donorPath);
		gBench.failed = true;
		gBench.active = false;
		gBench.ready = false;
		return false;
	}

	const float startX = navalBasin ? CeTestBench::kNavalStartX : CeTestBench::kStartX;
	const float startY = navalBasin ? CeTestBench::kNavalStartY : CeTestBench::kStartY;
	const float startZ = navalBasin ? CeTestBench::kNavalPadZ : CeTestBench::kStartZ;
	if (!CeTestBench::BuildBlankWorldBody(false, gBench.baseBytes, sizeof(gBench.baseBytes), &gBench.baseLen) ||
	    !CeTestBench::BuildBlankWorldBody(true, gBench.realBytes, sizeof(gBench.realBytes), &gBench.realLen,
	                                      startX, startY, startZ)) {
		gBench.failed = true;
		gBench.active = false;
		gBench.ready = false;
		return false;
	}

	CeTestBench::BlankWorldSummary baseSum = {}, realSum = {};
	if (!CeTestBench::VerifyBlankWorldBody(gBench.baseBytes, gBench.baseLen, &baseSum) ||
	    !CeTestBench::VerifyBlankWorldBody(gBench.realBytes, gBench.realLen, &realSum) ||
	    baseSum.thingCount != 0u || realSum.startCount != 1u || realSum.unitCount != 0u) {
		gBench.failed = true;
		gBench.active = false;
		gBench.ready = false;
		return false;
	}

	if (!CeModeActive(CE_MODE_TEST_BENCH) && CeModeBegin(CE_MODE_TEST_BENCH) != CE_MODE_BEGUN) {
		gBench.failed = true;
		gBench.active = false;
		gBench.ready = false;
		return false;
	}
	(void)CeCareerSnapshotAcquire(CE_MODE_TEST_BENCH, &CAREER, static_cast<unsigned>(sizeof(CCareer)));
	gBench.active = true;
	gBench.ready = true;
	gBench.failed = false;
	gBench.arenaInstalled = false;
	PortSessionLog(PORT_SESSION_GAME, false,
	               "test bench ready: donor=%s naval=%d base=%uB real=%uB",
	               gBench.donorPath, navalBasin ? 1 : 0, gBench.baseLen, gBench.realLen);
	return true;
}

extern "C" bool PortCeTestBenchStart(int donorLevel) {
	return PortCeTestBenchStartMode(donorLevel, false);
}

extern "C" void PortCeTestBenchCancel(void) {
	if (gBench.arenaInstalled) {
		MAP.mGeometryLoaded = FALSE;
		MAP.mPropertiesLoaded = FALSE;
	}
	gBench.active = false;
	gBench.ready = false;
	gBench.failed = false;
	gBench.arenaInstalled = false;
	gBench.baseLen = 0u;
	gBench.realLen = 0u;
	CeCareerSnapshotRelease(CE_MODE_TEST_BENCH);
	(void)CeModeEnd(CE_MODE_TEST_BENCH);
}

extern "C" int PortCeTestBenchReadWorld(const char *wrdName, const void **outBytes, unsigned *outLen) {
	if (!gBench.active || !gBench.ready || gBench.failed || !wrdName || !outBytes || !outLen)
		return 0;
	char norm[256] = {};
	CanonicalizePath(wrdName, norm, sizeof(norm));
	char expected[64] = {};
	std::snprintf(expected, sizeof(expected), "world%03d.wrd", CeTestBench::kBaseWorldId);
	if (std::strstr(norm, expected) != NULL) {
		*outBytes = gBench.baseBytes;
		*outLen = gBench.baseLen;
		return 1;
	}
	if (std::strstr(norm, ".wrd") != NULL) {
		*outBytes = gBench.realBytes;
		*outLen = gBench.realLen;
		return 1;
	}
	return 0;
}

extern "C" void PortCeTestBenchInstallArena(void) {
	if (!gBench.active) return;

	const UBYTE archiveSkyCube = MAP.mHFP.mUnknown18[0];
	const UBYTE archiveWaterSet = MAP.mHFP.mUnknown18[5];

	MAP.CHeightField::Shutdown();
	MAP.mHeightData = new(MEMTYPE_HEIGHTFIELD) SWORD[CeTestBench::kHeightSamples];
	if (!MAP.mHeightData) {
		gBench.failed = true;
		return;
	}
	if (gBench.navalBasin)
		CeTestBench::FillNavalBasinHeightSamples(MAP.mHeightData);
	else
		CeTestBench::FillFlatHeightSamples(MAP.mHeightData);

	MAP.mGridShiftX = CeTestBench::kGridShift;
	MAP.mGridShiftY = CeTestBench::kGridShift;
	MAP.mHeightScale = CeTestBench::kHeightScale;
	MAP.mWaterLevel = gBench.navalBasin ? CeTestBench::kNavalWaterLevel : CeTestBench::kWaterLevel;

	// Clean zero-fog uniform daylight for deterministic optical and aim calibration.
	std::memset(&MAP.mHFP, 0, sizeof(MAP.mHFP));
	MAP.mHFP.Fog = 0xffdce8f4u;
	MAP.mHFP.Sun = 0xfff0f0f0u;
	MAP.mHFP.AntiSun = 0xff606870u;
	// Disable binary-alpha-tested sun glitter oval on the flat naval calibration basin.
	const DWORD sunReflect = 0xff000000u;
	std::memcpy(&MAP.mHFP.mUnknown0c[0], &sunReflect, sizeof(sunReflect));
	MAP.mHFP.Ambient = 0xff70747au;
	MAP.mHFP.mUnknown18[0] = archiveSkyCube;
	MAP.mHFP.mUnknown18[1] = 0; // fog off
	MAP.mHFP.mUnknown18[2] = 0;
	MAP.mHFP.mUnknown18[3] = 255;
	MAP.mHFP.mUnknown18[4] = 0;
	MAP.mHFP.mUnknown18[5] = archiveWaterSet;
	MAP.mHFP.FogDensity = 0.0f;
	const DWORD waterCol = 0xff285070u;
	std::memcpy(&MAP.mHFP.mUnknown24[0], &waterCol, sizeof(waterCol));
	MAP.mHFP.VisibleSun = true;
	MAP.mHFP.SunPosX = 0.25f;
	MAP.mHFP.SunPosY = 0.25f;
	MAP.mHFP.SunPosZ = -0.935f;

	FinalizeHeightFieldLighting();
	InstallFullFlatMapExtents();
	if (!BuildCalibrationMixerMap()) {
		gBench.failed = true;
		return;
	}

	MAP.mMapNumber = CeTestBench::kMapId;
	MAP.mGeometryLoaded = TRUE;
	MAP.mPropertiesLoaded = TRUE;
	MAP.InitQuickCollisionMap();
	gBench.arenaInstalled = true;

	PortSessionLog(PORT_SESSION_GAME, false,
	               "test bench arena installed: flat 512x512 Z=0.0 water=+%.1f 10m/50m grid",
	               MAP.mWaterLevel);
}

extern "C" bool PortCeTestBenchPreloadUnitAssets(const char *unitName) {
	if (!unitName || !unitName[0]) return false;
	const CUnitData *data = UPhysicsManager::GetUnitData(const_cast<char *>(unitName));
	if (!data) return false;
	PreloadUnitDataMeshesRecursive(data, 0);
	return true;
}

extern "C" bool PortCeTestBenchLoadRefused(void) {
	return gBench.active && gBench.failed;
}

#endif
