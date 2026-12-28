#include "faberlive_profile.h"

#include "zlib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static s_oh2_faberlive_profile g_fl_cached = {};
static bool g_fl_cached_valid = false;
static bool g_fl_has_account = false;
static bool g_fl_connected = false;
static bool g_fl_connected_set = false;
static bool g_ui_main_menu_active = false;

static int fl_clamp_int(int v, int lo, int hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static unsigned char fl_paeth(unsigned char a, unsigned char b, unsigned char c)
{
	int p = (int)a + (int)b - (int)c;
	int pa = abs(p - (int)a);
	int pb = abs(p - (int)b);
	int pc = abs(p - (int)c);
	if (pa <= pb && pa <= pc) return a;
	if (pb <= pc) return b;
	return c;
}

static uint32_t fl_read_be32(uint8_t const *p)
{
	return ((uint32_t)p[0] << 24) |
	       ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) |
	       (uint32_t)p[3];
}

static void fl_trim_copy(char const *src, char *dst, size_t dst_cap)
{
	size_t len = 0;
	if (!dst || dst_cap == 0) return;
	dst[0] = '\0';
	if (!src) return;
	while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
	len = strlen(src);
	while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' || src[len - 1] == '\r' || src[len - 1] == '\n'))
		len--;
	if (len >= dst_cap) len = dst_cap - 1;
	memcpy(dst, src, len);
	dst[len] = '\0';
}

/* Exact 18-color palette matching FaberOnline\port\fabersuite\fs_cosmetics.c */
static unsigned char const k_fl_halo_colors[18][3] = {
	{236, 236, 236}, /* 0: White */
	{ 38,  38,  42}, /* 1: Black */
	{214,  43,  43}, /* 2: Red */
	{ 36,  94, 224}, /* 3: Blue */
	{126, 132, 140}, /* 4: Gray */
	{240, 200,  41}, /* 5: Yellow */
	{ 51, 166,  60}, /* 6: Green */
	{242, 120, 176}, /* 7: Pink */
	{133,  60, 196}, /* 8: Purple */
	{ 41, 212, 230}, /* 9: Cyan */
	{ 31,  66, 166}, /* 10: Cobalt */
	{240, 128,  31}, /* 11: Orange */
	{ 31, 150, 140}, /* 12: Teal */
	{ 94, 128,  73}, /* 13: Sage */
	{117,  78,  48}, /* 14: Brown */
	{199, 176, 128}, /* 15: Tan */
	{130,  28,  38}, /* 16: Maroon */
	{240, 115, 107}  /* 17: Salmon */
};

int oh2_faberlive_map_character_type(int armor_species)
{
	/* Halo 2 UI screens strictly check _player_character_type_masterchief (0) / _dervish (1). */
	return armor_species ? 1 : 0;
}

