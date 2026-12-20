/* SPDX-License-Identifier: GPL-3.0-only */
/* port/platform/common/ce_record_mode.h: unified CE run-context & opt-in bug-recording admission helper.
 * Plain BEA_PORT_RECORD / BEA_PORT_TAPE / BEA_PORT_PROBES / BEA_PORT_CLOCK runs (including BEA_PORT_CE_LAYER=1
 * screenshot captures) always return 0 for ce_record_ce_allowed() so every faithful/parity fence stays untouched. */
#ifndef PORT_CE_RECORD_MODE_H
#define PORT_CE_RECORD_MODE_H

#include <stddef.h>
#include <stdlib.h>

typedef struct CeRunContext
{
	int forced;
	int force_value;
	int fenced;
	int has_record_src;
	int hard_blocked;
	int record_ce_allowed;
	int layer;
} CeRunContext;

static inline CeRunContext ce_run_context_eval(void)
{
	enum
	{
		CE_ENV_FENCE      = 1u << 0,
		CE_ENV_RECORD_SRC = 1u << 1,
		CE_ENV_HARD_BLOCK = 1u << 2
	};
	static const struct
	{
		const char *name;
		unsigned roles;
	} kEnvTable[] = {
		{"BEA_PORT_CLOCK",     CE_ENV_FENCE},
		{"BEA_PORT_TAPE",      CE_ENV_FENCE | CE_ENV_RECORD_SRC},
		{"BEA_PORT_PROBES",    CE_ENV_FENCE},
		{"BEA_PORT_RECORD",    CE_ENV_FENCE | CE_ENV_RECORD_SRC},
		{"BEA_PORT_PILOT",     CE_ENV_HARD_BLOCK},
		{"BEA_PORT_AUTOPILOT", CE_ENV_HARD_BLOCK},
		{"BEA_NET_HOST",       CE_ENV_HARD_BLOCK},
		{"BEA_NET_JOIN",       CE_ENV_HARD_BLOCK},
		{"BEA_LOCKSTEP_HOST",  CE_ENV_HARD_BLOCK},
		{"BEA_LOCKSTEP_JOIN",  CE_ENV_HARD_BLOCK}
	};

	CeRunContext ctx;
	ctx.forced = 0;
	ctx.force_value = 0;
	ctx.fenced = 0;
	ctx.has_record_src = 0;
	ctx.hard_blocked = 0;
	ctx.record_ce_allowed = 0;
	ctx.layer = 1;

	const char *force = getenv("BEA_PORT_CE_LAYER");
	if (force && *force)
	{
		ctx.forced = 1;
		ctx.force_value = (force[0] == '1') ? 1 : 0;
	}
	for (size_t i = 0; i < sizeof(kEnvTable) / sizeof(kEnvTable[0]); ++i)
	{
		const char *v = getenv(kEnvTable[i].name);
		if (v && *v)
		{
			if (kEnvTable[i].roles & CE_ENV_FENCE)
				ctx.fenced = 1;
			if (kEnvTable[i].roles & CE_ENV_RECORD_SRC)
				ctx.has_record_src = 1;
			if (kEnvTable[i].roles & CE_ENV_HARD_BLOCK)
				ctx.hard_blocked = 1;
		}
	}
#ifdef CE_VERSION
	{
		const char *ceRec = getenv("BEA_PORT_RECORD_CE");
		if (ceRec && ceRec[0] == '1' && ceRec[1] == '\0' && ctx.has_record_src && !ctx.hard_blocked)
			ctx.record_ce_allowed = 1;
	}
#endif
	ctx.layer = ctx.forced ? ctx.force_value : (!ctx.fenced || ctx.record_ce_allowed);
	return ctx;
}

static inline int ce_record_ce_allowed(void)
{
	return ce_run_context_eval().record_ce_allowed;
}

#ifdef __cplusplus
static inline bool PortCeRecordFeaturesEval()
{
	return ce_record_ce_allowed() != 0;
}
#endif

#endif
