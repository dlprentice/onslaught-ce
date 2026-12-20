// SPDX-License-Identifier: GPL-3.0-only
// Shared in-place COM vtable patching helpers for port/platform/common/d3d9hooks.cpp and its unit test harness.
// Both platforms patch the object's real vtable in place rather than copying a guessed number of slots:
// - Windows: apphelp.dll hooks D3D9 methods in the real vtable and looks up originals via the object's vtable pointer,
//   and D3D9 calls internal entries past the public interface.
// - Linux (dxvk-native): DXVK classes (e.g. D3D9InterfaceEx = 24 slots, D3D9DeviceEx = 136 slots) live in PT_GNU_RELRO
//   (.data.rel.ro) and have exact vtable lengths; copying a fixed slot count reads out of bounds past the vtable.
#ifndef PORT_D3D9HOOKS_VTABLE_H
#define PORT_D3D9HOOKS_VTABLE_H

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#ifndef PORT_LOG_PREFIX
#define PORT_LOG_PREFIX "bea-port: "
#endif

namespace ce_d3d9_vtable
{
inline void **HookTable(void *object)
{
	void ***vptr = (void ***)object;
	return *vptr;
}

#ifndef _WIN32
// Read the VMA protection bits covering [start, end) from /proc/self/maps.
// Returns true and writes POSIX PROT_* flags to *outProt when a single VMA covers the range.
inline bool QueryVmaProt(uintptr_t start, uintptr_t end, int *outProt)
{
	FILE *maps = fopen("/proc/self/maps", "r");
	if (!maps)
		return false;
	char line[512];
	bool found = false;
	while (fgets(line, sizeof line, maps))
	{
		if (!strchr(line, '\n'))
		{
			int ch;
			while ((ch = fgetc(maps)) != '\n' && ch != EOF) {}
		}
		unsigned long long lo = 0, hi = 0;
		char perms[8] = {};
		if (sscanf(line, "%llx-%llx %7s", &lo, &hi, perms) != 3)
			continue;
		if (start >= (uintptr_t)lo && end <= (uintptr_t)hi)
		{
			int prot = 0;
			if (perms[0] == 'r') prot |= PROT_READ;
			if (perms[1] == 'w') prot |= PROT_WRITE;
			if (perms[2] == 'x') prot |= PROT_EXEC;
			*outProt = prot;
			found = true;
			break;
		}
	}
	fclose(maps);
	return found;
}
#endif

// Replaces one entry of a HookTable (temporarily making a read-only vtable page writable for the one write).
// Returns true on success; refuses unknown/unreadable VMA protections and reports protection-restore failures.
inline bool SetSlot(void **table, int slot, void *fn)
{
	if (!table || slot < 0)
		return false;
#ifdef _WIN32
	if (table[slot] == fn)
		return true;
	DWORD old = 0;
	if (!VirtualProtect(&table[slot], sizeof(void *), PAGE_READWRITE, &old))
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not hook Direct3D entry %d (error %lu)\n", slot, (unsigned long)GetLastError());
		return false;
	}
	table[slot] = fn;
	DWORD unused = 0;
	if (!VirtualProtect(&table[slot], sizeof(void *), old, &unused))
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not restore protection for Direct3D entry %d (error %lu)\n", slot, (unsigned long)GetLastError());
		return false;
	}
	return true;
#else
	const uintptr_t addr = (uintptr_t)&table[slot];
	const uintptr_t end = addr + sizeof(void *);
	int oldProt = 0;
	if (!QueryVmaProt(addr, end, &oldProt) || !(oldProt & PROT_READ))
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not read memory protection for Direct3D entry %d\n", slot);
		return false;
	}
	if (table[slot] == fn)
		return true;
	// Writable VMAs (heap/stack/BSS test mocks) need no mprotect and must never be stripped of PROT_WRITE.
	if (oldProt & PROT_WRITE)
	{
		table[slot] = fn;
		return true;
	}
	const long pageSizeLong = sysconf(_SC_PAGESIZE);
	const uintptr_t pageSize = pageSizeLong > 0 ? (uintptr_t)pageSizeLong : (uintptr_t)4096;
	const uintptr_t pageStart = addr & ~(pageSize - 1);
	const uintptr_t pageEnd = (end + pageSize - 1) & ~(pageSize - 1);
	const size_t span = (size_t)(pageEnd - pageStart);
	if (mprotect((void *)pageStart, span, oldProt | PROT_WRITE) != 0)
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not hook Direct3D entry %d (errno %d)\n", slot, errno);
		return false;
	}
	table[slot] = fn;
	if (mprotect((void *)pageStart, span, oldProt) != 0)
	{
		fprintf(stderr, PORT_LOG_PREFIX "could not restore protection for Direct3D entry %d (errno %d)\n", slot, errno);
		return false;
	}
	return true;
#endif
}
} // namespace ce_d3d9_vtable

#endif
