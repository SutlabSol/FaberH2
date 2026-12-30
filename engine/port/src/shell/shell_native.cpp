#define OPENH2_RAW_WIN32_FILE_IO
#include "cseries/cseries.h"
#include "cache/physical_memory_map.h"
#include "cseries/cseries_windows_debug.h"
#include "game/game.h"
#include "game/players.h"
#include "cutscene/cinematics.h"
#include "interface/user_interface_controller.h"
#include "main/main.h"
#include "memory/data.h"
#include "networking/online/voice_xbox.h"
#include "saved_games/player_profile.h"
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include "../physics/havok_native_bridge.h"
#include "../networking/network_compat.h"
#include "port/xiso_reader.h"
#include "../platform/iso_setup_ui.h"
#include "../platform/faberlive_profile.h"
#include "port_version.h"
#include "../config/config_toml.h"
#include "../config/options_overlay.h"
#include "../networking/ares_live_client.h"
#include "../networking/ed25519.h"
#include "../networking/halostats_telemetry.h" /* port: halo07 achievement telemetry */
#include "../networking/master_browser.h"
#include "../networking/mp_sync.h"
#include "../content/custom_map_manager.h" /* port: halo07 custom map discovery */
#include "rasterizer/xbox/rasterizer_xbox_main.h"
#include "shell/shell.h"
#include "shell/shell_xbox.h"
#include "sound/sound_xbox_shell.h"

#include <xtl.h>
extern "C" {
__declspec(dllimport) unsigned int __stdcall timeBeginPeriod(unsigned int uPeriod);
__declspec(dllimport) unsigned int __stdcall timeEndPeriod(unsigned int uPeriod);
}
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <ctype.h>

/* ---------- globals */

window_data window_globals;

static port_config g_port_cfg;
static char g_command_line[256] = { 0 };

port_config *port_get_config(void)
{
	return &g_port_cfg;
}

long port_network_get_active_executable_type(void)
{
	return oh2_network_get_local_executable_type((oh2_network_compat_mode)g_port_cfg.network_compat_mode);
}

/* port: MCC 1.3248.0.0 camera FOV & centered crosshair query hooks */
bool port_camera_get_field_of_view(long /*user_index*/, float *out_fov_radians)
{
	if (g_port_cfg.xbox_authentic || g_port_cfg.fov_degrees < 1.0f || cinematic_in_progress())
		return false;
	float deg = g_port_cfg.fov_degrees;
	if (deg < 55.0f) deg = 55.0f;
	else if (deg > 120.0f) deg = 120.0f;
	if (out_fov_radians)
		*out_fov_radians = deg * (3.14159265358979323846f / 180.0f);
	return true;
}

bool port_camera_use_centered_crosshair(long /*user_index*/)
{
	return !g_port_cfg.xbox_authentic && g_port_cfg.centered_crosshair;
}

void port_log(char const *format, ...)
{
	char buf[2048];
	va_list args;
	va_start(args, format);
	_vsnprintf_s(buf, sizeof(buf), _TRUNCATE, format, args);
	va_end(args);
	fprintf(stdout, "[FaberH2] %s\n", buf);
	fflush(stdout);
}

void port_request_exit(void)
{
	g_port_cfg.exit_requested = true;
}

bool port_is_exit_requested(void)
{
	return g_port_cfg.exit_requested;
}

void port_set_current_map(char const *map_name)
{
	_snprintf_s(g_port_cfg.current_map, sizeof(g_port_cfg.current_map), _TRUNCATE, "%s", map_name ? map_name : "");
}

static volatile long g_cinematic_camera_cut_serial = 0;

void port_notify_cinematic_camera_cut(void)
{
	InterlockedIncrement(&g_cinematic_camera_cut_serial);
}

uint32_t port_get_cinematic_camera_cut_serial(void)
{
	return (uint32_t)g_cinematic_camera_cut_serial;
}

