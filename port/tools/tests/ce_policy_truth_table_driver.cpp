// SPDX-License-Identifier: GPL-3.0-only
// port/tools/tests/ce_policy_truth_table_driver.cpp: Exhaustive host truth-table equivalence proof for
// port/platform/common/ce.cpp (PortCeLayer, PortCeRecordFeaturesAllowed), port/platform/common/ce_record_mode.h
// (ce_run_context_eval, ce_record_ce_allowed), and port/game/ce_policy.h (CePolicyCareerFilesAllowed).
//
// Linked against the real unmodified port/platform/common/ce.cpp with -Wl,--wrap=getenv so we exercise both:
//   1. Real unmodified PortCeLayer() first-call latching and live per-call reactivity via fork() workers;
//   2. Exhaustive Cartesian truth table across 1,772,928 env combinations x CE_VERSION on/off + all 16 live
//      career-input combinations, checked against the exact pre-Wave-4C reference predicates.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

#include "ce_record_mode.h"
#include "ce_policy.h"

// Production symbols from real port/platform/common/ce.cpp.
bool PortCeLayer();
extern "C" int PortCeRecordFeaturesAllowed(void);

// Stubs for unused ce.cpp dependencies (stripped by --gc-sections, provided cleanly for link safety).
extern "C" unsigned long long SDL_GetTicks(void) { return 0; }
extern "C" bool SDL_OpenURL(const char *) { return false; }
const char *PortUserDir() { return "/tmp"; }
const char *PortGameDir() { return "/tmp"; }

