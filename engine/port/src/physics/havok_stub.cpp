#include "cseries/cseries.h"
#include "physics/havok_memory_interface.h"
#include "bitmaps/bitmaps.h"
#include "cache/cache_files.h"
#include "game/game_time.h"
#include "models/model_definitions.h"
#include "models/models.h"
#include "objects/object_definitions.h"
#include "objects/objects.h"
#include "objects/scenery_definitions.h"
#include "physics/collision_bsp_physics_definitions.h"
#include "physics/collisions.h"
#include "physics/havok.h"
#include "physics/havok_component.h"
#include "physics/havok_memory.h"
#include "physics/havok_memory_pool.h"
#include "physics/havok_runtime_pool.h"
#include "physics/havok_shapes.h"
#include "physics/havok_utilities.h"
#include "physics/physics_model_definitions.h"
#include "physics/physics_models.h"
#include "port/port_runtime.h"
#include "rasterizer/rasterizer_vertex_buffers.h"
#include "structures/structure_bsp_definitions.h"
#include "structures/structures.h"
#include "tag_files/tag_group_tags.h"
#include "tag_files/tag_groups.h"

#include "havok_mopp_vm.h"
#include "havok_native_bridge.h"

#include <hkcollide2/algorithms/mopp/machine/hkMoppMachine.h>
#include <hkcollide2/shape/hkCdBody.h>
#include <hkcollide2/shape/mopp/hkMoppBvTreeShape.h>
#include <hkmath2/basetypes/hkAabb.h>

#include <float.h>
#include <malloc.h>
#include <new>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <xmmintrin.h>
#include <xtl.h>

/* Verify exact Xbox 32-bit guest ABI & binary struct sizes required for retail .map loading. */
static_assert(sizeof(void *) == 4, "OpenH2 Win32 native guest ABI requires 32-bit pointers");
static_assert(sizeof(D3DVertexBuffer) == 12, "D3DVertexBuffer size mismatch");
static_assert(sizeof(rasterizer_vertex_buffer) == 32, "rasterizer_vertex_buffer size mismatch");
static_assert(sizeof(D3DBaseTexture) == 20, "D3DBaseTexture size mismatch");
static_assert(sizeof(D3DPIXELSHADERDEF) == 240, "D3DPIXELSHADERDEF size mismatch");
static_assert(sizeof(s_cache_file_header) == 2048, "s_cache_file_header size mismatch");
static_assert(sizeof(cache_file_tags_header) == 32, "cache_file_tags_header size mismatch");
static_assert(offsetof(s_cache_file_header, tags_offset) == 16, "s_cache_file_header::tags_offset mismatch");
static_assert(offsetof(s_cache_file_header, tags_header_size) == 20, "s_cache_file_header::tags_header_size mismatch");
static_assert(offsetof(s_cache_file_header, tag_data_size) == 24, "s_cache_file_header::tag_data_size mismatch");
static_assert(offsetof(s_cache_file_header, total_tags_size) == 28, "s_cache_file_header::total_tags_size mismatch");
static_assert(offsetof(s_cache_file_header, footer_signature) == 2044, "s_cache_file_header::footer_signature mismatch");

/* ---------- constants & native Havok state */

namespace {

static int const k_mopp_object_table_cap = 2000;
static int const k_collision_damage_disabled_ticks = 3;
static long const k_environment_body_user_data = 1;
static real const k_havok_max_mass_scale = 16.0f; /* matches sep27 havok_utilities.cpp */
static hkShapeKey const k_invalid_shape_key = 0xFFFFFFFFu;

static hkMoppCode s_stub_mopp_code;
static bool g_havok_gc_locked = false;
static long g_last_rigid_body_added_tick = NONE;
static hkRigidBody const *g_havok_environment_rigid_body = NULL;

static long g_mopp_object_indexes[k_mopp_object_table_cap];
static bool g_mopp_object_table_initialized = false;

static std::vector<hkEntity *> g_havok_entities;
static std::vector<hkPhantom *> g_havok_phantoms;
static std::vector<hkConstraint *> g_havok_constraints;

static int g_fpu_nest_depth = 0;
static unsigned int g_saved_x87_cw = 0;
static unsigned int g_saved_mxcsr = 0;

static LARGE_INTEGER g_profile_freq = { 0 };
static LARGE_INTEGER g_profile_start_qpc = { 0 };
static bool g_profile_active = false;
static double g_profile_last_us = 0.0;
static double g_profile_peak_us = 0.0;
static uint64_t g_profile_samples = 0;

static void ensure_mopp_table_initialized()
{
	if (!g_mopp_object_table_initialized)
	{
		for (int i = 0; i < k_mopp_object_table_cap; ++i)
		{
			g_mopp_object_indexes[i] = NONE;
		}
		g_mopp_object_table_initialized = true;
	}
}

static void clear_mopp_object_table()
{
	for (int i = 0; i < k_mopp_object_table_cap; ++i)
	{
		g_mopp_object_indexes[i] = NONE;
	}
	g_mopp_object_table_initialized = true;
}

template <typename T>
static void registry_add_unique(std::vector<T *> &vec, T *item)
{
	if (!item) return;
	for (size_t i = 0; i < vec.size(); ++i)
	{
		if (vec[i] == item) return;
	}
	vec.push_back(item);
}

template <typename T>
static void registry_remove(std::vector<T *> &vec, T *item)
{
	if (!item) return;
	for (size_t i = 0; i < vec.size(); ++i)
	{
		if (vec[i] == item)
		{
			vec[i] = vec.back();
			vec.pop_back();
			return;
		}
	}
}

/* ---------- clean-room paged bucket runtime pool */

class c_native_havok_runtime_pool : public hkMemory
{
public:
	enum
	{
		k_bucket_count = 16,
		k_page_count = 118,
		k_page_size = 8192,
		k_max_small_block = 512,
		k_max_large_block = 8192,
		k_stack_size = 16384
	};

