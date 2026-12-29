#ifndef __OPENH2_MCC_CONTENT_H__
#define __OPENH2_MCC_CONTENT_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Primary content backend for Halo: The Master Chief Collection (Halo 2 Classic, v13 .map).
 * Keeps Xbox .map / XISO support as an explicit fallback (--iso).
 */

bool mcc_content_auto_detect(char *out_halo2_dir, size_t out_size);
bool mcc_content_initialize(char const *halo2_dir);

/* Pure helper: trims trailing slashes and strips a trailing "\h2_maps_win64_dx11" leaf (case-insensitive)
 * so callers passing either "<MCC>\halo2" or "<MCC>\halo2\h2_maps_win64_dx11" resolve to "<MCC>\halo2".
 * Returns true if the leaf was stripped, false if input was kept as-is (after trimming).
 */
static inline bool mcc_strip_maps_subdir(char const *input, char *out, size_t out_size)
{
	if (!out || out_size == 0) return false;
	out[0] = '\0';
	if (!input || !input[0]) return false;

	size_t len = strlen(input);
	while (len > 0 && (input[len - 1] == '\\' || input[len - 1] == '/'))
	{
		if (len == 3 && input[1] == ':') break;
		len--;
	}
	if (len >= out_size) len = out_size - 1;
	memcpy(out, input, len);
	out[len] = '\0';

	static char const k_leaf[] = "h2_maps_win64_dx11";
	size_t const leaf_len = sizeof(k_leaf) - 1;
	if (len > leaf_len + 1)
	{
		char sep = out[len - leaf_len - 1];
		if (sep == '\\' || sep == '/')
		{
			bool match = true;
			for (size_t i = 0; i < leaf_len; i++)
			{
				char a = out[len - leaf_len + i];
				char b = k_leaf[i];
				if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
				if (a != b) { match = false; break; }
			}
			if (match)
			{
				size_t cut = len - leaf_len - 1;
				if (cut == 2 && out[1] == ':') cut = 3;
				out[cut] = '\0';
				return true;
			}
		}
	}
	return false;
}

/* Pure helper: remap MCC v13 snd! flags to Xbox TU1.5 bit positions.
 * Verified across all 1,314 differing snd! tags in MCC vs Xbox shared.map:
 * bits 0..9 unchanged, bits 12..15 shift right by 2 to Xbox bits 10..13. */
static inline uint16_t mcc_content_sound_flags_to_xbox(uint16_t mcc_flags)
{
	return (uint16_t)((mcc_flags & 0x03FFu) | ((mcc_flags & 0xF000u) >> 2));
}

/* Pure helper: returns true iff [ugh_va, ugh_va + ugh_size) lies within [cache_base, cache_base + cache_size)
 * and [timers_va, timers_va + timers_bytes) lies within [ugh_va, ugh_va + ugh_size) with no overflow. */
static inline bool mcc_ugh_promotion_span_is_writable(
	uint32_t ugh_va,
	uint32_t ugh_size,
	uint32_t timers_va,
	uint32_t timers_bytes,
	uint32_t cache_base,
	uint32_t cache_size)
{
	if (ugh_size == 0u || timers_bytes == 0u || cache_size == 0u) return false;
	uint64_t u_start = (uint64_t)ugh_va;
	uint64_t u_end = u_start + (uint64_t)ugh_size;
	uint64_t t_start = (uint64_t)timers_va;
	uint64_t t_end = t_start + (uint64_t)timers_bytes;
	uint64_t c_start = (uint64_t)cache_base;
	uint64_t c_end = c_start + (uint64_t)cache_size;
	if (u_end < u_start || t_end < t_start || c_end < c_start) return false;
	return (u_start >= c_start && u_end <= c_end && t_start >= u_start && t_end <= u_end);
}
void mcc_content_shutdown(void);
bool mcc_content_is_active(void);
bool mcc_content_is_map_open(void);