bool oh2_faberlive_parse_cosmetics_text(char const *text, s_oh2_faberlive_profile *out_profile)
{
	bool parsed_any = false;
	char const *p = text;

	if (!out_profile || !text) return false;

	while (*p != '\0')
	{
		char line[512];
		size_t n = 0;
		while (*p != '\0' && *p != '\n' && *p != '\r')
		{
			if (n + 1 < sizeof(line)) line[n++] = *p;
			p++;
		}
		line[n] = '\0';
		while (*p == '\n' || *p == '\r') p++;

		if (strncmp(line, "EMBLEM:", 7) == 0)
		{
			int fg = 0, bg = 0, sec = 1, c1 = 10, c2 = 0, c3 = 0, np = 0;
			if (sscanf(line + 7, "%d:%d:%d:%d:%d:%d:%d", &fg, &bg, &sec, &c1, &c2, &c3, &np) >= 6)
			{
				out_profile->has_emblem = true;
				out_profile->fg_emblem = fl_clamp_int(fg, 0, 195);
				out_profile->bg_emblem = fl_clamp_int(bg, 0, 31);
				out_profile->secondary_layer = (sec != 0);
				out_profile->primary_color = fl_clamp_int(c1, 0, 17);
				out_profile->secondary_color = fl_clamp_int(c2, 0, 17);
				out_profile->background_color = fl_clamp_int(c3, 0, 17);
				out_profile->nameplate = fl_clamp_int(np, 0, 511);
				parsed_any = true;
			}
		}
		else if (strncmp(line, "ARMOR:", 6) == 0)
		{
			int v[14] = { 0, 0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
			int cnt = sscanf(line + 6, "%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d",
				&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
				&v[7], &v[8], &v[9], &v[10], &v[11], &v[12], &v[13]);
			if (cnt >= 5)
			{
				out_profile->has_armor = true;
				out_profile->armor_species = (v[0] != 0) ? 1 : 0;
				out_profile->armor_primary_color = fl_clamp_int(v[3], 0, 17);
				out_profile->armor_secondary_color = fl_clamp_int(v[4], 0, 17);
				parsed_any = true;
			}
		}
		else if (strncmp(line, "CLAN:", 5) == 0)
		{
			fl_trim_copy(line + 5, out_profile->clan_tag, sizeof(out_profile->clan_tag));
			parsed_any = true;
		}
		else if (strncmp(line, "NAMEPLATE_DISPLAY:", 18) == 0)
		{
			out_profile->nameplate_display = (atoi(line + 18) != 0);
			parsed_any = true;
		}
		else if (strncmp(line, "NAMEPLATE_CORNER:", 17) == 0)
		{
			out_profile->nameplate_corner = fl_clamp_int(atoi(line + 17), 0, 3);
			parsed_any = true;
		}
		else if (strncmp(line, "TOUR:", 5) == 0)
		{
			int t = atoi(line + 5);
			out_profile->tour = (t < 1) ? 1 : t;
			parsed_any = true;
		}
		else if (strncmp(line, "RANK:", 5) == 0)
		{
			int r = atoi(line + 5);
			out_profile->rank = (r < 1) ? 1 : r;
			parsed_any = true;
		}
	}

	return parsed_any;
}

bool oh2_faberlive_load_from_env(char const *fallback_name, s_oh2_faberlive_profile *out_profile)
{
	char const *gt_env = NULL;
	char const *cos_file = NULL;
	char const *cos_dir = NULL;
	char path_buf[1024];
	FILE *fp = NULL;

	if (!out_profile) return false;
	memset(out_profile, 0, sizeof(*out_profile));
	out_profile->secondary_layer = true;
	out_profile->primary_color = 10;
	out_profile->armor_primary_color = 10;
	out_profile->nameplate_display = true;
	out_profile->nameplate_corner = 0;
	out_profile->tour = 1;
	out_profile->rank = 1;

	gt_env = getenv("HALO_FABER_GAMERTAG");
	if (gt_env && gt_env[0])
	{
		fl_trim_copy(gt_env, out_profile->gamertag, sizeof(out_profile->gamertag));
		out_profile->has_gamertag = (out_profile->gamertag[0] != '\0');
	}
	else if (fallback_name && fallback_name[0])
	{
		fl_trim_copy(fallback_name, out_profile->gamertag, sizeof(out_profile->gamertag));
		out_profile->has_gamertag = (out_profile->gamertag[0] != '\0');
	}

	path_buf[0] = '\0';
	cos_file = getenv("HALO_FABER_COSMETICS_FILE");
	if (cos_file && cos_file[0])
	{
		snprintf(path_buf, sizeof(path_buf), "%s", cos_file);
	}
	else
	{
		cos_dir = getenv("HALO_FABER_COSMETICS_DIR");
		if (cos_dir && cos_dir[0])
		{
			snprintf(path_buf, sizeof(path_buf), "%s\\cosmetics.txt", cos_dir);
		}
		else
		{
			char const *local_app = getenv("LOCALAPPDATA");
			if (local_app && local_app[0])
			{
				snprintf(path_buf, sizeof(path_buf), "%s\\FaberOnline\\cosmetics.txt", local_app);
			}
		}
	}

	if (path_buf[0])
	{
		fp = fopen(path_buf, "rb");
		if (fp)
		{
			char buf[4096];
			size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
			fclose(fp);
			buf[rd] = '\0';
			oh2_faberlive_parse_cosmetics_text(buf, out_profile);
		}
	}

	return out_profile->has_gamertag || out_profile->has_emblem || out_profile->has_armor;
}

bool oh2_faberlive_decode_png_rgba(
	uint8_t const *png_bytes,
	size_t png_len,
	int *out_w,
	int *out_h,
	std::vector<uint8_t> *out_rgba)
{
	static uint8_t const k_sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	size_t pos = 8;
	int w = 0, h = 0;
	int bit_depth = 0, color_type = 0, interlace = 0;
	bool saw_ihdr = false;
	std::vector<uint8_t> idat;

	if (!png_bytes || png_len < 33 || !out_w || !out_h || !out_rgba) return false;
	if (memcmp(png_bytes, k_sig, 8) != 0) return false;

	while (pos + 12 <= png_len)
	{
		uint32_t clen = fl_read_be32(png_bytes + pos);
		uint8_t const *ctype = png_bytes + pos + 4;
		uint8_t const *cdata = png_bytes + pos + 8;
		if ((size_t)clen > png_len - (pos + 12)) return false;

		if (memcmp(ctype, "IHDR", 4) == 0)
		{
			if (clen != 13) return false;
			w = (int)fl_read_be32(cdata + 0);
			h = (int)fl_read_be32(cdata + 4);
			bit_depth = cdata[8];
			color_type = cdata[9];
			interlace = cdata[12];
			if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
			if (bit_depth != 8 || interlace != 0) return false;
			if (color_type != 2 && color_type != 6) return false;
			saw_ihdr = true;
		}
		else if (memcmp(ctype, "IDAT", 4) == 0)
		{
			idat.insert(idat.end(), cdata, cdata + clen);
		}
		else if (memcmp(ctype, "IEND", 4) == 0)
		{
			break;
		}
		pos += (size_t)clen + 12;
	}

	if (!saw_ihdr || idat.empty()) return false;

	size_t bpp = (color_type == 6) ? 4u : 3u;
	size_t stride = (size_t)w * bpp;
	if (stride > (64u * 1024u * 1024u) / (size_t)h) return false;
	size_t raw_size = (size_t)h * (stride + 1u);

	std::vector<uint8_t> raw(raw_size);
	uLongf dest_len = (uLongf)raw_size;
	z_stream zs;
	memset(&zs, 0, sizeof(zs));
	zs.next_in = (Bytef *)idat.data();
	zs.avail_in = (uInt)idat.size();
	zs.next_out = (Bytef *)raw.data();
	zs.avail_out = (uInt)dest_len;
	if (inflateInit(&zs) != Z_OK) return false;
	int zrc = inflate(&zs, Z_FINISH);
	inflateEnd(&zs);
	if (zrc != Z_STREAM_END || zs.total_out != raw_size) return false;

	out_rgba->assign((size_t)w * (size_t)h * 4u, 255u);
	std::vector<uint8_t> cur(stride, 0u);
	std::vector<uint8_t> prev(stride, 0u);

	for (int y = 0; y < h; y++)
	{
		uint8_t const *src_row = raw.data() + (size_t)y * (stride + 1u);
		uint8_t filter = src_row[0];
		uint8_t const *fbytes = src_row + 1;
		for (size_t x = 0; x < stride; x++)
		{
			uint8_t left = (x >= bpp) ? cur[x - bpp] : 0u;
			uint8_t up = prev[x];
			uint8_t ul = (x >= bpp) ? prev[x - bpp] : 0u;
			uint8_t v = fbytes[x];
			switch (filter)
			{
			case 0: cur[x] = v; break;
			case 1: cur[x] = (uint8_t)(v + left); break;
			case 2: cur[x] = (uint8_t)(v + up); break;
			case 3: cur[x] = (uint8_t)(v + (((unsigned)left + (unsigned)up) >> 1)); break;
			case 4: cur[x] = (uint8_t)(v + fl_paeth(left, up, ul)); break;
			default: return false;
			}
		}
		uint8_t *dst_row = out_rgba->data() + (size_t)y * (size_t)w * 4u;
		if (color_type == 6)
		{
			memcpy(dst_row, cur.data(), stride);
		}
		else
		{
			for (int x = 0; x < w; x++)
			{
				dst_row[x * 4 + 0] = cur[(size_t)x * 3 + 0];
				dst_row[x * 4 + 1] = cur[(size_t)x * 3 + 1];
				dst_row[x * 4 + 2] = cur[(size_t)x * 3 + 2];
				dst_row[x * 4 + 3] = 255u;
			}
		}
		prev.swap(cur);
	}

	*out_w = w;
	*out_h = h;
	return true;
}

bool oh2_faberlive_nameplate_is_animated(int np_id)
{
	if (np_id >= 10 && np_id <= 15) return true;
	if (np_id >= 16 && np_id < 56) return (((np_id - 16) % 4) == 3);
	if (np_id >= 56 && np_id < 64) return true;
	return false;
}

void oh2_faberlive_generate_rank_shield_rgba(int tour, int rank, uint8_t out_rgba[64 * 64 * 4])
{
	int rr0 = 178, gg0 = 186, bb0 = 200;
	if (!out_rgba) return;
	memset(out_rgba, 0, 64 * 64 * 4);
	if (tour < 1) tour = 1;
	if (rank < 1) rank = 1;
	if (tour == 1) { rr0 = 196; gg0 = 148; bb0 = 104; }
	else if (tour == 2) { rr0 = 182; gg0 = 190; bb0 = 204; }
	else if (tour == 3) { rr0 = 224; gg0 = 194; bb0 = 106; }
	else if (tour >= 4 && tour <= 5) { rr0 = 136; gg0 = 208; bb0 = 236; }
	else if (tour >= 6) { rr0 = 212; gg0 = 236; bb0 = 255; }
	int n_chev = rank >= 20 ? 3 : (rank >= 10 ? 2 : 1);

	for (int py = 0; py < 64; py++)
	{
		float ny = ((float)py + 0.5f) / 32.0f - 1.0f;
		if (ny < -0.84f || ny > 0.90f) continue;
		float hw_outer;
		if (ny < 0.08f) hw_outer = 0.78f;
		else { float t = (ny - 0.08f) / 0.82f; hw_outer = 0.78f * (1.0f - t * t); }
		float hw_bevel = hw_outer - 0.11f;
		float hw_inner = hw_outer - 0.22f;
		bool in_inner_y = (ny >= -0.64f && ny <= 0.66f);
		bool in_bevel_y = (ny >= -0.74f && ny <= 0.78f);

		for (int px = 0; px < 64; px++)
		{
			float nx = ((float)px + 0.5f) / 32.0f - 1.0f;
			float ax = nx < 0.0f ? -nx : nx;
			if (ax > hw_outer) continue;
			int r = 22, g = 30, b = 44, a = 244;
			if (in_inner_y && ax <= hw_inner)
			{
				float gt = (ny + 0.64f) / 1.30f;
				r = (int)(16.0f + gt * 12.0f);
				g = (int)(30.0f + gt * 18.0f);
				b = (int)(54.0f + gt * 26.0f);
				a = 255;
				float sy = ny + 0.30f;
				float asy = sy < 0.0f ? -sy : sy;
				if (ax + asy <= 0.20f) { r = 248; g = 212; b = 112; }
				else if (ax + asy <= 0.25f) { r = 168; g = 132; b = 60; }
				for (int ci = 0; ci < n_chev; ci++)
				{
					float cy = 0.14f + (float)ci * 0.19f - (float)(n_chev - 1) * 0.06f;
					float chy = ny - (cy - ax * 0.58f);
					float ach = chy < 0.0f ? -chy : chy;
					if (ax <= 0.36f && ach <= 0.075f)
					{
						int hi = chy < 0.0f ? 22 : -18;
						r = 238 + hi; g = 192 + hi; b = 86 + hi / 2;
					}
					else if (ax <= 0.39f && ach <= 0.105f)
					{
						r = 130; g = 98; b = 38;
					}
				}
			}
			else if (in_bevel_y && ax <= hw_bevel)
			{
				float spec = 0.55f - 0.32f * ny - 0.22f * nx;
				float mul = 0.68f + spec * 0.56f;
				r = (int)(rr0 * mul); g = (int)(gg0 * mul); b = (int)(bb0 * mul); a = 255;
			}
			size_t oi = ((size_t)py * 64u + (size_t)px) * 4u;
			out_rgba[oi + 0] = (uint8_t)fl_clamp_int(r, 0, 255);
			out_rgba[oi + 1] = (uint8_t)fl_clamp_int(g, 0, 255);
			out_rgba[oi + 2] = (uint8_t)fl_clamp_int(b, 0, 255);
			out_rgba[oi + 3] = (uint8_t)fl_clamp_int(a, 0, 255);
		}
	}
}

bool oh2_faberlive_composite_emblem_rgba(
	s_oh2_faberlive_profile const *prof,
	uint8_t const *fg_rgba,
	int fg_w,
	int fg_h,
	uint8_t const *bg_rgba,
	int bg_w,
	int bg_h,
	uint8_t out_rgba[64 * 64 * 4])
{
	int const T = 64;
	if (!prof || !out_rgba) return false;
	memset(out_rgba, 0, (size_t)(T * T * 4));

	int fg = fl_clamp_int(prof->fg_emblem, 0, 195);
	int bg = fl_clamp_int(prof->bg_emblem, 0, 31);
	int sec = prof->secondary_layer ? 1 : 0;
	int c1 = fl_clamp_int(prof->primary_color, 0, 17);
	int c2 = fl_clamp_int(prof->secondary_color, 0, 17);
	int c3 = fl_clamp_int(prof->background_color, 0, 17);

	int fg_tx = (fg % 16) * T, fg_ty = (fg / 16) * T;
	int bg_tx = (bg % 4) * T, bg_ty = (bg / 4) * T;
	bool have_fg = (fg_rgba && fg_w >= fg_tx + T && fg_h >= fg_ty + T);
	bool have_bg = (bg > 0 && bg_rgba && bg_w >= bg_tx + T && bg_h >= bg_ty + T);
	if (!have_fg && !have_bg) return false;

	float pri_r = (float)k_fl_halo_colors[c1][0], pri_g = (float)k_fl_halo_colors[c1][1], pri_b = (float)k_fl_halo_colors[c1][2];
	float sec_r = sec ? (float)k_fl_halo_colors[c2][0] : pri_r;
	float sec_g = sec ? (float)k_fl_halo_colors[c2][1] : pri_g;
	float sec_b = sec ? (float)k_fl_halo_colors[c2][2] : pri_b;
	float bg_r = (float)k_fl_halo_colors[c3][0], bg_g = (float)k_fl_halo_colors[c3][1], bg_b = (float)k_fl_halo_colors[c3][2];

	for (int py = 0; py < T; py++)
	{
		for (int px = 0; px < T; px++)
		{
			float out_r = 0.0f, out_g = 0.0f, out_b = 0.0f, out_a = 0.0f;

			if (have_bg)
			{
				size_t bi = ((size_t)(bg_ty + py) * (size_t)bg_w + (size_t)(bg_tx + px)) * 4u;
				unsigned char ba = bg_rgba[bi];
				unsigned char blum = bg_rgba[bi + 1];
				if (ba > 0)
				{
					float af = (float)ba / 255.0f;
					if (blum <= 24)
					{
						out_r = 6.0f; out_g = 10.0f; out_b = 18.0f;
					}
					else if (blum <= 165)
					{
						float sh = (float)blum / 148.0f;
						out_r = bg_r * sh; out_g = bg_g * sh; out_b = bg_b * sh;
						if (out_r > 255.0f) out_r = 255.0f;
						if (out_g > 255.0f) out_g = 255.0f;
						if (out_b > 255.0f) out_b = 255.0f;
					}
					else
					{
						float st = (float)(blum - 165) / 90.0f;
						float br = bg_r * 1.12f, bgc = bg_g * 1.12f, bb = bg_b * 1.12f;
						if (br > 255.0f) br = 255.0f;
						if (bgc > 255.0f) bgc = 255.0f;
						if (bb > 255.0f) bb = 255.0f;
						out_r = br + (255.0f - br) * st * 0.85f;
						out_g = bgc + (255.0f - bgc) * st * 0.85f;
						out_b = bb + (255.0f - bb) * st * 0.85f;
					}
					out_a = af;
				}
			}

			if (have_fg)
			{
				if (px >= 1 && py >= 2)
				{
					size_t si = ((size_t)(fg_ty + py - 2) * (size_t)fg_w + (size_t)(fg_tx + px - 1)) * 4u;
					unsigned char sb0 = fg_rgba[si];
					unsigned char scls = (unsigned char)(sb0 >> 6);
					unsigned char sa6 = (unsigned char)(sb0 & 63);
					if (scls != 0 && (sec || scls != 2) && sa6 > 0)
					{
						float sh_a = ((float)sa6 / 63.0f) * 0.55f;
						out_r *= (1.0f - sh_a);
						out_g *= (1.0f - sh_a);
						out_b *= (1.0f - sh_a);
						if (!have_bg && out_a < sh_a)
						{
							out_a = sh_a;
							out_r = 4.0f; out_g = 8.0f; out_b = 16.0f;
						}
					}
				}
				size_t fi = ((size_t)(fg_ty + py) * (size_t)fg_w + (size_t)(fg_tx + px)) * 4u;
				unsigned char b0 = fg_rgba[fi];
				unsigned char lum = fg_rgba[fi + 1];
				unsigned char cls = (unsigned char)(b0 >> 6);
				unsigned char a6 = (unsigned char)(b0 & 63);
				if (cls != 0 && (sec || cls != 2) && a6 > 0)
				{
					float fa = (float)a6 / 63.0f;
					float flum = (float)lum / 255.0f;
					float fr, fg_c, fb;
					if (cls == 3)
					{
						fr = 8.0f; fg_c = 12.0f; fb = 20.0f;
					}
					else if (cls == 2)
					{
						float sh = 0.28f + 0.72f * flum;
						float sp = (flum > 0.88f) ? (flum - 0.88f) * 1.4f * 255.0f : 0.0f;
						fr = sec_r * sh + sp; fg_c = sec_g * sh + sp; fb = sec_b * sh + sp;
					}
					else
					{
						float sh = 0.22f + 0.78f * flum;
						float sp = (flum > 0.90f) ? (flum - 0.90f) * 1.6f * 255.0f : 0.0f;
						fr = pri_r * sh + sp; fg_c = pri_g * sh + sp; fb = pri_b * sh + sp;
					}
					if (fr > 255.0f) fr = 255.0f;
					if (fg_c > 255.0f) fg_c = 255.0f;
					if (fb > 255.0f) fb = 255.0f;
					float comb_a = fa + out_a * (1.0f - fa);
					if (comb_a > 0.001f)
					{
						out_r = (fr * fa + out_r * out_a * (1.0f - fa)) / comb_a;
						out_g = (fg_c * fa + out_g * out_a * (1.0f - fa)) / comb_a;
						out_b = (fb * fa + out_b * out_a * (1.0f - fa)) / comb_a;
					}
					out_a = comb_a;
				}
			}

			if (out_a > 0.01f)
			{
				size_t oi = ((size_t)py * (size_t)T + (size_t)px) * 4u;
				out_rgba[oi + 0] = (uint8_t)fl_clamp_int((int)(out_r + 0.5f), 0, 255);
				out_rgba[oi + 1] = (uint8_t)fl_clamp_int((int)(out_g + 0.5f), 0, 255);
				out_rgba[oi + 2] = (uint8_t)fl_clamp_int((int)(out_b + 0.5f), 0, 255);
				out_rgba[oi + 3] = (uint8_t)fl_clamp_int((int)(out_a * 255.0f + 0.5f), 0, 255);
			}
		}
	}

	return true;
}

bool oh2_faberlive_has_account(void)
{
	return g_fl_has_account;
}

bool oh2_faberlive_is_connected(void)
{
	return g_fl_connected;
}

void oh2_faberlive_set_connected(bool connected)
{
	g_fl_connected = connected;
	g_fl_connected_set = true;
}

bool oh2_faberlive_is_offline_mode(void)
{
	return !g_fl_connected;
}

s_oh2_faberlive_profile const *oh2_faberlive_get_cached_profile(void)
{
	return g_fl_cached_valid ? &g_fl_cached : NULL;
}

void oh2_ui_set_main_menu_active(bool active)
{
	g_ui_main_menu_active = active;
}

bool oh2_ui_is_main_menu_active(void)
{
	return g_ui_main_menu_active;
}

#ifndef OPENH2_UNIT_TEST

#include "cseries/cseries.h"
#include "input/controllers.h"
#include "main/game_preferences.h"
#include "port/port_runtime.h"
#include "saved_games/player_profile.h"
#include "saved_games/saved_game_files.h"

#include <wchar.h>

static bool g_faberlive_profile_synced = false;
static long g_faberlive_profile_index = NONE;
static bool g_faberlive_emblem_tried = false;
static bool g_faberlive_emblem_valid = false;
static uint8_t g_faberlive_emblem_rgba[64 * 64 * 4];

static void fl_ascii_to_wchar(char const *src, wchar_t *dst, size_t dst_count)
{
	size_t i = 0;
	if (!dst || dst_count == 0) return;
	if (!src) { dst[0] = L'\0'; return; }
	for (; src[i] != '\0' && i + 1 < dst_count; i++)
	{
		dst[i] = (wchar_t)(unsigned char)src[i];
	}
	dst[i] = L'\0';
}

static bool fl_read_file_bytes(char const *path, std::vector<uint8_t> *out)
{
	if (!path || !path[0] || !out) return false;
	FILE *fp = fopen(path, "rb");
	if (!fp) return false;
	if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return false; }
	long sz = ftell(fp);
	if (sz <= 0 || sz > 32 * 1024 * 1024) { fclose(fp); return false; }
	if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return false; }
	out->resize((size_t)sz);
	size_t rd = fread(out->data(), 1, (size_t)sz, fp);
	fclose(fp);
	return rd == (size_t)sz;
}

