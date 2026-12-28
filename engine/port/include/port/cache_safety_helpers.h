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

#endif /* __OPENH2_CACHE_SAFETY_HELPERS_H__ */
