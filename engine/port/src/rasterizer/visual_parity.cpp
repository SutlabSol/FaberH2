#include "visual_parity.h"

#include <math.h>
#include <string.h>

static inline bool vp_is_finite(float x)
{
	return (x == x) && (x > -1e30f) && (x < 1e30f);
}

static inline float vp_clamp(float x, float lo, float hi)
{
	if (!vp_is_finite(x)) return lo;
	if (x < lo) return lo;
	if (x > hi) return hi;
	return x;
}

void oh2_bloom_override_reset_state(oh2_bloom_override_state *state)
{
	if (!state) return;
	memset(state, 0, sizeof(*state));
	state->threshold = 0.78f;
	state->brightness = 0.18f;
	state->max_factor = 1.0f;
	state->box_factor = 1.0f;
}

void oh2_bloom_override_apply(
	oh2_bloom_override_state const *state,
	float *io_threshold,
	float *io_intensity,
	float *io_blur_amount)
{
	if (!state || !state->enabled) return;

	if (io_threshold && state->has_threshold && vp_is_finite(state->threshold))
	{
		*io_threshold = vp_clamp(state->threshold, 0.05f, 1.0f);
	}
	if (io_intensity)
	{
		if (state->has_brightness && vp_is_finite(state->brightness))
		{
			float scaled = state->brightness;
			if (state->has_max_factor && vp_is_finite(state->max_factor))
			{
				scaled *= vp_clamp(state->max_factor, 0.0f, 4.0f);
			}
			*io_intensity = vp_clamp(scaled, 0.0f, 1.5f);
		}
		else if (state->has_max_factor && vp_is_finite(state->max_factor))
		{
			*io_intensity = vp_clamp(*io_intensity * vp_clamp(state->max_factor, 0.0f, 4.0f), 0.0f, 1.5f);
		}
	}
	if (io_blur_amount)
	{
		if (state->has_blur_amount && vp_is_finite(state->blur_amount))
		{
			*io_blur_amount = vp_clamp(state->blur_amount, 0.0f, 1.0f);
		}
		else if (state->only)
		{
			*io_blur_amount = 1.0f;
		}
	}
}

void oh2_ui_progress_reset_state(oh2_ui_progress_state *state)
{
	if (!state) return;
	memset(state, 0, sizeof(*state));
}

void oh2_ui_progress_begin_timed(oh2_ui_progress_state *state, float duration_sec, double now_sec)
{
	if (!state) return;
	oh2_ui_progress_reset_state(state);
	if (!vp_is_finite(duration_sec) || duration_sec <= 0.0f) return;
	state->running = true;
	state->tracking_ptr = false;
	state->progress_ptr = NULL;
	state->start_time_sec = now_sec;
	state->duration_sec = (double)vp_clamp(duration_sec, 0.01f, 3600.0f);
	state->last_fraction = 0.0f;
}

void oh2_ui_progress_begin_tracked(oh2_ui_progress_state *state, float const *progress_ptr, double now_sec)
{
	if (!state) return;
	oh2_ui_progress_reset_state(state);
	if (!progress_ptr) return;
	state->running = true;
	state->tracking_ptr = true;
	state->progress_ptr = progress_ptr;
	state->start_time_sec = now_sec;
	state->duration_sec = 0.0;
	state->last_fraction = vp_clamp(*progress_ptr, 0.0f, 1.0f);
}

void oh2_ui_progress_end_state(oh2_ui_progress_state *state)
{
	if (!state) return;
	state->running = false;
	state->tracking_ptr = false;
	state->progress_ptr = NULL;
	state->last_fraction = 1.0f;
}

bool oh2_ui_progress_is_active(oh2_ui_progress_state *state, double now_sec)
{
	if (!state || !state->running) return false;
	if (!state->tracking_ptr)
	{
		if (state->duration_sec <= 0.0 || (now_sec - state->start_time_sec) >= state->duration_sec)
		{
			oh2_ui_progress_end_state(state);
			return false;
		}
	}
	else if (!state->progress_ptr)
	{
		oh2_ui_progress_end_state(state);
		return false;
	}
	return true;
}