/* port: unified map source selector (Standard Xbox, MCC v13, Custom/Vista mods) */
enum e_oh2_map_source_mode
{
	k_oh2_map_source_standard = 0,
	k_oh2_map_source_mcc = 1,
	k_oh2_map_source_custom = 2,
	k_oh2_map_source_count = 3
};
int oh2_map_source_get(void);
void oh2_map_source_set(int mode);
int oh2_map_source_cycle(int dir);
char const *oh2_map_source_label(int mode);

char const *mcc_content_get_root_dir(void);
char const *mcc_content_get_maps_dir(void);
char const *mcc_content_get_fonts_dir(void);

/* Enumerates all available .map files in h2_maps_win64_dx11\ and prints a summary. */
int mcc_content_list_maps(void);

/* Translates an Xbox path such as d:\maps\fonts\conduit-12 to the MCC h2_fonts path. */
bool mcc_content_resolve_font_path(char const *xbox_path, char *out_host_path, size_t out_size);

/* Virtual v8 cache-file interface backed by decompressed & rebased MCC v13 maps. */
bool mcc_content_open_map(char const *scenario_name, void *out_v8_header);
void mcc_content_close_map(void);
bool mcc_content_read_virtual(long offset, long size, void *buffer, long *out_bytes_read);
bool mcc_content_has_map(char const *scenario_or_short_name);

/* Decodes/reads raw pixel data for an MCC-registered bitmap_data from textures.dat (zlib). */
bool mcc_content_has_bitmap_resource(void const *bitmap_data_ptr);
bool mcc_content_get_bitmap_resource_dims(void const *bitmap_data_ptr, int *out_w, int *out_h);
float mcc_content_get_hud_bitmap_scale(void const *bitmap_data_ptr);
float mcc_content_get_ui_bitmap_scale(void const *bitmap_data_ptr);
bool mcc_content_read_bitmap_pixels(void const *bitmap_data_ptr, void *out_buf, size_t out_cap, size_t *out_written);

/* Returns a persistent synthesized bitmap_data pointing to the real MCC map preview
 * bitmap inside MCC mainmenu.map / textures.dat for the given synthetic map_id. */
struct bitmap_data;
bitmap_data const *mcc_content_get_mp_map_preview_bitmap(int32_t map_id);

/* Raw textures.dat / sounds_*.dat readers for M3 textures and M5 audio. */
bool mcc_content_read_textures_dat_zlib(uint32_t offset, uint32_t comp_size, void *out_buf, size_t out_cap, size_t *out_written);
bool mcc_content_read_sound_dat(char const *lang_file, uint32_t offset, uint32_t size, void *out_buf, size_t *out_read);

/* MCC sound chunk metadata & Opus packet framing helpers. */
enum e_mcc_sound_dat_file
{
	k_mcc_sound_dat_neutral = 0,
	k_mcc_sound_dat_en = 1,
	k_mcc_sound_dat_remastered = 2
};

struct s_mcc_sound_chunk_info
{
	uint32_t dat_offset;
	uint32_t dat_size;
	uint32_t uncompressed_size;
	uint32_t sample_rate_hz;   /* 22050, 32000, 44100, or 48000 */
	uint8_t  mcc_compression;  /* 1=xbox_adpcm, 3=pcm16le, 4=wma, 5=opus */
	uint8_t  mcc_encoding;     /* 0=mono, 1=stereo, 2=codec, 3=4ch */
	uint8_t  dat_file_id;      /* e_mcc_sound_dat_file */
};

bool mcc_content_get_sound_chunk_info(long virtual_file_offset, s_mcc_sound_chunk_info *out_info);

