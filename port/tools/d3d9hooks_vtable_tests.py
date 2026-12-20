#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Linux DXVK in-place vtable patching tests (port/platform/common/d3d9hooks_vtable.h).

Compiles directly against the real d3d9hooks_vtable.h header (no C++ source text scraping)
and verifies:
  1. A 24-slot PROT_READ vtable placed flush against a PROT_NONE guard page (matching
     dxvk::D3D9InterfaceEx's exact 24-slot layout in .data.rel.ro) can be hooked via
     HookTable + SetSlot with zero out-of-bounds reads, zero vptr replacement, and
     PROT_READ restored immediately afterward.
  2. A writable stack/heap mock vtable keeps PROT_READ|PROT_WRITE intact after SetSlot
     (never stripping PROT_WRITE from a writable VMA).
  3. Causal negative control: substituting the legacy 64-slot memcpy copy crashes
     immediately with SIGSEGV on the 24-slot PROT_READ + PROT_NONE guard-page layout.
"""
from __future__ import annotations

from pathlib import Path
import resource
import signal
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
COMMON_INC = ROOT / "port/platform/common"

HARNESS = r"""
#define PORT_LOG_PREFIX "[d3d9hooks-vtable-test] "
#include "d3d9hooks_vtable.h"
#include <stdlib.h>

namespace
{
using ce_d3d9_vtable::HookTable;
using ce_d3d9_vtable::QueryVmaProt;
using ce_d3d9_vtable::SetSlot;

#ifdef TEST_MUTANT_LEGACY_64SLOT_COPY
void **ActiveHookTable(void *object)
{
	void ***vptr = (void ***)object;
	void **original = *vptr;
	void **copy = (void **)malloc(sizeof(void *) * (64 + 2));
	memcpy(copy, original - 2, sizeof(void *) * (64 + 2));
	*vptr = copy + 2;
	return copy + 2;
}
#else
void **ActiveHookTable(void *object)
{
	return HookTable(object);
}
#endif

int OrigFn(int x) { return x + 1; }
int HookFnA(int x) { return x + 100; }
int HookFnB(int x) { return x + 200; }

struct FakeComObj {
	void **vptr;
};
}

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); return 2; } } while (0)