	struct s_free_node
	{
		s_free_node *next;
	};

	struct s_alloc_header
	{
		uint32_t magic;
		int32_t total_size;
		int32_t align_offset;
		int32_t bucket_index;
	};

	static uint32_t const k_header_magic = 0x4832504Cu; /* 'H2PL' */

	c_native_havok_runtime_pool() :
		m_pages_used(0),
		m_page_cursor(0),
		m_bytes_in_use(0),
		m_peak_bytes_in_use(0),
		m_os_bytes_in_use(0)
	{
		static int const k_sizes[k_bucket_count] = {
			8, 16, 32, 48, 64, 96, 128, 160,
			192, 256, 320, 512, 1024, 2048, 4096, 8192
		};
		for (int i = 0; i < k_bucket_count; ++i)
		{
			m_bucket_sizes[i] = k_sizes[i];
			m_free_lists[i] = NULL;
			m_bucket_total[i] = 0;
			m_bucket_in_use[i] = 0;
		}
		memset(m_stack_buffer, 0, sizeof(m_stack_buffer));
		setStackArea(m_stack_buffer, k_stack_size);
	}

	virtual ~c_native_havok_runtime_pool()
	{
		setStackArea(NULL, 0);
	}

	int size_to_bucket(int nbytes) const
	{
		for (int i = 0; i < k_bucket_count; ++i)
		{
			if (nbytes <= m_bucket_sizes[i]) return i;
		}
		return -1;
	}

	virtual void *allocate(int nbytes, HK_MEMORY_CLASS cl)
	{
		if (nbytes < 0 || nbytes > (256 * 1024 * 1024) - static_cast<int>(sizeof(s_alloc_header))) return NULL;
		int req = nbytes + static_cast<int>(sizeof(s_alloc_header));
		s_alloc_header *hdr = static_cast<s_alloc_header *>(allocateChunk(req, cl));
		if (!hdr) return NULL;
		hdr->magic = k_header_magic;
		hdr->total_size = req;
		hdr->align_offset = static_cast<int>(sizeof(s_alloc_header));
		hdr->bucket_index = size_to_bucket(req);
		return hdr + 1;
	}

	virtual void deallocate(void *ptr)
	{
		if (!ptr) return;
		s_alloc_header *hdr = static_cast<s_alloc_header *>(ptr) - 1;
		if (hdr->magic != k_header_magic)
		{
			return;
		}
		int total = hdr->total_size;
		hdr->magic = 0xDEADBEEFu;
		deallocateChunk(hdr, total, HK_MEMORY_CLASS_UNKNOWN);
	}

	virtual void *alignedAllocate(int alignment, int nbytes, HK_MEMORY_CLASS cl)
	{
		if (nbytes < 0) return NULL;
		if (alignment < 1) alignment = 1;
		if (alignment > 16) alignment = 16;
		if (nbytes > (256 * 1024 * 1024) - alignment - static_cast<int>(sizeof(s_alloc_header))) return NULL;
		int req = nbytes + alignment + static_cast<int>(sizeof(s_alloc_header));
		uint8_t *raw = static_cast<uint8_t *>(allocateChunk(req, cl));
		if (!raw) return NULL;
		uintptr_t start = reinterpret_cast<uintptr_t>(raw + sizeof(s_alloc_header));
		uintptr_t mask = static_cast<uintptr_t>(alignment - 1);
		uintptr_t aligned = (start + mask) & ~mask;
		s_alloc_header *hdr = reinterpret_cast<s_alloc_header *>(aligned) - 1;
		hdr->magic = k_header_magic;
		hdr->total_size = req;
		hdr->align_offset = static_cast<int>(aligned - reinterpret_cast<uintptr_t>(raw));
		hdr->bucket_index = size_to_bucket(req);
		return reinterpret_cast<void *>(aligned);
	}

	virtual void alignedDeallocate(void *ptr)
	{
		if (!ptr) return;
		s_alloc_header *hdr = static_cast<s_alloc_header *>(ptr) - 1;
		if (hdr->magic != k_header_magic)
		{
			return;
		}
		uint8_t *raw = reinterpret_cast<uint8_t *>(ptr) - hdr->align_offset;
		int total = hdr->total_size;
		hdr->magic = 0xDEADBEEFu;
		deallocateChunk(raw, total, HK_MEMORY_CLASS_UNKNOWN);
	}

	virtual void *allocateChunk(int nbytes, HK_MEMORY_CLASS)
	{
		if (nbytes <= 0) nbytes = 8;
		int bucket = size_to_bucket(nbytes);
		if (bucket >= 0)
		{
			int bsize = m_bucket_sizes[bucket];
			s_free_node *node = m_free_lists[bucket];
			if (node)
			{
				m_free_lists[bucket] = node->next;
				m_bucket_in_use[bucket]++;
				m_bytes_in_use += bsize;
				if (m_bytes_in_use > m_peak_bytes_in_use) m_peak_bytes_in_use = m_bytes_in_use;
				return node;
			}
			if (m_pages_used == 0 || (k_page_size - m_page_cursor) < bsize)
			{
				if (m_pages_used >= k_page_count)
				{
					/* Fall back to OS heap if fixed pages saturate */
					void *os_ptr = _aligned_malloc(static_cast<size_t>(bsize), 16);
					if (os_ptr)
					{
						m_os_bytes_in_use += bsize;
						m_bytes_in_use += bsize;
						if (m_bytes_in_use > m_peak_bytes_in_use) m_peak_bytes_in_use = m_bytes_in_use;
					}
					return os_ptr;
				}
				m_pages_used++;
				m_page_cursor = 0;
			}
			uint8_t *page = m_pages[m_pages_used - 1];
			void *out = page + m_page_cursor;
			m_page_cursor += bsize;
			m_bucket_total[bucket]++;
			m_bucket_in_use[bucket]++;
			m_bytes_in_use += bsize;
			if (m_bytes_in_use > m_peak_bytes_in_use) m_peak_bytes_in_use = m_bytes_in_use;
			return out;
		}

		void *os_ptr = _aligned_malloc(static_cast<size_t>(nbytes), 16);
		if (os_ptr)
		{
			m_os_bytes_in_use += nbytes;
			m_bytes_in_use += nbytes;
			if (m_bytes_in_use > m_peak_bytes_in_use) m_peak_bytes_in_use = m_bytes_in_use;
		}
		return os_ptr;
	}

