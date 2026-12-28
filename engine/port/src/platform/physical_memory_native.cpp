#include "cseries/cseries.h"
#include "cache/physical_memory_map.h"
#include "cseries/cseries_errors.h"
#include "port/port_runtime.h"

#include <xtl.h>
#include <string.h>

enum
{
	k_physical_memory_base_address = 0x80061000,
	k_physical_memory_reserve_address = 0x80060000,
	k_physical_memory_reserve_margin = 0x0001C000,
	k_physical_memory_xbox_reserve_size = 0x03100000,
	k_maximum_physical_allocations = 64
};

static unsigned long g_physical_memory_reserve_size = k_physical_memory_xbox_reserve_size;
static unsigned long g_physical_memory_total_size = k_physical_memory_xbox_reserve_size - k_physical_memory_reserve_margin;

struct s_physical_memory_journal_entry
{
	memory_stage stage;
	char const *name;
	long size;
	unsigned long flags;
	char const *file;
	long line;
	void *address;
};

struct s_physical_memory_globals
{
	memory_stage current_stage;
	unsigned long low_address;
	unsigned long hi_address;
	unsigned long low_stage_address[k_memory_stage_count];
	unsigned long hi_stage_address[k_memory_stage_count];
	s_physical_memory_journal_entry journal[k_maximum_physical_allocations];
	void *reserved_base;
};

static s_physical_memory_globals physical_memory_globals;
static unsigned int g_extra_physical_memory_size = 0;
bool debug_physical_memory = false;