static void fl_build_dir_of_file(char const *file_path, char *out_dir, size_t cap)
{
	if (!out_dir || cap == 0) return;
	out_dir[0] = '\0';
	if (!file_path || !file_path[0]) return;
	snprintf(out_dir, cap, "%s", file_path);
	char *last_slash = strrchr(out_dir, '\\');
	char *last_fslash = strrchr(out_dir, '/');
	char *cut = (last_fslash && (!last_slash || last_fslash > last_slash)) ? last_fslash : last_slash;
	if (cut) *cut = '\0';
	else out_dir[0] = '\0';
}

static bool fl_try_load_atlas_pair(char const *dir, std::vector<uint8_t> *fg_rgba, int *fg_w, int *fg_h, std::vector<uint8_t> *bg_rgba, int *bg_w, int *bg_h)
{
	if (!dir || !dir[0]) return false;
	char fg_path[1024];
	char bg_path[1024];
	snprintf(fg_path, sizeof(fg_path), "%s\\emblems_fg_atlas.png", dir);
	snprintf(bg_path, sizeof(bg_path), "%s\\emblems_bg_atlas.png", dir);
	std::vector<uint8_t> fg_raw, bg_raw;
	if (!fl_read_file_bytes(fg_path, &fg_raw)) return false;
	if (!oh2_faberlive_decode_png_rgba(fg_raw.data(), fg_raw.size(), fg_w, fg_h, fg_rgba)) return false;
	if (fl_read_file_bytes(bg_path, &bg_raw))
	{
		if (!oh2_faberlive_decode_png_rgba(bg_raw.data(), bg_raw.size(), bg_w, bg_h, bg_rgba))
		{
			bg_rgba->clear();
			*bg_w = 0;
			*bg_h = 0;
		}
	}
	return true;
}