	virtual void deallocateChunk(void *ptr, int nbytes, HK_MEMORY_CLASS)
	{
		if (!ptr) return;
		if (contains_address(ptr))
		{
			int bucket = size_to_bucket(nbytes > 0 ? nbytes : 8);
			if (bucket >= 0)
			{
				int bsize = m_bucket_sizes[bucket];
				s_free_node *node = static_cast<s_free_node *>(ptr);
				node->next = m_free_lists[bucket];
				m_free_lists[bucket] = node;
				if (m_bucket_in_use[bucket] > 0) m_bucket_in_use[bucket]--;
				if (m_bytes_in_use >= bsize) m_bytes_in_use -= bsize;
				else m_bytes_in_use = 0;
			}
			return;
		}
		if (nbytes > 0)
		{
			if (m_os_bytes_in_use >= nbytes) m_os_bytes_in_use -= nbytes;
			else m_os_bytes_in_use = 0;
			if (m_bytes_in_use >= nbytes) m_bytes_in_use -= nbytes;
			else m_bytes_in_use = 0;
		}
		_aligned_free(ptr);
	}

	virtual void printStatistics(hkOstream *)
	{
		port_log("havok pool: pages=%d/%d bytes_in_use=%d peak=%d os_bytes=%d",
			m_pages_used, k_page_count, m_bytes_in_use, m_peak_bytes_in_use, m_os_bytes_in_use);
	}

	virtual void getStatSynopsis(hkMemoryStatistics *in)
	{
		if (!in) return;
		in->m_allocated = m_pages_used * k_page_size + m_os_bytes_in_use;
		in->m_inUse = m_bytes_in_use;
		in->m_peakInUse = m_peak_bytes_in_use;
	}

	bool contains_address(void const *ptr) const
	{
		if (!ptr) return false;
		uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
		uintptr_t base = reinterpret_cast<uintptr_t>(m_pages);
		uintptr_t end = base + sizeof(m_pages);
		return addr >= base && addr < end;
	}

	void fill_usage(s_runtime_pool_memory_usage *out) const
	{
		if (!out) return;
		out->runtime_memory = static_cast<long>((sizeof(c_native_havok_runtime_pool) + 15) & ~15);
		out->total_pages = k_page_count;
		out->pages_in_use = m_pages_used;
		out->page_size = k_page_size;
		out->current_page_free_bytes = (m_pages_used > 0) ? (k_page_size - m_page_cursor) : k_page_size;
		out->memory_usage_fraction = static_cast<real>(m_bytes_in_use) / static_cast<real>(k_page_count * k_page_size);
		out->bucket_count = k_bucket_count;
		out->debug_memory_size = 0;
		for (int i = 0; i < k_bucket_count; ++i)
		{
			out->buckets[i].bucket_size = m_bucket_sizes[i];
			out->buckets[i].expected_elements = 0;
			out->buckets[i].total_elements = m_bucket_total[i];
			out->buckets[i].elements_in_use = m_bucket_in_use[i];
		}
	}

