#include "vk_renderer.h"

#include <math.h>
#include <string.h>
#include <vector>

/* Clean CPU texture decoder for Halo 2 e_bitmap_format values,
 * including NV2A power-of-two 2D Morton unswizzle and BC1/BC2/BC3 (DXT1/3/5).
 */

static int const k_vk_max_tex_dim = 4096;
static int const k_vk_max_vol_depth = 256;
static int const k_vk_max_atlas_dim = 16384;
static uint64_t const k_vk_max_tex_bytes = 64ULL * 1024ULL * 1024ULL;

static inline uint32_t morton_index_2d(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
	uint32_t mask_x = w - 1;
	uint32_t mask_y = h - 1;
	uint32_t idx = 0;
	uint32_t bit = 1;
	uint32_t xbit = 1;
	uint32_t ybit = 1;
	while ((mask_x || mask_y) && bit != 0)
	{
		if (mask_x)
		{
			if (x & xbit) idx |= bit;
			bit <<= 1;
			xbit <<= 1;
			mask_x >>= 1;
		}
		if (mask_y && bit != 0)
		{
			if (y & ybit) idx |= bit;
			bit <<= 1;
			ybit <<= 1;
			mask_y >>= 1;
		}
	}
	return idx;
}

static inline bool is_pow2(int v)
{
	return v > 0 && (v & (v - 1)) == 0;
}

static inline void unpack_rgb565(uint16_t c, uint8_t &r, uint8_t &g, uint8_t &b)
{
	uint32_t r5 = (c >> 11) & 0x1F;
	uint32_t g6 = (c >> 5) & 0x3F;
	uint32_t b5 = c & 0x1F;
	r = (uint8_t)((r5 << 3) | (r5 >> 2));
	g = (uint8_t)((g6 << 2) | (g6 >> 4));
	b = (uint8_t)((b5 << 3) | (b5 >> 2));
}

static inline void decode_bc1_block(uint8_t const *blk, bool dxt1_punchthrough, uint8_t out_rgba[16][4])
{
	uint16_t c0 = (uint16_t)(blk[0] | (blk[1] << 8));
	uint16_t c1 = (uint16_t)(blk[2] | (blk[3] << 8));
	uint8_t pal[4][4];
	unpack_rgb565(c0, pal[0][0], pal[0][1], pal[0][2]); pal[0][3] = 255;
	unpack_rgb565(c1, pal[1][0], pal[1][1], pal[1][2]); pal[1][3] = 255;

	if (c0 > c1 || !dxt1_punchthrough)
	{
		for (int ch = 0; ch < 3; ch++)
		{
			pal[2][ch] = (uint8_t)((2 * pal[0][ch] + pal[1][ch] + 1) / 3);
			pal[3][ch] = (uint8_t)((pal[0][ch] + 2 * pal[1][ch] + 1) / 3);
		}
		pal[2][3] = 255;
		pal[3][3] = 255;
	}
	else
	{
		for (int ch = 0; ch < 3; ch++)
		{
			pal[2][ch] = (uint8_t)((pal[0][ch] + pal[1][ch]) / 2);
			pal[3][ch] = 0;
		}
		pal[2][3] = 255;
		pal[3][3] = 0;
	}

	uint32_t bits = (uint32_t)blk[4] | ((uint32_t)blk[5] << 8) | ((uint32_t)blk[6] << 16) | ((uint32_t)blk[7] << 24);
	for (int i = 0; i < 16; i++)
	{
		uint32_t idx = (bits >> (i * 2)) & 3u;
		out_rgba[i][0] = pal[idx][0];
		out_rgba[i][1] = pal[idx][1];
		out_rgba[i][2] = pal[idx][2];
		out_rgba[i][3] = pal[idx][3];
	}
}

