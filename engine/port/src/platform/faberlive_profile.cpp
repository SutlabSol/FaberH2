#include "faberlive_profile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fl_clamp_int(int v, int lo, int hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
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

bool oh2_faberlive_parse_cosmetics_text(char const *text, s_oh2_faberlive_profile *out_profile)
{
	bool parsed_any = false;
	char const *p = text;

	if (!out_profile) return false;
	if (!text) return false;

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
				out_profile->fg_emblem = fl_clamp_int(fg, 0, 63);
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

#ifndef OPENH2_UNIT_TEST

#include "cseries/cseries.h"
#include "input/controllers.h"
#include "main/game_preferences.h"
#include "port/port_runtime.h"
#include "saved_games/player_profile.h"
#include "saved_games/saved_game_files.h"

#include <wchar.h>

static bool g_faberlive_profile_synced = false;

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

void oh2_faberlive_sync_profile_once(void)
{
	port_config const *cfg = port_get_config();
	s_oh2_faberlive_profile fl;
	wchar_t wname[k_maximum_player_profile_name_length];
	s_player_profile profile;
	long profile_index = NONE;

	if (g_faberlive_profile_synced) return;
	if (!cfg || cfg->xbox_authentic) return;
	if (!oh2_faberlive_load_from_env(cfg->player_name, &fl) || !fl.has_gamertag) return;

	g_faberlive_profile_synced = true;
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
		port_log("faberlive_profile: could not create/open local profile for '%s'", fl.gamertag);
		return;
	}

	strncpy_s(profile.last_used_gamertag, sizeof(profile.last_used_gamertag), fl.gamertag, _TRUNCATE);

	if (fl.has_emblem)
	{
		profile.appearance.emblem_info.foreground_emblem_index = (byte)fl.fg_emblem;
		profile.appearance.emblem_info.background_emblem_index = (byte)fl.bg_emblem;
		profile.appearance.emblem_info.flags.set(
			_emblem_info_flag_alternate_foreground_channel_off, !fl.secondary_layer);
		profile.appearance.change_color_index[2] = (e_player_color_index)fl.primary_color;
		profile.appearance.change_color_index[3] = (e_player_color_index)fl.secondary_color;
	}
	if (fl.has_armor)
	{
		profile.appearance.player_character_type = fl.armor_species
			? _player_character_type_elite : _player_character_type_spartan;
		profile.appearance.change_color_index[0] = (e_player_color_index)fl.armor_primary_color;
		profile.appearance.change_color_index[1] = (e_player_color_index)fl.armor_secondary_color;
	}
	else if (fl.has_emblem)
	{
		profile.appearance.change_color_index[0] = (e_player_color_index)fl.primary_color;
		profile.appearance.change_color_index[1] = (e_player_color_index)fl.background_color;
	}

	if (player_profile_save_blocking(profile_index, &profile))
	{
		global_preferences_set_last_used_player_profile(_controller0, wname);
		port_log("faberlive_profile: synced '%s' (fg=%d bg=%d sec=%d c=%d,%d,%d)",
			fl.gamertag, fl.fg_emblem, fl.bg_emblem, fl.secondary_layer ? 1 : 0,
			fl.primary_color, fl.secondary_color, fl.background_color);
	}
}

#endif // OPENH2_UNIT_TEST