	e_havok_memory_condition_type condition_type() const
	{
		real page_frac = static_cast<real>(m_pages_used) / static_cast<real>(k_page_count);
		if (page_frac >= 0.80f) return _havok_memory_condition_type_red;
		real used_frac = static_cast<real>(m_bytes_in_use) / static_cast<real>(k_page_count * k_page_size);
		if (used_frac >= 0.85f) return _havok_memory_condition_type_red;
		if (used_frac >= 0.75f) return _havok_memory_condition_type_orange;
		if (used_frac >= 0.65f) return _havok_memory_condition_type_yellow;
		return _havok_memory_condition_type_green;
	}

private:
	alignas(16) uint8_t m_stack_buffer[k_stack_size];
	alignas(16) uint8_t m_pages[k_page_count][k_page_size];
	int m_bucket_sizes[k_bucket_count];
	s_free_node *m_free_lists[k_bucket_count];
	long m_bucket_total[k_bucket_count];
	long m_bucket_in_use[k_bucket_count];
	int m_pages_used;
	int m_page_cursor;
	int m_bytes_in_use;
	int m_peak_bytes_in_use;
	int m_os_bytes_in_use;
};

static c_native_havok_runtime_pool *g_active_runtime_pool = NULL;

static void fill_mopp_view(hkMoppCode const *code, oh2_mopp_code_view *view)
{
	view->offset_and_scale = { 0.0f, 0.0f, 0.0f, 0.0f };
	view->bytes = NULL;
	view->byte_count = 0;
	if (!code) return;
	int data_size = code->getDataSize();
	hkUint8 const *data = code->getData();
	if (!data || data_size <= 0) return;
	view->offset_and_scale.x = code->m_info.m_offset(0);
	view->offset_and_scale.y = code->m_info.m_offset(1);
	view->offset_and_scale.z = code->m_info.m_offset(2);
	view->offset_and_scale.w = code->m_info.m_offset(3);
	view->bytes = data;
	view->byte_count = data_size;
}

static void run_mopp_planes_wrapper(
	hkMoppCode const *code,
	hkMoppPlanesQueryInput const &input,
	bool optimized_ranges,
	hkArray<hkShapeKey> *partialHits,
	hkArray<hkShapeKey> *hits)
{
	/* Havok 2.x appends hits across multi-volume portal loops; callers clear before looping. */
	if (!code || !input.m_planes || input.m_numPlanes <= 0) return;

	oh2_mopp_code_view view;
	fill_mopp_view(code, &view);
	if (!view.bytes || view.byte_count <= 0) return;

	oh2_mopp_vec4 planes[32];
	int np = (input.m_numPlanes < 32) ? input.m_numPlanes : 32;
	for (int i = 0; i < np; ++i)
	{
		planes[i].x = input.m_planes[i](0);
		planes[i].y = input.m_planes[i](1);
		planes[i].z = input.m_planes[i](2);
		planes[i].w = input.m_planes[i](3);
	}

	int p_start = partialHits ? partialHits->m_size : 0;
	int p_cap = partialHits ? partialHits->getCapacity() : 0;
	int p_rem = (p_cap > p_start) ? (p_cap - p_start) : 0;
	hkShapeKey *p_dst = (partialHits && partialHits->m_data && p_rem > 0) ? (partialHits->m_data + p_start) : NULL;

	int h_start = hits ? hits->m_size : 0;
	int h_cap = hits ? hits->getCapacity() : 0;
	int h_rem = (h_cap > h_start) ? (h_cap - h_start) : 0;
	if (optimized_ranges)
	{
		if ((h_start & 1) != 0) h_rem = 0;
		h_rem &= ~1;
	}
	hkShapeKey *h_dst = (hits && hits->m_data && h_rem > 0) ? (hits->m_data + h_start) : NULL;

	int p_added = 0;
	int h_added = 0;
	oh2_mopp_query_planes(
		view, planes, np, optimized_ranges,
		p_dst, &p_added, p_dst ? p_rem : 0,
		h_dst, &h_added, h_dst ? h_rem : 0);
	if (partialHits && p_dst) partialHits->m_size = p_start + p_added;
	if (hits && h_dst) hits->m_size = h_start + h_added;
}

static void run_mopp_sphere_wrapper(
	hkMoppCode const *code,
	hkSphere const &sphere,
	bool optimized_ranges,
	hkArray<hkShapeKey> *partialHits,
	hkArray<hkShapeKey> *hits)
{
	/* Havok 2.x appends hits; callers clear before querying. */
	if (!code) return;

	oh2_mopp_code_view view;
	fill_mopp_view(code, &view);
	if (!view.bytes || view.byte_count <= 0) return;

	hkVector4 const &pr = sphere.getPositionAndRadius();
	oh2_mopp_vec4 sp = { pr(0), pr(1), pr(2), pr(3) };

	int p_start = partialHits ? partialHits->m_size : 0;
	int p_cap = partialHits ? partialHits->getCapacity() : 0;
	int p_rem = (p_cap > p_start) ? (p_cap - p_start) : 0;
	hkShapeKey *p_dst = (partialHits && partialHits->m_data && p_rem > 0) ? (partialHits->m_data + p_start) : NULL;

	int h_start = hits ? hits->m_size : 0;
	int h_cap = hits ? hits->getCapacity() : 0;
	int h_rem = (h_cap > h_start) ? (h_cap - h_start) : 0;
	if (optimized_ranges)
	{
		if ((h_start & 1) != 0) h_rem = 0;
		h_rem &= ~1;
	}
	hkShapeKey *h_dst = (hits && hits->m_data && h_rem > 0) ? (hits->m_data + h_start) : NULL;

	int p_added = 0;
	int h_added = 0;
	oh2_mopp_query_sphere(
		view, sp, optimized_ranges,
		p_dst, &p_added, p_dst ? p_rem : 0,
		h_dst, &h_added, h_dst ? h_rem : 0);
	if (partialHits && p_dst) partialHits->m_size = p_start + p_added;
	if (hits && h_dst) hits->m_size = h_start + h_added;
}

} // anonymous namespace

/* ---------- MOPP visibility query API */

hkMoppCode *mopp_code_data_get_mopp_code(tag_data *data, long offset)
{
	static long const k_max_mopp_code_bytes = 16 * 1024 * 1024;
	if (!data || !data->address || offset < 0 || data->size < hkMoppCode::k_header_size)
	{
		return &s_stub_mopp_code;
	}
	if (offset > data->size - hkMoppCode::k_header_size)
	{
		return &s_stub_mopp_code;
	}
	hkMoppCode *code = reinterpret_cast<hkMoppCode *>(reinterpret_cast<uint8_t *>(data->address) + offset);
	if (code->m_size < hkMoppCode::k_header_size || code->m_size > k_max_mopp_code_bytes || code->m_size > data->size - offset)
	{
		return &s_stub_mopp_code;
	}
	return code;
}

void hkMoppUsingFloatAabbVirtualMachine_queryPlanes(hkMoppCode const *code, hkMoppPlanesQueryInput const &input, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits)
{
	run_mopp_planes_wrapper(code, input, false, partialHits, hits);
}

void hkMoppUsingFloatAabbVirtualMachine_queryPlanesOptimized(hkMoppCode const *code, hkMoppPlanesQueryInput const &input, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits)
{
	run_mopp_planes_wrapper(code, input, true, partialHits, hits);
}

void hkMoppUsingFloatAabbVirtualMachine_querySphere(hkMoppCode const *code, hkSphere const &sphere, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits)
{
	run_mopp_sphere_wrapper(code, sphere, false, partialHits, hits);
}

void hkMoppUsingFloatAabbVirtualMachine_querySphereOptimized(hkMoppCode const *code, hkSphere const &sphere, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits)
{
	run_mopp_sphere_wrapper(code, sphere, true, partialHits, hits);
}

/* ---------- Core Havok globals & constants */