static void decode_dxt(int fmt, int width, int height, uint8_t const *src, size_t src_size, uint8_t *dst)
{
	memset(dst, 0, (size_t)width * (size_t)height * 4);
	int bw = (width + 3) / 4;
	int bh = (height + 3) / 4;
	size_t block_bytes = (fmt == 14) ? 8 : 16;

	for (int by = 0; by < bh; by++)
	{
		for (int bx = 0; bx < bw; bx++)
		{
			uint64_t boff64 = ((uint64_t)by * (uint64_t)bw + (uint64_t)bx) * (uint64_t)block_bytes;
			if (boff64 > (uint64_t)src_size || (uint64_t)block_bytes > (uint64_t)src_size - boff64) return;
			uint8_t const *blk = src + (size_t)boff64;
			uint8_t texels[16][4];

			if (fmt == 14) /* DXT1 */
			{
				decode_bc1_block(blk, true, texels);
			}
			else if (fmt == 15) /* DXT3 */
			{
				decode_bc1_block(blk + 8, false, texels);
				for (int i = 0; i < 16; i++)
				{
					uint8_t a4 = (blk[i / 2] >> ((i & 1) * 4)) & 0x0Fu;
					texels[i][3] = (uint8_t)(a4 | (a4 << 4));
				}
			}
			else /* DXT5 */
			{
				decode_bc1_block(blk + 8, false, texels);
				uint8_t a[8];
				a[0] = blk[0];
				a[1] = blk[1];
				if (a[0] > a[1])
				{
					for (int k = 1; k <= 6; k++) a[k + 1] = (uint8_t)(((7 - k) * a[0] + k * a[1] + 3) / 7);
				}
				else
				{
					for (int k = 1; k <= 4; k++) a[k + 1] = (uint8_t)(((5 - k) * a[0] + k * a[1] + 2) / 5);
					a[6] = 0;
					a[7] = 255;
				}
				uint64_t abits = 0;
				for (int k = 0; k < 6; k++) abits |= ((uint64_t)blk[2 + k]) << (k * 8);
				for (int i = 0; i < 16; i++)
				{
					texels[i][3] = a[(abits >> (i * 3)) & 7u];
				}
			}

			for (int py = 0; py < 4; py++)
			{
				int y = by * 4 + py;
				if (y >= height) break;
				for (int px = 0; px < 4; px++)
				{
					int x = bx * 4 + px;
					if (x >= width) break;
					uint8_t *out = dst + ((size_t)y * width + x) * 4;
					uint8_t const *t = texels[py * 4 + px];
					out[0] = t[0];
					out[1] = t[1];
					out[2] = t[2];
					out[3] = t[3];
				}
			}
		}
	}
}

