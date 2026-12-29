/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Shared overflow-safe cache read and tag-block bounds validators for native FaberH2 builds. */
#ifndef __OPENH2_CACHE_SAFETY_HELPERS_H__
#define __OPENH2_CACHE_SAFETY_HELPERS_H__
#pragma once

#include <stddef.h>
#include <stdint.h>

static inline bool oh2_safe_range_add_u32(uint32_t offset, uint32_t size, uint32_t limit)
{
	if (offset > limit) return false;
	return size <= (limit - offset);
}

static inline bool oh2_safe_array_bytes_u32(uint32_t count, uint32_t stride, uint32_t *out_bytes)
{
	if (stride == 0) return false;
	if (count > (UINT32_MAX / stride)) return false;
	if (out_bytes) *out_bytes = count * stride;
	return true;
}

static inline bool oh2_safe_read_complete(size_t requested, size_t actual)
{
	return requested > 0 && actual == requested;
}

static inline bool oh2_safe_index_in_count(long index, long count)
{
	return index >= 0 && count > 0 && index < count;
}

static inline bool oh2_safe_tag_block_elem(long index, long count, void const *address)
{
	return address != NULL && oh2_safe_index_in_count(index, count);
}

static inline bool oh2_safe_finite_f(float v)
{
	return (v == v) && ((v - v) == 0.0f);
}

static inline bool oh2_safe_finite_vec3(float x, float y, float z, float max_abs)
{
	if (!oh2_safe_finite_f(x) || !oh2_safe_finite_f(y) || !oh2_safe_finite_f(z))
	{
		return false;
	}
	if (max_abs > 0.0f)
	{
		if (x < -max_abs || x > max_abs) return false;
		if (y < -max_abs || y > max_abs) return false;
		if (z < -max_abs || z > max_abs) return false;
	}
	return true;
}

static inline bool oh2_safe_decal_slot(long cluster_index, long max_clusters, long layer, long layer_count)
{
	return oh2_safe_index_in_count(cluster_index, max_clusters) &&
		oh2_safe_index_in_count(layer, layer_count);
}

static inline bool oh2_safe_decal_quad_cache_bytes(long quad_count, size_t vertex_size, long verts_per_quad, long *out_bytes)
{
	const uint32_t k_max_decal_cache_bytes = 16u * 1024u * 1024u;
	uint32_t verts = 0;
	uint32_t bytes = 0;
	if (quad_count <= 0 || verts_per_quad <= 0 || vertex_size == 0 || vertex_size > (size_t)UINT32_MAX)
	{
		return false;
	}
	if (!oh2_safe_array_bytes_u32((uint32_t)quad_count, (uint32_t)verts_per_quad, &verts))
	{
		return false;
	}
	if (!oh2_safe_array_bytes_u32(verts, (uint32_t)vertex_size, &bytes))
	{
		return false;
	}
	if (bytes > (uint32_t)INT32_MAX || bytes > k_max_decal_cache_bytes)
	{
		return false;
	}
	if (out_bytes) *out_bytes = (long)bytes;
	return true;
}

static inline bool oh2_safe_block_append(long current_count, long add_count, long max_count)
{
	if (current_count < 0 || add_count < 0 || max_count < 0) return false;
	if (current_count > max_count) return false;
	return add_count <= (max_count - current_count);
}

static inline bool oh2_safe_payload_size_short(long payload_size)
{
	return payload_size >= 0 && payload_size <= 32767;
}

static inline bool oh2_safe_rasterizer_index_count(long index_count)
{
	return index_count >= 3 && index_count <= 65536;
}

static inline bool oh2_safe_vb_vertex_count(long count)
{
	return count > 0 && count <= 262144;
}

static inline bool oh2_safe_bitmap_read_size(long rsz)
{
	return rsz > 0 && rsz <= (64 * 1024 * 1024);
}

static inline bool oh2_safe_bitmap_rgba_dims(int w, int h)
{
	return w > 0 && h > 0 && w <= 8192 && h <= 8192;
}

static inline bool oh2_safe_audio_chunk_bytes(uint32_t byte_size)
{
	return byte_size > 0u && byte_size <= (32u * 1024u * 1024u);
}

static inline bool oh2_safe_stack_push(long top, long capacity)
{
	return top >= 0 && capacity > 0 && top < capacity;
}

static inline bool oh2_safe_clump_prop_count(long count)
{
	return count >= 0 && count < 50;
}

static inline bool oh2_safe_object_header_block_alloc(long data_size, long block_ref_offset, long block_ref_size, long size, long alignment_bits, long max_bytes)
{
	long mask;
	if (data_size < 0 || size < 0 || alignment_bits < 0 || alignment_bits >= 8 || block_ref_offset < 0 || block_ref_size < 0)
	{
		return false;
	}
	if (block_ref_offset > data_size || block_ref_size > (data_size - block_ref_offset))
	{
		return false;
	}
	if (size == 0)
	{
		return true;
	}
	mask = (1L << alignment_bits) - 1L;
	if (data_size > max_bytes || size > (max_bytes - data_size))
	{
		return false;
	}
	return mask <= (max_bytes - data_size - size);
}

#endif /* __OPENH2_CACHE_SAFETY_HELPERS_H__ */