void port_on_frame_presented(void)
{
	extern bool main_game_loaded_map(void);
	extern bool main_game_loaded_pregame(void);
	extern bool main_game_change_in_progress(void);
	extern bool main_halted_with_errors(void);
	extern char const *error_get(void);
	extern void main_exit_game(void);
	extern long cache_files_get_total_tags_size(void);
	extern bool user_interface_storage_io_in_progress(void);
	extern bool user_interface_active_map_switch_preventing_dialog(void);

	static bool s_logged_halted_error = false;
	static bool s_logged_map_loaded = false;
	static bool s_launched_initial_map = false;
	static bool s_test_browser_opened = false;

	g_port_cfg.frames_presented++;
	if (!s_test_browser_opened && g_port_cfg.test_browser && !g_port_cfg.xbox_authentic && g_port_cfg.frames_presented >= 28)
	{
		if (g_port_cfg.test_browser_preview)
		{
			oh2_browser_seed_test_preview_entries();
		}
		oh2_browser_set_visible(true);
		s_test_browser_opened = true;
	}
	if (!g_port_cfg.debug_console)
	{
		extern bool g_terminal_render_enable;
		extern bool *console_status_render;
		g_terminal_render_enable = false;
		if (console_status_render) *console_status_render = false;
	}
	if (g_port_cfg.dedicated)
	{
		oh2_dedicated_tick();
		if (g_port_cfg.ares_url[0]) oh2_ares_host_tick();
	}
	else
	{
		if (oh2_listen_host_is_active())
		{
			oh2_listen_host_tick();
			if (g_port_cfg.ares_url[0]) oh2_ares_host_tick();
		}
		if (oh2_mp_client_is_active())
		{
			oh2_mp_client_tick();
		}
	}

	if (!s_launched_initial_map && g_port_cfg.initial_map[0] && g_port_cfg.frames_presented >= 2 && !main_game_change_in_progress())
	{
		if (_stricmp(g_port_cfg.initial_map, "mainmenu") == 0)
		{
			s_launched_initial_map = true;
		}
		else
		{
			extern void main_game_launch(char const *map_name);
			extern void main_game_launch_set_multiplayer_splitscreen_count(long splitscreen_count);
			extern void main_game_launch_set_multiplayer_variant(char const *variant_name);
			extern void main_game_launch_set_difficulty(long difficulty);
			extern void main_game_launch_set_coop_player_count(long coop_player_count);
			s_launched_initial_map = true;
			char const *m = g_port_cfg.initial_map;
			bool is_coop = false;
			bool is_campaign = false;
			if (g_port_cfg.game_mode[0])
			{
				is_coop = (_stricmp(g_port_cfg.game_mode, "coop") == 0 || _stricmp(g_port_cfg.game_mode, "co-op") == 0);
				is_campaign = is_coop || (_stricmp(g_port_cfg.game_mode, "campaign") == 0);
			}
			else
			{
				is_campaign = (m[0] >= '0' && m[0] <= '9' && m[1] >= '0' && m[1] <= '9');
			}
			if (!is_campaign)
			{
				main_game_launch_set_multiplayer_splitscreen_count(1);
				main_game_launch_set_multiplayer_variant(g_port_cfg.variant_name[0] ? g_port_cfg.variant_name : "slayer");
			}
			else
			{
				long diff = g_port_cfg.difficulty;
				if (diff < 0 || diff > 3) diff = 1; /* Normal */
				main_game_launch_set_difficulty(diff);
				if (is_coop)
				{
					if (!g_port_cfg.xbox_authentic && (g_port_cfg.dedicated || g_port_cfg.connect_address[0] || g_port_cfg.max_players > 2))
					{
						extern void main_game_launch_set_online_coop(void);
						main_game_launch_set_online_coop();
					}
					else
					{
						main_game_launch_set_coop_player_count(2);
					}
				}
			}
			port_log("Launching requested map '%s' (mode=%s, diff=%ld, variant='%s', max_players=%d)...",
				m, is_coop ? "coop" : (is_campaign ? "campaign" : "multiplayer"),
				g_port_cfg.difficulty,
				g_port_cfg.variant_name[0] ? g_port_cfg.variant_name : "slayer",
				g_port_cfg.max_players);
			main_game_launch(m);
		}
	}

	if (g_port_cfg.test_fire && g_port_cfg.current_map[0] && _stricmp(g_port_cfg.current_map, "mainmenu") != 0)
	{
		if (g_port_cfg.frames_presented == 140)
		{
			port_log("test_fire: pressing fire (LMB) + jump (SPACE)");
			port_input_on_mouse_button(0, true);
			port_input_on_key(VK_SPACE, true, 0);
		}
		else if (g_port_cfg.frames_presented == 150)
		{
			port_log("test_fire: releasing fire (LMB) + jump (SPACE)");
			port_input_on_mouse_button(0, false);
			port_input_on_key(VK_SPACE, false, 0);
		}
	}

	if (main_halted_with_errors() && !s_logged_halted_error)
	{
		s_logged_halted_error = true;
		port_log("ERROR STATE (main_halted_with_errors): %s", error_get());
	}

	if (main_game_loaded_map() && !s_logged_map_loaded)
	{
		s_logged_map_loaded = true;
		port_log("map loaded summary: map='%s', tags_size=%ld",
			g_port_cfg.current_map[0] ? g_port_cfg.current_map : "<none>",
			cache_files_get_total_tags_size());
	}

	/* Direct --map launches leave local players with all-zero appearance (white-on-white emblem).
	 * Apply the saved player profile or stock Halo 2 default appearance once per loaded non-menu map. */
	static char s_appearance_map[128] = "";
	if (g_port_cfg.initial_map[0] &&
		g_port_cfg.current_map[0] &&
		_stricmp(g_port_cfg.current_map, "mainmenu") != 0 &&
		_stricmp(s_appearance_map, g_port_cfg.current_map) != 0 &&
		game_in_progress() &&
		player_data != NULL)
	{
		oh2_faberlive_sync_profile_once();
		bool applied_any = false;
		c_data_iterator<player_datum> it;
		it.begin(player_data);
		while (it.next())
		{
			player_datum *pd = it.get_datum();
			if (!pd || !TEST_BIT(pd->flags, _player_active_in_game_bit) || pd->controller_index == k_no_controller)
				continue;
			s_player_appearance *app = &pd->configuration.appearance;
			bool is_all_zero =
				app->change_color_index[0] == _player_color_00 &&
				app->change_color_index[1] == _player_color_00 &&
				app->change_color_index[2] == _player_color_00 &&
				app->change_color_index[3] == _player_color_00 &&
				app->emblem_info.foreground_emblem_index == 0 &&
				app->emblem_info.background_emblem_index == 0;
			if (!is_all_zero)
				continue;

			s_player_profile profile;
			long profile_index = NONE;
			user_interface_controller_get_player_profile(pd->controller_index, &profile, &profile_index);
			s_player_appearance const *src = &profile.appearance;
			bool src_nonzero = (profile_index != NONE) && (
				!(src->change_color_index[0] == _player_color_00) ||
				!(src->change_color_index[1] == _player_color_00) ||
				!(src->change_color_index[2] == _player_color_00) ||
				!(src->change_color_index[3] == _player_color_00) ||
				src->emblem_info.foreground_emblem_index != 0 ||
				src->emblem_info.background_emblem_index != 0);
			if (src_nonzero)
			{
				*app = profile.appearance;
				if (pd->configuration.name[0] == L'\0' && profile.name[0] != L'\0')
				{
					wcsncpy_s(pd->configuration.name, NUMBEROF(pd->configuration.name), profile.name, _TRUNCATE);
				}
			}
			else
			{
				app->change_color_index[0] = k_default_primary_color;
				app->change_color_index[1] = k_default_secondary_color;
				app->change_color_index[2] = k_default_tertiary_color;
				app->change_color_index[3] = k_default_quaternary_color;
				app->emblem_info.foreground_emblem_index = 0;
				app->emblem_info.background_emblem_index = 0;
			}
			if (pd->unit_index != NONE)
			{
				player_copy_object_appearance(it.get_index(), pd->unit_index);
			}
			applied_any = true;
		}
		if (applied_any)
		{
			_snprintf_s(s_appearance_map, sizeof(s_appearance_map), _TRUNCATE, "%s", g_port_cfg.current_map);
		}
	}

	bool const interactive_log_throttle = (!g_port_cfg.headless && g_port_cfg.max_frames == 0);
	long const log_stride = interactive_log_throttle ? 120L : 10L;
	if (g_port_cfg.frames_presented == 1 || (g_port_cfg.frames_presented % log_stride) == 0)
	{
		extern void vk_renderer_get_stats(long *out_ui_quads, long *out_text_quads, long *out_textures_uploaded);
		extern void vk_renderer_get_3d_stats(long *out_world_draws, long *out_world_tris, long *out_sky_draws);
		long ui_q = 0, txt_q = 0, tex_up = 0;
		long d3d = 0, tri = 0, sky = 0;
		vk_renderer_get_stats(&ui_q, &txt_q, &tex_up);
		vk_renderer_get_3d_stats(&d3d, &tri, &sky);
		port_log("frame %ld presented (map='%s', loaded=%d, pregame=%d, pending=%d, ui_io=%d, ui_dlg=%d, d3d=%ld, tri=%ld, sky=%ld, ui_q=%ld, txt_q=%ld, tex_up=%ld)",
			g_port_cfg.frames_presented,
			g_port_cfg.current_map[0] ? g_port_cfg.current_map : "<none>",
			(int)main_game_loaded_map(),
			(int)main_game_loaded_pregame(),
			(int)main_game_change_in_progress(),
			(int)user_interface_storage_io_in_progress(),
			(int)user_interface_active_map_switch_preventing_dialog(),
			d3d, tri, sky, ui_q, txt_q, tex_up);
	}

	if (g_port_cfg.dump_trace_path[0] && g_port_cfg.frames_presented > 0)
	{
		extern unsigned long get_random_seed(void);
		extern long game_time_get(void);
		static FILE *s_trace_fp = NULL;
		static bool s_trace_opened = false;
		static long s_trace_count = 0;
		if (!s_trace_opened)
		{
			s_trace_opened = true;
			s_trace_fp = fopen(g_port_cfg.dump_trace_path, "wb");
			if (s_trace_fp)
			{
				fprintf(s_trace_fp,
					"{\n  \"schema\": 1,\n  \"tool\": \"simulation\",\n"
					"  \"source_revision\": \"openh2-v%s\",\n"
					"  \"configuration\": { \"platform\": \"win32-x86\", \"net_mode\": \"%s\" },\n"
					"  \"seed\": 0,\n"
					"  \"settings\": { \"hz\": 30 },\n"
					"  \"records\": [\n",
					OPENH2_VERSION_STRING,
					oh2_network_compat_mode_to_string((oh2_network_compat_mode)g_port_cfg.network_compat_mode));
			}
		}
		if (s_trace_fp)
		{
			long gtime = (main_game_loaded_map() || main_game_loaded_pregame()) ? game_time_get() : 0;
			unsigned long rseed = (main_game_loaded_map() || main_game_loaded_pregame()) ? get_random_seed() : 0;
			char const *mname = g_port_cfg.current_map[0] ? g_port_cfg.current_map : "none";
			fprintf(s_trace_fp,
				"%s    { \"tick\": %ld, \"inputs\": { \"frame\": %ld }, \"map\": \"%s\", \"loaded\": %d, \"pregame\": %d, \"game_time\": %ld, \"random_seed\": %lu }",
				s_trace_count > 0 ? ",\n" : "",
				g_port_cfg.frames_presented,
				g_port_cfg.frames_presented,
				mname,
				(int)main_game_loaded_map(),
				(int)main_game_loaded_pregame(),
				gtime,
				rseed);
			s_trace_count++;
			if (g_port_cfg.max_frames > 0 && g_port_cfg.frames_presented >= g_port_cfg.max_frames)
			{
				fprintf(s_trace_fp, "\n  ]\n}\n");
				fclose(s_trace_fp);
				s_trace_fp = NULL;
				port_log("trace: wrote %ld simulation records to '%s'", s_trace_count, g_port_cfg.dump_trace_path);
			}
		}
	}

	if (g_port_cfg.bench_vehicles_path[0] != '\0')
	{
		oh2_bench_vehicles_on_tick();
	}

	if (g_port_cfg.max_frames > 0 && g_port_cfg.frames_presented == g_port_cfg.max_frames)
	{
		oh2_havok_trace_flush_and_close();
		port_log("reached --max-frames %ld, requesting clean exit", g_port_cfg.max_frames);
		g_port_cfg.exit_requested = true;
		main_exit_game();
	}
	else if (g_port_cfg.max_frames > 0 && g_port_cfg.frames_presented >= g_port_cfg.max_frames + 2)
	{
		port_log("FATAL: trapped in halt/crash loop; last errors:\n%s", error_get());
		rasterizer_dispose();
		physical_memory_dispose();
		xiso_unmount();
		ExitProcess(4);
	}
}

void port_ensure_parent_dirs(char const *host_file_path)
{
	if (!host_file_path || !host_file_path[0]) return;
	char tmp[512];
	_snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s", host_file_path);
	for (char *p = tmp; *p; p++)
	{
		if (*p == '\\' || *p == '/')
		{
			char saved = *p;
			*p = '\0';
			if (p > tmp && !(p == tmp + 2 && tmp[1] == ':'))
			{
				CreateDirectoryA(tmp, NULL);
			}
			*p = saved;
		}
	}
}

static bool is_reserved_win32_device_name(char const *seg, size_t seg_len)
{
	/* Strip trailing spaces/dots and optional extension before comparing */
	while (seg_len > 0 && (seg[seg_len - 1] == ' ' || seg[seg_len - 1] == '.')) seg_len--;
	size_t base_len = seg_len;
	for (size_t i = 0; i < seg_len; i++)
	{
		if (seg[i] == '.') { base_len = i; break; }
	}
	if (base_len == 3)
	{
		if (_strnicmp(seg, "CON", 3) == 0 || _strnicmp(seg, "PRN", 3) == 0 ||
			_strnicmp(seg, "AUX", 3) == 0 || _strnicmp(seg, "NUL", 3) == 0)
			return true;
	}
	else if (base_len == 4)
	{
		if ((_strnicmp(seg, "COM", 3) == 0 || _strnicmp(seg, "LPT", 3) == 0) &&
			seg[3] >= '1' && seg[3] <= '9')
			return true;
	}
	return false;
}

static bool is_safe_relative_subpath(char const *rel)
{
	if (!rel) return false;
	if (!rel[0]) return true;
	char const *seg_start = rel;
	for (size_t i = 0; ; i++)
	{
		unsigned char c = (unsigned char)rel[i];
		if (c == '\\' || c == '/' || c == '\0')
		{
			size_t seg_len = (size_t)((rel + i) - seg_start);
			if (seg_len == 1 && seg_start[0] == '.') return false;
			if (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.') return false;
			if (seg_len > 0 && is_reserved_win32_device_name(seg_start, seg_len)) return false;
			if (c == '\0') break;
			seg_start = rel + i + 1;
		}
		else
		{
			if (c < 0x20 || c == ':') return false;
		}
	}
	return true;
}

static bool path_is_within_root(char const *candidate, char const *root)
{
	if (!candidate || !candidate[0] || !root || !root[0]) return false;
	char cand_full[512] = "";
	char root_full[512] = "";
	DWORD cn = GetFullPathNameA(candidate, sizeof(cand_full), cand_full, NULL);
	DWORD rn = GetFullPathNameA(root, sizeof(root_full), root_full, NULL);
	if (cn == 0 || cn >= sizeof(cand_full) || rn == 0 || rn >= sizeof(root_full)) return false;
	while (rn > 3 && (root_full[rn - 1] == '\\' || root_full[rn - 1] == '/')) root_full[--rn] = '\0';
	while (cn > 3 && (cand_full[cn - 1] == '\\' || cand_full[cn - 1] == '/')) cand_full[--cn] = '\0';
	if (cn < rn) return false;
	if (_strnicmp(cand_full, root_full, rn) != 0) return false;
	if (cn == rn) return true;
	return cand_full[rn] == '\\' || cand_full[rn] == '/' || (rn == 3 && root_full[2] == '\\');
}

static bool is_safe_map_or_variant_name(std::string const &s)
{
	if (s.empty() || s.size() > 63) return false;
	if (s[0] == '.' || s[0] == ' ') return false;
	for (size_t i = 0; i < s.size(); i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' '))
			return false;
	}
	return true;
}