bool vk_decode_bitmap_to_rgba8_paletted(
	int halo_format,
	int width,
	int height,
	bool swizzled,
	uint8_t const *src,
	size_t src_size,
	uint32_t const *palette_256,
	uint8_t *dst_rgba8)
{
	if (!src || !dst_rgba8 || width <= 0 || height <= 0 ||
		width > k_vk_max_tex_dim || height > k_vk_max_tex_dim) return false;
	uint64_t out_bytes = (uint64_t)width * (uint64_t)height * 4ULL;
	if (out_bytes > k_vk_max_tex_bytes) return false;

	if (halo_format == 14 || halo_format == 15 || halo_format == 16)
	{
		if (src_size < 8)
		{
			memset(dst_rgba8, 0, (size_t)width * (size_t)height * 4);
			return false;
		}
		decode_dxt(halo_format, width, height, src, src_size, dst_rgba8);
		return true;
	}

	int bpp = 0;
	switch (halo_format)
	{
	case 0: case 1: case 2: case 17: case 18: bpp = 1; break;
	case 3: case 6: case 8: case 9: case 22: case 23: bpp = 2; break;
	case 10: case 11: bpp = 4; break;
	default:
		memset(dst_rgba8, 255, (size_t)width * height * 4);
		return false;
	}

	uint64_t needed64 = (uint64_t)width * (uint64_t)height * (uint64_t)bpp;
	if (needed64 > k_vk_max_tex_bytes || (uint64_t)src_size < needed64)
	{
		return false;
	}

	bool do_unswizzle = swizzled && is_pow2(width) && is_pow2(height);
	for (int y = 0; y < height; y++)
	{
		for (int x = 0; x < width; x++)
		{
			uint32_t sidx = do_unswizzle
				? morton_index_2d((uint32_t)x, (uint32_t)y, (uint32_t)width, (uint32_t)height)
				: (uint32_t)(y * width + x);
			uint8_t const *p = src + (size_t)sidx * bpp;
			uint8_t *out = dst_rgba8 + ((size_t)y * width + x) * 4;

			switch (halo_format)
			{
			case 0: /* a8 */
				out[0] = 255; out[1] = 255; out[2] = 255; out[3] = p[0];
				break;
			case 1: /* y8 */
				out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = 255;
				break;
			case 2: /* ay8 */
				out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = p[0];
				break;
			case 3: /* a8y8 */
				out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = p[1];
				break;
			case 6: /* r5g6b5 */
			{
				uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
				unpack_rgb565(v, out[0], out[1], out[2]);
				out[3] = 255;
				break;
			}
			case 8: /* a1r5g5b5 */
			{
				uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
				uint32_t a1 = (v >> 15) & 1u;
				uint32_t r5 = (v >> 10) & 0x1Fu;
				uint32_t g5 = (v >> 5) & 0x1Fu;
				uint32_t b5 = v & 0x1Fu;
				out[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
				out[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
				out[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
				out[3] = a1 ? 255 : 0;
				break;
			}
			case 9: /* a4r4g4b4 */
			{
				uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
				uint8_t b4 = (uint8_t)(v & 0xFu);
				uint8_t g4 = (uint8_t)((v >> 4) & 0xFu);
				uint8_t r4 = (uint8_t)((v >> 8) & 0xFu);
				uint8_t a4 = (uint8_t)((v >> 12) & 0xFu);
				out[0] = (uint8_t)(r4 | (r4 << 4));
				out[1] = (uint8_t)(g4 | (g4 << 4));
				out[2] = (uint8_t)(b4 | (b4 << 4));
				out[3] = (uint8_t)(a4 | (a4 << 4));
				break;
			}
			case 10: /* x8r8g8b8 (BGRA byte order in memory) */
				out[0] = p[2]; out[1] = p[1]; out[2] = p[0]; out[3] = 255;
				break;
			case 11: /* a8r8g8b8 (BGRA byte order in memory) */
				out[0] = p[2]; out[1] = p[1]; out[2] = p[0]; out[3] = p[3];
				break;
			case 17: /* p8_bump */
				if (palette_256)
				{
					uint32_t c = palette_256[p[0]];
					out[0] = (uint8_t)((c >> 16) & 0xFFu);
					out[1] = (uint8_t)((c >> 8) & 0xFFu);
					out[2] = (uint8_t)(c & 0xFFu);
					out[3] = ((palette_256[0] >> 24) != 0u) ? (uint8_t)((c >> 24) & 0xFFu) : 255u;
				}
				else
				{
					out[0] = 128; out[1] = 128; out[2] = 255; out[3] = 255;
				}
				break;
			case 18: /* p8 */
				if (palette_256)
				{
					uint32_t c = palette_256[p[0]];
					out[0] = (uint8_t)((c >> 16) & 0xFFu);
					out[1] = (uint8_t)((c >> 8) & 0xFFu);
					out[2] = (uint8_t)(c & 0xFFu);
					out[3] = 255;
				}
				else
				{
					out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = 255;
				}
				break;
			case 22: /* v8u8 signed DX6 EMBM bump map (water_mip, distortion_ring, distortion_ripple) */
			case 23: /* g8b8 signed DX6 water bump map (water_deltatemple, water_earthcity_beach) */
			{
				int su = (int)(int8_t)p[0];
				int sv = (int)(int8_t)p[1];
				int rx = 128 + su;
				int ry = 128 + sv;
				if (rx < 0) rx = 0; else if (rx > 255) rx = 255;
				if (ry < 0) ry = 0; else if (ry > 255) ry = 255;
				float du = (float)su / 127.0f;
				float dv = (float)sv / 127.0f;
				float nz2 = 1.0f - du * du - dv * dv;
				float nz = (nz2 > 0.0f) ? sqrtf(nz2) : 0.0f;
				int rz = 128 + (int)(nz * 127.0f + 0.5f);
				if (rz < 128) rz = 128; else if (rz > 255) rz = 255;
				out[0] = (uint8_t)rx;
				out[1] = (uint8_t)ry;
				out[2] = (uint8_t)rz;
				out[3] = 255;
				break;
			}
			}
		}
	}
	return true;
}

bool vk_decode_bitmap_to_rgba8(
	int halo_format,
	int width,
	int height,
	bool swizzled,
	uint8_t const *src,
	size_t src_size,
	uint8_t *dst_rgba8)
{
	return vk_decode_bitmap_to_rgba8_paletted(halo_format, width, height, swizzled, src, src_size, NULL, dst_rgba8);
}

static inline uint32_t morton_index_3d(uint32_t x, uint32_t y, uint32_t z, uint32_t w, uint32_t h, uint32_t d)
{
	uint32_t mx = w - 1;
	uint32_t my = h - 1;
	uint32_t mz = d - 1;
	uint32_t idx = 0;
	uint32_t bit = 1;
	uint32_t xb = 1;
	uint32_t yb = 1;
	uint32_t zb = 1;
	while ((mx || my || mz) && bit != 0)
	{
		if (mx)
		{
			if (x & xb) idx |= bit;
			bit <<= 1;
			xb <<= 1;
			mx >>= 1;
		}
		if (my && bit != 0)
		{
			if (y & yb) idx |= bit;
			bit <<= 1;
			yb <<= 1;
			my >>= 1;
		}
		if (mz && bit != 0)
		{
			if (z & zb) idx |= bit;
			bit <<= 1;
			zb <<= 1;
			mz >>= 1;
		}
	}
	return idx;
}

void vk_bitmap_3d_atlas_dims(
	int width,
	int height,
	int depth,
	int *out_cols,
	int *out_rows,
	int *out_atlas_w,
	int *out_atlas_h)
{
	if (width <= 0) width = 1;
	if (width > k_vk_max_tex_dim) width = k_vk_max_tex_dim;
	if (height <= 0) height = 1;
	if (height > k_vk_max_tex_dim) height = k_vk_max_tex_dim;
	if (depth <= 0) depth = 1;
	if (depth > k_vk_max_vol_depth) depth = k_vk_max_vol_depth;
	int cols = 1;
	while (cols < 256 && cols * cols < depth)
	{
		cols <<= 1;
	}
	int rows = (depth + cols - 1) / cols;
	if (out_cols) *out_cols = cols;
	if (out_rows) *out_rows = rows;
	if (out_atlas_w) *out_atlas_w = cols * (width + 2);
	if (out_atlas_h) *out_atlas_h = rows * (height + 2);
}

bool vk_decode_bitmap_3d_atlas_to_rgba8(
	int halo_format,
	int width,
	int height,
	int depth,
	bool swizzled,
	uint8_t const *src,
	size_t src_size,
	int *out_cols,
	int *out_rows,
	int *out_atlas_w,
	int *out_atlas_h,
	uint8_t *dst_rgba8)
{
	if (!src || !dst_rgba8 || width <= 0 || height <= 0 || depth <= 0 ||
		width > k_vk_max_tex_dim || height > k_vk_max_tex_dim || depth > k_vk_max_vol_depth)
	{
		return false;
	}

	int bpp = 0;
	switch (halo_format)
	{
	case 0: /* a8 */
	case 1: /* y8 */
	case 2: /* ay8 */
		bpp = 1;
		break;
	case 3: /* a8y8 */
		bpp = 2;
		break;
	case 10: /* x8r8g8b8 */
	case 11: /* a8r8g8b8 */
		bpp = 4;
		break;
	default:
		return false;
	}

	uint64_t needed64 = (uint64_t)width * (uint64_t)height * (uint64_t)depth * (uint64_t)bpp;
	if (needed64 > k_vk_max_tex_bytes || (uint64_t)src_size < needed64)
	{
		return false;
	}

	int cols = 1, rows = 1, atlas_w = 0, atlas_h = 0;
	vk_bitmap_3d_atlas_dims(width, height, depth, &cols, &rows, &atlas_w, &atlas_h);
	if (atlas_w <= 0 || atlas_h <= 0 || atlas_w > k_vk_max_atlas_dim || atlas_h > k_vk_max_atlas_dim)
	{
		return false;
	}
	uint64_t atlas_bytes = (uint64_t)atlas_w * (uint64_t)atlas_h * 4ULL;
	if (atlas_bytes > k_vk_max_tex_bytes)
	{
		return false;
	}
	if (out_cols) *out_cols = cols;
	if (out_rows) *out_rows = rows;
	if (out_atlas_w) *out_atlas_w = atlas_w;
	if (out_atlas_h) *out_atlas_h = atlas_h;

	memset(dst_rgba8, 0, (size_t)atlas_w * (size_t)atlas_h * 4);

	bool do_unswizzle = swizzled && is_pow2(width) && is_pow2(height) && is_pow2(depth);
	int cell_w = width + 2;
	int cell_h = height + 2;

	for (int z = 0; z < depth; z++)
	{
		int col = z % cols;
		int row = z / cols;
		int ox = col * cell_w;
		int oy = row * cell_h;

		for (int py = 0; py < cell_h; py++)
		{
			int sy = (py - 1 + height) % height;
			for (int px = 0; px < cell_w; px++)
			{
				int sx = (px - 1 + width) % width;
				uint32_t sidx = do_unswizzle
					? morton_index_3d((uint32_t)sx, (uint32_t)sy, (uint32_t)z, (uint32_t)width, (uint32_t)height, (uint32_t)depth)
					: (uint32_t)(((z * height) + sy) * width + sx);
				uint8_t const *p = src + (size_t)sidx * bpp;
				uint8_t *out = dst_rgba8 + ((size_t)(oy + py) * (size_t)atlas_w + (size_t)(ox + px)) * 4;

				switch (halo_format)
				{
				case 0: /* a8 */
					out[0] = 255; out[1] = 255; out[2] = 255; out[3] = p[0];
					break;
				case 1: /* y8 */
					out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = 255;
					break;
				case 2: /* ay8 */
					out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = p[0];
					break;
				case 3: /* a8y8 */
					out[0] = p[0]; out[1] = p[0]; out[2] = p[0]; out[3] = p[1];
					break;
				case 10: /* x8r8g8b8 (BGRA byte order) */
					out[0] = p[2]; out[1] = p[1]; out[2] = p[0]; out[3] = 255;
					break;
				case 11: /* a8r8g8b8 (BGRA byte order) */
					out[0] = p[2]; out[1] = p[1]; out[2] = p[0]; out[3] = p[3];
					break;
				}
			}
		}
	}
	return true;
}
