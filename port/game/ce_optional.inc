// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_optional.inc: Single tracked X-macro registry of optional cross-module CE entry points.
//
// SAFETY (Windows MinGW/COFF weak-link rule):
//   NEVER include this file from a defining .cpp file to emit __attribute__((weak)) declarations!
//   On Windows COFF, a weak declaration visible in the defining translation unit turns the definition
//   weak and lets the linker silently resolve the feature to address 0. Include this ONLY from:
//     - asker-only dispatch files (e.g. port/game/ce_hooks.cpp, which defines none of these symbols),
//     - standalone host test stub archives (port/tools/tests/ce_weak_stubs.cpp),
//     - offline registry audits (port/tools/tests/ce_optional_dump.cpp -> windows_weak_link_tests.py).
//
// Macros (each defaults to empty if not defined before #include):
//   CE_OPTIONAL_HOOK(sym, ret, params, default_body, owner, win_req, reason)
//     Optional extern "C" hook handler weakly referenced by port/game/ce_hooks.cpp.
//   CE_OPTIONAL_SYMBOL(sym, ret, params, default_body, owner, win_req, reason)
//     Optional extern "C" cross-module query/hook weakly referenced outside ce_hooks.cpp.

#ifndef CE_OPTIONAL_HOOK
#define CE_OPTIONAL_HOOK(sym, ret, params, default_body, owner, win_req, reason)
#endif

#ifndef CE_OPTIONAL_SYMBOL
#define CE_OPTIONAL_SYMBOL(sym, ret, params, default_body, owner, win_req, reason)
#endif

// ---- Optional CE hook handlers (asked by port/game/ce_hooks.cpp) ----
CE_OPTIONAL_HOOK(PortCeMuspellCockpitLevelEnd, void, (void), {}, "port/game/ce_muspell_cockpit.cpp", 0, "Muspell cockpit level-end hook")

// ---- Optional cross-module symbols (weakly queried outside ce_hooks.cpp) ----
CE_OPTIONAL_SYMBOL(PortFeelOn, int, (void), { return 0; }, "port/platform/common/feel.cpp", 1, "the platform layer asks it before every frame-feel call")
CE_OPTIONAL_SYMBOL(PortCeDemoModeActive, int, (void), { return 0; }, "port/game/ce_demo_mode.cpp", 1, "PortCeSimulationAllowed asks it to fence playable demos, autoconfig, stress, and attract modes")