float oh2_ui_progress_sample(oh2_ui_progress_state *state, double now_sec)
{
	if (!oh2_ui_progress_is_active(state, now_sec))
	{
		return state ? state->last_fraction : 0.0f;
	}
	if (state->tracking_ptr && state->progress_ptr)
	{
		state->last_fraction = vp_clamp(*state->progress_ptr, 0.0f, 1.0f);
	}
	else if (state->duration_sec > 0.0)
	{
		double elapsed = now_sec - state->start_time_sec;
		state->last_fraction = vp_clamp((float)(elapsed / state->duration_sec), 0.0f, 1.0f);
	}
	return state->last_fraction;
}

float oh2_fog_compute_view_z(
	float const world_pos[3],
	float const camera_pos[3],
	float const camera_forward[3])
{
	if (!world_pos || !camera_pos || !camera_forward) return 0.0f;
	float dx = world_pos[0] - camera_pos[0];
	float dy = world_pos[1] - camera_pos[1];
	float dz = world_pos[2] - camera_pos[2];
	float vz = dx * camera_forward[0] + dy * camera_forward[1] + dz * camera_forward[2];
	return vp_is_finite(vz) ? vz : 0.0f;
}

float oh2_fog_compute_atmospheric_factor(
	float dist,
	float fog_start,
	float fog_density,
	float max_density)
{
	if (!vp_is_finite(dist) || !vp_is_finite(fog_start) || !vp_is_finite(fog_density) || fog_density <= 0.0f)
		return 0.0f;
	float max_d = (vp_is_finite(max_density) && max_density > 0.001f)
		? vp_clamp(max_density, 0.0f, 1.0f)
		: 1.0f;
	float d = (dist - fog_start) * fog_density;
	return vp_clamp(d, 0.0f, max_d);
}

float oh2_fog_compute_xbox_atmospheric_factor(
	float view_z,
	float min_distance,
	float max_distance,
	float max_density)
{
	if (!vp_is_finite(view_z) || !vp_is_finite(min_distance) || !vp_is_finite(max_distance) || !vp_is_finite(max_density))
		return 0.0f;
	if (max_density <= 0.0f) return 0.0f;
	float range = max_distance - min_distance;
	if (range < 0.0001f) range = 0.0001f;
	float t = vp_clamp((view_z - min_distance) / range, 0.0f, 1.0f);
	return vp_clamp(t * vp_clamp(max_density, 0.0f, 1.0f), 0.0f, 1.0f);
}

float oh2_fog_compute_planar_factor(
	float plane_dist,
	float dist,
	float max_depth,
	float max_dist,
	float max_density)
{
	if (!vp_is_finite(plane_dist) || !vp_is_finite(dist) || !vp_is_finite(max_density) || max_density <= 0.001f)
		return 0.0f;
	if (plane_dist >= 0.0f)
		return 0.0f;
	float depth = -plane_dist;
	float md = (vp_is_finite(max_depth) && max_depth > 0.0001f) ? max_depth : 0.0001f;
	float mdist = (vp_is_finite(max_dist) && max_dist > 0.0001f) ? max_dist : 0.0001f;
	float dist_f = vp_clamp(dist / mdist, 0.0f, 1.0f);
	float depth_f = vp_clamp(depth / md, 0.0f, 1.0f);
	float dens_f = vp_clamp(max_density, 0.0f, 1.0f);
	return depth_f * dist_f * dens_f;
}

