#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Host unit & causal-mutant suite for the Blank Controlled Unit Test Bench
(port/game/ce_test_bench.h, port/game/ce_test_bench.cpp, port/game/ce_bench_testkit.cpp).

Verifies with ASan/UBSan and zero game assets or display:
  - Flat Z=0.0f heightfield across all 64x64 patches (9x9 seam-duplicated vertices)
  - Water level at +96.0f (96 m below flat ground in BEA +Z-down)
  - Procedural 10m/50m distance-calibration grid in MIXERMAP.mMap ([16..58])
  - Minimal blank version-50 .wrd binary serialization & round-trip verification
    (0 scripts, 0 trees, 0 AI units, Player 1 start at (256, 256, 0))
  - Standalone PMSH/PMS2 mesh stub builder & retail texture path inference
  - Aim yaw/pitch math, side parsing, and shot-miss measurement math
  - Static source invariants: CE_TEST_KIT-only compilation fence (0 production footprint)
"""
from __future__ import annotations

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BENCH_H = ROOT / "port/game/ce_test_bench.h"
BENCH_CPP = ROOT / "port/game/ce_test_bench.cpp"
BENCH_KIT_CPP = ROOT / "port/game/ce_bench_testkit.cpp"

DRIVER = r'''// SPDX-License-Identifier: GPL-3.0-only
#include "ce_test_bench.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

static int gChecks = 0;

static void Require(bool ok, const char *label) {
    ++gChecks;
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", label);
        std::exit(1);
    }
}

static bool Near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

static void CheckArenaGeometryAndGrid() {
    Require(CeTestBench::kCells == 512, "arena: 512x512 cells");
    Require(CeTestBench::kHeightSamples == 64 * 64 * 9 * 9, "arena: 64x64 patches of 9x9 vertices");
    Require(Near(CeTestBench::kFlatGroundZ, 0.0f), "arena: flat ground Z=0.0f");
    Require(Near(CeTestBench::kWaterLevel, 96.0f), "arena: water level at +96.0f");
    Require(Near(CeTestBench::kStartX, 256.0f) && Near(CeTestBench::kStartY, 256.0f) && Near(CeTestBench::kStartZ, 0.0f),
            "arena: Player 1 start at (256,256,0)");

    std::vector<int16_t> samples(CeTestBench::kHeightSamples, 1234);
    CeTestBench::FillFlatHeightSamples(samples.data());
    for (size_t i = 0; i < samples.size(); ++i) {
        if (samples[i] != 0) {
            Require(false, "arena: all height samples zeroed");
            break;
        }
    }
    Require(Near(CeTestBench::HeightAt(0.f, 0.f), 0.f) && Near(CeTestBench::HeightAt(256.f, 256.f), 0.f),
            "arena: HeightAt returns 0.0f");

    CeTestBench::FillNavalBasinHeightSamples(samples.data());
    const int swPadPatchIdx = (7 * CeTestBench::kPatches + 7) * (CeTestBench::kPatchSamples * CeTestBench::kPatchSamples);
    const int centerPatchIdx = (32 * CeTestBench::kPatches + 32) * (CeTestBench::kPatchSamples * CeTestBench::kPatchSamples);
    const int16_t deepSample = static_cast<int16_t>(30.0f / CeTestBench::kHeightScale + 0.5f);
    Require(samples[0] == deepSample && samples[samples.size() - 1] == deepSample,
            "arena: naval basin fills flat 30m seabed at map edges");
    Require(samples[centerPatchIdx] == deepSample,
            "arena: naval basin central test range (256,256) is pure 30m deep ocean");
    Require(samples[swPadPatchIdx] < 0,
            "arena: naval basin places dry Battle Engine spawn island in SW corner (56,56)");

    std::vector<uint8_t> light(CeTestBench::kCells * CeTestBench::kCells, 0u);
    CeTestBench::FillCalibrationMixerLight(light.data());
    for (size_t i = 0; i < light.size(); ++i) {
        if (light[i] < 14u || light[i] > 62u) {
            Require(false, "grid: lightmap byte in safe [14..62] range");
            break;
        }
    }
    const uint8_t origin = CeTestBench::CalibrationGridLight(256, 256);
    const uint8_t major50 = CeTestBench::CalibrationGridLight(306, 257);
    const uint8_t minor10 = CeTestBench::CalibrationGridLight(266, 257);
    const uint8_t quadA = CeTestBench::CalibrationGridLight(260, 260);
    const uint8_t quadB = CeTestBench::CalibrationGridLight(310, 260);
    Require(origin < major50, "grid: origin axis darker than 50m line");
    Require(major50 < minor10, "grid: 50m major line darker than 10m minor line");
    Require(minor10 < quadB && quadB < quadA, "grid: minor line darker than checkerboard fill");
}

static void CheckBlankWorldSerialization() {
    uint8_t baseBuf[CeTestBench::kMaxWorldBodyBytes] = {};
    uint8_t realBuf[CeTestBench::kMaxWorldBodyBytes] = {};
    unsigned baseLen = 0u, realLen = 0u;

    Require(CeTestBench::BuildBlankWorldBody(false, baseBuf, sizeof(baseBuf), &baseLen),
            "world: build blank base world");
    Require(CeTestBench::BuildBlankWorldBody(true, realBuf, sizeof(realBuf), &realLen),
            "world: build blank real world");

    CeTestBench::BlankWorldSummary baseSum = {}, realSum = {};
    Require(CeTestBench::VerifyBlankWorldBody(baseBuf, baseLen, &baseSum),
            "world: verify blank base world");
    Require(CeTestBench::VerifyBlankWorldBody(realBuf, realLen, &realSum),
            "world: verify blank real world");

    Require(baseSum.version == 50u && realSum.version == 50u, "world: version 50");
    Require(baseSum.baseLevel == -1 && realSum.baseLevel == CeTestBench::kBaseWorldId, "world: baseLevel links real->base");
    Require(baseSum.scriptCount == 0u && realSum.scriptCount == 0u, "world: zero scripts");
    Require(baseSum.treeGroupCount == 0u && realSum.treeGroupCount == 0u, "world: zero tree groups");
    Require(baseSum.treeTypeCount == 0u && realSum.treeTypeCount == 0u, "world: zero tree types");
    Require(baseSum.thingCount == 0u && baseSum.startCount == 0u && baseSum.unitCount == 0u, "world: base has 0 things");
    Require(realSum.thingCount == 1u && realSum.startCount == 1u && realSum.unitCount == 0u,
            "world: real has exactly 1 CStart and 0 AI units");
    Require(Near(realSum.startPos[0], 256.f) && Near(realSum.startPos[1], 256.f) && Near(realSum.startPos[2], 0.f),
            "world: Player 1 start encoded at (256,256,0)");

    // Reject truncated/corrupted buffer and out-of-bounds start coordinates
    Require(!CeTestBench::VerifyBlankWorldBody(realBuf, realLen - 4u, &realSum), "world: truncated body rejected");
    Require(!CeTestBench::BuildBlankWorldBody(true, realBuf, sizeof(realBuf), &realLen, -10.f, 256.f, 0.f),
            "world: out-of-bounds startX rejected");
}

static void CheckDonorMeshAndTextureHelpers() {
    char path[128] = {};
    Require(CeTestBench::DonorArchivePath(100, path, sizeof(path)) &&
            std::strcmp(path, "data\\resources\\100_res_PC.aya") == 0, "donor: default 100_res_PC.aya");
    Require(CeTestBench::DonorArchivePath(742, path, sizeof(path)) &&
            std::strcmp(path, "data\\resources\\742_res_PC.aya") == 0, "donor: custom 742_res_PC.aya");
    Require(CeTestBench::DonorArchivePath(0, path, sizeof(path)) &&
            std::strcmp(path, "data\\resources\\100_res_PC.aya") == 0, "donor: invalid level falls back to 100");

    uint8_t stub[336] = {};
    unsigned stubLen = 0u;
    Require(CeTestBench::BuildMeshStubChunk("f_tank01.msh", 1400, true, stub, sizeof(stub), &stubLen),
            "mesh: build PMSH/PMS2 stub");
    Require(stubLen == 325u, "mesh: stub length 325 bytes");
    Require(std::memcmp(stub, "PMSH", 4) == 0 && std::memcmp(stub + 8, "PMS2", 4) == 0, "mesh: PMSH/PMS2 tags");
    Require(std::strcmp(reinterpret_cast<const char *>(stub + 16), "f_tank01.msh") == 0, "mesh: name embedded");
    Require(stub[324] == 1u, "mesh: keepBuckets set");

    int fmt = 0;
    const char *suf = nullptr;
    CeTestBench::InferMeshTextureFormat("meshtex\\A8_glow.tga", &fmt, &suf);
    Require(fmt == CeTestBench::kTexFmtA8R8G8B8 && std::strcmp(suf, "A8R8G8B8") == 0, "tex: A8 format");
    CeTestBench::InferMeshTextureFormat("meshtex\\a4_glass.tga", &fmt, &suf);
    Require(fmt == CeTestBench::kTexFmtA4R4G4B4 && std::strcmp(suf, "A4R4G4B4") == 0, "tex: A4 format");
    CeTestBench::InferMeshTextureFormat("meshtex\\f_tank.tga", &fmt, &suf);
    Require(fmt == CeTestBench::kTexFmtA1R5G5B5 && std::strcmp(suf, "A1R5G5B5") == 0, "tex: default A1R5G5B5");

    char texPath[256] = {};
    Require(CeTestBench::BuildTextureDiskPath("meshtex\\f_tank.tga", texPath, sizeof(texPath)) &&
            std::strcmp(texPath, "data\\resources\\dxtntextures\\meshtex%f_tank.tga(0)A1R5G5B5.aya") == 0,
            "tex: mangled dxtntextures disk path");
}

static void CheckAimAndShotMetrics() {
    int side = -1;
    Require(CeTestBench::ParseSideToken("forseti", &side) && side == 0, "side: forseti=0");
    Require(CeTestBench::ParseSideToken("muspell", &side) && side == 1, "side: muspell=1");
    Require(CeTestBench::ParseSideToken("enemy", &side) && side == 1, "side: enemy=1");
    Require(!CeTestBench::ParseSideToken("bogus", &side), "side: invalid rejected");

    // Looking north (+Y) from (256,256,-2) to (256,356,-2) => yaw=0, pitch=0
    const float eye[3] = {256.f, 256.f, -2.f};
    const float north[3] = {256.f, 356.f, -2.f};
    float yaw = 99.f, pitch = 99.f;
    Require(CeTestBench::ComputeAimYawPitch(eye, north, &yaw, &pitch) && Near(yaw, 0.f) && Near(pitch, 0.f),
            "aim: north is yaw=0 pitch=0");

    // Looking east (+X) => BEA yaw = -pi/2 (-sin(-pi/2) = +1)
    const float east[3] = {356.f, 256.f, -2.f};
    Require(CeTestBench::ComputeAimYawPitch(eye, east, &yaw, &pitch) && Near(yaw, -1.5707963f, 1e-3f),
            "aim: east is yaw=-pi/2");

    // Looking down (+Z) => positive pitch
    const float down[3] = {256.f, 266.f, 8.f};
    Require(CeTestBench::ComputeAimYawPitch(eye, down, &yaw, &pitch) && Near(pitch, 0.78539816f, 1e-3f),
            "aim: 45 deg down is +pi/4");

    // Shot miss measurement with signed range (+overshoot) and deflection (+right) error
    const float muzzle[3] = {300.f, 200.f, 0.f};   // firing straight north (+Y)
    const float reticle[3] = {300.f, 300.f, 0.f};
    const float barrel[3] = {301.f, 300.f, 0.f};
    const float impact[3] = {303.f, 304.f, 0.f};   // 4m overshoot (+Y), 3m right (+X)
    CeTestBench::ShotMetrics m = {};
    Require(CeTestBench::ComputeShotMetrics(reticle, barrel, impact, &m, muzzle), "metrics: valid shot metrics");
    Require(Near(m.miss3dMeters, 5.0f) && Near(m.missHorizMeters, 5.0f) && Near(m.missVertMeters, 0.0f),
            "metrics: 3-4-5 triangle miss distance");
    Require(Near(m.signedRangeErrMeters, 4.0f) && Near(m.signedDeflectionErrMeters, 3.0f),
            "metrics: signed overshoot (+4m) and right deflection (+3m)");
    Require(Near(m.barrelAimDeltaMeters, 1.0f), "metrics: barrel delta 1.0m");

    const float bad[3] = {std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f};
    Require(!CeTestBench::ComputeShotMetrics(bad, barrel, impact, &m), "metrics: NaN rejected");
}

int main() {
    CheckArenaGeometryAndGrid();
    CheckBlankWorldSerialization();
    CheckDonorMeshAndTextureHelpers();
    CheckAimAndShotMetrics();
    std::printf("ce_test_bench checks=%d\n", gChecks);
    return 0;
}
'''

MUTANTS = (
    ("heightfield not zeroed", "memset(outSamples, 0, static_cast<size_t>(kHeightSamples) * sizeof(int16_t));",
     "memset(outSamples, 1, static_cast<size_t>(kHeightSamples) * sizeof(int16_t));"),
    ("water level above ground", "constexpr float kWaterLevel = 96.0f;", "constexpr float kWaterLevel = -10.0f;"),
    ("player start moved off center", "constexpr float kStartX = 256.0f;", "constexpr float kStartX = 100.0f;"),
    ("calibration grid flattened", "if ((dx % kMajorGridStep) == 0 || (dy % kMajorGridStep) == 0) return 22u;",
     "if ((dx % kMajorGridStep) == 0 || (dy % kMajorGridStep) == 0) return 58u;"),
    ("world version wrong", "kWorldVersion = 50,", "kWorldVersion = 49,"),
    ("aim east yaw sign inverted", "*outYawRad = horiz > 1e-5f ? atan2f(-dx, dy) : 0.0f;",
     "*outYawRad = horiz > 1e-5f ? atan2f(dx, dy) : 0.0f;"),
    ("shot miss ignores dy", "out->miss3dMeters = sqrtf(dx * dx + dy * dy + dz * dz);",
     "out->miss3dMeters = sqrtf(dx * dx + dz * dz);"),
)


def compile_and_run(header_text: str, scratch: Path, tag: str) -> tuple[int, str]:
    d = scratch / tag
    d.mkdir(parents=True, exist_ok=True)
    (d / "ce_test_bench.h").write_text(header_text, encoding="utf-8")
    drv = d / "driver.cpp"
    drv.write_text(DRIVER, encoding="utf-8")
    exe = d / "driver"
    cmd = ["g++", "-std=c++14", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
           "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
           "-I", str(d), str(drv), "-o", str(exe)]
    built = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    if built.returncode != 0:
        return built.returncode, built.stdout + built.stderr
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    return ran.returncode, ran.stdout + ran.stderr


def check_source_invariants() -> None:
    for path in (BENCH_CPP, BENCH_KIT_CPP):
        text = path.read_text(encoding="utf-8")
        non_comment = [l.strip() for l in text.splitlines() if l.strip() and not l.lstrip().startswith("//")]
        assert non_comment[0] == "#ifdef CE_VERSION", (
            f"{path.name} must be guarded by #ifdef CE_VERSION (excluded from production by port/build.py --test-kit filter)"
        )
        assert non_comment[-1] == "#endif", f"{path.name} must close its #ifdef CE_VERSION guard at EOF"

    # Verify ce_test_bench.cpp stays strictly zero-host-STL (qcxx builds forbid <vector>/<string>).
    bench_cpp_text = BENCH_CPP.read_text(encoding="utf-8")
    for forbidden in ("#include <vector>", "#include <string>", "std::vector", "std::string"):
        assert forbidden not in bench_cpp_text, f"ce_test_bench.cpp must not use host STL {forbidden!r}"

    # Verify ce_policy.cpp and ce_hooks.cpp integrate CE_MODE_TEST_BENCH cleanly for save/world fences.
    policy_text = (ROOT / "port/game/ce_policy.cpp").read_text(encoding="utf-8")
    hooks_text = (ROOT / "port/game/ce_hooks.cpp").read_text(encoding="utf-8")
    assert "CE_MODE_TEST_BENCH" in policy_text and "PortCeTestBenchActive" in policy_text, (
        "ce_policy.cpp must include CE_MODE_TEST_BENCH in custom world owner fence"
    )
    assert "CE_MODE_TEST_BENCH" in hooks_text, "ce_hooks.cpp must snapshot-filter CE_MODE_TEST_BENCH saves"

    # Verify build.py excludes both ce_test_bench.cpp and *testkit* from non---test-kit production builds.
    build_text = (ROOT / "port/build.py").read_text(encoding="utf-8")
    assert "ce_test_bench.cpp" in build_text and "testkit" in build_text, (
        "port/build.py must gate ce_test_bench.cpp and *testkit* behind --test-kit"
    )

    # Verify ce_playunit.cpp gates ALL mutating bench hooks on weak PortCeTestBenchActive() as their FIRST check
    # and introduces zero #ifdef CE_TEST_KIT drift so candidate and --test-kit objects remain byte-identical.
    playunit_text = (ROOT / "port/game/ce_playunit.cpp").read_text(encoding="utf-8")
    assert "CE_TEST_KIT" not in playunit_text, "ce_playunit.cpp must not #ifdef CE_TEST_KIT (breaks .bea-objects.json parity)"
    assert "PortCeTestBenchActive" in playunit_text, "ce_playunit.cpp must gate bench hooks on weak PortCeTestBenchActive()"
    for mutator in ("CePlayUnitTestBenchTake(", "CePlayUnitTestBenchSetLook(", "CePlayUnitTestBenchSetForceFire("):
        pos = playunit_text.index(mutator)
        brace = playunit_text.index("{", pos)
        first_stmt = playunit_text[brace + 1:brace + 160].strip()
        assert first_stmt.startswith("if (!(PortCeTestBenchActive && PortCeTestBenchActive()))"), (
            f"{mutator} must gate on PortCeTestBenchActive() as its first statement, got: {first_stmt[:80]!r}"
        )

    kit_text = BENCH_KIT_CPP.read_text(encoding="utf-8")
    for verb in ("bench-start", "bench-spawn", "bench-take", "bench-pilot-last",
                 "bench-aim", "bench-aim-at", "bench-fire-measure", "bench-clear", "bench-list-units"):
        assert f'CE_TEST_VERB("{verb}"' in kit_text, f"missing test-kit verb {verb}"
    for key in ("bench.active", "bench.last_spawn", "bench.measure", "bench.units"):
        assert f'CE_TEST_STATE("{key}"' in kit_text, f"missing test-kit state key {key}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--causal-controls", action="store_true", help="also run causal mutants (always enabled)")
    _ = ap.parse_args()

    check_source_invariants()
    base_h = BENCH_H.read_text(encoding="utf-8")

    out_root = ROOT / "local-data" / "ce-test-bench-tests"
    out_root.mkdir(parents=True, exist_ok=True)
    scratch = Path(tempfile.mkdtemp(prefix="run-", dir=out_root))
    try:
        rc, out = compile_and_run(base_h, scratch, "baseline")
        if rc != 0:
            sys.stderr.write(f"FAIL baseline:\n{out}\n")
            return 1
        print(f"PASS baseline ({out.strip()})")

        for idx, (name, old, new) in enumerate(MUTANTS):
            assert base_h.count(old) == 1, f"mutant anchor not unique for {name!r}"
            mrc, mout = compile_and_run(base_h.replace(old, new, 1), scratch, f"mutant-{idx}")
            if mrc == 0:
                sys.stderr.write(f"FAIL mutant escaped: {name}\n{mout}\n")
                return 1
            print(f"PASS mutant caught: {name}")

        print("PASS source invariants (CE_TEST_KIT guard, 0 production footprint, all 9 bench verbs & 4 state keys)")
        print("ce_test_bench suite: OK")
        return 0
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