static DWORD sanitize_win32_protect(DWORD flProtect)
{
	DWORD clean = flProtect & ~(PAGE_WRITECOMBINE | PAGE_NOCACHE | PAGE_GUARD |
		PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
	if (flProtect & (PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) clean = PAGE_READWRITE;
	else if (flProtect & PAGE_EXECUTE_READ) clean = PAGE_READONLY;
	else if (clean == 0) clean = PAGE_READWRITE;
	return clean;
}

extern "C" LPVOID WINAPI XPhysicalAlloc(SIZE_T dwSize, ULONG_PTR ulPhysicalAddress, ULONG_PTR ulAlignment, DWORD flProtect)
{
	DWORD clean = sanitize_win32_protect(flProtect);
	if (ulPhysicalAddress != 0 && ulPhysicalAddress != MAXULONG_PTR)
	{
		void *addr = (void *)((ulPhysicalAddress | 0x80000000UL) & ~0xFFFUL);
		DWORD old_prot = 0;
		if (physical_memory_globals.reserved_base &&
			(uintptr_t)addr >= k_physical_memory_reserve_address &&
			dwSize <= g_physical_memory_reserve_size &&
			(uintptr_t)addr - k_physical_memory_reserve_address <= g_physical_memory_reserve_size - dwSize)
		{
			VirtualProtect(addr, dwSize, clean, &old_prot);
			return addr;
		}
		void *p = VirtualAlloc(addr, dwSize, MEM_RESERVE | MEM_COMMIT, clean);
		if (p) return p;
	}
	return VirtualAlloc(NULL, dwSize, MEM_RESERVE | MEM_COMMIT, clean);
}

extern "C" void WINAPI XPhysicalFree(LPVOID lpAddress)
{
	if (!lpAddress) return;
	if ((uintptr_t)lpAddress >= k_physical_memory_reserve_address &&
		(uintptr_t)lpAddress < k_physical_memory_reserve_address + g_physical_memory_reserve_size)
	{
		return;
	}
	VirtualFree(lpAddress, 0, MEM_RELEASE);
}

extern "C" void WINAPI XPhysicalProtect(LPVOID lpAddress, SIZE_T dwSize, DWORD flNewProtect)
{
	if (!lpAddress || dwSize == 0) return;
	DWORD old_prot = 0;
	DWORD clean = sanitize_win32_protect(flNewProtect);
	VirtualProtect(lpAddress, dwSize, clean, &old_prot);
}

extern "C" DWORD WINAPI XQueryMemoryProtect(LPVOID lpAddress)
{
	MEMORY_BASIC_INFORMATION mbi;
	memset(&mbi, 0, sizeof(mbi));
	if (VirtualQuery(lpAddress, &mbi, sizeof(mbi)) == 0)
	{
		return 0;
	}
	return mbi.Protect;
}

void physical_memory_initialize(void)
{
	memset(&physical_memory_globals, 0, sizeof(physical_memory_globals));

	/* Reserve & commit at the exact Xbox physical base address so raw .map tag pointers stay valid.
	 * Try larger arenas first to accommodate MCC shared.map + level.map without altering Xbox tag layouts.
	 */
	static unsigned long const k_candidate_sizes[] = {
		0x0C000000u, /* 192 MB */
		0x06000000u, /* 96 MB */
		k_physical_memory_xbox_reserve_size /* 49 MB Xbox baseline */
	};
	void *reserved = NULL;
	unsigned long chosen_size = 0;
	for (size_t i = 0; i < sizeof(k_candidate_sizes) / sizeof(k_candidate_sizes[0]); i++)
	{
		reserved = VirtualAlloc(
			(void *)k_physical_memory_reserve_address,
			k_candidate_sizes[i],
			MEM_RESERVE | MEM_COMMIT,
			PAGE_READWRITE);
		if (reserved)
		{
			chosen_size = k_candidate_sizes[i];
			break;
		}
	}

	if (!reserved)
	{
		DWORD err = GetLastError();
		port_log("FATAL: VirtualAlloc failed at 0x%08X size 0x%08X (err=%lu)",
			k_physical_memory_reserve_address, k_physical_memory_xbox_reserve_size, err);
		ExitProcess(2);
	}

	g_physical_memory_reserve_size = chosen_size;
	g_physical_memory_total_size = chosen_size - k_physical_memory_reserve_margin;

	port_log("Physical memory reserved & committed at 0x%08X (game base 0x%08X, size 0x%08X)",
		(unsigned)reserved, k_physical_memory_base_address, g_physical_memory_total_size);

	physical_memory_globals.reserved_base = reserved;
	physical_memory_globals.current_stage = _memory_stage_initial;
	physical_memory_globals.low_address = k_physical_memory_base_address;
	physical_memory_globals.hi_address = k_physical_memory_base_address + g_physical_memory_total_size;
	physical_memory_globals.low_stage_address[_memory_stage_initial] = physical_memory_globals.low_address;
	physical_memory_globals.hi_stage_address[_memory_stage_initial] = physical_memory_globals.hi_address;

	XPhysicalProtect((void *)k_physical_memory_base_address, g_physical_memory_total_size, PAGE_READONLY);
}

void physical_memory_dispose(void)
{
	void *reserved = physical_memory_globals.reserved_base;
	memset(&physical_memory_globals, 0, sizeof(physical_memory_globals));
	if (reserved)
	{
		VirtualFree(reserved, 0, MEM_RELEASE);
	}
}

void physical_memory_stage_push(memory_stage stage)
{
	memory_stage cur = physical_memory_globals.current_stage;
	if (stage < 0 || stage >= k_memory_stage_count || cur < 0 || cur >= k_memory_stage_count) return;
	physical_memory_globals.low_stage_address[stage] = physical_memory_globals.low_stage_address[cur];
	physical_memory_globals.hi_stage_address[stage] = physical_memory_globals.hi_stage_address[cur];
	physical_memory_globals.current_stage = stage;
}

void physical_memory_stage_pop(memory_stage stage)
{
	if (stage <= _memory_stage_initial || stage >= k_memory_stage_count) return;
	if (physical_memory_globals.current_stage <= _memory_stage_initial) return;
	for (long i = 0; i < k_maximum_physical_allocations; i++)
	{
		if (physical_memory_globals.journal[i].address != NULL &&
			physical_memory_globals.journal[i].stage == stage)
		{
			port_log("Warning: physical memory leak on stage pop: %s (%ld bytes)",
				physical_memory_globals.journal[i].name ? physical_memory_globals.journal[i].name : "?",
				physical_memory_globals.journal[i].size);
		}
	}
	physical_memory_globals.current_stage = (memory_stage)(stage - 1);
	unsigned long start_addr = physical_memory_globals.low_stage_address[physical_memory_globals.current_stage];
	unsigned long end_addr = physical_memory_globals.hi_stage_address[physical_memory_globals.current_stage];
	if (end_addr > start_addr)
	{
		XPhysicalProtect((void *)start_addr, end_addr - start_addr, PAGE_READONLY);
	}
}

s_physical_memory_journal_entry *physical_memory_get_free_journal_entry(void)
{
	for (long i = 0; i < k_maximum_physical_allocations; i++)
	{
		if (physical_memory_globals.journal[i].address == NULL)
		{
			return &physical_memory_globals.journal[i];
		}
	}
	return NULL;
}

s_physical_memory_journal_entry *physical_memory_get_journal_entry(void *ptr)
{
	for (long i = 0; i < k_maximum_physical_allocations; i++)
	{
		if (physical_memory_globals.journal[i].address == ptr)
		{
			return &physical_memory_globals.journal[i];
		}
	}
	return NULL;
}

void physical_memory_free_journal_entry(s_physical_memory_journal_entry *entry)
{
	if (entry)
	{
		memset(entry, 0, sizeof(*entry));
	}
}

s_physical_memory_journal_entry *physical_memory_get_next_journal_entry(memory_stage stage, s_physical_memory_journal_entry const *prev)
{
	long start = prev ? (long)(prev - physical_memory_globals.journal) + 1 : 0;
	for (long i = start; i < k_maximum_physical_allocations; i++)
	{
		if (physical_memory_globals.journal[i].address != NULL &&
			physical_memory_globals.journal[i].stage == stage)
		{
			return &physical_memory_globals.journal[i];
		}
	}
	return NULL;
}

void *_physical_memory_malloc(memory_stage stage, char const *name, long size, unsigned long flags, char const *file, long line)
{
	if (size <= 0) return NULL;
	memory_stage current_stage = physical_memory_globals.current_stage;
	long rounded_size = physical_memory_round_up_allocation_size(size);
	if (rounded_size <= 0) return NULL;
	unsigned long low = physical_memory_globals.low_stage_address[current_stage];
	unsigned long hi = physical_memory_globals.hi_stage_address[current_stage];
	unsigned long addr = 0;

	if (hi < low || (unsigned long)rounded_size > hi - low)
	{
		port_log("ERROR: _physical_memory_malloc('%s', %ld) out of memory! (remaining=%ld)",
			name ? name : "?", size, physical_memory_get_remaining());
		return NULL;
	}

	if (TEST_BIT(flags, _physical_memory_fixed_address_bit))
	{
		addr = low;
		physical_memory_globals.low_stage_address[current_stage] = low + (unsigned long)rounded_size;
	}
	else
	{
		addr = hi - (unsigned long)rounded_size;
		physical_memory_globals.hi_stage_address[current_stage] = addr;
	}

	if (!addr)
	{
		port_log("ERROR: _physical_memory_malloc('%s', %ld) out of memory! (remaining=%ld)",
			name ? name : "?", size, physical_memory_get_remaining());
		return NULL;
	}

	void *result = (void *)addr;
	XPhysicalProtect(result, (SIZE_T)rounded_size, PAGE_READWRITE);

	s_physical_memory_journal_entry *entry = physical_memory_get_free_journal_entry();
	if (entry)
	{
		entry->stage = stage;
		entry->name = name;
		entry->size = size;
		entry->flags = flags;
		entry->file = file;
		entry->line = line;
		entry->address = result;
	}

	if (debug_physical_memory || TEST_BIT(flags, _physical_memory_fixed_address_bit))
	{
		port_log("phys_malloc '%s' %ld bytes%s @ 0x%08X (rem=%ld)",
			name ? name : "?", size,
			TEST_BIT(flags, _physical_memory_fixed_address_bit) ? " (fixed)" : "",
			(unsigned)result, physical_memory_get_remaining());
	}

	return result;
}

void physical_memory_free(void *base_address)
{
	if (!base_address) return;
	s_physical_memory_journal_entry *entry = physical_memory_get_journal_entry(base_address);
	if (entry)
	{
		XPhysicalProtect(entry->address, (SIZE_T)physical_memory_round_up_allocation_size(entry->size), PAGE_READONLY);
		physical_memory_free_journal_entry(entry);
	}
}

void *physical_memory_map_physical_address(unsigned long physical_address)
{
	return (void *)(physical_address | 0x80000000UL);
}

long physical_memory_get_remaining(void)
{
	memory_stage cur = physical_memory_globals.current_stage;
	return (long)(physical_memory_globals.hi_stage_address[cur] - physical_memory_globals.low_stage_address[cur]);
}

bool physical_memory_range_writable(void *base, long length)
{
	if (!base || length <= 0 || (unsigned long)length > g_physical_memory_total_size)
	{
		return false;
	}
	unsigned long base_addr = (unsigned long)(uintptr_t)base;
	if (base_addr < k_physical_memory_base_address ||
		base_addr - k_physical_memory_base_address > g_physical_memory_total_size - (unsigned long)length)
	{
		return false;
	}
	/* Include the final page of an unaligned range before rounding up. */
	unsigned long page_mask = (unsigned long)(k_physical_memory_page_size - 1);
	unsigned long aligned_base = base_addr & ~page_mask;
	unsigned long span = (unsigned long)length + (base_addr & page_mask);
	long rounded = physical_memory_round_up_allocation_size((long)span);
	for (long off = 0; off < rounded; off += k_physical_memory_page_size)
	{
		DWORD prot = XQueryMemoryProtect((byte *)(uintptr_t)aligned_base + off);
		if (!(prot & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)))
		{
			return false;
		}
	}
	return true;
}

unsigned int get_extra_physical_memory_size(void)
{
	return g_extra_physical_memory_size;
}

long physical_memory_get_minidump_count(void)
{
	long count = 0;
	for (long i = 0; i < k_maximum_physical_allocations; i++)
	{
		if (physical_memory_globals.journal[i].address != NULL &&
			TEST_BIT(physical_memory_globals.journal[i].flags, _physical_memory_minidump_bit))
		{
			count++;
		}
	}
	return count;
}

void *physical_memory_get_minidump_block(long desired_index, unsigned long *size)
{
	long count = 0;
	for (long i = 0; i < k_maximum_physical_allocations; i++)
	{
		if (physical_memory_globals.journal[i].address != NULL &&
			TEST_BIT(physical_memory_globals.journal[i].flags, _physical_memory_minidump_bit))
		{
			if (count == desired_index)
			{
				if (size) *size = (unsigned long)physical_memory_globals.journal[i].size;
				return physical_memory_globals.journal[i].address;
			}
			count++;
		}
	}
	if (size) *size = 0;
	return NULL;
}