float oh2_fog_compute_xbox_planar_factor(
	float plane_dist,
	float view_z,
	float planar_min_distance,
	float planar_max_distance,
	float planar_max_depth,
	float eye_distance_to_plane,
	float planar_max_density)
{
	if (!vp_is_finite(plane_dist) || !vp_is_finite(view_z) || !vp_is_finite(planar_min_distance) ||
		!vp_is_finite(planar_max_distance) || !vp_is_finite(planar_max_depth) ||
		!vp_is_finite(eye_distance_to_plane) || !vp_is_finite(planar_max_density))
		return 0.0f;
	if (planar_max_density <= 0.0f) return 0.0f;
	float inv_depth = 1.0f / (planar_max_depth > 0.0001f ? planar_max_depth : 0.0001f);
	float inv_dist = 1.0f / (planar_max_distance > 0.0001f ? planar_max_distance : 0.0001f);
	float eye_depth_f = vp_clamp(-eye_distance_to_plane * inv_depth, 0.0f, 1.0f);
	float pix_depth_f = vp_clamp(-plane_dist * inv_depth, 0.0f, 1.0f);
	float depth_f = (eye_depth_f > pix_depth_f) ? eye_depth_f : pix_depth_f;
	if (depth_f <= 0.0f) return 0.0f;
	float dist_f = vp_clamp((view_z - planar_min_distance) * inv_dist, 0.0f, 1.0f);
	return vp_clamp(depth_f * dist_f * vp_clamp(planar_max_density, 0.0f, 1.0f), 0.0f, 1.0f);
}

bool oh2_is_widescreen_aspect(uint32_t width, uint32_t height)
{
	if (width == 0 || height == 0) return true;
	return ((float)width / (float)height) >= 1.5f;
}

float oh2_compute_viewport_aspect(
	int vp_x0, int vp_y0, int vp_x1, int vp_y1,
	uint32_t fallback_w, uint32_t fallback_h)
{
	int vw = vp_x1 - vp_x0;
	int vh = vp_y1 - vp_y0;
	if (vw > 0 && vh > 0)
	{
		float a = (float)vw / (float)vh;
		if (vp_is_finite(a) && a >= 0.25f && a <= 6.0f) return a;
	}
	if (fallback_w > 0 && fallback_h > 0)
	{
		float a = (float)fallback_w / (float)fallback_h;
		if (vp_is_finite(a) && a >= 0.25f && a <= 6.0f) return a;
	}
	return 4.0f / 3.0f;
}

void oh2_map_mouse_to_ui_coords(
	int mouse_x, int mouse_y,
	uint32_t win_w, uint32_t win_h,
	float ui_w, float ui_h,
	float *out_ui_x, float *out_ui_y)
{
	if (!out_ui_x || !out_ui_y) return;
	if (win_w == 0 || win_h == 0 || ui_w <= 0.0f || ui_h <= 0.0f)
	{
		*out_ui_x = 0.0f;
		*out_ui_y = 0.0f;
		return;
	}
	float win_aspect = (float)win_w / (float)win_h;
	float ui_aspect = ui_w / ui_h;
	float draw_x = 0.0f, draw_y = 0.0f;
	float draw_w = (float)win_w, draw_h = (float)win_h;
	if (win_aspect > ui_aspect)
	{
		/* Pillarbox (e.g. 21:9 or 32:9 ultrawide hosting 16:9/4:3 UI) */
		draw_w = draw_h * ui_aspect;
		draw_x = ((float)win_w - draw_w) * 0.5f;
	}
	else if (win_aspect < ui_aspect)
	{
		/* Letterbox */
		draw_h = draw_w / ui_aspect;
		draw_y = ((float)win_h - draw_h) * 0.5f;
	}
	float ux = ((float)mouse_x - draw_x) * (ui_w / (draw_w > 1.0f ? draw_w : 1.0f));
	float uy = ((float)mouse_y - draw_y) * (ui_h / (draw_h > 1.0f ? draw_h : 1.0f));
	*out_ui_x = vp_clamp(ux, 0.0f, ui_w);
	*out_ui_y = vp_clamp(uy, 0.0f, ui_h);
}

void oh2_water_compute_bump_matrix(
	float cam_fwd_x,
	float cam_fwd_y,
	float rotate_offset,
	float out_m2x2[4])
{
	if (!out_m2x2) return;
	float angle = 0.0f;
	if (vp_is_finite(cam_fwd_x) && vp_is_finite(cam_fwd_y) &&
		(cam_fwd_x * cam_fwd_x + cam_fwd_y * cam_fwd_y) > 1e-8f)
	{
		angle = atan2f(cam_fwd_x, cam_fwd_y);
	}
	if (vp_is_finite(rotate_offset))
	{
		angle += rotate_offset;
	}
	float s = sinf(angle);
	float c = cosf(angle);
	out_m2x2[0] = c;
	out_m2x2[1] = s;
	out_m2x2[2] = -s;
	out_m2x2[3] = c;
}