namespace
{
bool gMenus = true;
bool gProjectCareer = true;
bool gExtrasActive = true;

enum EnvSlot
{
	ENV_CE_LAYER = 0,
	ENV_RECORD_CE,
	ENV_CLOCK,
	ENV_TAPE,
	ENV_PROBES,
	ENV_RECORD,
	ENV_PILOT,
	ENV_AUTOPILOT,
	ENV_NET_HOST,
	ENV_NET_JOIN,
	ENV_LOCKSTEP_HOST,
	ENV_LOCKSTEP_JOIN,
	ENV_COUNT
};

const char *const kEnvNames[ENV_COUNT] = {
	"BEA_PORT_CE_LAYER",
	"BEA_PORT_RECORD_CE",
	"BEA_PORT_CLOCK",
	"BEA_PORT_TAPE",
	"BEA_PORT_PROBES",
	"BEA_PORT_RECORD",
	"BEA_PORT_PILOT",
	"BEA_PORT_AUTOPILOT",
	"BEA_NET_HOST",
	"BEA_NET_JOIN",
	"BEA_LOCKSTEP_HOST",
	"BEA_LOCKSTEP_JOIN",
};

// Every value domain required by Wave 4C: unset (nullptr), "", "0", "1", "10", "other".
const char *const kVals[6] = {nullptr, "", "0", "1", "10", "other"};

bool gFastEnv = false;
const char *gEnvVals[ENV_COUNT] = {};

void ClearFastEnv()
{
	for (int i = 0; i < ENV_COUNT; ++i)
		gEnvVals[i] = nullptr;
}

int EnvSlotForName(const char *name)
{
	if (!name || name[0] != 'B' || name[1] != 'E' || name[2] != 'A' || name[3] != '_')
		return -1;
	for (int i = 0; i < ENV_COUNT; ++i)
	{
		if (std::strcmp(name, kEnvNames[i]) == 0)
			return i;
	}
	return -1;
}

// ---- Exact pre-Wave-4C reference predicates (commit a5ffd8af7) ----
int RefCeRecordCeAllowed()
{
#ifdef CE_VERSION
	const char *ceRec = std::getenv("BEA_PORT_RECORD_CE");
#if defined(CE_TRUTH_MUTANT) && CE_TRUTH_MUTANT == 5
	if (!ceRec || ceRec[0] != '1')
		return 0;
#else
	if (!ceRec || ceRec[0] != '1' || ceRec[1] != '\0')
		return 0;
#endif
	const char *rec = std::getenv("BEA_PORT_RECORD");
	const char *tape = std::getenv("BEA_PORT_TAPE");
	if (!((rec && *rec) || (tape && *tape)))
		return 0;
	static const char *const kHard[] = {
		"BEA_PORT_PILOT", "BEA_PORT_AUTOPILOT",
		"BEA_NET_HOST", "BEA_NET_JOIN", "BEA_LOCKSTEP_HOST",
#if defined(CE_TRUTH_MUTANT) && CE_TRUTH_MUTANT == 3
		"BEA_LOCKSTEP_HOST"
#else
		"BEA_LOCKSTEP_JOIN"
#endif
	};
	for (size_t i = 0; i < sizeof(kHard) / sizeof(kHard[0]); ++i)
	{
		const char *v = std::getenv(kHard[i]);
		if (v && *v)
			return 0;
	}
	return 1;
#else
	return 0;
#endif
}

bool RefPortCeLayer()
{
	const char *force = std::getenv("BEA_PORT_CE_LAYER");
	if (force && *force)
	{
#if defined(CE_TRUTH_MUTANT) && CE_TRUTH_MUTANT == 1
		return force[0] == '1' && force[1] == '\0';
#else
		return force[0] == '1';
#endif
	}
	static const char *const names[] = {"BEA_PORT_CLOCK", "BEA_PORT_TAPE", "BEA_PORT_PROBES", "BEA_PORT_RECORD"};
	int on = 1;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
	{
		const char *v = std::getenv(names[i]);
		if (v && *v)
			on = 0;
	}
	if (!on && RefCeRecordCeAllowed())
		on = 1;
	return on == 1;
}

bool RefCareerPredicate(bool require_extras)
{
	const char *r = std::getenv("BEA_PORT_RECORD");
	const char *t = std::getenv("BEA_PORT_TAPE");
	const bool base = gMenus && gProjectCareer &&
#if defined(CE_TRUTH_MUTANT) && CE_TRUTH_MUTANT == 4
	                  true;
	(void)require_extras;
#else
	                  (!require_extras || gExtrasActive);
#endif
#if defined(CE_TRUTH_MUTANT) && CE_TRUTH_MUTANT == 2
	(void)r;
	(void)t;
	return base && (PortCeLayer() || RefCeRecordCeAllowed());
#else
	return base && (RefCeRecordCeAllowed() || ((!r || !*r) && (!t || !*t)));
#endif
}

const char *FmtVal(const char *v)
{
	return v ? v : "<unset>";
}

void DumpEnv(const char *tag)
{
	std::fprintf(stderr, "MISMATCH (%s): menus=%d proj=%d extras=%d",
	             tag, gMenus ? 1 : 0, gProjectCareer ? 1 : 0, gExtrasActive ? 1 : 0);
	for (int i = 0; i < ENV_COUNT; ++i)
		std::fprintf(stderr, " %s=%s", kEnvNames[i], FmtVal(gEnvVals[i]));
	std::fprintf(stderr, "\n");
}

// Spawn an isolated child process to invoke the real lazily-latched PortCeLayer() from ce.cpp cleanly.
bool ForkCheckRealPortCeLayer(bool &outActual)
{
	pid_t pid = fork();
	if (pid < 0)
	{
		std::perror("fork");
		std::exit(2);
	}
	if (pid == 0)
	{
		const bool actual = PortCeLayer();
		// Flip every env var after first call to verify first-call latch immutability.
		gEnvVals[ENV_CE_LAYER] = actual ? "0" : "1";
		gEnvVals[ENV_CLOCK] = "mutated";
		gEnvVals[ENV_RECORD] = "mutated";
		gEnvVals[ENV_RECORD_CE] = "0";
		const bool second = PortCeLayer();
		if (second != actual)
			_exit(42);
		_exit(actual ? 10 : 20);
	}
	int status = 0;
	if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status))
	{
		std::fprintf(stderr, "child crashed or failed waitpid\n");
		std::exit(3);
	}
	const int code = WEXITSTATUS(status);
	if (code == 42)
	{
		std::fprintf(stderr, "FAIL: PortCeLayer() did not latch on first call!\n");
		return false;
	}
	if (code != 10 && code != 20)
	{
		std::fprintf(stderr, "FAIL: unexpected child exit %d\n", code);
		return false;
	}
	outActual = (code == 10);
	return true;
}

} // namespace