/* Parses MCC H2C signed-length-prefixed Opus packets (int16_t len; <0 marks final packet). */
static inline bool mcc_opus_parse_packets(
	uint8_t const *buf,
	size_t buf_size,
	void (*on_packet)(uint8_t const *pkt, uint16_t pkt_len, bool is_final, void *ctx),
	void *ctx,
	uint32_t *out_packet_count)
{
	if (out_packet_count) *out_packet_count = 0u;
	if (!buf || buf_size < 2u) return false;
	size_t pos = 0u;
	uint32_t pkt_count = 0u;
	while (pos + 2u <= buf_size)
	{
		uint16_t raw = (uint16_t)buf[pos] | ((uint16_t)buf[pos + 1u] << 8);
		int16_t slen = (int16_t)raw;
		if (slen == 0) break;
		bool is_final = (slen < 0);
		uint32_t plen = is_final ? (uint32_t)(-(int32_t)slen) : (uint32_t)slen;
		if (plen == 0u || plen > 65535u || pos + 2u + plen > buf_size)
		{
			return false;
		}
		if (on_packet) on_packet(buf + pos + 2u, (uint16_t)plen, is_final, ctx);
		pos += 2u + plen;
		pkt_count++;
		if (is_final) break;
	}
	if (out_packet_count) *out_packet_count = pkt_count;
	return pkt_count > 0u;
}

/* MCC model vertex decompression & 2-node skinned weight offset helpers. */
static inline void mcc_decompress_float3_position(
	float raw_x, float raw_y, float raw_z,
	float x0, float x1, float y0, float y1, float z0, float z1,
	float *out_x, float *out_y, float *out_z)
{
	if (out_x) *out_x = x0 + (raw_x * 0.5f + 0.5f) * (x1 - x0);
	if (out_y) *out_y = y0 + (raw_y * 0.5f + 0.5f) * (y1 - y0);
	if (out_z) *out_z = z0 + (raw_z * 0.5f + 0.5f) * (z1 - z0);
}

static inline void mcc_decompress_float2_uv(
	float raw_u, float raw_v,
	float u0, float u1, float v0, float v1,
	float *out_u, float *out_v)
{
	if (out_u) *out_u = u0 + (raw_u * 0.5f + 0.5f) * (u1 - u0);
	if (out_v) *out_v = v0 + (raw_v * 0.5f + 0.5f) * (v1 - v0);
}

/* MCC H2PC removed _rasterizer_vertex_declaration_rigid_compressed (enum 2),
 * shifting every cached blkh vertex declaration index >= 2 down by 1 relative to Xbox 02.09.27.09809.
 */
static inline int mcc_normalize_vertex_decl_type(bool mcc_active, int raw_type)
{
	if (mcc_active && raw_type >= 2 && raw_type < 62) return raw_type + 1;
	return raw_type;
}

/* MCC PC pads 2 zero bytes at +14..+15 in skinned_2_nodes (Xbox decl 5 / raw MCC 4, stride>=20)
 * and 1 zero byte at +15 in skinned_3_nodes (Xbox decl 7 / raw MCC 6, stride>=20) before weights at +16. */
static inline int mcc_resolve_node_weights_offset(bool mcc_active, int vb0_type, int vb0_stride, int ni_off, int nw_off)
{
	if (mcc_active && vb0_stride >= 20 && ni_off == 12 &&
		((vb0_type == 5 && nw_off == 14) || (vb0_type == 7 && nw_off == 15)))
	{
		return 16;
	}
	return nw_off;
}

/* Tag count diagnostics for tests. */
uint32_t mcc_content_get_loaded_tag_count(void);
uint32_t mcc_content_get_registered_bitmap_count(void);

/* Compacts MCC Halo 2 PC 52-byte c_decorator_cache_block elements in-place to Xbox 44-byte stride,
 * resetting runtime-only geometry_block_info fields and m_cache_block_data so unloaded blocks
 * start cleanly until geometry_cache_block_load() populates them. Returns elements compacted.
 */