bool oh2_faberlive_load_emblem_rgba(uint8_t out_rgba[64 * 64 * 4])
{
	if (!out_rgba) return false;
	port_config const *cfg = port_get_config();
	if (!cfg || cfg->xbox_authentic) return false;
	if (g_faberlive_emblem_tried)
	{
		if (!g_faberlive_emblem_valid) return false;
		memcpy(out_rgba, g_faberlive_emblem_rgba, sizeof(g_faberlive_emblem_rgba));
		return true;
	}
	g_faberlive_emblem_tried = true;

	oh2_faberlive_sync_profile_once();
	s_oh2_faberlive_profile const *prof = oh2_faberlive_get_cached_profile();
	if (!prof || !prof->has_emblem) return false;

	char candidates[5][1024];
	int ncand = 0;
	char const *cos_dir = getenv("HALO_FABER_COSMETICS_DIR");
	char const *cos_file = getenv("HALO_FABER_COSMETICS_FILE");
	char const *local_app = getenv("LOCALAPPDATA");
	if (cos_dir && cos_dir[0])
	{
		snprintf(candidates[ncand++], sizeof(candidates[0]), "%s\\cosmetics_cache", cos_dir);
		snprintf(candidates[ncand++], sizeof(candidates[0]), "%s", cos_dir);
	}
	if (cos_file && cos_file[0])
	{
		char fdir[1024];
		fl_build_dir_of_file(cos_file, fdir, sizeof(fdir));
		if (fdir[0])
		{
			snprintf(candidates[ncand++], sizeof(candidates[0]), "%s\\cosmetics_cache", fdir);
			snprintf(candidates[ncand++], sizeof(candidates[0]), "%s", fdir);
		}
	}
	if (local_app && local_app[0])
	{
		snprintf(candidates[ncand++], sizeof(candidates[0]), "%s\\FaberOnline\\cosmetics_cache", local_app);
	}

	std::vector<uint8_t> fg_rgba, bg_rgba;
	int fg_w = 0, fg_h = 0, bg_w = 0, bg_h = 0;
	bool loaded = false;
	for (int i = 0; i < ncand; i++)
	{
		if (fl_try_load_atlas_pair(candidates[i], &fg_rgba, &fg_w, &fg_h, &bg_rgba, &bg_w, &bg_h))
		{
			loaded = true;
			port_log("faberlive_profile: loaded emblem atlases from '%s' (fg=%dx%d bg=%dx%d)",
				candidates[i], fg_w, fg_h, bg_w, bg_h);
			break;
		}
	}
	if (!loaded)
	{
		port_log("faberlive_profile: emblem atlases not found; using stock H2 emblem fallback");
		return false;
	}

	if (!oh2_faberlive_composite_emblem_rgba(
		prof,
		fg_rgba.data(), fg_w, fg_h,
		bg_rgba.empty() ? NULL : bg_rgba.data(), bg_w, bg_h,
		g_faberlive_emblem_rgba))
	{
		return false;
	}

	g_faberlive_emblem_valid = true;
	memcpy(out_rgba, g_faberlive_emblem_rgba, sizeof(g_faberlive_emblem_rgba));
	return true;
}