s_havok_constants::s_havok_constants() :
	havok_collision_tolerance(0.01f),
	havok_environment_type(0),
	havok_debug_mode(0),
	havok_shape_radius(0.04f),
	havok_jumping_beans(false),
	havok_weld_environment(true),
	havok_enable_back_stepping(true),
	havok_enable_sweep_shapes(true),
	havok_display_stats(false),
	havok_back_step_penetration_depth(0.07f),
	havok_render_impacts(false),
	havok_render_collision_damage(false),
	havok_play_impact_effects(true),
	havok_play_biped_impact_effects(true),
	havok_render_shape_properties(false),
	havok_cleanup_inactive_agents(true)
{
}

s_havok_constants g_havok_constants;
static hkMoppBvTreeShape s_breakable_surface_mopp_bv_tree;
hkMoppBvTreeShape *g_breakable_surface_mopp_bv_tree = &s_breakable_surface_mopp_bv_tree;
hkWorld *g_havok_world = NULL;
hkMemory *hkMemory::s_instance = NULL;

void hkVector4_from_real_point3d(hkVector4 *dst, real_point3d const *src)
{
	if (!dst || !src) return;
	dst->set(src->x, src->y, src->z, 0.0f);
}

struct s_bs_key_value_layout
{
	short instanced_geometry_index;
	short breakable_surface_index;
	long seed_surface_index;
	real_rectangle3d bounding_rectangle;
};

static bool aabb_intersects_sphere(real_rectangle3d const &box, float cx, float cy, float cz, float radius)
{
	float px = (cx < box.x0) ? box.x0 : ((cx > box.x1) ? box.x1 : cx);
	float py = (cy < box.y0) ? box.y0 : ((cy > box.y1) ? box.y1 : cy);
	float pz = (cz < box.z0) ? box.z0 : ((cz > box.z1) ? box.z1 : cz);
	float dx = cx - px;
	float dy = cy - py;
	float dz = cz - pz;
	return (dx * dx + dy * dy + dz * dz) <= (radius * radius);
}

void hkMoppBvTreeShape::querySphere(hkSphere const &sphere, hkArray<hkShapeKey> &hits) const
{
	hits.clear();
	structure_bsp *sbsp = global_structure_bsp_get();
	if (!sbsp) return;
	s_structure_physics const *sp = &sbsp->structure_physics;
	if (sp->breakable_surface_key_table.count <= 0 || !sp->breakable_surface_key_table.address) return;

	hkVector4 const &pr = sphere.getPositionAndRadius();
	float cx = pr(0), cy = pr(1), cz = pr(2);
	float r = pr(3);
	if (r < 0.0f) r = 0.0f;

	for (long i = 0; i < sp->breakable_surface_key_table.count; i++)
	{
		s_bs_key_value_layout const *key = TAG_BLOCK_GET_ELEMENT(&sp->breakable_surface_key_table, i, s_bs_key_value_layout const);
		if (!key) continue;
		if (aabb_intersects_sphere(key->bounding_rectangle, cx, cy, cz, r))
		{
			hits.pushBack((hkShapeKey)i);
		}
	}
}

/* ---------- Havok world state, registries, culling & notifications */

bool havok_must_rebuild_environtment_when_tag_of_this_group_changes(unsigned long group_tag)
{
	switch (group_tag)
	{
	case COLLISION_MODEL_DEFINITION_TAG:
	case MODEL_DEFINITION_TAG:
	case PHYSICS_MODEL_DEFINITION_TAG:
	case SCENERY_DEFINITION_TAG:
		return true;
	default:
		return false;
	}
}

bool havok_can_allocate_space_for_instance_of_object_definition(long object_definition_index)
{
	if (object_definition_index == NONE) return true;
	object_definition *def = static_cast<object_definition *>(tag_get(OBJECT_DEFINITION_TAG, object_definition_index));
	if (!def) return true;

	unsigned long const havok_mask = _object_mask_unit | _object_mask_machine | _object_mask_crate | _object_mask_creature;
	if (TEST_MASK(FLAG(def->object.type), havok_mask))
	{
		if (g_havok_component_data && g_havok_component_data->valid)
		{
			return g_havok_component_data->actual_count < g_havok_component_data->maximum_count;
		}
	}
	return true;
}

void havok_notify_havok_component_created(long)
{
	g_last_rigid_body_added_tick = game_time_get();
}

void havok_notify_havok_component_deleted(long)
{
}

void havok_world_add_entity(hkEntity *entity, bool)
{
	registry_add_unique(g_havok_entities, entity);
	g_last_rigid_body_added_tick = game_time_get();
}

void havok_world_remove_entity(hkEntity *entity)
{
	registry_remove(g_havok_entities, entity);
}

void havok_world_add_phantom(hkPhantom *phantom)
{
	registry_add_unique(g_havok_phantoms, phantom);
}

void havok_world_remove_phantom(hkPhantom *phantom)
{
	registry_remove(g_havok_phantoms, phantom);
}

void havok_world_add_constraint(hkConstraint *constraint)
{
	registry_add_unique(g_havok_constraints, constraint);
}

void havok_world_remove_constraint(hkConstraint *constraint)
{
	registry_remove(g_havok_constraints, constraint);
}

void havok_debug_render()
{
	if (g_havok_constants.havok_display_stats)
	{
		havok_display_stats(false);
	}
}

void havok_profile_start()
{
	if (g_profile_freq.QuadPart == 0)
	{
		QueryPerformanceFrequency(&g_profile_freq);
	}
	QueryPerformanceCounter(&g_profile_start_qpc);
	g_profile_active = true;
}

void havok_profile_end()
{
	if (!g_profile_active || g_profile_freq.QuadPart == 0) return;
	LARGE_INTEGER end_qpc;
	QueryPerformanceCounter(&end_qpc);
	double us = static_cast<double>(end_qpc.QuadPart - g_profile_start_qpc.QuadPart) * 1.0e6 / static_cast<double>(g_profile_freq.QuadPart);
	g_profile_last_us = us;
	if (us > g_profile_peak_us) g_profile_peak_us = us;
	g_profile_samples++;
	g_profile_active = false;
}