int main(void)
{
	const long pageLong = sysconf(_SC_PAGESIZE);
	CHECK(pageLong > 0, "valid page size");
	const size_t page = (size_t)pageLong;

	// Allocate two adjacent pages: page 0 holds a 24-slot vtable flush against page 1 (PROT_NONE guard).
	unsigned char *region = (unsigned char *)mmap(NULL, page * 2, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(region != MAP_FAILED, "mmap two pages");
	CHECK(mprotect(region + page, page, PROT_NONE) == 0, "guard page PROT_NONE");

	// Place 2 Itanium ABI header slots + 24 function slots right at the end of page 0.
	const size_t totalSlots = 26;
	void **base = (void **)(region + page - totalSlots * sizeof(void *));
	base[0] = (void *)0;
	base[1] = (void *)0x1234;
	void **roTable = base + 2;
	for (int i = 0; i < 24; ++i)
		roTable[i] = (void *)&OrigFn;
	CHECK(mprotect(region, page, PROT_READ) == 0, "vtable page PROT_READ");

	FakeComObj obj = { roTable };
	void **hooked = ActiveHookTable(&obj);
	CHECK(hooked == roTable && obj.vptr == roTable, "HookTable returns real vtable in place without copying");

	CHECK(SetSlot(hooked, 16, (void *)&HookFnA), "SetSlot returns true on read-only vtable slot 16");
	CHECK(SetSlot(hooked, 23, (void *)&HookFnB), "SetSlot returns true on read-only vtable slot 23");
	CHECK(hooked[16] == (void *)&HookFnA, "slot 16 patched in read-only vtable");
	CHECK(hooked[23] == (void *)&HookFnB, "slot 23 (last slot before guard page) patched cleanly");
	CHECK(hooked[15] == (void *)&OrigFn && hooked[22] == (void *)&OrigFn, "neighbor slots untouched");

	int protAfterRo = 0;
	CHECK(QueryVmaProt((uintptr_t)&hooked[16], (uintptr_t)&hooked[16] + sizeof(void *), &protAfterRo),
		"QueryVmaProt finds read-only vtable page");
	CHECK(protAfterRo == PROT_READ, "PROT_READ restored after SetSlot on read-only page");

	// Idempotent second call must succeed cleanly.
	CHECK(SetSlot(hooked, 16, (void *)&HookFnA), "idempotent SetSlot returns true");
	CHECK(hooked[16] == (void *)&HookFnA, "idempotent SetSlot preserves hook");

	// Refusal cases: NULL table, negative slot, PROT_NONE guard page, and VMA-straddling address must
	// all return false without mutating page protections.
	CHECK(!SetSlot(NULL, 0, (void *)&HookFnA), "SetSlot refuses NULL table");
	CHECK(!SetSlot(hooked, -1, (void *)&HookFnA), "SetSlot refuses negative slot");
	void **guardTable = (void **)(region + page);
	CHECK(!SetSlot(guardTable, 0, (void *)&HookFnA), "SetSlot refuses PROT_NONE guard page");
	int guardProt = -1;
	CHECK(QueryVmaProt((uintptr_t)guardTable, (uintptr_t)guardTable + sizeof(void *), &guardProt) && guardProt == 0,
		"PROT_NONE guard page stays PROT_NONE after refusal");
	void **straddleTable = (void **)(region + page - 2);
	CHECK(!SetSlot(straddleTable, 0, (void *)&HookFnA), "SetSlot refuses VMA-straddling unknown protection");
	int roProtStill = 0;
	CHECK(QueryVmaProt((uintptr_t)&hooked[16], (uintptr_t)&hooked[16] + sizeof(void *), &roProtStill) && roProtStill == PROT_READ,
		"vtable page stays PROT_READ after VMA-straddling refusal");

	// Writable stack mock vtable must keep PROT_WRITE intact.
	void *stackTable[32];
	for (int i = 0; i < 32; ++i)
		stackTable[i] = (void *)&OrigFn;
	FakeComObj stackObj = { stackTable };
	void **stackHooked = ActiveHookTable(&stackObj);
	CHECK(stackHooked == stackTable, "HookTable works on writable stack table");
	CHECK(SetSlot(stackHooked, 6, (void *)&HookFnA), "SetSlot returns true on writable stack table");
	CHECK(stackHooked[6] == (void *)&HookFnA, "SetSlot updates writable stack table");
	int protAfterStack = 0;
	CHECK(QueryVmaProt((uintptr_t)&stackHooked[6], (uintptr_t)&stackHooked[6] + sizeof(void *), &protAfterStack),
		"QueryVmaProt finds stack page");
	CHECK((protAfterStack & PROT_WRITE) != 0, "stack page retains PROT_WRITE");
	stackTable[7] = (void *)&HookFnB;
	CHECK(stackTable[7] == (void *)&HookFnB, "direct write to stack table still works");

	// Writable heap mock vtable must also keep PROT_WRITE intact.
	void **heapTable = (void **)calloc(32, sizeof(void *));
	CHECK(heapTable != NULL, "calloc heap table");
	for (int i = 0; i < 32; ++i)
		heapTable[i] = (void *)&OrigFn;
	CHECK(SetSlot(heapTable, 17, (void *)&HookFnB), "SetSlot returns true on writable heap table");
	CHECK(heapTable[17] == (void *)&HookFnB, "SetSlot updates writable heap table");
	int protAfterHeap = 0;
	CHECK(QueryVmaProt((uintptr_t)&heapTable[17], (uintptr_t)&heapTable[17] + sizeof(void *), &protAfterHeap),
		"QueryVmaProt finds heap page");
	CHECK((protAfterHeap & PROT_WRITE) != 0, "heap page retains PROT_WRITE");
	heapTable[18] = (void *)&HookFnA;
	free(heapTable);

	munmap(region, page * 2);
	printf("d3d9hooks_vtable_tests: all checks passed\n");
	return 0;
}
"""


def _no_core() -> None:
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


class D3D9HooksVtableTests(unittest.TestCase):
    def _compile_and_run(self, extra_flags: list[str], tmpdir: Path, name: str) -> subprocess.CompletedProcess[str]:
        cpp = tmpdir / f"{name}.cpp"
        exe = tmpdir / name
        cpp.write_text(HARNESS, encoding="utf-8")
        comp = subprocess.run(
            ["clang++", "-std=c++14", "-O1", "-Wall", "-Wextra", "-Werror", f"-I{COMMON_INC}", *extra_flags, str(cpp), "-o", str(exe)],
            capture_output=True,
            text=True,
            timeout=30,
        )
        self.assertEqual(comp.returncode, 0, f"compile failed:\n{comp.stderr}")
        return subprocess.run([str(exe)], capture_output=True, text=True, timeout=30, preexec_fn=_no_core)

    def test_header_exists(self) -> None:
        self.assertTrue((COMMON_INC / "d3d9hooks_vtable.h").is_file())

    def test_in_place_readonly_guard_and_writable_mocks(self) -> None:
        with tempfile.TemporaryDirectory(prefix="d3d9hooks-vtable-") as td:
            res = self._compile_and_run([], Path(td), "actual")
            self.assertEqual(res.returncode, 0, f"stdout:\n{res.stdout}\nstderr:\n{res.stderr}")
            self.assertIn("all checks passed", res.stdout)

    def test_causal_mutant_legacy_64slot_copy_segfaults(self) -> None:
        with tempfile.TemporaryDirectory(prefix="d3d9hooks-mutant-") as td:
            res = self._compile_and_run(["-DTEST_MUTANT_LEGACY_64SLOT_COPY=1"], Path(td), "mutant")
            self.assertEqual(
                res.returncode,
                -signal.SIGSEGV,
                f"Expected legacy 64-slot copy to SIGSEGV on 24-slot guard page, got rc={res.returncode}\n{res.stderr}",
            )


if __name__ == "__main__":
    unittest.main()