bool port_translate_path_ex(char const *xbox_path, bool for_write, char *out_path, size_t out_size, bool *out_is_game_volume)
{
	if (out_is_game_volume) *out_is_game_volume = false;
	if (!xbox_path || !out_path || out_size == 0) return false;
	out_path[0] = '\0';

	/* Reject UNC paths, Win32 device prefixes, and control characters */
	if ((xbox_path[0] == '\\' && xbox_path[1] == '\\') || (xbox_path[0] == '/' && xbox_path[1] == '/'))
		return false;

	char const *user_root = g_port_cfg.user_dir[0] ? g_port_cfg.user_dir : ".";
	char const *game_root = g_port_cfg.game_dir;

	char drive = 0;
	char const *rest = xbox_path;
	if (isalpha((unsigned char)xbox_path[0]) && xbox_path[1] == ':' && (xbox_path[2] == '\\' || xbox_path[2] == '/' || xbox_path[2] == '\0'))
	{
		drive = (char)tolower((unsigned char)xbox_path[0]);
		rest = xbox_path + 2;
		while (*rest == '\\' || *rest == '/') rest++;
	}

	if (drive == 't' || drive == 'u' || drive == 'z' || drive == 'n')
	{
		if (!is_safe_relative_subpath(rest)) return false;
		char const *sub = "user";
		if (drive == 't') sub = "title";
		else if (drive == 'u') sub = "user";
		else if (drive == 'z') sub = "cache_z";
		else if (drive == 'n') sub = "cache_n";

		char root_sub[512] = "";
		if (_snprintf_s(root_sub, sizeof(root_sub), _TRUNCATE, "%s\\%s", user_root, sub) < 0)
			return false;
		int nw = rest[0]
			? _snprintf_s(out_path, out_size, _TRUNCATE, "%s\\%s", root_sub, rest)
			: _snprintf_s(out_path, out_size, _TRUNCATE, "%s", root_sub);
		if (nw < 0) { out_path[0] = '\0'; return false; }
		for (char *p = out_path; *p; p++) { if (*p == '/') *p = '\\'; }
		if (!path_is_within_root(out_path, root_sub)) { out_path[0] = '\0'; return false; }
		return true;
	}

	if (drive == 'd' || drive == 0)
	{
		while (*rest == '\\' || *rest == '/') rest++;
		if (!is_safe_relative_subpath(rest)) return false;
		if (!for_write && g_port_cfg.mcc_mode && mcc_content_is_active())
		{
			if (mcc_content_resolve_font_path(xbox_path, out_path, out_size))
			{
				if (out_is_game_volume) *out_is_game_volume = false;
				return true;
			}
		}
		char const *root = NULL;
		char root_buf[512] = "";
		if (for_write)
		{
			if (out_is_game_volume) *out_is_game_volume = false;
			if (_snprintf_s(root_buf, sizeof(root_buf), _TRUNCATE, "%s\\logs", user_root) < 0) return false;
			root = root_buf;
		}
		else
		{
			if (out_is_game_volume) *out_is_game_volume = true;
			if (game_root && game_root[0])
			{
				root = game_root;
			}
			else
			{
				if (_snprintf_s(root_buf, sizeof(root_buf), _TRUNCATE, "%s\\logs", user_root) < 0) return false;
				root = root_buf;
			}
		}
		int nw = rest[0]
			? _snprintf_s(out_path, out_size, _TRUNCATE, "%s\\%s", root, rest)
			: _snprintf_s(out_path, out_size, _TRUNCATE, "%s", root);
		if (nw < 0) { out_path[0] = '\0'; return false; }
		for (char *p = out_path; *p; p++) { if (*p == '/') *p = '\\'; }
		if (!path_is_within_root(out_path, root)) { out_path[0] = '\0'; return false; }
		if (!for_write && !g_port_cfg.mcc_mode && mcc_content_is_active() &&
			GetFileAttributesA(out_path) == INVALID_FILE_ATTRIBUTES)
		{
			char mcc_font[512] = "";
			if (mcc_content_resolve_font_path(xbox_path, mcc_font, sizeof(mcc_font)))
			{
				_snprintf_s(out_path, out_size, _TRUNCATE, "%s", mcc_font);
				if (out_is_game_volume) *out_is_game_volume = false;
			}
		}
		return true;
	}

	/* Non-Xbox host drive (e.g. C:\): permit ONLY canonical paths strictly inside approved roots */
	if (!is_safe_relative_subpath(rest)) return false;
	char cand[512] = "";
	DWORD fn = GetFullPathNameA(xbox_path, sizeof(cand), cand, NULL);
	if (fn == 0 || fn >= sizeof(cand)) return false;

	bool allowed = path_is_within_root(cand, user_root);
	if (!allowed && !for_write)
	{
		if (game_root && game_root[0] && path_is_within_root(cand, game_root)) allowed = true;
		else if (g_port_cfg.mcc_dir[0] && path_is_within_root(cand, g_port_cfg.mcc_dir)) allowed = true;
		else if (mcc_content_is_active())
		{
			char const *fd = mcc_content_get_fonts_dir();
			char const *md = mcc_content_get_maps_dir();
			if (fd && fd[0] && path_is_within_root(cand, fd)) allowed = true;
			else if (md && md[0] && path_is_within_root(cand, md)) allowed = true;
		}
		if (!allowed)
		{
			char custom_dir[512] = "";
			if (_snprintf_s(custom_dir, sizeof(custom_dir), _TRUNCATE, "%s\\custom_maps", user_root) >= 0 &&
				path_is_within_root(cand, custom_dir))
				allowed = true;
		}
	}
	if (!allowed)
	{
		out_path[0] = '\0';
		return false;
	}
	if (_snprintf_s(out_path, out_size, _TRUNCATE, "%s", cand) < 0)
	{
		out_path[0] = '\0';
		return false;
	}
	return true;
}

bool port_translate_path(char const *xbox_path, char *out_path, size_t out_size, bool *out_is_game_volume)
{
	return port_translate_path_ex(xbox_path, false, out_path, out_size, out_is_game_volume);
}

static void init_user_dirs(void)
{
	char const *root = g_port_cfg.user_dir[0] ? g_port_cfg.user_dir : ".";
	CreateDirectoryA(root, NULL);
	char sub[512];
	char const *names[] = { "title", "user", "cache_z", "cache_n", "logs" };
	for (int i = 0; i < 5; i++)
	{
		_snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s\\%s", root, names[i]);
		CreateDirectoryA(sub, NULL);
	}
}

static LONG WINAPI unhandled_filter(EXCEPTION_POINTERS *ep)
{
	if (ep && ep->ExceptionRecord)
	{
		port_log("UNHANDLED EXCEPTION code=0x%08lX addr=0x%p",
			ep->ExceptionRecord->ExceptionCode,
			ep->ExceptionRecord->ExceptionAddress);
	}
	return EXCEPTION_EXECUTE_HANDLER;
}

/* ---------- XMemAlloc family */

extern "C" {

void *WINAPI XMemAlloc_Internal(SIZE_T dwSize, DWORD)
{
	return _aligned_malloc(dwSize ? dwSize : 1, 16);
}

void WINAPI XMemFree_Internal(void *pAddress, DWORD)
{
	if (pAddress) _aligned_free(pAddress);
}

SIZE_T WINAPI XMemSize_Internal(void *pAddress, DWORD)
{
	if (!pAddress) return 0;
	return _aligned_msize(pAddress, 16, 0);
}

void *WINAPI XMemAlloc(SIZE_T dwSize, DWORD dwAllocAttributes)
{
	XALLOC_ATTRIBUTES *attr = (XALLOC_ATTRIBUTES *)&dwAllocAttributes;
	switch (attr->dwAllocatorId)
	{
	case eXALLOCAllocatorId_DSOUND:
		return shell_sound_memory_allocate(dwSize, *attr);
	case eXALLOCAllocatorId_XVOICE:
	case eXALLOCAllocatorId_XHV:
		return voice_memory_allocate(dwSize, *attr);
	default:
		return XMemAlloc_Internal(dwSize, dwAllocAttributes);
	}
}

void WINAPI XMemFree(void *pAddress, DWORD dwAllocAttributes)
{
	XALLOC_ATTRIBUTES *attr = (XALLOC_ATTRIBUTES *)&dwAllocAttributes;
	switch (attr->dwAllocatorId)
	{
	case eXALLOCAllocatorId_DSOUND:
		shell_sound_memory_free(pAddress, *attr);
		break;
	case eXALLOCAllocatorId_XVOICE:
	case eXALLOCAllocatorId_XHV:
		voice_memory_free(pAddress, *attr);
		break;
	default:
		XMemFree_Internal(pAddress, dwAllocAttributes);
		break;
	}
}

SIZE_T WINAPI XMemSize(void *pAddress, DWORD dwAllocAttributes)
{
	XALLOC_ATTRIBUTES *attr = (XALLOC_ATTRIBUTES *)&dwAllocAttributes;
	switch (attr->dwAllocatorId)
	{
	case eXALLOCAllocatorId_DSOUND:
		return shell_sound_memory_size(pAddress, *attr);
	case eXALLOCAllocatorId_XVOICE:
	case eXALLOCAllocatorId_XHV:
		return voice_memory_size(pAddress, *attr);
	default:
		return XMemSize_Internal(pAddress, dwAllocAttributes);
	}
}

void *WINAPI XMemAllocDefault(SIZE_T dwSize, DWORD dwAllocAttributes) { return XMemAlloc_Internal(dwSize, dwAllocAttributes); }
void  WINAPI XMemFreeDefault(void *pAddress, DWORD dwAllocAttributes) { XMemFree_Internal(pAddress, dwAllocAttributes); }
SIZE_T WINAPI XMemSizeDefault(void *pAddress, DWORD dwAllocAttributes) { return XMemSize_Internal(pAddress, dwAllocAttributes); }

} // extern "C"

/* ---------- shell_xbox.h implementation */

bool shell_platform_initialize(void) { return true; }
void shell_platform_verify(void) {}
void shell_platform_dispose(void) {}
void shell_screen_pause(bool) {}

