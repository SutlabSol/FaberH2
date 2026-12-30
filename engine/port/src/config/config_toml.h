#ifndef __OPENH2_CONFIG_TOML_H__
#define __OPENH2_CONFIG_TOML_H__
#pragma once

#include <stdint.h>
#include <string>
#include "../input/input_bindings.h"

struct port_config;

/* Pure, asset-free persistent user settings model for config.toml.
 * Defaults preserve stock Xbox behavior / optional features OFF.
 */
struct oh2_user_settings
{
	/* [video] */
	int width;
	int height;
	bool fullscreen;
	bool vsync;
	int fps_cap;              /* 30 = stock Xbox default, 60/120/144/240, or 0 = uncapped */
	bool frame_interpolation; /* false = stock Xbox default */
	int fps_mode;             /* legacy alias synchronized with fps_cap/frame_interpolation */
	float fov_degrees;        /* 0 = stock Xbox FOV; otherwise clamped [55, 120] */
	bool centered_crosshair;  /* false = stock lowered Xbox crosshair; true = MCC centered crosshair */

	/* [input] */
	float mouse_sensitivity; /* clamped [0.1, 5.0] */
	bool invert_y;
	bool raw_mouse_aim;      /* true = direct radian mouse look (default); false = stick-emulated fallback */

	/* [audio] */
	float master_volume; /* clamped [0.0, 1.0] */
	bool mute;

	/* [network] */
	char master_url[256];
	char master_key[128];
	uint16_t master_network_version; /* 0 = default 1002 */
	char ares_url[256];
	char ares_peer_id[128];
	char player_name[64];
	char network_compat_mode[16]; /* "retail" (type 4 default) or "profile" (type 3 fallback) */
	uint16_t listen_port;
	int max_players;          /* clamped [2, 16] MP / [2, 8] Co-op */
	bool coop_iron;           /* false = safe-teammate respawn (default); true = revert on any death */
	bool live_population_share; /* true = anonymous ~2 deg ping; false = view-only */

	/* [content] */
	char mcc_dir[512];
	char vista_dir[512];
	char iso_path[512];
	char game_dir[512];
	char ffmpeg_path[512];
	bool utility_drive_cache;
	bool tu15_mp_balance;     /* true = Bungie TU1.5 v1.1 MP tag/netpoint balance (default) */

	/* [physics] */
	bool classic_superbounce; /* false = clean modern depenetration; true = opt-in H2 seam bounce */

	/* [debug] */
	bool debug_console;

	/* [bindings.kbm] and [bindings.controller_0..3] */
	oh2_kbm_bindings kbm_bindings;
	oh2_controller_bindings controller_bindings[k_oh2_controller_slot_count];
};

void oh2_config_defaults(oh2_user_settings *out);
bool oh2_config_parse_string(char const *toml_text, oh2_user_settings *io_settings);
std::string oh2_config_serialize(oh2_user_settings const &s);
bool oh2_config_load_file(char const *path, oh2_user_settings *io_settings);
bool oh2_config_save_file(char const *path, oh2_user_settings const &s);
void oh2_config_apply_to_port_config(oh2_user_settings const &s, port_config *cfg);
void oh2_config_capture_from_port_config(port_config const *cfg, oh2_user_settings *out);

#endif // __OPENH2_CONFIG_TOML_H__