static inline uint32_t mcc_compact_decorator_cache_blocks(uint8_t *cb_base, uint32_t cb_cnt, size_t available_bytes)
{
	if (!cb_base || cb_cnt == 0 || cb_cnt > 4096u || (size_t)cb_cnt > (available_bytes / 52u))
	{
		return 0u;
	}
	uint32_t const k_mcc_stride = 52u;
	uint32_t const k_xbox_stride = 44u;
	for (uint32_t k = 0; k < cb_cnt; ++k)
	{
		uint8_t *elem = cb_base + (size_t)k * k_xbox_stride;
		if (k > 0)
		{
			memmove(elem, cb_base + (size_t)k * k_mcc_stride, k_xbox_stride);
		}
		elem[0x1E] = 0u;                  /* runtime_section_data_valid = false */
		elem[0x1F] &= (uint8_t)~0x04u;    /* clear _geometry_block_predicted_bit (bit 2) */
		int32_t none_idx = -1;
		memcpy(elem + 0x20, &none_idx, 4); /* runtime_cache_block_index = NONE */
		uint32_t zero_u32 = 0u;
		memcpy(elem + 0x24, &zero_u32, 4); /* m_cache_block_data.count = 0 */
		memcpy(elem + 0x28, &zero_u32, 4); /* m_cache_block_data.address = NULL */
	}
	memset(cb_base + (size_t)cb_cnt * k_xbox_stride, 0, (size_t)cb_cnt * (k_mcc_stride - k_xbox_stride));
	return cb_cnt;
}

/* Marks skip_word entries for all bytes of a struct element EXCEPT the 8-byte inner tag_block
 * at inner_tb_off so scalar fields (e.g. c_object_identifier) are never falsely rebased while
 * the inner tag_block's address pointer still rebases normally.
 */
static inline void mcc_mark_skip_around_inner_block(
	uint8_t *skip_word,
	uint32_t skip_word_count,
	uint32_t elem_off,
	uint32_t elem_size,
	uint32_t inner_tb_off)
{
	if (!skip_word || elem_size == 0 || inner_tb_off + 8u > elem_size)
	{
		return;
	}
	auto mark = [&](uint32_t off, uint32_t len)
	{
		if (len == 0) return;
		uint32_t w_start = off >> 2;
		uint32_t w_end = (off + len + 3u) >> 2;
		if (w_start >= skip_word_count) return;
		if (w_end > skip_word_count) w_end = skip_word_count;
		if (w_end > w_start) memset(skip_word + w_start, 1, w_end - w_start);
	};
	if (inner_tb_off > 0)
	{
		mark(elem_off, inner_tb_off);
	}
	if (inner_tb_off + 8u < elem_size)
	{
		mark(elem_off + inner_tb_off + 8u, elem_size - (inner_tb_off + 8u));
	}
}

/* Marks skip_word entries for non-pointer fields and leaf arrays inside an MCC 'coll'
 * (collision_model_definition) tag so rebase_tag_pointers_in_slice() never falsely rebases
 * bsp3d_node child indices, scalar flags, string_ids, or Havok bsp_physics data, while leaving
 * every tag_block/tag_data header un-skipped so valid pointers rebase normally.
 */
