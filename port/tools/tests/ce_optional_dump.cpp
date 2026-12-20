// SPDX-License-Identifier: GPL-3.0-only
// port/tools/tests/ce_optional_dump.cpp: compiles port/game/ce_optional.inc and prints its entries as JSON
// so Python tests inspect the registry through the real C++ preprocessor/compiler rather than text scraping.
#include <cstdio>

struct CeOptionalMeta
{
	const char *kind;
	const char *symbol;
	const char *owner;
	int windows_required;
	const char *reason;
};

static const CeOptionalMeta kEntries[] = {
#define CE_OPTIONAL_HOOK(sym, ret, params, default_body, owner, win_req, reason) \
	{"hook", #sym, owner, (win_req) ? 1 : 0, reason},
#define CE_OPTIONAL_SYMBOL(sym, ret, params, default_body, owner, win_req, reason) \
	{"symbol", #sym, owner, (win_req) ? 1 : 0, reason},
#include "ce_optional.inc"
#undef CE_OPTIONAL_HOOK
#undef CE_OPTIONAL_SYMBOL
};

static void PrintJsonStr(const char *s)
{
	std::putchar('"');
	for (; *s; ++s)
	{
		if (*s == '"' || *s == '\\')
		{
			std::putchar('\\');
			std::putchar(*s);
		}
		else
		{
			std::putchar(*s);
		}
	}
	std::putchar('"');
}

int main()
{
	const size_t n = sizeof(kEntries) / sizeof(kEntries[0]);
	std::puts("[");
	for (size_t i = 0; i < n; ++i)
	{
		std::printf("  {\"kind\": ");
		PrintJsonStr(kEntries[i].kind);
		std::printf(", \"symbol\": ");
		PrintJsonStr(kEntries[i].symbol);
		std::printf(", \"owner\": ");
		PrintJsonStr(kEntries[i].owner);
		std::printf(", \"windows_required\": %s, \"reason\": ", kEntries[i].windows_required ? "true" : "false");
		PrintJsonStr(kEntries[i].reason);
		std::printf("}%s\n", (i + 1 < n) ? "," : "");
	}
	std::puts("]");
	return 0;
}