char *shell_get_command_line(void)
{
	return g_command_line;
}

void shell_idle(void)
{
	if (!g_port_cfg.headless)
	{
		extern void vk_renderer_pump_messages(void);
		vk_renderer_pump_messages();
	}
	if (g_port_cfg.dedicated)
	{
		oh2_dedicated_tick();
		if (g_port_cfg.ares_url[0]) oh2_ares_host_tick();
	}
	else
	{
		if (oh2_listen_host_is_active())
		{
			oh2_listen_host_tick();
			if (g_port_cfg.ares_url[0]) oh2_ares_host_tick();
		}
		if (oh2_mp_client_is_active())
		{
			oh2_mp_client_tick();
		}
	}

	if (port_is_exit_requested())
	{
		main_exit_game();
	}
}

e_shell_user_choice shell_ask_user(char const *message, char const *caption, e_shell_user_query)
{
	port_log("shell_ask_user [%s]: %s", caption ? caption : "", message ? message : "");
	return _shell_user_cancel;
}

bool shell_check_version(void)
{
	return true;
}

bool shell_get_system_identifier(char *string, long string_length)
{
	if (!string || string_length <= 0) return false;
	_snprintf_s(string, (size_t)string_length, _TRUNCATE, "openh2-native");
	return true;
}

static int run_self_test_crypto(void)
{
	bool crypto_ok = oh2_ed25519_selftest();
	uint8_t test_seed[32];
	memset(test_seed, 0x42, sizeof(test_seed));
	uint8_t test_tok[16];
	memset(test_tok, 0x11, sizeof(test_tok));
	std::vector<uint8_t> hl = oh2_listing_make(
		test_seed, k_openh2_network_version,
		(uint8_t)(k_listing_flag_open | k_listing_flag_dedicated),
		7, 1700000000u, test_tok, 4, 16, 1,
		"Test Ded", "lockout", "slayer", k_openh2_game_id_openh2);
	oh2_listing_info li;
	bool hl_ok = oh2_listing_parse_and_verify(hl.data(), hl.size(), &li) &&
		li.is_dedicated && li.map == "lockout" && li.name == "Test Ded" && li.kind == k_openh2_game_id_openh2;
	hl[hl.size() - 1] ^= 0xFF;
	bool tamper_rejected = !oh2_listing_parse_and_verify(hl.data(), hl.size(), &li);
	port_log("self-test-crypto: ed25519=%s, hl_listing=%s, tamper_rejected=%s",
		crypto_ok ? "PASS" : "FAIL",
		hl_ok ? "PASS" : "FAIL",
		tamper_rejected ? "PASS" : "FAIL");
	return (crypto_ok && hl_ok && tamper_rejected) ? 0 : 1;
}

static int run_list_servers(char const *master_url, char const *master_key)
{
	std::vector<oh2_server_entry> servers;
	oh2_browser_stats bst;
	if (!oh2_browser_fetch_servers(master_url, master_key, &servers, &bst))
	{
		port_log("list-servers: FAILED (%s)", bst.error.c_str());
		return 1;
	}
	port_log("list-servers: master_key_id=%s sig_verified=%d accepted=%d rejected_p2p=%d rejected_wrong_game=%d rejected_bad_sig=%d",
		bst.master_key_id.c_str(), (int)bst.master_sig_verified, bst.accepted,
		bst.rejected_p2p, bst.rejected_wrong_game, bst.rejected_bad_sig);
	for (size_t k = 0; k < servers.size(); k++)
	{
		oh2_server_entry const &srv = servers[k];
		port_log("  [%u] game_id=%d dedicated=%d reachable=%d name='%s' map='%s' variant='%s' players=%d/%d addr='%s' host_key=%s",
			(unsigned)k, srv.game_id, (int)srv.dedicated, (int)srv.reachable,
			srv.name.c_str(), srv.map.c_str(), srv.variant.c_str(),
			srv.players, srv.max_players, srv.address.c_str(), srv.host_key_id.c_str());
	}
	return 0;
}

static bool run_connect_udp(port_config *cfg, uint64_t *out_sync_token)
{
	if (out_sync_token) *out_sync_token = 0;
	oh2_join_result jr;
	char const *pname = (cfg->player_name[0]) ? cfg->player_name : "Spartan";
	if (!oh2_client_connect_udp(cfg->connect_address, pname, &jr))
	{
		port_log("client: connect failed (%s)", jr.error.c_str());
		return false;
	}
	if (out_sync_token) *out_sync_token = jr.sync_token;
	if (!cfg->initial_map[0] && !jr.map.empty() && is_safe_map_or_variant_name(jr.map))
	{
		_snprintf_s(cfg->initial_map, sizeof(cfg->initial_map), _TRUNCATE, "%s", jr.map.c_str());
	}
	if (!jr.variant.empty() && is_safe_map_or_variant_name(jr.variant))
	{
		_snprintf_s(cfg->variant_name, sizeof(cfg->variant_name), _TRUNCATE, "%s", jr.variant.c_str());
	}
	return true;
}

static int run_ares_test(char const *ares_url)
{
	return oh2_ares_run_self_test(ares_url) ? 0 : 1;
}

static bool run_ares_matchmake(port_config *cfg)
{
	return oh2_ares_matchmake_join(cfg);
}

static void print_usage(void)
{
	printf("FaberH2 Native v%s (target build 02.09.27.09809_TU1.5, Win32 x86)\n\n", OPENH2_VERSION_STRING);
	printf("Content options:\n");
	printf("  --extract-iso <path>        Extract Xbox Halo 2 ISO once to game-dir, save config, and launch\n");
	printf("  --game-dir <dir>            Extracted Xbox game directory (default: <exe_dir>\\game_data)\n");
	printf("  --mcc-dir <halo2_dir>       Path to MCC halo2 folder\n");
	printf("  --iso <path>                Xbox Halo 2 retail ISO (headless mounts; interactive extracts)\n");
	printf("  --user-dir <dir>            Isolated save/cache/log directory (default: <exe_dir>\\faberh2_user_data)\n");
	printf("  --config <path>             Path to config.toml (default: <user-dir>\\config.toml)\n");
	printf("  --player-name <name>        Local multiplayer player name (default: Spartan)\n");
	printf("  --list-maps                 List discovered MCC Halo 2 Classic maps and exit\n\n");
	printf("Launch / display options:\n");
	printf("  --map <name>                Initial map to launch (e.g. mainmenu, lockout, ascension)\n");
	printf("  --variant <name>            Multiplayer variant name (default: slayer)\n");
	printf("  --mode <campaign|coop|mp>   Override game mode (auto-detected by map name)\n");
	printf("  --max-players <n>           Max lobby players (2..16 MP, 2..8 Co-op)\n");
	printf("  --coop-iron                 Enable Iron death-revert rules in Campaign Co-op\n");
	printf("  --difficulty <0..3>         Campaign difficulty (0=Easy, 1=Normal, 2=Heroic, 3=Legendary)\n");
	printf("  --headless                  Run without Vulkan window or WinMM audio output\n");
	printf("  --max-frames <n>            Exit cleanly after presenting n frames\n");
	printf("  --screenshot <path>         Capture frame to BMP (use with --screenshot-frame <n>)\n");
	printf("  --screenshot-frame <n>      Frame number for --screenshot\n");
	printf("  --raw-mouse                 Enable direct raw mouse look radians (default)\n");
	printf("  --stick-mouse               Use legacy stick-emulated mouse look fallback\n");
	printf("  --retail-net                Advertise Retail Xbox Shipping type 4 (default)\n");
	printf("  --profile-net               Advertise legacy sep27 Profile type 3 fallback\n");
	printf("  --no-utility-cache          Disable persistent X/Y/Z utility-drive map cache\n");
	printf("  --dump-trace <path>         Write schema-v1 simulation trace JSON on exit\n");
	printf("  --physics-trace <path>      Write schema-v1 physics trace + anomaly summary JSON\n");
	printf("  --seed <u32>                Fix RNG seed for deterministic physics/spawn tests\n");
	printf("  --classic-superbounce       Enable opt-in classic H2 crouch-load seam bounce\n");
	printf("  --fps <0|30|60|120|144|240> Frame rate cap (30=stock default, 0=uncapped)\n");
	printf("  --interp / --no-interp      Enable/disable continuous sub-tick frame interpolation\n");
	printf("  --tu15-balance / --no-tu15-balance Enable/disable TU1.5 v1.1 MP tag/netpoint balance\n");
	printf("  --xbox-authentic            Authentic 2004 Xbox defaults (30 FPS, no interp, lowered crosshair, stock FOV)\n");
	printf("  --fov <0|55..120>           Horizontal FOV override in degrees (0=stock Xbox default)\n");
	printf("  --centered-crosshair        Enable MCC-style centered crosshair & weapon pitch offset\n");
	printf("  --lowered-crosshair         Use stock Xbox lowered crosshair\n");
	printf("  --res <WxH>                 Window resolution (e.g. 1280x720, 2560x1080)\n");
	printf("  --fullscreen / --windowed   Borderless fullscreen or windowed mode\n");
	printf("  --vsync / --no-vsync        Enable/disable Vulkan VSync (FIFO vs Immediate/Mailbox)\n\n");
	printf("Dedicated server & server browser (dedicated-only, no P2P listings):\n");
	printf("  --dedicated                 Run headless dedicated server + UDP responder\n");
	printf("  --port <n>                  UDP listen/remap base port (default: 11775 dedicated)\n");
	printf("  --server-name <name>        Server name advertised to master/clients\n");
	printf("  --instance <name>           Server instance ID suffix (default: main)\n");
	printf("  --master <url>              OpenCE multi-game master server URL (game_id=2)\n");
	printf("  --master-key <hex/b64>      Pinned master Ed25519 public key\n");
	printf("  --operator-key <path/hex>   Server operator Ed25519 private seed\n");
	printf("  --public-address <ip:port>  Explicit advertised address\n");
	printf("  --list-servers              Fetch and print verified dedicated servers and exit\n");
	printf("  --show-browser              Open the F2 server browser overlay on startup\n");
	printf("  --connect <ip:port>         Ping + Ed25519-verified UDP join and launch server map\n\n");
	printf("Ares Live matchmaking (Blam-Network/api src/ares_live):\n");
	printf("  --ares-url <url>            Ares Live HTTP/WebSocket base URL (default port 5088)\n");
	printf("  --ares-peer-id <id>         WebSocket signalling peer ID (8..128 chars)\n");
	printf("  --ares-xuid <u64>           Player XUID for Ares sessions/stats\n");
	printf("  --ares-matchmake            Discover session via Ares, query stats, and UDP join\n");
	printf("  --ares-test                 Run BLF self-test (and all endpoints if --ares-url set)\n\n");
	printf("Diagnostics:\n");
	printf("  --debug-console             Show profile-build console/error text overlay\n");
	printf("  --self-test-crypto          Verify SHA-256/512, Ed25519, and HL listing codec\n");
	printf("  --test-fire                 Inject synthetic fire+jump input at frames 140..150\n");
	printf("  -h, --help                  Show this help and exit\n");
}