static inline uint32_t mcc_mark_skip_collision_model(
	uint8_t const *unified,
	uint32_t data_base_size,
	uint32_t tag_unified_off,
	uint32_t tag_size,
	bool uses_shared,
	uint32_t map_vbase,
	uint32_t shared_end_aligned,
	uint8_t *skip_word,
	uint32_t skip_word_count)
{
	uint32_t const k_coll_def_size = 0x34u;
	uint32_t const k_coll_region_size = 0x0Cu;
	uint32_t const k_coll_perm_size = 0x14u;
	uint32_t const k_coll_bsp_size = 0x44u;
	uint32_t const k_coll_material_size = 4u;
	uint32_t const k_coll_pf_sphere_size = 0x14u;
	uint32_t const k_coll_node_size = 12u;
	uint32_t const k_mcc_bsp_physics_size = 0xA0u;
	uint32_t const k_mcc_bsp_physics_mopp_off = 0x98u;
	static uint32_t const k_col_elem_sizes[8] = { 8u, 16u, 4u, 4u, 16u, 8u, 12u, 16u };

	if (!unified || !skip_word || tag_size < k_coll_def_size ||
		tag_unified_off > data_base_size || k_coll_def_size > data_base_size - tag_unified_off)
	{
		return 0u;
	}

	auto resolve = [&](uint32_t ptr, uint32_t &out_off) -> bool
	{
		if (ptr == 0u) return false;
		if (uses_shared && ptr >= map_vbase)
		{
			if (shared_end_aligned >= data_base_size) return false;
			uint32_t rel = ptr - map_vbase;
			if ((uint64_t)rel >= (uint64_t)(data_base_size - shared_end_aligned)) return false;
			out_off = shared_end_aligned + rel;
			return true;
		}
		if (ptr >= data_base_size) return false;
		out_off = ptr;
		return true;
	};

	auto mark = [&](uint32_t off, uint64_t byte_len64)
	{
		if (byte_len64 == 0u || off >= data_base_size) return;
		uint64_t max_len = (uint64_t)(data_base_size - off);
		if (byte_len64 > max_len) byte_len64 = max_len;
		uint32_t w_start = off >> 2;
		uint64_t w_end64 = ((uint64_t)off + byte_len64 + 3u) >> 2;
		if (w_start >= skip_word_count) return;
		uint32_t w_end = (w_end64 > (uint64_t)skip_word_count) ? skip_word_count : (uint32_t)w_end64;
		if (w_end > w_start) memset(skip_word + w_start, 1, w_end - w_start);
	};

	auto read_u32 = [&](uint32_t off) -> uint32_t
	{
		uint32_t v = 0u;
		memcpy(&v, unified + off, 4);
		return v;
	};

	auto mark_flat_block = [&](uint32_t hdr_off, uint32_t elem_size, uint32_t max_cnt)
	{
		if (hdr_off > data_base_size || 8u > data_base_size - hdr_off) return;
		uint32_t cnt = read_u32(hdr_off);
		uint32_t ptr = read_u32(hdr_off + 4u);
		if (cnt == 0u || cnt > max_cnt) return;
		uint32_t off = 0u;
		if (!resolve(ptr, off)) return;
		uint64_t bytes64 = (uint64_t)cnt * (uint64_t)elem_size;
		if (bytes64 <= (uint64_t)(data_base_size - off))
		{
			mark(off, bytes64);
		}
	};

	/* 1. collision_model_definition::flags (+0x10..+0x13); keep tag_block headers un-skipped. */
	mark(tag_unified_off + 0x10u, 4u);

	/* 2. Flat top-level payload blocks. */
	mark_flat_block(tag_unified_off + 0x14u, k_coll_material_size, 4096u);
	mark_flat_block(tag_unified_off + 0x24u, k_coll_pf_sphere_size, 1024u);
	mark_flat_block(tag_unified_off + 0x2Cu, k_coll_node_size, 1024u);

	/* 3. regions -> permutations -> bsps (+ 8 collision_bsp leaf arrays) and bsp_physics (+ mopp_code_data). */
	uint32_t protected_bsps = 0u;
	uint32_t reg_cnt = read_u32(tag_unified_off + 0x1Cu);
	uint32_t reg_ptr = read_u32(tag_unified_off + 0x20u);
	uint32_t reg_base = 0u;
	if (reg_cnt == 0u || reg_cnt > 256u || !resolve(reg_ptr, reg_base))
	{
		return 0u;
	}
	uint64_t reg_bytes64 = (uint64_t)reg_cnt * (uint64_t)k_coll_region_size;
	if (reg_bytes64 > (uint64_t)(data_base_size - reg_base))
	{
		return 0u;
	}

	for (uint32_t r = 0u; r < reg_cnt; ++r)
	{
		uint32_t r_off = reg_base + r * k_coll_region_size;
		mark(r_off, 4u); /* name; leave permutations (+0x04..+0x0B) un-skipped */

		uint32_t perm_cnt = read_u32(r_off + 0x04u);
		uint32_t perm_ptr = read_u32(r_off + 0x08u);
		uint32_t perm_base = 0u;
		if (perm_cnt == 0u || perm_cnt > 256u || !resolve(perm_ptr, perm_base)) continue;
		uint64_t perm_bytes64 = (uint64_t)perm_cnt * (uint64_t)k_coll_perm_size;
		if (perm_bytes64 > (uint64_t)(data_base_size - perm_base)) continue;

		for (uint32_t p = 0u; p < perm_cnt; ++p)
		{
			uint32_t p_off = perm_base + p * k_coll_perm_size;
			mark(p_off, 4u); /* name; leave bsps (+0x04..+0x0B) and bsp_physics (+0x0C..+0x13) un-skipped */

			uint32_t bsp_cnt = read_u32(p_off + 0x04u);
			uint32_t bsp_ptr = read_u32(p_off + 0x08u);
			uint32_t bsp_base = 0u;
			if (bsp_cnt > 0u && bsp_cnt <= 256u && resolve(bsp_ptr, bsp_base) &&
				(uint64_t)bsp_cnt * (uint64_t)k_coll_bsp_size <= (uint64_t)(data_base_size - bsp_base))
			{
				for (uint32_t b = 0u; b < bsp_cnt; ++b)
				{
					uint32_t b_off = bsp_base + b * k_coll_bsp_size;
					mark(b_off, 4u); /* node_index, pad; leave 8 collision_bsp tag_block headers un-skipped */
					for (uint32_t k = 0u; k < 8u; ++k)
					{
						uint32_t lc = read_u32(b_off + 4u + k * 8u);
						uint32_t lp = read_u32(b_off + 4u + k * 8u + 4u);
						uint32_t l_off = 0u;
						if (lc > 0u && lc <= 0x00400000u && resolve(lp, l_off))
						{
							uint64_t l_bytes64 = (uint64_t)lc * (uint64_t)k_col_elem_sizes[k];
							if (l_bytes64 <= (uint64_t)(data_base_size - l_off))
							{
								mark(l_off, l_bytes64);
							}
						}
					}
					protected_bsps++;
				}
			}

			uint32_t bp_cnt = read_u32(p_off + 0x0Cu);
			uint32_t bp_ptr = read_u32(p_off + 0x10u);
			uint32_t bp_base = 0u;
			if (bp_cnt > 0u && bp_cnt <= 256u && resolve(bp_ptr, bp_base) &&
				(uint64_t)bp_cnt * (uint64_t)k_mcc_bsp_physics_size <= (uint64_t)(data_base_size - bp_base))
			{
				for (uint32_t bp = 0u; bp < bp_cnt; ++bp)
				{
					uint32_t bp_off = bp_base + bp * k_mcc_bsp_physics_size;
					mcc_mark_skip_around_inner_block(
						skip_word,
						skip_word_count,
						bp_off,
						k_mcc_bsp_physics_size,
						k_mcc_bsp_physics_mopp_off);
					uint32_t mopp_sz = read_u32(bp_off + k_mcc_bsp_physics_mopp_off);
					uint32_t mopp_ptr = read_u32(bp_off + k_mcc_bsp_physics_mopp_off + 4u);
					uint32_t m_off = 0u;
					if (mopp_sz > 0u && mopp_sz <= 0x00400000u && resolve(mopp_ptr, m_off) &&
						(uint64_t)mopp_sz <= (uint64_t)(data_base_size - m_off))
					{
						mark(m_off, (uint64_t)mopp_sz);
					}
				}
			}
		}
	}

	return protected_bsps;
}

