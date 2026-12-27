#include "cseries/cseries.h"
#include "memory/rockall_heap.h"

#include <xtl.h>
#include <malloc.h>
#include <string.h>
#include <stdint.h>

/* Clean-room allocator replacing Microsoft Rockall heap.
 * Supports both heap-backed (capped) and fixed-buffer arenas with exact size tracking.
 */

struct s_fixed_block
{
	size_t size;       /* usable bytes after header */
	bool used;
	s_fixed_block *next;
	s_fixed_block *prev;
};

struct s_native_heap_header
{
	DWORD magic;
	size_t size;
	size_t alignment_offset;
};

static DWORD const k_heap_magic = 0x524F434BUL; /* 'ROCK' */

class ROCKALL_FRONT_END
{
public:
	CRITICAL_SECTION cs;
	bool is_fixed;
	BYTE *arena_base;
	size_t arena_size;
	s_fixed_block *first_block;
	long max_bytes;
	long allocated_bytes;
	long *tracker;

	ROCKALL_FRONT_END()
	{
		InitializeCriticalSection(&cs);
		is_fixed = false;
		arena_base = NULL;
		arena_size = 0;
		first_block = NULL;
		max_bytes = 0;
		allocated_bytes = 0;
		tracker = NULL;
	}

	~ROCKALL_FRONT_END()
	{
		DeleteCriticalSection(&cs);
	}

	void init_fixed(void *start, long size, long *page_tracker)
	{
		is_fixed = true;
		arena_base = (BYTE *)start;
		arena_size = (size_t)size;
		tracker = page_tracker;
		if (tracker) *tracker = 0;

		if (arena_size > sizeof(s_fixed_block))
		{
			first_block = (s_fixed_block *)arena_base;
			first_block->size = arena_size - sizeof(s_fixed_block);
			first_block->used = false;
			first_block->next = NULL;
			first_block->prev = NULL;
		}
	}

	void init_capped(long max_size, long *byte_tracker)
	{
		is_fixed = false;
		max_bytes = max_size;
		tracker = byte_tracker;
		if (tracker) *tracker = 0;
	}

	void *alloc_fixed(size_t size, size_t alignment)
	{
		if (size == 0) size = 1;
		if (alignment < 8) alignment = 8;
		size = (size + 7) & ~7;

		EnterCriticalSection(&cs);
		for (s_fixed_block *blk = first_block; blk != NULL; blk = blk->next)
		{
			if (blk->used) continue;
			uintptr_t data_start = (uintptr_t)blk + sizeof(s_fixed_block);
			uintptr_t aligned = (data_start + alignment - 1) & ~(alignment - 1);
			size_t pad = (size_t)(aligned - data_start);
			if (blk->size < pad + size) continue;

			/* Keep block simple: if pad == 0 or small, allocate from start; otherwise check room for header. */
			if (pad == 0)
			{
				if (blk->size >= size + sizeof(s_fixed_block) + 16)
				{
					s_fixed_block *tail = (s_fixed_block *)(data_start + size);
					tail->size = blk->size - size - sizeof(s_fixed_block);
					tail->used = false;
					tail->next = blk->next;
					tail->prev = blk;
					if (blk->next) blk->next->prev = tail;
					blk->next = tail;
					blk->size = size;
				}
				blk->used = true;
				allocated_bytes += (long)blk->size;
				if (tracker) *tracker = (allocated_bytes + 4095) / 4096;
				LeaveCriticalSection(&cs);
				return (void *)data_start;
			}
		}
		LeaveCriticalSection(&cs);
		return NULL;
	}

	s_fixed_block *find_fixed_block(void *ptr)
	{
		if (!ptr) return NULL;
		uintptr_t p = (uintptr_t)ptr;
		if (p < (uintptr_t)arena_base + sizeof(s_fixed_block) || p >= (uintptr_t)arena_base + arena_size)
		{
			return NULL;
		}
		s_fixed_block *blk = (s_fixed_block *)(p - sizeof(s_fixed_block));
		return blk->used ? blk : NULL;
	}