static bool get_exe_dir(char *out, size_t out_size)
{
	if (!out || out_size == 0) return false;
	out[0] = '\0';
	char exe_path[512] = "";
	DWORD n = GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path));
	if (n == 0 || n >= sizeof(exe_path)) return false;
	char *last_sep = NULL;
	for (char *p = exe_path; *p; p++)
	{
		if (*p == '\\' || *p == '/') last_sep = p;
	}
	if (!last_sep) return false;
	if (last_sep == exe_path + 2 && exe_path[1] == ':') last_sep[1] = '\0';
	else *last_sep = '\0';
	_snprintf_s(out, out_size, _TRUNCATE, "%s", exe_path);
	return out[0] != '\0';
}

static void canonicalize_host_path(char *path, size_t cap)
{
	if (!path || !path[0] || cap == 0) return;
	char tmp[512] = "";
	DWORD n = GetFullPathNameA(path, (DWORD)sizeof(tmp), tmp, NULL);
	if (n > 0 && n < sizeof(tmp))
	{
		size_t len = strlen(tmp);
		while (len > 0 && tmp[len - 1] == '\\' && !(len == 3 && tmp[1] == ':'))
		{
			tmp[--len] = '\0';
		}
		_snprintf_s(path, cap, _TRUNCATE, "%s", tmp);
	}
}

static void persist_content_config(void)
{
	if (!g_port_cfg.config_path[0]) return;
	port_ensure_parent_dirs(g_port_cfg.config_path);
	oh2_user_settings s;
	oh2_config_capture_from_port_config(&g_port_cfg, &s);
	s.iso_path[0] = '\0';
	if (oh2_config_save_file(g_port_cfg.config_path, s))
	{
		port_log("config: saved content settings to '%s' (game_dir='%s', mcc_dir='%s')",
			g_port_cfg.config_path, g_port_cfg.game_dir, g_port_cfg.mcc_dir);
	}
	else
	{
		port_log("WARNING: failed to save config to '%s'", g_port_cfg.config_path);
	}
}

static int list_custom_maps_helper(char const *user_dir, char const *game_dir)
{
	oh2_custom_map_manager_init(user_dir, game_dir);
	oh2_custom_map_manager_start_synchronize();
	oh2_custom_map_manager_wait_idle();
	std::vector<oh2_custom_map_entry> custom_maps;
	oh2_custom_map_manager_list_entries(&custom_maps);
	if (!custom_maps.empty())
	{
		port_log("Discovered %u valid Halo 2 .map files (custom_map_manager):", (unsigned)custom_maps.size());
		for (size_t ci = 0; ci < custom_maps.size(); ci++)
		{
			port_log("  [%s] v%d build='%s' size=%llu fnv1a=%016llX (%s)",
				custom_maps[ci].name,
				(int)custom_maps[ci].engine_version,
				custom_maps[ci].build_number,
				(unsigned long long)custom_maps[ci].file_size,
				(unsigned long long)custom_maps[ci].content_fnv1a,
				custom_maps[ci].full_path);
		}
	}
	int found = (int)custom_maps.size();
	oh2_custom_map_manager_shutdown();
	return found;
}

static void try_join_session_helper(port_config *cfg)
{
	std::string jerr;
	if (!oh2_ares_join_session_by_id(cfg, cfg->join_session_id, &jerr))
	{
		port_log("WARNING: --join-session '%s' failed (%s); continuing to main menu",
			cfg->join_session_id, jerr.c_str());
	}
}

/* ---------- entry point called from shell_main.cpp */