bool havok_cull_objects(e_havok_reclaim_memory_level level, bool active_rigid_bodies, bool, bool, long ignore_hc_index)
{
	return oh2_havok_cull_native_bodies(static_cast<long>(level), active_rigid_bodies, ignore_hc_index);
}

void havok_display_stats(bool error_output)
{
	long active_bodies = 0, total_bodies = 0, active_ragdolls = 0;
	oh2_havok_get_native_body_counts(&active_bodies, &total_bodies, &active_ragdolls);
	int pool_pages = 0, pool_bytes = 0;
	if (g_active_runtime_pool)
	{
		s_runtime_pool_memory_usage usage;
		g_active_runtime_pool->fill_usage(&usage);
		pool_pages = usage.pages_in_use;
		pool_bytes = static_cast<int>(usage.memory_usage_fraction * (c_native_havok_runtime_pool::k_page_count * c_native_havok_runtime_pool::k_page_size));
	}
	port_log("havok%s: bodies=%d/%d ragdolls=%d ent=%u ph=%u con=%u pool_pages=%d pool_bytes=%d prof_us=%.1f peak=%.1f (%llu)",
		error_output ? " [ERR]" : "",
		active_bodies, total_bodies, active_ragdolls,
		static_cast<unsigned>(g_havok_entities.size()),
		static_cast<unsigned>(g_havok_phantoms.size()),
		static_cast<unsigned>(g_havok_constraints.size()),
		pool_pages, pool_bytes, g_profile_last_us, g_profile_peak_us,
		static_cast<unsigned long long>(g_profile_samples));
}

void havok_component_notify_havok_object_activated(long havok_component_index)
{
	oh2_havok_set_body_active(havok_component_index, true);
}

void havok_component_notify_havok_object_deactivated(long havok_component_index)
{
	oh2_havok_set_body_active(havok_component_index, false);
}

bool havok_world_shape_collides(hkShape const *shape, long havok_component_to_ignore_index, real_matrix4x3 const *transform, e_havok_group)
{
	if (!shape || !transform) return false;

	hkTransform xf;
	xf.m_rotation.m_col0.set(transform->matrix3x3.forward.i, transform->matrix3x3.forward.j, transform->matrix3x3.forward.k, 0.0f);
	xf.m_rotation.m_col1.set(transform->matrix3x3.left.i, transform->matrix3x3.left.j, transform->matrix3x3.left.k, 0.0f);
	xf.m_rotation.m_col2.set(transform->matrix3x3.up.i, transform->matrix3x3.up.j, transform->matrix3x3.up.k, 0.0f);
	xf.m_translation.set(transform->position.x, transform->position.y, transform->position.z, 0.0f);

	hkAabb aabb;
	shape->getAabb(xf, g_havok_constants.havok_collision_tolerance, aabb);

	real_point3d center;
	center.x = 0.5f * (aabb.m_min(0) + aabb.m_max(0));
	center.y = 0.5f * (aabb.m_min(1) + aabb.m_max(1));
	center.z = 0.5f * (aabb.m_min(2) + aabb.m_max(2));

	real hx = 0.5f * (aabb.m_max(0) - aabb.m_min(0));
	real hy = 0.5f * (aabb.m_max(1) - aabb.m_min(1));
	real hz = 0.5f * (aabb.m_max(2) - aabb.m_min(2));
	if (!_finite(center.x) || !_finite(center.y) || !_finite(center.z)) return false;
	if (hx <= 0.0f && hy <= 0.0f && hz <= 0.0f) return false;

	long ignore_obj = NONE;
	if (havok_component_to_ignore_index != NONE && g_havok_component_data && g_havok_component_data->valid)
	{
		c_havok_component const *hc = static_cast<c_havok_component const *>(datum_try_and_get(g_havok_component_data, havok_component_to_ignore_index));
		if (hc) ignore_obj = hc->get_object_index();
	}

	unsigned long const mask =
		_collision_test_structure_geometry_flags |
		FLAG(_collision_test_objects_bit) |
		FLAG(_collision_test_objects_vehicles_bit) |
		FLAG(_collision_test_objects_scenery_bit) |
		FLAG(_collision_test_objects_machines_bit) |
		FLAG(_collision_test_objects_crates_bit);

	real_vector3d const dirs[6] = {
		{  hx, 0.0f, 0.0f }, { -hx, 0.0f, 0.0f },
		{ 0.0f,  hy, 0.0f }, { 0.0f, -hy, 0.0f },
		{ 0.0f, 0.0f,  hz }, { 0.0f, 0.0f, -hz }
	};

	collision_result col;
	for (int i = 0; i < 6; ++i)
	{
		if (dirs[i].i == 0.0f && dirs[i].j == 0.0f && dirs[i].k == 0.0f) continue;
		if (collision_test_vector(mask, &center, &dirs[i], ignore_obj, NONE, &col))
		{
			return true;
		}
	}
	return false;
}

void havok_prepare_fpu_for_update()
{
	if (g_fpu_nest_depth == 0)
	{
		g_saved_x87_cw = _control87(0, 0);
		g_saved_mxcsr = _mm_getcsr();
		_control87(_MCW_EM | _PC_53, _MCW_EM | _MCW_PC);
		_MM_SET_EXCEPTION_MASK(_MM_MASK_MASK);
	}
	g_fpu_nest_depth++;
}

void havok_restore_fpu_from_update()
{
	if (g_fpu_nest_depth <= 0) return;
	g_fpu_nest_depth--;
	if (g_fpu_nest_depth == 0)
	{
		_MM_SET_EXCEPTION_STATE(0);
		_mm_setcsr(g_saved_mxcsr);
		_clearfp();
		_control87(g_saved_x87_cw, _MCW_EM | _MCW_PC);
		real_math_reset_precision();
	}
}

void havok_notify_static_geometry_deleted()
{
	oh2_havok_wake_all_dynamic_bodies();
}

