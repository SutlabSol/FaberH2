#ifndef __OPENH2_VISUAL_PARITY_H__
#define __OPENH2_VISUAL_PARITY_H__
#pragma once

#include <stdint.h>

/* Pure, asset-free visual parity helpers for OpenH2 (bloom overrides,
 * loading progress bar state, atmospheric/planar fog attenuation math,
 * and stock 4:3 vs 16:9 widescreen aspect detection).
 */

struct oh2_bloom_override_state
{
	bool enabled;
	bool only;
	bool high_res;
	bool silver_bullet;
	bool has_blur_amount;
	bool has_threshold;
	bool has_brightness;
	bool has_brightness_alpha;
	bool has_max_factor;
	bool has_max_factor_alpha;
	bool has_box_factor;
	float blur_amount;
	float threshold;
	float brightness;
	float brightness_alpha;
	float max_factor;
	float max_factor_alpha;
	float box_factor;
};

struct oh2_ui_progress_state
{
	bool running;
	bool tracking_ptr;
	float const *progress_ptr;
	double start_time_sec;
	double duration_sec;
	float last_fraction;
};

void oh2_bloom_override_reset_state(oh2_bloom_override_state *state);
void oh2_bloom_override_apply(
	oh2_bloom_override_state const *state,
	float *io_threshold,
	float *io_intensity,
	float *io_blur_amount);

void oh2_ui_progress_reset_state(oh2_ui_progress_state *state);
void oh2_ui_progress_begin_timed(oh2_ui_progress_state *state, float duration_sec, double now_sec);
void oh2_ui_progress_begin_tracked(oh2_ui_progress_state *state, float const *progress_ptr, double now_sec);
void oh2_ui_progress_end_state(oh2_ui_progress_state *state);
bool oh2_ui_progress_is_active(oh2_ui_progress_state *state, double now_sec);
float oh2_ui_progress_sample(oh2_ui_progress_state *state, double now_sec);

float oh2_fog_compute_view_z(
	float const world_pos[3],
	float const camera_pos[3],
	float const camera_forward[3]);

float oh2_fog_compute_atmospheric_factor(
	float dist,
	float fog_start,
	float fog_density,
	float max_density);

float oh2_fog_compute_xbox_atmospheric_factor(
	float view_z,
	float min_distance,
	float max_distance,
	float max_density);

float oh2_fog_compute_planar_factor(
	float plane_dist,
	float dist,
	float max_depth,
	float max_dist,
	float max_density);

float oh2_fog_compute_xbox_planar_factor(
	float plane_dist,
	float view_z,
	float planar_min_distance,
	float planar_max_distance,
	float planar_max_depth,
	float eye_distance_to_plane,
	float planar_max_density);

bool oh2_is_widescreen_aspect(uint32_t width, uint32_t height);

/* Computes active sub-viewport aspect ratio (safe for 2P-4P split-screen and 21:9/32:9 ultrawide). */
float oh2_compute_viewport_aspect(
	int vp_x0, int vp_y0, int vp_x1, int vp_y1,
	uint32_t fallback_w, uint32_t fallback_h);

/* Maps host window mouse coordinates to letterboxed/pillarboxed virtual UI coordinates
 * so menu hitboxes stay pixel-accurate on 4:3, 16:9, 21:9, and 32:9 displays.
 */
void oh2_map_mouse_to_ui_coords(
	int mouse_x, int mouse_y,
	uint32_t win_w, uint32_t win_h,
	float ui_w, float ui_h,
	float *out_ui_x, float *out_ui_y);

/* DX6 EMBM water & signed bump helpers (matching render_water.cpp:582-585, 741-748). */
void oh2_water_compute_bump_matrix(
	float cam_fwd_x,
	float cam_fwd_y,
	float rotate_offset,
	float out_m2x2[4]);

void oh2_water_compute_sun_dir(
	float heading,
	float pitch,
	float out_dir[3]);

void oh2_embm_unpack_signed_rg8(
	uint8_t r8,
	uint8_t g8,
	float *out_du,
	float *out_dv);

/* Returns true when a gameplay HUD icon/meter should be suppressed because user_alpha faded to zero. */
bool oh2_hud_should_suppress_for_user_alpha(
	bool is_waypoint_shader,
	bool is_rank_icon,
	bool in_gameplay,
	float user_alpha);

/* Returns true for Halo 2 opaque unlit self-illumination shader templates (e.g. opaque\illum). */
bool oh2_is_opaque_unlit_illum_template(char const *stem_name);

/* Selects emissive RGB for tex_bump_plasma_one_channel_illum (PC[4] plasma color, scaled by PC[2].a). */
void oh2_select_plasma_one_channel_emissive(
	unsigned long const *pixel_constants,
	long count,
	float out_rgb[3]);

#endif // __OPENH2_VISUAL_PARITY_H__