/* Collects exact 4-byte-aligned short string_id values ((len << 24) | sid) with 1 <= len <= 7
 * from an MCC map's string_id table, sorted ascending for O(log N) lookup.
 * Prevents the pointer rebaser from falsely treating short string_ids as tag pointers while
 * avoiding 32 KB dead zones around 0x0100xxxx..0x0700xxxx on large campaign maps.
 */
static inline size_t mcc_collect_aligned_short_string_ids(
	uint32_t sid_count,
	uint32_t const *sid_indices,
	char const *sid_data,
	uint32_t sid_data_size,
	uint32_t *out_ids,
	size_t out_cap)
{
	if (!sid_indices || !sid_data || sid_data_size == 0u || !out_ids || out_cap == 0u)
	{
		return 0u;
	}
	uint32_t limit = (sid_count > 0x10000u) ? 0x10000u : sid_count;
	size_t count = 0u;
	for (uint32_t sid = 0u; sid < limit; sid += 4u)
	{
		uint32_t soff = sid_indices[sid];
		if (soff >= sid_data_size) continue;
		size_t max_len = (size_t)(sid_data_size - soff);
		size_t slen = strnlen(sid_data + soff, max_len);
		if (slen >= 1u && slen <= 7u)
		{
			if (count >= out_cap) break;
			out_ids[count++] = (uint32_t)((slen << 24) | (sid & 0xFFFFu));
		}
	}
	/* Sort ascending (count is typically < 256). */
	for (size_t i = 1u; i < count; ++i)
	{
		uint32_t key = out_ids[i];
		size_t j = i;
		while (j > 0u && out_ids[j - 1u] > key)
		{
			out_ids[j] = out_ids[j - 1u];
			--j;
		}
		out_ids[j] = key;
	}
	/* Deduplicate just in case. */
	if (count > 1u)
	{
		size_t write = 1u;
		for (size_t i = 1u; i < count; ++i)
		{
			if (out_ids[i] != out_ids[write - 1u])
			{
				out_ids[write++] = out_ids[i];
			}
		}
		count = write;
	}
	return count;
}