void havok_notify_mopp_object_deleted(long object_index, long mopp_object_index)
{
	ensure_mopp_table_initialized();
	if (mopp_object_index >= 0 && mopp_object_index < k_mopp_object_table_cap)
	{
		if (g_mopp_object_indexes[mopp_object_index] == object_index)
		{
			g_mopp_object_indexes[mopp_object_index] = NONE;
		}
	}
}

void havok_notify_mopp_object_created(long object_index, long mopp_object_index)
{
	ensure_mopp_table_initialized();
	if (mopp_object_index >= 0 && mopp_object_index < k_mopp_object_table_cap)
	{
		g_mopp_object_indexes[mopp_object_index] = object_index;
	}
}

long oh2_havok_get_mopp_object_index(long array_index)
{
	ensure_mopp_table_initialized();
	if (array_index < 0 || array_index >= k_mopp_object_table_cap)
	{
		return NONE;
	}
	return g_mopp_object_indexes[array_index];
}

void havok_notify_object_changing_region_permutation(long object_index)
{
	if (object_index == NONE) return;
	oh2_havok_wake_object_body(object_index);
}

void havok_notify_object_changed_region_permutation(long object_index, long old_region_count, char const *old_region_permutation_indices)
{
	if (object_index == NONE) return;
	if (old_region_count <= 0 || !old_region_permutation_indices)
	{
		oh2_havok_wake_object_body(object_index);
		return;
	}
	long cur_count = 0;
	char *cur_indices = NULL;
	object_get_region_information(object_index, &cur_count, &cur_indices, NULL, NULL);
	if (cur_count != old_region_count || !cur_indices)
	{
		oh2_havok_wake_object_body(object_index);
		return;
	}
	for (long i = 0; i < old_region_count; ++i)
	{
		if (cur_indices[i] != old_region_permutation_indices[i])
		{
			oh2_havok_wake_object_body(object_index);
			return;
		}
	}
}

bool is_havok_environment_rigid_body(hkRigidBody const *rigid_body)
{
	return rigid_body != NULL && rigid_body == g_havok_environment_rigid_body;
}

unsigned int havok_get_environment_shape_key_from_cd_body(hkCdBody const *body)
{
	while (body && body->m_parent)
	{
		if (body->m_parent->m_shape && body->m_parent->m_shape->getUserData() == k_environment_body_user_data)
		{
			return body->m_shapeKey;
		}
		body = body->m_parent;
	}
	return k_invalid_shape_key;
}

bool havok_garbage_collection_locked()
{
	return g_havok_gc_locked;
}

void havok_garbage_collection_lock(bool lock)
{
	g_havok_gc_locked = lock;
}

void havok_reset_allocated_state()
{
	havok_dispose_all_allocated_state();
	havok_initialize_all_allocated_state();
}

void havok_dispose_all_allocated_state()
{
	g_havok_entities.clear();
	g_havok_phantoms.clear();
	g_havok_constraints.clear();
	clear_mopp_object_table();
	g_last_rigid_body_added_tick = NONE;
	g_havok_environment_rigid_body = NULL;
	havok_dispose_from_old_structure_bsp();
}

void havok_initialize_all_allocated_state()
{
	ensure_mopp_table_initialized();
	havok_initialize_for_new_structure_bsp();
}

bool havok_collision_damage_is_disabled()
{
	if (g_last_rigid_body_added_tick == NONE) return false;
	long now = game_time_get();
	return (now >= g_last_rigid_body_added_tick) && ((now - g_last_rigid_body_added_tick) <= k_collision_damage_disabled_ticks);
}

bool __cdecl halo_managed_memory_address(hkReferencedObject const *object)
{
	if (!object) return true;
	if (g_active_runtime_pool && g_active_runtime_pool->contains_address(object))
	{
		return true;
	}
	if (object->m_referenceCount >= k_minimum_physics_model_shape_reference_count)
	{
		return true;
	}
	/* Protect serialized tag-cache addresses & static globals inside module image. */
	uintptr_t addr = reinterpret_cast<uintptr_t>(object);
	if (addr >= 0x80000000u && addr < 0x90000000u)
	{
		return true;
	}
	return false;
}

/* ---------- transform, mass & runtime pool utilities */

void matrix4x3_from_hkTransform(real_matrix4x3 *out, hkTransform const *src)
{
	if (!out || !src) return;
	out->scale = 1.0f;
	hkRotation const &rot = src->getRotation();
	hkVector4 const &c0 = rot.m_col0;
	hkVector4 const &c1 = rot.m_col1;
	hkVector4 const &c2 = rot.m_col2;
	out->matrix3x3.forward.i = c0(0); out->matrix3x3.forward.j = c0(1); out->matrix3x3.forward.k = c0(2);
	out->matrix3x3.left.i    = c1(0); out->matrix3x3.left.j    = c1(1); out->matrix3x3.left.k    = c1(2);
	out->matrix3x3.up.i      = c2(0); out->matrix3x3.up.j      = c2(1); out->matrix3x3.up.k      = c2(2);
	hkVector4 const &tr = src->getTranslation();
	out->position.x = tr(0);
	out->position.y = tr(1);
	out->position.z = tr(2);
}

float havok_masses_get_maximum_scale(void)
{
	return k_havok_max_mass_scale;
}

long calculate_16byte_aligned_runtime_pool_size(void)
{
	return static_cast<long>((sizeof(c_native_havok_runtime_pool) + 15) & ~15);
}

void update_physics_referenced_object_to_minimum_reference_count(hkReferencedObject const *object)
{
	if (object)
	{
		object->m_referenceCount = k_minimum_physics_model_shape_reference_count;
	}
}

bool is_runtime_pool_memory_address(void *address, hkMemory *pool)
{
	if (!address || !pool) return false;
	c_native_havok_runtime_pool const *rp = static_cast<c_native_havok_runtime_pool const *>(pool);
	return rp->contains_address(address);
}

