#ifndef __PORT_RUNTIME_H__
#define __PORT_RUNTIME_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "../../src/input/input_bindings.h"

struct port_config
{
	char mcc_dir[512];
	char iso_path[512];
	char extract_iso_path[512];
	char game_dir[512];
	char user_dir[512];
	char initial_map[128];
	bool mcc_mode;
	bool list_maps;
	bool headless;
	long max_frames;
	bool exit_requested;
	long frames_presented;
	char current_map[128];
	char screenshot_path[512];
	long screenshot_frame;
	bool screenshot_taken;
	bool test_fire;
	bool test_walk;
	bool test_grenade;
	bool test_menu;
	bool test_xbl;
	bool test_browser;
	bool test_browser_preview;
	bool debug_console;
	char game_mode[32];
	long difficulty;
	/* Milestone 6: dedicated server, master browser & direct UDP connect */
	bool dedicated;
	uint16_t listen_port;
	int max_players;          /* 2..16 MP (2..8 Co-op); locked 16/2 under --xbox-authentic */
	bool coop_iron;           /* true = opt-in revert on any death in Co-op; false = safe-teammate respawn */
	char variant_name[64];
	char server_name[64];
	char instance_name[64];
	char master_url[256];
	char master_key[128];
	uint16_t master_network_version; /* 0 = default k_openh2_network_version (1002) */
	char operator_key[256];
	char public_address[128];
	char connect_address[128];
	bool list_servers;
	bool show_browser;
	bool self_test_crypto;
	/* Milestone 7: Ares Live (Blam-Network/api src/ares_live) matchmaking & online services */
	char ares_url[256];
	char ares_peer_id[128];
	uint64_t ares_xuid;
	bool ares_matchmake;
	bool ares_test;
	char join_session_id[32];
	/* Milestone 13: persistent config.toml & F10 options */
	int window_width;
	int window_height;
	bool fullscreen;
	bool vsync;
	int fps_cap; /* 30 = stock Xbox default, 60/120/144/240, or 0 = uncapped */
	int fps_mode; /* legacy alias kept in sync: 60 when fps_cap!=30||interp else 30 */
	bool frame_interpolation; /* false = stock Xbox default */
	float fov_degrees;
	bool centered_crosshair; /* MCC/PC centered crosshair mode (locked false under --xbox-authentic) */
	float mouse_sensitivity;
	bool invert_y;
	bool raw_mouse_aim;
	float master_volume;
	bool audio_mute;
	char config_path[512];
	char player_name[64];
	char vista_dir[512];
	char ffmpeg_path[512];
	char dump_trace_path[512];
	char physics_trace_path[512];
	char bench_vehicles_path[512];
	bool has_fixed_seed;
	uint32_t fixed_seed;
	bool classic_superbounce;
	int network_compat_mode; /* 0 = retail (type 4 default), 1 = profile (type 3 fallback) */
	bool utility_drive_cache;
	bool tu15_mp_balance; /* true = Bungie TU1.5 v1.1 MP tag/netpoint balance (default); false = stock Xbox v1.0 */
	bool live_population_share; /* true = send anonymous ~2 deg region ping; false = view-only */
	bool xbox_authentic; /* true = authentic 2004 Xbox mode (keeps FaberLive profile sync isolated) */
	bool show_options;
	/* Per-player desktop bindings (outside Xbox profile saves) */
	oh2_kbm_bindings kbm_bindings;
	oh2_controller_bindings controller_bindings[k_oh2_controller_slot_count];
};

port_config *port_get_config(void);
void port_log(char const *format, ...);
void port_request_exit(void);
bool port_is_exit_requested(void);
void port_on_frame_presented(void);
void port_set_current_map(char const *map_name);

/* Window-to-input forwarding hooks implemented in port/src/input/input_native.cpp */
void port_input_on_key(int vk_code, bool down, unsigned int repeat_char);
void port_input_on_mouse_move(int x, int y);
void port_input_on_mouse_delta(int dx, int dy);
void port_input_on_mouse_button(int button, bool down);
void port_input_on_mouse_wheel(int delta);
void port_input_on_focus(bool focused);
bool port_input_is_ui_active(void);
bool port_input_consume_raw_mouse_look(long user_index, float zoom_magnification, float stun_multiplier, bool profile_invert_y, float *out_delta_yaw, float *out_delta_pitch);

/* Translates an Xbox path (d:\, t:\, u:\, z:\, n:\, or relative) to a host path for read/write storage.
 * Returns true if the path targets the read-only game volume (d:\ or relative read-only asset).
 */
bool port_translate_path(char const *xbox_path, char *out_path, size_t out_size, bool *out_is_game_volume);
bool port_translate_path_ex(char const *xbox_path, bool for_write, char *out_path, size_t out_size, bool *out_is_game_volume);
void port_ensure_parent_dirs(char const *host_file_path);