bool oh2_faberlive_load_nameplate_rgba(int np_id, int *out_w, int *out_h, std::vector<uint8_t> *out_rgba)
{
	if (!out_w || !out_h || !out_rgba) return false;
	port_config const *cfg = port_get_config();
	if (!cfg || cfg->xbox_authentic) return false;
	if (np_id < 0) np_id = 0;

	char candidates[5][1024];
	int ncand = 0;
	char const *cos_dir = getenv("HALO_FABER_COSMETICS_DIR");
	char const *cos_file = getenv("HALO_FABER_COSMETICS_FILE");
	char const *local_app = getenv("LOCALAPPDATA");
	if (cos_dir && cos_dir[0])
	{
		snprintf(candidates[ncand++], sizeof(candidates[0]), "%s\\cosmetics_cache", cos_dir);
		snprintf(candidates[ncand++], sizeof(candidates[0]), "%s", cos_dir);
	}
	if (cos_file && cos_file[0])
	{
		char fdir[1024];
		fl_build_dir_of_file(cos_file, fdir, sizeof(fdir));
		if (fdir[0])
		{
			snprintf(candidates[ncand++], sizeof(candidates[0]), "%s\\cosmetics_cache", fdir);
			snprintf(candidates[ncand++], sizeof(candidates[0]), "%s", fdir);
		}
	}
	if (local_app && local_app[0])
	{
		snprintf(candidates[ncand++], sizeof(candidates[0]), "%s\\FaberOnline\\cosmetics_cache", local_app);
	}

	for (int i = 0; i < ncand; i++)
	{
		char np_path[1088];
		snprintf(np_path, sizeof(np_path), "%s\\np_%02d.png", candidates[i], np_id);
		std::vector<uint8_t> raw;
		if (fl_read_file_bytes(np_path, &raw) &&
			oh2_faberlive_decode_png_rgba(raw.data(), raw.size(), out_w, out_h, out_rgba))
		{
			port_log("faberlive_profile: loaded nameplate '%s' (%dx%d)", np_path, *out_w, *out_h);
			return true;
		}
	}
	return false;
}