void oh2_water_compute_sun_dir(
	float heading,
	float pitch,
	float out_dir[3])
{
	if (!out_dir) return;
	if (!vp_is_finite(heading) || !vp_is_finite(pitch))
	{
		out_dir[0] = 0.35f; out_dir[1] = 0.45f; out_dir[2] = 0.82f;
		return;
	}
	float sin_theta = sinf(heading);
	float cos_theta = cosf(heading);
	float sin_phi = sinf(pitch);
	float cos_phi = cosf(pitch);
	float x = cos_theta * sin_phi;
	float y = sin_theta * sin_phi;
	float z = cos_phi;
	float len = sqrtf(x * x + y * y + z * z);
	if (!vp_is_finite(len) || len < 1e-4f)
	{
		out_dir[0] = 0.35f; out_dir[1] = 0.45f; out_dir[2] = 0.82f;
		return;
	}
	out_dir[0] = x / len;
	out_dir[1] = y / len;
	out_dir[2] = z / len;
}

void oh2_embm_unpack_signed_rg8(
	uint8_t r8,
	uint8_t g8,
	float *out_du,
	float *out_dv)
{
	if (out_du) *out_du = vp_clamp(((float)r8 - 128.0f) / 127.0f, -1.0f, 1.0f);
	if (out_dv) *out_dv = vp_clamp(((float)g8 - 128.0f) / 127.0f, -1.0f, 1.0f);
}

bool oh2_hud_should_suppress_for_user_alpha(
	bool is_waypoint_shader,
	bool is_rank_icon,
	bool in_gameplay,
	float user_alpha)
{
	if (is_waypoint_shader || is_rank_icon || !in_gameplay) return false;
	return vp_is_finite(user_alpha) && user_alpha <= 0.001f;
}

static bool vp_contains_ci(char const *haystack, char const *needle)
{
	if (!haystack || !needle || !needle[0]) return false;
	for (char const *h = haystack; *h; h++)
	{
		char const *p = h;
		char const *q = needle;
		while (*p && *q)
		{
			char a = (*p >= 'A' && *p <= 'Z') ? (char)(*p - 'A' + 'a') : *p;
			char b = (*q >= 'A' && *q <= 'Z') ? (char)(*q - 'A' + 'a') : *q;
			if (a != b) break;
			p++;
			q++;
		}
		if (!*q) return true;
	}
	return false;
}

bool oh2_is_opaque_unlit_illum_template(char const *stem_name)
{
	if (!stem_name || !stem_name[0]) return false;
	if (vp_contains_ci(stem_name, "transparent")) return false;
	return vp_contains_ci(stem_name, "\\opaque\\illum") ||
		vp_contains_ci(stem_name, "/opaque/illum") ||
		vp_contains_ci(stem_name, "illum_opaque") ||
		vp_contains_ci(stem_name, "illum_bloom_opaque") ||
		vp_contains_ci(stem_name, "illum_3_channel_opaque") ||
		vp_contains_ci(stem_name, "illum_bloom_3_channel_opaque");
}

void oh2_select_plasma_one_channel_emissive(
	unsigned long const *pixel_constants,
	long count,
	float out_rgb[3])
{
	if (!pixel_constants || !out_rgb || count <= 0) return;
	if (count >= 5)
	{
		unsigned long pc4 = pixel_constants[4];
		unsigned long r = (pc4 >> 16) & 0xFFu;
		unsigned long g = (pc4 >> 8) & 0xFFu;
		unsigned long b = pc4 & 0xFFu;
		if ((r | g | b) > 5u)
		{
			out_rgb[0] = (float)r / 255.0f;
			out_rgb[1] = (float)g / 255.0f;
			out_rgb[2] = (float)b / 255.0f;
		}
	}
	if (count >= 3)
	{
		unsigned long pc2_a = (pixel_constants[2] >> 24) & 0xFFu;
		if (pc2_a > 0u)
		{
			float sc = (float)pc2_a / 255.0f;
			out_rgb[0] *= sc;
			out_rgb[1] *= sc;
			out_rgb[2] *= sc;
		}
	}
}