bool PortCeMenus() { return gMenus; }
bool PortCeProjectCareerAllowed() noexcept { return gProjectCareer; }
bool PortCeExtrasActive() { return gExtrasActive; }

extern "C" char *__real_getenv(const char *name);
extern "C" char *__wrap_getenv(const char *name)
{
	if (gFastEnv)
	{
		const int slot = EnvSlotForName(name);
		if (slot >= 0)
			return const_cast<char *>(gEnvVals[slot]);
		return nullptr;
	}
	return __real_getenv(name);
}

int main()
{
	gFastEnv = true;
	unsigned long long envCases = 0;
	unsigned long long careerLiveCases = 0;
	unsigned long long forkLatchCases = 0;

	// ---- Phase 1: Real PortCeLayer() (compiled in ce.cpp) fork() latch + boundary parity ----
	// Covers every env var across all 6 values, force precedence, RECORD_CE exact-"1" rule,
	// every hard-block var, and first-call latch immutability.
	auto checkForkCase = [&](const char *label) {
		const bool expected = RefPortCeLayer();
		bool actual = false;
		if (!ForkCheckRealPortCeLayer(actual))
			std::exit(1);
		if (actual != expected)
		{
			DumpEnv(label);
			std::fprintf(stderr, "  real PortCeLayer()=%d expected=%d\n", actual ? 1 : 0, expected ? 1 : 0);
			std::exit(1);
		}
		++forkLatchCases;
	};

	// 1a. Every single env var individually across all 6 values (12 * 6 = 72 cases).
	for (int s = 0; s < ENV_COUNT; ++s)
	{
		for (int v = 0; v < 6; ++v)
		{
			ClearFastEnv();
			gEnvVals[s] = kVals[v];
			checkForkCase("fork-single-var");
		}
	}
	// 1b. BEA_PORT_CE_LAYER (6 values) x fenced + hard-blocked (6 * 4 = 24 cases).
	for (int v = 0; v < 6; ++v)
	{
		for (int mode = 0; mode < 4; ++mode)
		{
			ClearFastEnv();
			gEnvVals[ENV_CE_LAYER] = kVals[v];
			if (mode >= 1) gEnvVals[ENV_TAPE] = "a.tape";
			if (mode >= 2) gEnvVals[ENV_RECORD_CE] = "1";
			if (mode >= 3) gEnvVals[ENV_PILOT] = "1";
			checkForkCase("fork-force-precedence");
		}
	}
	// 1c. BEA_PORT_RECORD_CE (6 values) x {none, CLOCK, PROBES, RECORD, TAPE, CLOCK+RECORD, PROBES+TAPE} (42 cases).
	for (int v = 0; v < 6; ++v)
	{
		for (int src = 0; src < 7; ++src)
		{
			ClearFastEnv();
			gEnvVals[ENV_RECORD_CE] = kVals[v];
			if (src == 1 || src == 5) gEnvVals[ENV_CLOCK] = "shim";
			if (src == 2 || src == 6) gEnvVals[ENV_PROBES] = "p.txt";
			if (src == 3 || src == 5) gEnvVals[ENV_RECORD] = "r.tape";
			if (src == 4 || src == 6) gEnvVals[ENV_TAPE] = "t.tape";
			checkForkCase("fork-record-ce-sources");
		}
	}
	// 1d. Valid RECORD_CE=1 + RECORD=1 crossed with each of the 6 hard-block vars over all 6 values (36 cases).
	for (int h = ENV_PILOT; h <= ENV_LOCKSTEP_JOIN; ++h)
	{
		for (int v = 0; v < 6; ++v)
		{
			ClearFastEnv();
			gEnvVals[ENV_RECORD_CE] = "1";
			gEnvVals[ENV_RECORD] = "r.tape";
			gEnvVals[h] = kVals[v];
			checkForkCase("fork-hard-blocks");
		}
	}

	// ---- Phase 2: Post-latch live per-call behavior (BEA_PORT_CE_LAYER=1 replay capture keeps career I/O OFF) ----
	{
		ClearFastEnv();
		gEnvVals[ENV_CE_LAYER] = "1";
		gEnvVals[ENV_RECORD] = "replay.tape";
		gMenus = true;
		gProjectCareer = true;
		gExtrasActive = true;
		// Latch PortCeLayer() == true in this process.
		if (!PortCeLayer())
		{
			std::fprintf(stderr, "FAIL: expected PortCeLayer()==true under BEA_PORT_CE_LAYER=1\n");
			return 1;
		}
		if (PortCeRecordFeaturesAllowed() != 0 || ce_record_ce_allowed() != 0)
		{
			std::fprintf(stderr, "FAIL: record features must stay off under BEA_PORT_CE_LAYER=1 without RECORD_CE=1\n");
			return 1;
		}
		if (CePolicyCareerFilesAllowed(false) || CePolicyCareerFilesAllowed(true))
		{
			std::fprintf(stderr, "FAIL: career file I/O must stay OFF under BEA_PORT_CE_LAYER=1 replay capture!\n");
			return 1;
		}
		// Mutate env AFTER PortCeLayer() is latched: PortCeLayer() stays true, while career I/O responds live.
		gEnvVals[ENV_RECORD] = nullptr;
		if (!PortCeLayer())
		{
			std::fprintf(stderr, "FAIL: PortCeLayer() latch broke\n");
			return 1;
		}
		if (!CePolicyCareerFilesAllowed(false) || !CePolicyCareerFilesAllowed(true))
		{
			std::fprintf(stderr, "FAIL: career I/O did not re-evaluate env live after PortCeLayer() latch\n");
			return 1;
		}
		gExtrasActive = false;
		if (!CePolicyCareerFilesAllowed(false) || CePolicyCareerFilesAllowed(true))
		{
			std::fprintf(stderr, "FAIL: require_extras live toggle mismatch\n");
			return 1;
		}
		gProjectCareer = false;
		if (CePolicyCareerFilesAllowed(false))
		{
			std::fprintf(stderr, "FAIL: PortCeProjectCareerAllowed() live toggle mismatch\n");
			return 1;
		}
	}

	// ---- Phase 3: Exhaustive Cartesian truth table across 38 hard-block patterns x 6^6 core env states ----
	// Build 38 hard-block patterns covering:
	//   0: all 6 hard-block vars unset
	//   1..30: each of the 6 hard-block vars individually set to "", "0", "1", "10", "other"
	//   31..36: 6 adjacent pairs set to "1"
	//   37: all 6 set to "1"
	struct HardPattern
	{
		const char *vals[6];
	};
	HardPattern hardPatterns[38];
	int nHard = 0;
	// Pattern 0: all unset
	for (int j = 0; j < 6; ++j) hardPatterns[nHard].vals[j] = nullptr;
	++nHard;
	// Patterns 1..30: single hard-block var across non-unset values kVals[1..5]
	for (int h = 0; h < 6; ++h)
	{
		for (int v = 1; v < 6; ++v)
		{
			for (int j = 0; j < 6; ++j) hardPatterns[nHard].vals[j] = nullptr;
			hardPatterns[nHard].vals[h] = kVals[v];
			++nHard;
		}
	}
	// Patterns 31..36: adjacent pairs set to "1"
	for (int h = 0; h < 6; ++h)
	{
		for (int j = 0; j < 6; ++j) hardPatterns[nHard].vals[j] = nullptr;
		hardPatterns[nHard].vals[h] = "1";
		hardPatterns[nHard].vals[(h + 1) % 6] = "1";
		++nHard;
	}
	// Pattern 37: all 6 set to "1"
	for (int j = 0; j < 6; ++j) hardPatterns[nHard].vals[j] = "1";
	++nHard;

	gMenus = true;
	gProjectCareer = true;
	gExtrasActive = true;

	for (int hp = 0; hp < nHard; ++hp)
	{
		for (int j = 0; j < 6; ++j)
			gEnvVals[ENV_PILOT + j] = hardPatterns[hp].vals[j];

		for (int iLayer = 0; iLayer < 6; ++iLayer)
		{
			gEnvVals[ENV_CE_LAYER] = kVals[iLayer];
			for (int iRecCe = 0; iRecCe < 6; ++iRecCe)
			{
				gEnvVals[ENV_RECORD_CE] = kVals[iRecCe];
				for (int iClk = 0; iClk < 6; ++iClk)
				{
					gEnvVals[ENV_CLOCK] = kVals[iClk];
					for (int iTape = 0; iTape < 6; ++iTape)
					{
						gEnvVals[ENV_TAPE] = kVals[iTape];
						for (int iProbes = 0; iProbes < 6; ++iProbes)
						{
							gEnvVals[ENV_PROBES] = kVals[iProbes];
							for (int iRec = 0; iRec < 6; ++iRec)
							{
								gEnvVals[ENV_RECORD] = kVals[iRec];

								const bool refLayer = RefPortCeLayer();
								const int refRecCe = RefCeRecordCeAllowed();
								const CeRunContext ctx = ce_run_context_eval();
								const int gotRecCeHdr = ce_record_ce_allowed();
								const int gotRecCeCpp = PortCeRecordFeaturesAllowed();

								if ((ctx.layer != 0) != refLayer)
								{
									DumpEnv("ce_run_context_eval.layer");
									std::fprintf(stderr, "  got=%d expected=%d\n", ctx.layer, refLayer ? 1 : 0);
									return 1;
								}
								if (gotRecCeHdr != refRecCe || gotRecCeCpp != refRecCe)
								{
									DumpEnv("record_ce_allowed");
									std::fprintf(stderr, "  hdr=%d cpp=%d expected=%d\n", gotRecCeHdr, gotRecCeCpp, refRecCe);
									return 1;
								}

								// On patterns 0 (unblocked) and 37 (all blocked), check all 16 live career combinations.
								if (hp == 0 || hp == 37)
								{
									for (int m = 0; m < 2; ++m)
									{
										gMenus = (m != 0);
										for (int p = 0; p < 2; ++p)
										{
											gProjectCareer = (p != 0);
											for (int e = 0; e < 2; ++e)
											{
												gExtrasActive = (e != 0);
												for (int req = 0; req < 2; ++req)
												{
													const bool got = CePolicyCareerFilesAllowed(req != 0);
													const bool exp = RefCareerPredicate(req != 0);
													if (got != exp)
													{
														DumpEnv("CePolicyCareerFilesAllowed-live16");
														std::fprintf(stderr, "  req=%d got=%d expected=%d\n",
														             req, got ? 1 : 0, exp ? 1 : 0);
														return 1;
													}
													++careerLiveCases;
												}
											}
										}
									}
									gMenus = true;
									gProjectCareer = true;
									gExtrasActive = true;
								}
								else
								{
									for (int req = 0; req < 2; ++req)
									{
										const bool got = CePolicyCareerFilesAllowed(req != 0);
										const bool exp = RefCareerPredicate(req != 0);
										if (got != exp)
										{
											DumpEnv("CePolicyCareerFilesAllowed");
											std::fprintf(stderr, "  req=%d got=%d expected=%d\n",
											             req, got ? 1 : 0, exp ? 1 : 0);
											return 1;
										}
										++careerLiveCases;
									}
								}
								++envCases;
							}
						}
					}
				}
			}
		}
	}

	std::printf("{\"ok\": true, \"ce_version\": %s, \"env_cases\": %llu, \"career_live_cases\": %llu, \"fork_latch_cases\": %llu}\n",
#ifdef CE_VERSION
	            "true",
#else
	            "false",
#endif
	            envCases, careerLiveCases, forkLatchCases);
	return 0;
}