long oh2_faberlive_get_synced_profile_index(void)
{
	return g_faberlive_profile_index;
}

long oh2_faberlive_ensure_valid_profile_index(void)
{
	port_config const *cfg = port_get_config();
	s_player_profile tmp;
	if (!cfg || cfg->xbox_authentic) return NONE;
	if (g_faberlive_profile_index != NONE && player_profile_get(g_faberlive_profile_index, &tmp))
	{
		return g_faberlive_profile_index;
	}
	g_faberlive_profile_synced = false;
	g_faberlive_profile_index = NONE;
	oh2_faberlive_sync_profile_once();
	if (g_faberlive_profile_index != NONE && player_profile_get(g_faberlive_profile_index, &tmp))
	{
		return g_faberlive_profile_index;
	}
	return NONE;
}

bool oh2_faberlive_is_synced_profile_name(wchar_t const *name)
{
	if (!name || !name[0] || !g_fl_cached_valid || !g_fl_cached.gamertag[0]) return false;
	wchar_t wgt[k_maximum_player_profile_name_length];
	fl_ascii_to_wchar(g_fl_cached.gamertag, wgt, NUMBEROF(wgt));
	return (_wcsicmp(name, wgt) == 0);
}

void oh2_faberlive_sync_profile_once(void)
{
	port_config const *cfg = port_get_config();
	s_oh2_faberlive_profile fl;
	wchar_t wname[k_maximum_player_profile_name_length];
	s_player_profile profile;
	long profile_index = NONE;

	if (g_faberlive_profile_synced && g_faberlive_profile_index != NONE) return;
	if (!cfg || cfg->xbox_authentic) return;

	char const *gt_env = getenv("HALO_FABER_GAMERTAG");
	bool launched_with_fl_env = (gt_env && gt_env[0]) ||
		(getenv("HALO_FABER_COSMETICS_FILE") && getenv("HALO_FABER_COSMETICS_FILE")[0]) ||
		(getenv("HALO_FABER_COSMETICS_DIR") && getenv("HALO_FABER_COSMETICS_DIR")[0]);

	if (!oh2_faberlive_load_from_env(cfg->player_name, &fl) || !fl.has_gamertag) return;

	g_fl_cached = fl;
	g_fl_cached_valid = true;
	g_fl_has_account = launched_with_fl_env || (fl.has_gamertag && cfg->player_name[0] != '\0');
	if (!g_fl_connected_set)
	{
		g_fl_connected = g_fl_has_account;
		g_fl_connected_set = true;
	}

	fl_ascii_to_wchar(fl.gamertag, wname, NUMBEROF(wname));
	if (wname[0] == L'\0') return;

	memset(&profile, 0, sizeof(profile));
	if (!player_profile_get_by_name(wname, &profile, &profile_index) || profile_index == NONE)
	{
		profile_index = player_profile_new(_controller0, wname);
		if (profile_index != NONE && !player_profile_get(profile_index, &profile))
		{
			player_profile_initialize_default(&profile);
			wcsncpy_s(profile.name, NUMBEROF(profile.name), wname, _TRUNCATE);
		}
	}

	if (profile_index == NONE)
	{
		port_log("faberlive_profile: could not create/open local profile for '%s' (will retry)", fl.gamertag);
		return;
	}

	g_faberlive_profile_synced = true;
	g_faberlive_profile_index = profile_index;
	strncpy_s(profile.last_used_gamertag, sizeof(profile.last_used_gamertag), fl.gamertag, _TRUNCATE);

	if (fl.has_emblem)
	{
		/* Keep stock Halo 2 struct indices clamped in bounds as fallback; exact FaberLive atlas overrides at render time. */
		profile.appearance.emblem_info.foreground_emblem_index = (byte)fl_clamp_int(fl.fg_emblem, 0, 63);
		profile.appearance.emblem_info.background_emblem_index = (byte)fl_clamp_int(fl.bg_emblem, 0, 31);
		profile.appearance.emblem_info.flags.set(
			_emblem_info_flag_alternate_foreground_channel_off, !fl.secondary_layer);
		profile.appearance.change_color_index[2] = (e_player_color_index)fl.primary_color;
		profile.appearance.change_color_index[3] = (e_player_color_index)fl.secondary_color;
	}
	if (fl.has_armor)
	{
		profile.appearance.player_character_type =
			(e_player_character_type)oh2_faberlive_map_character_type(fl.armor_species);
		profile.appearance.change_color_index[0] = (e_player_color_index)fl.armor_primary_color;
		profile.appearance.change_color_index[1] = (e_player_color_index)fl.armor_secondary_color;
	}
	else if (fl.has_emblem)
	{
		profile.appearance.player_character_type = _player_character_type_masterchief;
		profile.appearance.change_color_index[0] = (e_player_color_index)fl.primary_color;
		profile.appearance.change_color_index[1] = (e_player_color_index)fl.background_color;
	}

	if (player_profile_save_blocking(profile_index, &profile))
	{
		global_preferences_set_last_used_player_profile(_controller0, wname);
		port_log("faberlive_profile: synced '%s' (idx=%ld acct=%d conn=%d char=%d fg=%d bg=%d sec=%d c=%d,%d,%d)",
			fl.gamertag, profile_index, g_fl_has_account ? 1 : 0, g_fl_connected ? 1 : 0,
			(int)profile.appearance.player_character_type,
			fl.fg_emblem, fl.bg_emblem, fl.secondary_layer ? 1 : 0,
			fl.primary_color, fl.secondary_color, fl.background_color);
	}
}

#endif // OPENH2_UNIT_TEST