void port_audio_bink_push_pcm(int16_t const *stereo_pcm, uint32_t frame_count);
void port_audio_bink_clear(void);
void port_audio_bink_set_volume(float left, float right);
void port_audio_on_focus(bool focused);
long port_network_get_active_executable_type(void);

/* Async worker coordination hooks implemented in port/src/platform/async_io_native.cpp */
void port_async_drain_category(int category);
bool port_async_test_flag(bool volatile const *flag);

/* High-precision frame timing hooks for >30 FPS / interpolated mode */
bool port_use_high_precision_frame_time(void);
double port_qpc_step_seconds(void);

/* Batch 2 runtime frame interpolation hooks (implemented in rasterizer_native.cpp). */
void port_interp_invalidate_object(long object_index);
void port_interp_clear_all(void);
void port_notify_cinematic_camera_cut(void);
uint32_t port_get_cinematic_camera_cut_serial(void);
bool port_interp_get_object_origin(long object_index, float out_origin[3]);
bool port_interp_get_object_delta(long object_index, float out_delta[3]);
bool port_interp_get_light_position(long light_index, float out_position[3]);
void port_qpc_reset(void);

/* halo07-modeled achievement telemetry hooks implemented in port/src/networking/halostats_telemetry.cpp */
void oh2_achievement_event_campaign_level_complete(char const *map_name, int difficulty, uint32_t duration_seconds, bool laso_active);
void oh2_achievement_event_weapon_picked_up(char const *weapon_tag_name);
void oh2_achievement_event_multiplayer_kill(char const *weapon_tag_name, bool dual_wielding, bool is_bxr_combo);
void oh2_achievement_event_medal_received(char const *medal_key);
void oh2_achievement_event_multiplayer_match_complete(bool won, int kills, int deaths, int assists);

/* Headless Coagulation vehicle/grenade/camera physics parity benchmark (physics_native.cpp) */
void oh2_bench_vehicles_on_tick(void);
bool oh2_bench_vehicles_get_input(short *lx, short *ly, short *rx, short *ry, bool *ltrig, bool *rtrig, bool *a_btn);

/* MCC 1.3248.0.0 camera FOV & centered crosshair hooks (implemented in shell_native.cpp) */
#ifdef __cplusplus
#include <math.h>
bool port_camera_get_field_of_view(long user_index, float *out_fov_radians);
bool port_camera_use_centered_crosshair(long user_index);

/* Pure MCC 1.3248.0.0 first-person body FOV pull-back ramp: 0.0 at <=80 deg, -0.075 at >=120 deg. */
static inline float oh2_fp_weapon_fov_offset_distance(float fov_radians)
{
	float const k_deg_to_rad = 3.14159265358979323846f / 180.0f;
	float const x0 = 80.0f * k_deg_to_rad;
	float const x1 = 120.0f * k_deg_to_rad;
	float const y0 = 0.0f;
	float const y1 = -0.075f;
	if (fov_radians <= x0) return y0;
	if (fov_radians >= x1) return y1;
	return y0 + ((fov_radians - x0) / (x1 - x0)) * (y1 - y0);
}

/* Deterministic radial ring fallback for 4-8p Co-op & dense MP spawns (slot 0 = center, 1..N on ring). */
static inline void oh2_coop_radial_spawn_offset(int slot_index, int ring_slots, float radius_wu, float out_xyz[3])
{
	if (!out_xyz) return;
	out_xyz[0] = 0.0f; out_xyz[1] = 0.0f; out_xyz[2] = 0.0f;
	if (slot_index <= 0 || radius_wu <= 0.0f) return;
	int denom = (ring_slots > 1) ? (ring_slots - 1) : 7;
	int ring_pos = (slot_index - 1) % denom;
	int ring_tier = (slot_index - 1) / denom;
	float r = radius_wu * (1.0f + 0.55f * (float)ring_tier);
	float ang = (6.28318530717958647692f * (float)ring_pos) / (float)denom;
	out_xyz[0] = cosf(ang) * r;
	out_xyz[1] = sinf(ang) * r;
	out_xyz[2] = 0.15f;
}
#endif

/* Per-peer XNet / multi-instance UDP port helpers (winsock_native.cpp) */
#ifdef __cplusplus
extern "C" {
#endif
void oh2_xnet_set_bound_game_port(uint16_t port);
uint16_t oh2_xnet_get_bound_game_port(void);
void oh2_xnet_set_public_ipv4(uint32_t ipv4_net);
void oh2_xnet_build_peer_xnaddr(uint32_t ipv4_net, uint16_t game_port, uint8_t out_xnaddr36[36]);
uint16_t oh2_xnet_extract_peer_port(void const *xnaddr36);
#ifdef __cplusplus
}
#endif

#endif // __PORT_RUNTIME_H__