static inline bool mcc_is_aligned_short_string_id(
	uint32_t val,
	uint32_t const *sorted_ids,
	size_t count)
{
	if (!sorted_ids || count == 0u) return false;
	if ((val & 0xFF000000u) == 0u || (val & 0x00FF0000u) != 0u || (val & 3u) != 0u) return false;
	size_t lo = 0u;
	size_t hi = count;
	while (lo < hi)
	{
		size_t mid = lo + ((hi - lo) >> 1);
		uint32_t v = sorted_ids[mid];
		if (v == val) return true;
		if (v < val) lo = mid + 1u;
		else hi = mid;
	}
	return false;
}

/* MCC v13 header/shared/WDP helpers aligned with upstream 1.3248.0.0/source/cache/
 * (cache_file_header.h, cache_files.cpp, wdp.cpp).
 */
enum
{
	k_mcc_flag_compressed_bit = 0,
	k_mcc_flag_shared_tags_bit = 2,
	k_mcc_flag_suppresses_callbacks_bit = 4
};

static inline bool mcc_header_is_compressed(uint16_t flags, uint32_t chunk_count)
{
	return ((flags & (1u << k_mcc_flag_compressed_bit)) != 0u) && (chunk_count > 0u);
}

static inline uint32_t mcc_resolve_map_vbase(uint32_t header_tags_virtual_base, uint32_t fallback_vbase)
{
	return (header_tags_virtual_base != 0u) ? header_tags_virtual_base : fallback_vbase;
}

static inline bool mcc_should_use_shared_map(
	uint16_t flags,
	uint8_t uses_shared_map_flags,
	int16_t scenario_type,
	uint32_t min_map_addr,
	uint32_t effective_vbase)
{
	/* Only solo (0) and multiplayer (1) maps depend on shared.map / single_player_shared.map. */
	if (scenario_type != 0 && scenario_type != 1) return false;
	if ((flags & (1u << k_mcc_flag_shared_tags_bit)) != 0u) return true;
	if (uses_shared_map_flags != 0u) return true;
	return min_map_addr >= effective_vbase;
}