	void free_fixed(void *ptr)
	{
		if (!ptr) return;
		EnterCriticalSection(&cs);
		s_fixed_block *blk = find_fixed_block(ptr);
		if (blk)
		{
			blk->used = false;
			allocated_bytes -= (long)blk->size;
			if (allocated_bytes < 0) allocated_bytes = 0;

			/* Coalesce with next */
			if (blk->next && !blk->next->used)
			{
				s_fixed_block *n = blk->next;
				blk->size += sizeof(s_fixed_block) + n->size;
				blk->next = n->next;
				if (n->next) n->next->prev = blk;
			}
			/* Coalesce with prev */
			if (blk->prev && !blk->prev->used)
			{
				s_fixed_block *p = blk->prev;
				p->size += sizeof(s_fixed_block) + blk->size;
				p->next = blk->next;
				if (blk->next) blk->next->prev = p;
			}
			if (tracker) *tracker = (allocated_bytes + 4095) / 4096;
		}
		LeaveCriticalSection(&cs);
	}
};

static s_native_heap_header *header_from_ptr(void *p)
{
	if (!p) return NULL;
	return (s_native_heap_header *)((BYTE *)p - sizeof(s_native_heap_header));
}

c_rockall_heap::c_rockall_heap(ROCKALL_FRONT_END *fe, bool is_debug_heap) :
	m_rockall_front_end(fe),
	m_extant_allocation_count(0),
	m_is_debug_heap(is_debug_heap)
{
}

c_rockall_heap::~c_rockall_heap()
{
	delete m_rockall_front_end;
	m_rockall_front_end = NULL;
}

bool c_rockall_heap::can_use_default_allocation(long alignment_bits) const
{
	return alignment_bits <= 3;
}

long c_rockall_heap::align_allocation_size(long size, long alignment_bits) const
{
	long mask = (1 << alignment_bits) - 1;
	return (size + mask) & ~mask;
}

void *c_rockall_heap::allocate(long size)
{
	return allocate_aligned(size, 3);
}

void *c_rockall_heap::allocate_aligned(long size, long alignment_bits)
{
	if (!m_rockall_front_end || size <= 0) return NULL;
	size_t alignment = (size_t)1 << (alignment_bits < 0 ? 0 : alignment_bits);

	if (m_rockall_front_end->is_fixed)
	{
		void *p = m_rockall_front_end->alloc_fixed((size_t)size, alignment);
		if (p) InterlockedIncrement(&m_extant_allocation_count);
		return p;
	}

	EnterCriticalSection(&m_rockall_front_end->cs);
	if (m_rockall_front_end->max_bytes > 0 &&
		m_rockall_front_end->allocated_bytes + size > m_rockall_front_end->max_bytes)
	{
		LeaveCriticalSection(&m_rockall_front_end->cs);
		return NULL;
	}

	if (alignment < 8) alignment = 8;
	size_t total = (size_t)size + sizeof(s_native_heap_header) + alignment;
	BYTE *raw = (BYTE *)malloc(total);
	if (!raw)
	{
		LeaveCriticalSection(&m_rockall_front_end->cs);
		return NULL;
	}

	uintptr_t start = (uintptr_t)raw + sizeof(s_native_heap_header);
	uintptr_t aligned = (start + alignment - 1) & ~(alignment - 1);
	s_native_heap_header *hdr = (s_native_heap_header *)(aligned - sizeof(s_native_heap_header));
	hdr->magic = k_heap_magic;
	hdr->size = (size_t)size;
	hdr->alignment_offset = (size_t)((uintptr_t)hdr - (uintptr_t)raw);

	m_rockall_front_end->allocated_bytes += size;
	if (m_rockall_front_end->tracker)
	{
		*m_rockall_front_end->tracker = m_rockall_front_end->allocated_bytes;
	}
	LeaveCriticalSection(&m_rockall_front_end->cs);
	InterlockedIncrement(&m_extant_allocation_count);
	return (void *)aligned;
}

void c_rockall_heap::deallocate(void *pointer)
{
	deallocate_aligned(pointer, 3);
}