int port_main(int argc, char **argv)
{
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	SetDllDirectoryA("");
	memset(&g_port_cfg, 0, sizeof(g_port_cfg));
	char exe_dir[512] = "";
	char default_game_dir[512] = "";
	if (get_exe_dir(exe_dir, sizeof(exe_dir)))
	{
		_snprintf_s(g_port_cfg.user_dir, sizeof(g_port_cfg.user_dir), _TRUNCATE, "%s\\faberh2_user_data", exe_dir);
		_snprintf_s(default_game_dir, sizeof(default_game_dir), _TRUNCATE, "%s\\game_data", exe_dir);
	}
	else
	{
		_snprintf_s(g_port_cfg.user_dir, sizeof(g_port_cfg.user_dir), _TRUNCATE, "faberh2_user_data");
		_snprintf_s(default_game_dir, sizeof(default_game_dir), _TRUNCATE, "game_data");
	}
	canonicalize_host_path(default_game_dir, sizeof(default_game_dir));

	_snprintf_s(g_port_cfg.variant_name, sizeof(g_port_cfg.variant_name), _TRUNCATE, "slayer");
	_snprintf_s(g_port_cfg.server_name, sizeof(g_port_cfg.server_name), _TRUNCATE, "FaberH2 Dedicated Server");
	_snprintf_s(g_port_cfg.instance_name, sizeof(g_port_cfg.instance_name), _TRUNCATE, "main");
	_snprintf_s(g_port_cfg.player_name, sizeof(g_port_cfg.player_name), _TRUNCATE, "Spartan");
	g_port_cfg.window_width = 1280;
	g_port_cfg.window_height = 720;
	g_port_cfg.fullscreen = false;
	g_port_cfg.vsync = true;
	g_port_cfg.fps_cap = 30;
	g_port_cfg.fps_mode = 30;
	g_port_cfg.frame_interpolation = false;
	g_port_cfg.fov_degrees = 0.0f;
	g_port_cfg.centered_crosshair = false;
	g_port_cfg.mouse_sensitivity = 1.0f;
	g_port_cfg.raw_mouse_aim = true;
	g_port_cfg.listen_port = 0;
	g_port_cfg.max_players = 16;
	g_port_cfg.coop_iron = false;
	g_port_cfg.network_compat_mode = OH2_NET_COMPAT_RETAIL;
	g_port_cfg.utility_drive_cache = true;
	g_port_cfg.tu15_mp_balance = true;
	g_port_cfg.master_volume = 1.0f;
	g_port_cfg.max_frames = 0;
	oh2_kbm_bindings_defaults(&g_port_cfg.kbm_bindings);
	for (int ci = 0; ci < k_oh2_controller_slot_count; ci++)
	{
		oh2_controller_bindings_defaults(&g_port_cfg.controller_bindings[ci]);
	}

	/* Pre-scan --help, --user-dir, and --config so precedence is strictly: defaults < config.toml < CLI */
	char explicit_cfg_path[512] = "";
	for (int i = 1; i < argc; i++)
	{
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
		{
			print_usage();
			return 0;
		}
		else if (strcmp(argv[i], "--user-dir") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.user_dir, sizeof(g_port_cfg.user_dir), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
		{
			_snprintf_s(explicit_cfg_path, sizeof(explicit_cfg_path), _TRUNCATE, "%s", argv[++i]);
		}
	}
	canonicalize_host_path(g_port_cfg.user_dir, sizeof(g_port_cfg.user_dir));
	if (explicit_cfg_path[0])
	{
		_snprintf_s(g_port_cfg.config_path, sizeof(g_port_cfg.config_path), _TRUNCATE, "%s", explicit_cfg_path);
	}
	else
	{
		_snprintf_s(g_port_cfg.config_path, sizeof(g_port_cfg.config_path), _TRUNCATE, "%s\\config.toml", g_port_cfg.user_dir);
	}
	canonicalize_host_path(g_port_cfg.config_path, sizeof(g_port_cfg.config_path));

	oh2_user_settings file_settings;
	oh2_config_defaults(&file_settings);
	bool loaded_toml = oh2_config_load_file(g_port_cfg.config_path, &file_settings);
	if (loaded_toml)
	{
		g_port_cfg.player_name[0] = '\0'; /* allow config.toml to override default before CLI */
		oh2_config_apply_to_port_config(file_settings, &g_port_cfg);
	}
	else
	{
		g_port_cfg.live_population_share = true;
	}
	{
		char env_pop[16] = "";
		if (GetEnvironmentVariableA("HALO_POPULATION_OPT_OUT", env_pop, (DWORD)sizeof(env_pop)) > 0 &&
			(strcmp(env_pop, "1") == 0 || _stricmp(env_pop, "true") == 0))
		{
			g_port_cfg.live_population_share = false;
		}
	}

	bool cli_mcc_dir = false;
	bool cli_game_dir = false;
	bool cli_iso = false;
	bool cli_extract_iso = false;
	bool cli_tu15_explicit = false;
	bool xbox_authentic_mode = false;
	{
		char env_xmode[16] = "";
		if (GetEnvironmentVariableA("HALO_XBOX_MODE", env_xmode, (DWORD)sizeof(env_xmode)) > 0 && strcmp(env_xmode, "1") == 0)
		{
			xbox_authentic_mode = true;
		}
	}

	for (int i = 1; i < argc; i++)
	{
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
		{
			print_usage();
			return 0;
		}
		else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
		{
			i++; /* already applied */
		}
		else if (strcmp(argv[i], "--player-name") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.player_name, sizeof(g_port_cfg.player_name), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--mcc-dir") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.mcc_dir, sizeof(g_port_cfg.mcc_dir), _TRUNCATE, "%s", argv[++i]);
			cli_mcc_dir = true;
		}
		else if (strcmp(argv[i], "--list-maps") == 0)
		{
			g_port_cfg.list_maps = true;
		}
		else if (strcmp(argv[i], "--map") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.initial_map, sizeof(g_port_cfg.initial_map), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--iso") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.iso_path, sizeof(g_port_cfg.iso_path), _TRUNCATE, "%s", argv[++i]);
			cli_iso = true;
		}
		else if (strcmp(argv[i], "--extract-iso") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.extract_iso_path, sizeof(g_port_cfg.extract_iso_path), _TRUNCATE, "%s", argv[++i]);
			cli_extract_iso = true;
		}
		else if (strcmp(argv[i], "--game-dir") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir), _TRUNCATE, "%s", argv[++i]);
			cli_game_dir = true;
		}
		else if (strcmp(argv[i], "--user-dir") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.user_dir, sizeof(g_port_cfg.user_dir), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--headless") == 0)
		{
			g_port_cfg.headless = true;
		}
		else if (strcmp(argv[i], "--max-frames") == 0 && i + 1 < argc)
		{
			g_port_cfg.max_frames = atol(argv[++i]);
		}
		else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.screenshot_path, sizeof(g_port_cfg.screenshot_path), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--screenshot-frame") == 0 && i + 1 < argc)
		{
			g_port_cfg.screenshot_frame = atol(argv[++i]);
		}
		else if (strcmp(argv[i], "--test-fire") == 0)
		{
			g_port_cfg.test_fire = true;
		}
		else if (strcmp(argv[i], "--test-walk") == 0)
		{
			g_port_cfg.test_walk = true;
		}
		else if (strcmp(argv[i], "--test-grenade") == 0)
		{
			g_port_cfg.test_grenade = true;
		}
		else if (strcmp(argv[i], "--test-menu") == 0)
		{
			g_port_cfg.test_menu = true;
		}
		else if (strcmp(argv[i], "--test-xbl") == 0)
		{
			g_port_cfg.test_xbl = true;
		}
		else if (strcmp(argv[i], "--test-browser") == 0)
		{
			g_port_cfg.test_browser = true;
		}
		else if (strcmp(argv[i], "--test-browser-preview") == 0)
		{
			g_port_cfg.test_browser = true;
			g_port_cfg.test_browser_preview = true;
		}
		else if (strcmp(argv[i], "--debug-console") == 0)
		{
			g_port_cfg.debug_console = true;
		}
		else if (strcmp(argv[i], "--raw-mouse") == 0)
		{
			g_port_cfg.raw_mouse_aim = true;
		}
		else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc)
		{
			int fm = atoi(argv[++i]);
			if (fm <= 0) g_port_cfg.fps_cap = 0;
			else if (fm < 30) g_port_cfg.fps_cap = 30;
			else if (fm > 500) g_port_cfg.fps_cap = 500;
			else g_port_cfg.fps_cap = fm;
			g_port_cfg.fps_mode = (g_port_cfg.fps_cap == 60 || (g_port_cfg.fps_cap != 30 && g_port_cfg.frame_interpolation)) ? 60 : 30;
		}
		else if (strcmp(argv[i], "--interp") == 0)
		{
			g_port_cfg.frame_interpolation = true;
			if (g_port_cfg.fps_cap != 30) g_port_cfg.fps_mode = 60;
		}
		else if (strcmp(argv[i], "--no-interp") == 0)
		{
			g_port_cfg.frame_interpolation = false;
			g_port_cfg.fps_mode = (g_port_cfg.fps_cap == 60) ? 60 : 30;
		}
		else if (strcmp(argv[i], "--tu15-balance") == 0)
		{
			g_port_cfg.tu15_mp_balance = true;
			cli_tu15_explicit = true;
		}
		else if (strcmp(argv[i], "--no-tu15-balance") == 0)
		{
			g_port_cfg.tu15_mp_balance = false;
			cli_tu15_explicit = true;
		}
		else if (strcmp(argv[i], "--xbox-authentic") == 0)
		{
			xbox_authentic_mode = true;
		}
		else if (strcmp(argv[i], "--fov") == 0 && i + 1 < argc)
		{
			float fv = (float)atof(argv[++i]);
			if (fv < 1.0f) g_port_cfg.fov_degrees = 0.0f;
			else if (fv < 55.0f) g_port_cfg.fov_degrees = 55.0f;
			else if (fv > 120.0f) g_port_cfg.fov_degrees = 120.0f;
			else g_port_cfg.fov_degrees = fv;
		}
		else if (strcmp(argv[i], "--centered-crosshair") == 0)
		{
			g_port_cfg.centered_crosshair = true;
		}
		else if (strcmp(argv[i], "--lowered-crosshair") == 0)
		{
			g_port_cfg.centered_crosshair = false;
		}
		else if (strcmp(argv[i], "--res") == 0 && i + 1 < argc)
		{
			int rw = 0, rh = 0;
			if (sscanf(argv[++i], "%dx%d", &rw, &rh) == 2 && rw >= 320 && rw <= 7680 && rh >= 240 && rh <= 4320)
			{
				g_port_cfg.window_width = rw;
				g_port_cfg.window_height = rh;
			}
		}
		else if (strcmp(argv[i], "--fullscreen") == 0)
		{
			g_port_cfg.fullscreen = true;
		}
		else if (strcmp(argv[i], "--windowed") == 0)
		{
			g_port_cfg.fullscreen = false;
		}
		else if (strcmp(argv[i], "--vsync") == 0)
		{
			g_port_cfg.vsync = true;
		}
		else if (strcmp(argv[i], "--no-vsync") == 0)
		{
			g_port_cfg.vsync = false;
		}
		else if (strcmp(argv[i], "--vista-dir") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.vista_dir, sizeof(g_port_cfg.vista_dir), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--stick-mouse") == 0)
		{
			g_port_cfg.raw_mouse_aim = false;
		}
		else if (strcmp(argv[i], "--retail-net") == 0)
		{
			g_port_cfg.network_compat_mode = OH2_NET_COMPAT_RETAIL;
		}
		else if (strcmp(argv[i], "--profile-net") == 0)
		{
			g_port_cfg.network_compat_mode = OH2_NET_COMPAT_PROFILE;
		}
		else if (strcmp(argv[i], "--no-utility-cache") == 0)
		{
			g_port_cfg.utility_drive_cache = false;
		}
		else if (strcmp(argv[i], "--dump-trace") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.dump_trace_path, sizeof(g_port_cfg.dump_trace_path), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--physics-trace") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.physics_trace_path, sizeof(g_port_cfg.physics_trace_path), _TRUNCATE, "%s", argv[++i]);
			oh2_havok_trace_configure(g_port_cfg.physics_trace_path);
		}
		else if (strcmp(argv[i], "--bench-vehicles") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.bench_vehicles_path, sizeof(g_port_cfg.bench_vehicles_path), _TRUNCATE, "%s", argv[++i]);
			g_port_cfg.raw_mouse_aim = false;
		}
		else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
		{
			g_port_cfg.has_fixed_seed = true;
			g_port_cfg.fixed_seed = (uint32_t)strtoul(argv[++i], NULL, 10);
		}
		else if (strcmp(argv[i], "--classic-superbounce") == 0)
		{
			g_port_cfg.classic_superbounce = true;
		}
		else if (strcmp(argv[i], "--dedicated") == 0)
		{
			g_port_cfg.dedicated = true;
			g_port_cfg.headless = true;
		}
		else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)
		{
			g_port_cfg.listen_port = (uint16_t)atoi(argv[++i]);
		}
		else if (strcmp(argv[i], "--max-players") == 0 && i + 1 < argc)
		{
			int mp = atoi(argv[++i]);
			if (mp < 2) mp = 2;
			else if (mp > 16) mp = 16;
			g_port_cfg.max_players = mp;
		}
		else if (strcmp(argv[i], "--coop-iron") == 0)
		{
			g_port_cfg.coop_iron = true;
		}
		else if (strcmp(argv[i], "--variant") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.variant_name, sizeof(g_port_cfg.variant_name), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.game_mode, sizeof(g_port_cfg.game_mode), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--difficulty") == 0 && i + 1 < argc)
		{
			g_port_cfg.difficulty = atol(argv[++i]);
		}
		else if (strcmp(argv[i], "--server-name") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.server_name, sizeof(g_port_cfg.server_name), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--instance") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.instance_name, sizeof(g_port_cfg.instance_name), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--master") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.master_url, sizeof(g_port_cfg.master_url), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--master-key") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.master_key, sizeof(g_port_cfg.master_key), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--net-version") == 0 && i + 1 < argc)
		{
			int mv = atoi(argv[++i]);
			if (mv > 0 && mv <= 65535) g_port_cfg.master_network_version = (uint16_t)mv;
		}
		else if (strcmp(argv[i], "--operator-key") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.operator_key, sizeof(g_port_cfg.operator_key), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--public-address") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.public_address, sizeof(g_port_cfg.public_address), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--connect") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.connect_address, sizeof(g_port_cfg.connect_address), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--list-servers") == 0)
		{
			g_port_cfg.list_servers = true;
		}
		else if (strcmp(argv[i], "--show-browser") == 0)
		{
			g_port_cfg.show_browser = true;
		}
		else if (strcmp(argv[i], "--self-test-crypto") == 0)
		{
			g_port_cfg.self_test_crypto = true;
		}
		else if ((strcmp(argv[i], "--ares-url") == 0 || strcmp(argv[i], "--blam-live-url") == 0) && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.ares_url, sizeof(g_port_cfg.ares_url), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--ares-peer-id") == 0 && i + 1 < argc)
		{
			_snprintf_s(g_port_cfg.ares_peer_id, sizeof(g_port_cfg.ares_peer_id), _TRUNCATE, "%s", argv[++i]);
		}
		else if (strcmp(argv[i], "--ares-xuid") == 0 && i + 1 < argc)
		{
			g_port_cfg.ares_xuid = _strtoui64(argv[++i], NULL, 0);
		}
		else if (strcmp(argv[i], "--ares-matchmake") == 0)
		{
			g_port_cfg.ares_matchmake = true;
		}
		else if (strcmp(argv[i], "--ares-test") == 0)
		{
			g_port_cfg.ares_test = true;
		}
		else if (strcmp(argv[i], "--join-session") == 0 && i + 1 < argc)
		{
			char const *sid_arg = argv[++i];
			if (oh2_ares_is_valid_session_id_hex(sid_arg))
			{
				_snprintf_s(g_port_cfg.join_session_id, sizeof(g_port_cfg.join_session_id), _TRUNCATE, "%s", sid_arg);
			}
			else
			{
				port_log("WARNING: ignoring invalid --join-session value (expected 16 hex chars)");
			}
		}
	}

	g_port_cfg.xbox_authentic = xbox_authentic_mode;
	if (xbox_authentic_mode)
	{
		/* port: lock retail Xbox Halo 2 TU1.5 parity (30 Hz sim/present, no frame interp, stock FOV, TU1.5 balance, classic superbounce ON) */
		g_port_cfg.fps_cap = 30;
		g_port_cfg.fps_mode = 30;
		g_port_cfg.frame_interpolation = false;
		g_port_cfg.fov_degrees = 0.0f;
		g_port_cfg.centered_crosshair = false;
		g_port_cfg.classic_superbounce = true;
		g_port_cfg.max_players = 16;
		g_port_cfg.coop_iron = false;
		if (!cli_tu15_explicit)
		{
			g_port_cfg.tu15_mp_balance = true;
		}
	}

	/* Default FaberLive/OpenCE master & BlamLive URLs in Faber mode when unset (never in --xbox-authentic). */
	if (!g_port_cfg.xbox_authentic)
	{
		if (!g_port_cfg.master_url[0])
		{
			char env_master[sizeof(g_port_cfg.master_url)] = {};
			DWORD mn = GetEnvironmentVariableA("HALO_MASTER_URL", env_master, (DWORD)sizeof(env_master));
			if (mn > 0 && mn < sizeof(env_master))
				_snprintf_s(g_port_cfg.master_url, sizeof(g_port_cfg.master_url), _TRUNCATE, "%s", env_master);
			else
				_snprintf_s(g_port_cfg.master_url, sizeof(g_port_cfg.master_url), _TRUNCATE, "https://master.opencommunityedition.com");
		}
		if (!g_port_cfg.master_key[0])
		{
			char env_mkey[sizeof(g_port_cfg.master_key)] = {};
			DWORD kn = GetEnvironmentVariableA("HALO_MASTER_KEY", env_mkey, (DWORD)sizeof(env_mkey));
			if (kn > 0 && kn < sizeof(env_mkey))
				_snprintf_s(g_port_cfg.master_key, sizeof(g_port_cfg.master_key), _TRUNCATE, "%s", env_mkey);
			else
				_snprintf_s(g_port_cfg.master_key, sizeof(g_port_cfg.master_key), _TRUNCATE, "ed25519:89f4eda71229f11f3538679f49ef7fb0c2b407b380093f7f4fe02105b92225aa");
		}
		if (!g_port_cfg.ares_url[0])
		{
			char env_blam[sizeof(g_port_cfg.ares_url)] = {};
			DWORD env_n = GetEnvironmentVariableA("HALO_FABER_BLAM_LIVE_URL", env_blam, (DWORD)sizeof(env_blam));
			if (env_n > 0 && env_n < sizeof(env_blam))
				_snprintf_s(g_port_cfg.ares_url, sizeof(g_port_cfg.ares_url), _TRUNCATE, "%s", env_blam);
			else
				_snprintf_s(g_port_cfg.ares_url, sizeof(g_port_cfg.ares_url), _TRUNCATE, "https://live.halostats.cc");
		}
	}
	if (!g_port_cfg.join_session_id[0])
	{
		char env_join[64] = {};
		DWORD jn = GetEnvironmentVariableA("HALO_FABER_JOIN_SESSION", env_join, (DWORD)sizeof(env_join));
		if (jn > 0 && jn < sizeof(env_join) && oh2_ares_is_valid_session_id_hex(env_join))
		{
			_snprintf_s(g_port_cfg.join_session_id, sizeof(g_port_cfg.join_session_id), _TRUNCATE, "%s", env_join);
		}
	}
	if (g_port_cfg.ares_xuid == 0)
	{
		char env_xuid[64] = {};
		DWORD xn = GetEnvironmentVariableA("HALO_FABER_XUID", env_xuid, (DWORD)sizeof(env_xuid));
		if (xn > 0 && xn < sizeof(env_xuid))
		{
			g_port_cfg.ares_xuid = _strtoui64(env_xuid, NULL, 0);
		}
		if (g_port_cfg.ares_xuid == 0)
		{
			char env_pid[128] = {};
			DWORD pn = GetEnvironmentVariableA("HALO_FABER_PLAYER_ID", env_pid, (DWORD)sizeof(env_pid));
			if (pn > 0 && pn < sizeof(env_pid))
			{
				g_port_cfg.ares_xuid = oh2_blam_derive_xuid_from_player_id(env_pid);
			}
		}
	}
	/* Forward signed BlamLive ticket strictly in-memory (NEVER log ticket). */
	{
		char env_tok[1024] = {};
		DWORD tn = GetEnvironmentVariableA("HALO_FABER_BLAM_LIVE_TICKET", env_tok, (DWORD)sizeof(env_tok));
		if (tn > 0 && tn < sizeof(env_tok))
		{
			oh2_ares_set_ticket(env_tok);
		}
	}

	/* Enforce explicit CLI override precedence over config.toml content keys.
	 * Preserve fallback_game_dir when --mcc-dir is passed so an invalid MCC path can
	 * fall back cleanly to valid Xbox game_data instead of hard-failing startup. */
	char fallback_game_dir[512] = "";
	if (g_port_cfg.game_dir[0])
	{
		_snprintf_s(fallback_game_dir, sizeof(fallback_game_dir), _TRUNCATE, "%s", g_port_cfg.game_dir);
	}
	else
	{
		_snprintf_s(fallback_game_dir, sizeof(fallback_game_dir), _TRUNCATE, "%s", default_game_dir);
	}
	if (cli_mcc_dir)
	{
		g_port_cfg.iso_path[0] = '\0';
		g_port_cfg.extract_iso_path[0] = '\0';
		if (!cli_game_dir)
		{
			g_port_cfg.game_dir[0] = '\0';
		}
	}
	else if (cli_extract_iso)
	{
		g_port_cfg.mcc_dir[0] = '\0';
		g_port_cfg.iso_path[0] = '\0';
	}
	else if (cli_game_dir)
	{
		g_port_cfg.mcc_dir[0] = '\0';
		g_port_cfg.iso_path[0] = '\0';
	}
	else if (cli_iso)
	{
		g_port_cfg.mcc_dir[0] = '\0';
	}

	canonicalize_host_path(g_port_cfg.user_dir, sizeof(g_port_cfg.user_dir));
	canonicalize_host_path(g_port_cfg.config_path, sizeof(g_port_cfg.config_path));
	canonicalize_host_path(g_port_cfg.mcc_dir, sizeof(g_port_cfg.mcc_dir));
	canonicalize_host_path(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir));
	canonicalize_host_path(g_port_cfg.iso_path, sizeof(g_port_cfg.iso_path));
	canonicalize_host_path(g_port_cfg.extract_iso_path, sizeof(g_port_cfg.extract_iso_path));

	SetUnhandledExceptionFilter(unhandled_filter);

	port_log("FaberH2 Native v%s (target build 02.09.27.09809_TU1.5, Win32 x86)", OPENH2_VERSION_STRING);
	if (loaded_toml)
	{
		port_log("config: loaded '%s' (res=%dx%d, fs=%d, vsync=%d, fps_cap=%d, interp=%d, fov=%.1f, centered_xhair=%d, sens=%.2f, invert_y=%d, raw_mouse=%d, net=%s(%ld), vol=%.2f, mute=%d, name='%s')",
			g_port_cfg.config_path, g_port_cfg.window_width, g_port_cfg.window_height,
			(int)g_port_cfg.fullscreen, (int)g_port_cfg.vsync,
			g_port_cfg.fps_cap, (int)g_port_cfg.frame_interpolation,
			g_port_cfg.fov_degrees, (int)g_port_cfg.centered_crosshair, g_port_cfg.mouse_sensitivity,
			(int)g_port_cfg.invert_y, (int)g_port_cfg.raw_mouse_aim,
			oh2_network_compat_mode_to_string((oh2_network_compat_mode)g_port_cfg.network_compat_mode),
			port_network_get_active_executable_type(),
			g_port_cfg.master_volume, (int)g_port_cfg.audio_mute, g_port_cfg.player_name);
	}

	if (g_port_cfg.self_test_crypto)
	{
		return run_self_test_crypto();
	}

	if (g_port_cfg.ares_test)
	{
		return run_ares_test(g_port_cfg.ares_url);
	}

	if (g_port_cfg.list_servers)
	{
		if (!g_port_cfg.master_url[0])
		{
			port_log("FATAL: --list-servers requires --master <url>");
			return 1;
		}
		return run_list_servers(g_port_cfg.master_url, g_port_cfg.master_key);
	}

	if (g_port_cfg.ares_matchmake)
	{
		if (!g_port_cfg.ares_url[0])
		{
			port_log("FATAL: --ares-matchmake requires --ares-url <url>");
			return 1;
		}
		if (!run_ares_matchmake(&g_port_cfg))
		{
			oh2_ares_client_shutdown();
			return 1;
		}
	}

	if (g_port_cfg.join_session_id[0] && g_port_cfg.ares_url[0] && !g_port_cfg.connect_address[0])
	{
		try_join_session_helper(&g_port_cfg);
	}

	if (g_port_cfg.connect_address[0])
	{
		uint64_t sync_token = 0;
		if (!run_connect_udp(&g_port_cfg, &sync_token))
		{
			oh2_ares_client_shutdown();
			return 1;
		}
		oh2_mp_client_start(g_port_cfg.connect_address, g_port_cfg.player_name[0] ? g_port_cfg.player_name : "Spartan", sync_token);
	}

	if (g_port_cfg.show_browser)
	{
		oh2_browser_set_visible(true);
	}
	port_log("Mode: %s, max-frames: %ld, user-dir: %s",
		g_port_cfg.headless ? "headless" : "windowed",
		g_port_cfg.max_frames,
		g_port_cfg.user_dir);

	init_user_dirs();

	/* port: halo07 achievement telemetry & custom map discovery */
	{
		char env_api[256] = "";
		GetEnvironmentVariableA("HALO_FABER_API_URL", env_api, (DWORD)sizeof(env_api));
		oh2_telemetry_init(g_port_cfg.user_dir, env_api, g_port_cfg.player_name);
	}

	/* Content resolution policy:
	 *  - Interactive launches NEVER run Halo 2 directly from an Xbox .iso.
	 *    On first launch (no extracted game_data), prompt for the .iso, extract all files
	 *    into <exe_dir>\game_data, unmount/close the .iso, persist game_dir in config.toml,
	 *    and run strictly from the extracted files.
	 *  - Explicit CLI flags (--extract-iso, --mcc-dir, --game-dir, --headless --iso) remain supported.
	 */
	bool interactive = (!g_port_cfg.headless && !g_port_cfg.dedicated);
	if (g_port_cfg.extract_iso_path[0])
	{
		char const *dest = g_port_cfg.game_dir[0] ? g_port_cfg.game_dir : default_game_dir;
		char err[512] = "";
		if (!oh2_extract_iso_with_ui(g_port_cfg.extract_iso_path, dest, interactive, err, sizeof(err)))
		{
			port_log("FATAL: ISO extraction failed: %s", err[0] ? err : "unknown error");
			return 1;
		}
		_snprintf_s(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir), _TRUNCATE, "%s", dest);
		canonicalize_host_path(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir));
		g_port_cfg.iso_path[0] = '\0';
		g_port_cfg.mcc_dir[0] = '\0';
		persist_content_config();
		port_log("Using extracted Xbox game directory: %s", g_port_cfg.game_dir);
	}
	else if (g_port_cfg.mcc_dir[0])
	{
		if (mcc_content_initialize(g_port_cfg.mcc_dir))
		{
			_snprintf_s(g_port_cfg.mcc_dir, sizeof(g_port_cfg.mcc_dir), _TRUNCATE, "%s", mcc_content_get_root_dir());
			g_port_cfg.mcc_mode = true;
			g_port_cfg.game_dir[0] = '\0';
			g_port_cfg.iso_path[0] = '\0';
		}
		else if (fallback_game_dir[0] && (cli_game_dir || xiso_validate_halo2_game_dir(fallback_game_dir)))
		{
			port_log("WARNING: invalid MCC halo2 dir '%s'; falling back to Xbox game directory '%s'",
				g_port_cfg.mcc_dir, fallback_game_dir);
			g_port_cfg.mcc_dir[0] = '\0';
			_snprintf_s(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir), _TRUNCATE, "%s", fallback_game_dir);
			canonicalize_host_path(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir));
			g_port_cfg.iso_path[0] = '\0';
		}
		else
		{
			port_log("FATAL: failed to initialize MCC halo2 dir '%s'", g_port_cfg.mcc_dir);
			return 1;
		}
	}
	else if (g_port_cfg.game_dir[0] && (cli_game_dir || xiso_validate_halo2_game_dir(g_port_cfg.game_dir)))
	{
		g_port_cfg.iso_path[0] = '\0';
		port_log("Using extracted Xbox game directory: %s", g_port_cfg.game_dir);
		if (!g_port_cfg.xbox_authentic && !mcc_content_is_active())
		{
			char detected[512] = "";
			char const *mcc_cand = g_port_cfg.mcc_dir[0] ? g_port_cfg.mcc_dir : NULL;
			if (!mcc_cand && mcc_content_auto_detect(detected, sizeof(detected)))
			{
				mcc_cand = detected;
			}
			if (mcc_cand && mcc_content_initialize(mcc_cand))
			{
				port_log("Dual-source MCC content active alongside Xbox game_dir: %s", mcc_content_get_root_dir());
			}
		}
	}
	else if (g_port_cfg.iso_path[0])
	{
		if (!interactive)
		{
			if (!xiso_mount(g_port_cfg.iso_path))
			{
				port_log("FATAL: failed to mount ISO '%s'", g_port_cfg.iso_path);
				return 1;
			}
		}
		else
		{
			if (!xiso_validate_halo2_game_dir(default_game_dir))
			{
				char err[512] = "";
				if (!oh2_extract_iso_with_ui(g_port_cfg.iso_path, default_game_dir, true, err, sizeof(err)))
				{
					port_log("FATAL: ISO extraction failed: %s", err[0] ? err : "unknown error");
					return 1;
				}
			}
			_snprintf_s(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir), _TRUNCATE, "%s", default_game_dir);
			g_port_cfg.iso_path[0] = '\0';
			persist_content_config();
			port_log("Using extracted Xbox game directory: %s", g_port_cfg.game_dir);
		}
	}
	else if (xiso_validate_halo2_game_dir(default_game_dir))
	{
		_snprintf_s(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir), _TRUNCATE, "%s", default_game_dir);
		port_log("Using extracted Xbox game directory: %s", g_port_cfg.game_dir);
	}
	else if (interactive && !g_port_cfg.list_maps)
	{
		g_port_cfg.game_dir[0] = '\0';
		g_port_cfg.mcc_dir[0] = '\0';
		if (!oh2_run_first_launch_iso_setup(
			default_game_dir,
			g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir),
			g_port_cfg.mcc_dir, sizeof(g_port_cfg.mcc_dir)))
		{
			port_log("First-launch setup cancelled by user. Exiting.");
			return 0;
		}
		if (g_port_cfg.game_dir[0])
		{
			canonicalize_host_path(g_port_cfg.game_dir, sizeof(g_port_cfg.game_dir));
			g_port_cfg.iso_path[0] = '\0';
			persist_content_config();
			port_log("Using extracted Xbox game directory: %s", g_port_cfg.game_dir);
		}
		else if (g_port_cfg.mcc_dir[0])
		{
			canonicalize_host_path(g_port_cfg.mcc_dir, sizeof(g_port_cfg.mcc_dir));
			if (!mcc_content_initialize(g_port_cfg.mcc_dir))
			{
				port_log("FATAL: failed to initialize MCC halo2 dir '%s'", g_port_cfg.mcc_dir);
				return 1;
			}
			g_port_cfg.mcc_mode = true;
			persist_content_config();
		}
	}
	else
	{
		char detected[512] = "";
		if (mcc_content_auto_detect(detected, sizeof(detected)) && mcc_content_initialize(detected))
		{
			_snprintf_s(g_port_cfg.mcc_dir, sizeof(g_port_cfg.mcc_dir), _TRUNCATE, "%s", detected);
			g_port_cfg.mcc_mode = true;
			port_log("Auto-detected primary MCC content: %s", g_port_cfg.mcc_dir);
		}
		else
		{
			port_log("WARNING: no extracted Xbox game directory or MCC installation detected");
		}
	}

	if (g_port_cfg.list_maps)
	{
		int count = 0;
		if (g_port_cfg.mcc_mode)
		{
			count = mcc_content_list_maps();
		}
		else
		{
			port_log("list-maps: MCC content not active (use --mcc-dir <halo2_dir>)");
		}
		count += list_custom_maps_helper(g_port_cfg.user_dir, g_port_cfg.game_dir);
		oh2_telemetry_shutdown();
		mcc_content_shutdown();
		xiso_unmount();
		return count > 0 ? 0 : 1;
	}

	oh2_custom_map_manager_init(g_port_cfg.user_dir, g_port_cfg.game_dir);
	oh2_custom_map_manager_start_synchronize();

	timeBeginPeriod(1);
	rasterizer_preinitialize();
	physical_memory_initialize();
	physical_memory_stage_push(_memory_stage_game_initialize);

	port_log("Calling shell_initialize()...");
	bool init_ok = false;
	__try
	{
		init_ok = shell_initialize();
		port_log("shell_initialize() returned %s", init_ok ? "true" : "false");
		if (init_ok)
		{
			if (!g_port_cfg.debug_console)
			{
				extern bool g_terminal_render_enable;
				extern bool *console_status_render;
				g_terminal_render_enable = false;
				if (console_status_render) *console_status_render = false;
			}
			if (g_port_cfg.dedicated)
			{
				oh2_dedicated_start();
				if (g_port_cfg.ares_url[0]) oh2_ares_host_start();
			}
			port_log("Entering main_loop()...");
			main_loop();
			if (g_port_cfg.dedicated)
			{
				if (g_port_cfg.ares_url[0]) oh2_ares_host_shutdown();
				oh2_dedicated_shutdown();
			}
			if (oh2_listen_host_is_active())
			{
				if (g_port_cfg.ares_url[0]) oh2_ares_host_shutdown();
				oh2_listen_host_stop();
			}
			oh2_mp_client_shutdown();
			shell_dispose();
		}
	}
	__except (generic_exception_filter(GetExceptionCode(), GetExceptionInformation()))
	{
		if (g_port_cfg.dedicated)
		{
			if (g_port_cfg.ares_url[0]) oh2_ares_host_shutdown();
			oh2_dedicated_shutdown();
		}
		if (oh2_listen_host_is_active())
		{
			if (g_port_cfg.ares_url[0]) oh2_ares_host_shutdown();
			oh2_listen_host_stop();
		}
		oh2_mp_client_shutdown();
		oh2_ares_client_shutdown();
		port_log("EXCEPTION caught inside main_loop/shell_initialize (code=0x%08lX)", GetExceptionCode());
		main_halt_and_catch_fire();
		xiso_unmount();
		timeEndPeriod(1);
		return 3;
	}

	oh2_ares_client_shutdown();
	oh2_havok_trace_flush_and_close();
	oh2_custom_map_manager_shutdown();
	oh2_telemetry_shutdown();

	physical_memory_stage_pop(_memory_stage_game_initialize);
	physical_memory_dispose();
	mcc_content_shutdown();
	xiso_unmount();
	timeEndPeriod(1);

	port_log("Shutdown complete.");
	return init_ok ? 0 : 1;
}

void port_crash_release_window(void)
{
	ClipCursor(NULL);
	ShowCursor(TRUE);
}