static inline bool mcc_select_bitmap_texture_lod(
	uint32_t const tex_offset[3],
	uint32_t const tex_comp_size[3],
	uint32_t *out_offset,
	uint32_t *out_comp_size)
{
	if (out_offset) *out_offset = 0u;
	if (out_comp_size) *out_comp_size = 0u;
	if (!tex_offset || !tex_comp_size) return false;
	/* Iterate _texture_size_standard (0), _medium (1), _low (2).
	 * Offset 0 is a VALID start-of-file offset in textures.dat!
	 */
	for (int k = 0; k < 3; k++)
	{
		if (tex_comp_size[k] > 0u && tex_offset[k] != 0xFFFFFFFFu)
		{
			if (out_offset) *out_offset = tex_offset[k];
			if (out_comp_size) *out_comp_size = tex_comp_size[k];
			return true;
		}
	}
	return false;
}

static inline bool mcc_wdp_validate_block_table(
	uint8_t const *raw,
	size_t raw_size,
	uint32_t *out_block_count,
	size_t *out_data_start)
{
	if (out_block_count) *out_block_count = 0u;
	if (out_data_start) *out_data_start = 0u;
	if (!raw || raw_size < 8u) return false;
	uint32_t block_count = 0u;
	memcpy(&block_count, raw, 4u);
	if (block_count == 0u || block_count > 4096u) return false;
	size_t data_start = 4u + (size_t)block_count * 4u;
	if (data_start > raw_size) return false;
	size_t avail = raw_size - data_start;
	size_t total = 0u;
	for (uint32_t i = 0u; i < block_count; i++)
	{
		int32_t sz = 0;
		memcpy(&sz, raw + 4u + (size_t)i * 4u, 4u);
		if (sz == 0) continue;
		int64_t mag = (sz > 0) ? (int64_t)sz : -(int64_t)sz;
		if ((uint64_t)mag > (uint64_t)(avail - total)) return false;
		total += (size_t)mag;
	}
	if (out_block_count) *out_block_count = block_count;
	if (out_data_start) *out_data_start = data_start;
	return true;
}

/* port: bidirectional MCC <-> Xbox TU1.5 string_id remapping */
uint32_t mcc_content_remap_xbox_to_mcc_string_id(uint32_t xbox_sid);
uint32_t mcc_content_remap_mcc_to_xbox_string_id(uint32_t mcc_sid);

/* port: true for MCC 2x HD HUD bitmaps under ui\hud\bitmaps\new_hud\ whose virtual draw size must be halved. */
static inline bool mcc_content_is_new_hud_bitmap_tag(char const *tag_name)
{
	if (!tag_name || !tag_name[0]) return false;
	static char const k_prefix[] = "ui\\hud\\bitmaps\\new_hud\\";
	for (size_t i = 0; k_prefix[i] != '\0'; i++)
	{
		char a = tag_name[i];
		if (a == '/') a = '\\';
		if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
		if (a != k_prefix[i]) return false;
	}
	return true;
}

/* port: MCC nhdt fullscreen_offset values are authored at 2x Xbox resolution while half/quarterscreen stay 1x. */
static inline float mcc_hud_fullscreen_offset_scale(bool mcc_map_open)
{
	return mcc_map_open ? 0.5f : 1.0f;
}

/* port: installed MCC multiplayer & DLC map enumeration for SELECT MAP - MCC */
enum { k_mcc_synthetic_map_id_base = 10000 };
struct s_mcc_mp_map_info
{
	int32_t synthetic_map_id;
	int32_t sort_order;
	char const *file_stem;
	char const *display_name;
	char const *description;
};
int mcc_content_get_mp_maps(s_mcc_mp_map_info const **out_entries, int max_entries);
s_mcc_mp_map_info const *mcc_content_find_mp_map_by_id(int32_t map_id);

#endif // __OPENH2_MCC_CONTENT_H__