void c_rockall_heap::deallocate_aligned(void *pointer, long)
{
	if (!m_rockall_front_end || !pointer) return;

	if (m_rockall_front_end->is_fixed)
	{
		m_rockall_front_end->free_fixed(pointer);
		InterlockedDecrement(&m_extant_allocation_count);
		return;
	}

	s_native_heap_header *hdr = header_from_ptr(pointer);
	if (hdr->magic != k_heap_magic) return;
	EnterCriticalSection(&m_rockall_front_end->cs);
	m_rockall_front_end->allocated_bytes -= (long)hdr->size;
	if (m_rockall_front_end->allocated_bytes < 0) m_rockall_front_end->allocated_bytes = 0;
	if (m_rockall_front_end->tracker)
	{
		*m_rockall_front_end->tracker = m_rockall_front_end->allocated_bytes;
	}
	BYTE *raw = (BYTE *)hdr - hdr->alignment_offset;
	hdr->magic = 0;
	free(raw);
	LeaveCriticalSection(&m_rockall_front_end->cs);
	InterlockedDecrement(&m_extant_allocation_count);
}

void *c_rockall_heap::reallocate(void *pointer, long new_size)
{
	return reallocate_aligned(pointer, new_size, 3);
}

void *c_rockall_heap::reallocate_aligned(void *pointer, long size, long alignment_bits)
{
	if (!pointer) return allocate_aligned(size, alignment_bits);
	if (size <= 0)
	{
		deallocate_aligned(pointer, alignment_bits);
		return NULL;
	}
	long old_size = get_allocation_size(pointer);
	void *next = allocate_aligned(size, alignment_bits);
	if (!next) return NULL;
	size_t copy_n = (size_t)(old_size < size ? old_size : size);
	if (copy_n > 0) memcpy(next, pointer, copy_n);
	deallocate_aligned(pointer, alignment_bits);
	return next;
}

bool c_rockall_heap::verify_pointer(void *pointer)
{
	if (!m_rockall_front_end || !pointer) return false;
	if (m_rockall_front_end->is_fixed)
	{
		return m_rockall_front_end->find_fixed_block(pointer) != NULL;
	}
	return header_from_ptr(pointer)->magic == k_heap_magic;
}

bool c_rockall_heap::verify_pointer_aligned(void *pointer)
{
	return verify_pointer(pointer);
}

long c_rockall_heap::get_allocation_size(void *pointer)
{
	if (!m_rockall_front_end || !pointer) return 0;
	if (m_rockall_front_end->is_fixed)
	{
		s_fixed_block *blk = m_rockall_front_end->find_fixed_block(pointer);
		return blk ? (long)blk->size : 0;
	}
	s_native_heap_header *hdr = header_from_ptr(pointer);
	return (hdr->magic == k_heap_magic) ? (long)hdr->size : 0;
}

static __declspec(thread) ROCKALL_FRONT_END *s_last_fe = NULL;

static ROCKALL_FRONT_END *make_capped_fe(long max_size)
{
	ROCKALL_FRONT_END *fe = new ROCKALL_FRONT_END();
	fe->init_capped(max_size, NULL);
	s_last_fe = fe;
	return fe;
}

static ROCKALL_FRONT_END *make_fixed_fe(void *start_address, long size)
{
	ROCKALL_FRONT_END *fe = new ROCKALL_FRONT_END();
	fe->init_fixed(start_address, size, NULL);
	s_last_fe = fe;
	return fe;
}

c_capped_rockall_heap::c_capped_rockall_heap(long maximum_allocated_size, bool) :
	c_rockall_heap(make_capped_fe(maximum_allocated_size), false),
	m_allocated_size_tracker(0)
{
	s_last_fe->tracker = &m_allocated_size_tracker;
}

long c_capped_rockall_heap::get_backend_allocation_size() const
{
	return m_allocated_size_tracker;
}

c_fixed_memory_rockall_heap::c_fixed_memory_rockall_heap(void *start_address, long size, bool) :
	c_rockall_heap(make_fixed_fe(start_address, size), false),
	m_allocated_page_count_tracker(0)
{
	s_last_fe->tracker = &m_allocated_page_count_tracker;
}

long c_fixed_memory_rockall_heap::get_backend_allocation_size() const
{
	return m_allocated_page_count_tracker;
}