hkMemory *initialize_runtime_pool(void *memory)
{
	if (!memory) return NULL;
	c_native_havok_runtime_pool *pool = new (memory) c_native_havok_runtime_pool();
	g_active_runtime_pool = pool;
	return pool;
}

void dispose_runtime_pool(hkMemory *runtime_pool)
{
	if (!runtime_pool) return;
	c_native_havok_runtime_pool *rp = static_cast<c_native_havok_runtime_pool *>(runtime_pool);
	if (g_active_runtime_pool == rp)
	{
		g_active_runtime_pool = NULL;
	}
	rp->~c_native_havok_runtime_pool();
}

e_havok_memory_condition_type havok_get_runtime_pool_memory_condition_type(hkMemory *pool, bool)
{
	if (!pool) return _havok_memory_condition_type_green;
	return static_cast<c_native_havok_runtime_pool const *>(pool)->condition_type();
}

void havok_compute_runtime_pool_memory_in_use(s_runtime_pool_memory_usage *usage, hkMemory *pool)
{
	if (!usage) return;
	if (!pool)
	{
		memset(usage, 0, sizeof(*usage));
		return;
	}
	static_cast<c_native_havok_runtime_pool const *>(pool)->fill_usage(usage);
}

bool physics_model_instance_new(s_physics_model_instance *instance, long object_index)
{
	if (!instance) return false;
	csmemset(instance, 0, sizeof(*instance));
	instance->object_index = object_index;
	instance->havok_component_index = NONE;
	instance->model_definition_index = NONE;
	instance->physics_model_definition_index = NONE;

	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return false;

	instance->havok_component_index = obj->object.havok_component_index;
	object_definition *odef = (object_definition *)tag_get(OBJECT_DEFINITION_TAG, obj->definition_index);
	if (!odef || odef->object.model.index == NONE) return false;

	instance->model_definition_index = odef->object.model.index;
	instance->model = model_definition_get(odef->object.model.index);
	if (!instance->model || instance->model->physics_model.index == NONE) return false;

	instance->physics_model_definition_index = instance->model->physics_model.index;
	instance->physics_model = (s_physics_model_definition *)tag_get(PHYSICS_MODEL_DEFINITION_TAG, instance->physics_model_definition_index);

	object_get_world_matrix(object_index, &instance->object_matrix);
	long ncnt = 0;
	instance->matrices = object_get_node_matrices(object_index, &ncnt);

	return instance->physics_model != NULL;
}

real_matrix4x3 const *s_physics_model_instance::get_node_matrix(long node_index) const
{
	if (matrices && node_index >= 0)
	{
		long ncnt = 0;
		real_matrix4x3 const *cur = object_get_node_matrices(object_index, &ncnt);
		if (cur == matrices && node_index < ncnt)
		{
			return &matrices[node_index];
		}
	}
	return &object_matrix;
}

/* ---------- hkMemory 16-byte aligned scratch stack management */

void hkMemory::setStackArea(void *buf, int nbytes)
{
	while (m_stack.m_prev != NULL)
	{
		Stack *prev = m_stack.m_prev;
		void *old_chunk = m_stack.m_base;
		m_stack = *prev;
		free(prev);
		if (old_chunk != NULL && old_chunk != (void *)(-1))
		{
			_aligned_free(old_chunk);
		}
	}

	if (!buf || nbytes < 16)
	{
		m_stack.m_current = NULL;
		m_stack.m_freebytes = 0;
		m_stack.m_prev = NULL;
		m_stack.m_base = (char *)(-1);
		return;
	}

	uintptr_t raw = reinterpret_cast<uintptr_t>(buf);
	uintptr_t aligned = (raw + 15u) & ~static_cast<uintptr_t>(15u);
	int delta = static_cast<int>(aligned - raw);
	int usable = (nbytes > delta) ? ((nbytes - delta) & ~15) : 0;
	if (usable < 16)
	{
		m_stack.m_current = NULL;
		m_stack.m_freebytes = 0;
		m_stack.m_prev = NULL;
		m_stack.m_base = (char *)(-1);
		return;
	}

	m_stack.m_base = reinterpret_cast<char *>(aligned);
	m_stack.m_current = m_stack.m_base;
	m_stack.m_freebytes = usable;
	m_stack.m_prev = NULL;
}

void *hkMemory::onStackOverflow(int nbytes)
{
	int aligned_size = (nbytes + 15) & ~15;
	if (aligned_size < 16) aligned_size = 16;

	int chunk_size = (aligned_size > 16384) ? aligned_size : 16384;
	void *chunk = _aligned_malloc(static_cast<size_t>(chunk_size), 16);
	if (!chunk) return NULL;

	Stack *prev = static_cast<Stack *>(malloc(sizeof(Stack)));
	if (!prev)
	{
		_aligned_free(chunk);
		return NULL;
	}

	*prev = m_stack;
	m_stack.m_prev = prev;
	m_stack.m_base = static_cast<char *>(chunk);
	m_stack.m_current = m_stack.m_base + aligned_size;
	m_stack.m_freebytes = chunk_size - aligned_size;
	return chunk;
}

void hkMemory::onStackUnderflow(void *p, int nbytes)
{
	int aligned_size = (nbytes + 15) & ~15;

	if (m_stack.m_prev != NULL && p == m_stack.m_base)
	{
		Stack *prev = m_stack.m_prev;
		void *old_chunk = m_stack.m_base;
		m_stack = *prev;
		free(prev);
		if (old_chunk != NULL && old_chunk != (void *)(-1))
		{
			_aligned_free(old_chunk);
		}
		return;
	}

	if (p == m_stack.m_base && m_stack.m_base != NULL && m_stack.m_base != (char *)(-1))
	{
		m_stack.m_current = m_stack.m_base;
		m_stack.m_freebytes += aligned_size;
	}
}
