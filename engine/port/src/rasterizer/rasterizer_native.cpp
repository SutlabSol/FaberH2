#include "cseries/cseries.h"
#include "bitmaps/bitmap_group.h"
#include "bitmaps/bitmap_palettes.h"
#include "bitmaps/bitmaps.h"
#include "cache/cache_files.h"
#include "cache/cache_files_windows.h"
#include "cache/geometry_cache.h"
#include "cache/texture_cache.h"
#include "camera/director.h"
#include "effects/contrail_definitions.h"
#include "effects/decal_definitions.h"
#include "effects/decals.h"
#include "effects/effects.h"
#include "effects/particle_definitions.h"
#include "effects/particle_system.h"
#include "decorators/decorators.h"
#include "decorators/decorator_definitions.h"
#include "geometry/geometry_definitions_new.h"
#include "game/game.h"
#include "game/game_engine.h"
#include "game/game_globals.h"
#include "game/game_time.h"
#include "game/player_control.h"
#include "game/players.h"
#include "interface/interface.h"
#include "interface/new_hud.h"
#include "interface/new_hud_draw.h"
#include "interface/user_interface.h"
#include "interface/user_interface_channel.h"
#include "interface/user_interface_controller.h"
#include "main/level_definitions.h"
#include "main/levels.h"
#include "main/main_game.h"
#include "memory/data.h"
#include "math/function_definitions.h"
#include "math/real_math.h"
#include "models/model_definitions.h"
#include "models/model_skinning.h"
#include "models/models.h"
#include "models/render_model_definitions.h"
#include "networking/network_utilities.h"
#include "objects/light_definitions.h"
#include "objects/lights.h"
#include "objects/object_definitions.h"
#include "objects/objects.h"
#include "objects/widgets/liquid.h"
#include "objects/widgets/widgets.h"
#include "physics/breakable_surfaces.h"
#include "physics/collisions.h"
#include "port/cache_safety_helpers.h"
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include <exception>
#include "../config/options_overlay.h"
#include "../networking/master_browser.h"
#include "../networking/mp_sync.h"
#include "../platform/faberlive_profile.h"
#include "rasterizer/rasterizer.h"
#include "rasterizer/rasterizer_cinematics.h"
#include "rasterizer/rasterizer_decals.h"
#include "rasterizer/rasterizer_dynamic_reflect.h"
#include "rasterizer/rasterizer_dynamic_screen_geometry.h"
#include "rasterizer/rasterizer_fog.h"
#include "rasterizer/rasterizer_globals.h"
#include "rasterizer/rasterizer_lens_flares.h"
#include "rasterizer/rasterizer_main.h"
#include "rasterizer/rasterizer_memory.h"
#include "rasterizer/rasterizer_occlusion.h"
#include "rasterizer/rasterizer_profile.h"
#include "rasterizer/rasterizer_screen_effects.h"
#include "rasterizer/rasterizer_text.h"
#include "rasterizer/rasterizer_transparent_geometry.h"
#include "rasterizer/rasterizer_vertex_buffers.h"
#include "rasterizer/rasterizer_vertex_definitions.h"
#include "rasterizer/rasterizer_widgets.h"
#include "visual_parity.h"
#include "vulkan/vk_renderer.h"
#include "rasterizer/xbox/rasterizer_xbox_bink.h"
#include "rasterizer/xbox/rasterizer_xbox_bitmaps.h"
#include "rasterizer/xbox/rasterizer_xbox_decorators.h"
#include "rasterizer/xbox/rasterizer_xbox_dynamic_geometry.h"
#include "rasterizer/xbox/rasterizer_xbox_dynavobgeom.h"
#include "rasterizer/xbox/rasterizer_xbox_fog.h"
#include "rasterizer/xbox/rasterizer_xbox_lens_flares.h"
#include "rasterizer/xbox/rasterizer_xbox_main.h"
#include "rasterizer/xbox/rasterizer_xbox_particles.h"
#include "rasterizer/xbox/rasterizer_xbox_porn_dof.h"
#include "rasterizer/xbox/rasterizer_xbox_shader_submit_new.h"
#include "rasterizer/xbox/rasterizer_xbox_shadowbuffer.h"
#include "rasterizer/xbox/rasterizer_xbox_targets.h"
#include "rasterizer/xbox/rasterizer_xbox_widgets.h"
#include "render/render.h"
#include "render/render_cameras.h"
#include "render/render_contrails.h"
#include "render/render_layers.h"
#include "render/render_objects.h"
#include "render/render_prt.h"
#include "render/render_primitive.h"
#include "render/render_section_visibility.h"
#include "render/render_sky.h"
#include "render/render_submit.h"
#include "render/render_visibility.h"
#include "render/render_visible_geometry.h"
#include "render/render_water.h"
#include "render/render_weather.h"
#include "render/weather_system_definitions.h"
#include "render/shader_extern_info.h"
#include "saved_games/game_state.h"
#include "scenario/scenario.h"
#include "scenario/scenario_fog.h"
#include "scenario/scenario_interpolators.h"
#include "scenario/sky_definitions.h"
#include "shaders/shader_definitions.h"
#include "shaders/xbox_shader_states.h"
#include "structures/structure_bsp_definitions.h"
#include "structures/structure_lightmap_definitions.h"
#include "tag_files/string_ids.h"
#include "tag_files/tag_group_tags.h"
#include "tag_files/tag_groups.h"
#include "units/units.h"
#include "visibility/visibility_collection.h"
#include "frame_interp.h"

#include <xtl.h>
#include <ctype.h>
#include <malloc.h>
#include <math.h>
#include <string.h>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>

enum
{
	k_geometry_part_no_strips_bit = 3,
	k_lightmap_vb_incident_radiosity = 0,
	k_lightmap_vb_color = 1
};

struct structure_lightmap_geometry_bucket_data
{
	tag_block vertex_buffers; /* rasterizer_vertex_buffer */
};

extern s_new_hud_global_shader_data new_hud_global_shader_data;
extern bool debug_frame_rate_based_on_system_time;

static inline void *safe_tag_get(unsigned long group_tag, long tag_index)
{
	if (tag_index == NONE) return NULL;
	return tag_try_and_get_unsafe(group_tag, tag_index);
}

static bool g_rasterizer_initialized = false;
static DWORD g_render_states[64];
static rasterizer_dynamic_screen_geometry_parameters g_active_text_params;
static bool g_active_text_valid = false;
static long g_current_scene_depth_range = _render_scene_depth_range_all;
static long g_cached_scenario_index = NONE;
static float g_main_ui_vp_w = 640.0f;
static float g_main_ui_vp_h = 480.0f;
static float g_full_screen_w = 640.0f;
static float g_full_screen_h = 480.0f;

/* Milestone 3 (v0.22.0): Visual parity state (bloom overrides, fog, shadow buffer,
 * decorators, loading progress bar, and first-person scope aux copy). */
struct s_native_shadowbuffer_state
{
	bool generation_active;
	bool application_active;
	bool has_cinematic_bounds;
	bool blur_requested;
	float cinematic_half_ext;
	long last_light_index;
};

static oh2_bloom_override_state g_bloom_override;
static bool g_in_cinematic_bloom = false;
static oh2_ui_progress_state g_ui_progress;
static bool g_planar_fog_enabled = true;
static bool g_patchy_fog_active = false;
static bool g_atmo_fog_pass_active = false;
static s_native_shadowbuffer_state g_shadowbuffer_state;
static uint64_t g_decorators_drawn = 0;
static float g_scope_aux1_size[2] = { 0.0f, 0.0f };

static void submit_world_decorators(vk_world_draw_params const &base);
static void rasterizer_clear_map_caches(void);

static void compute_active_vp_norm(float out_vp[4])
{
	if (render_globals.player_window_count <= 1)
	{
		out_vp[0] = 0.0f; out_vp[1] = 0.0f; out_vp[2] = 1.0f; out_vp[3] = 1.0f;
		return;
	}
	float fw = g_full_screen_w > 1.0f ? g_full_screen_w : 640.0f;
	float fh = g_full_screen_h > 1.0f ? g_full_screen_h : 480.0f;
	out_vp[0] = (float)render.camera.viewport_bounds.x0 / fw;
	out_vp[1] = (float)render.camera.viewport_bounds.y0 / fh;
	out_vp[2] = (float)render.camera.viewport_bounds.x1 / fw;
	out_vp[3] = (float)render.camera.viewport_bounds.y1 / fh;
	if (out_vp[2] <= out_vp[0] || out_vp[3] <= out_vp[1])
	{
		out_vp[0] = 0.0f; out_vp[1] = 0.0f; out_vp[2] = 1.0f; out_vp[3] = 1.0f;
	}
}
static LARGE_INTEGER g_qpc_freq = {};
static LARGE_INTEGER g_qpc_start = {};
static LARGE_INTEGER g_qpc_last_present = {};
static bool g_qpc_inited = false;

/* Continuous sub-tick frame interpolation state (simulation stays strictly 30 Hz via game_time_get()). */
static long g_interp_last_tick = -1;
static int g_interp_subframe = 0;
static float g_interp_alpha = 1.0f;
static LARGE_INTEGER g_qpc_main_time_prev = {};
static bool g_qpc_main_time_inited = false;

bool port_use_high_precision_frame_time(void)
{
	port_config const *cfg = port_get_config();
	if (!cfg) return false;
	return (cfg->fps_cap != 30) || cfg->frame_interpolation;
}

void port_qpc_reset(void)
{
	if (!g_qpc_inited)
	{
		QueryPerformanceFrequency(&g_qpc_freq);
		QueryPerformanceCounter(&g_qpc_start);
		g_qpc_last_present = g_qpc_start;
		g_qpc_inited = true;
	}
	QueryPerformanceCounter(&g_qpc_main_time_prev);
	g_qpc_main_time_inited = true;
}

double port_qpc_step_seconds(void)
{
	port_config const *cfg = port_get_config();
	if (cfg && cfg->headless && (cfg->fps_cap > 30 || cfg->frame_interpolation))
	{
		int rate = (cfg->fps_cap > 30) ? cfg->fps_cap : 60;
		return 1.0 / (double)rate;
	}
	if (!g_qpc_inited)
	{
		QueryPerformanceFrequency(&g_qpc_freq);
		QueryPerformanceCounter(&g_qpc_start);
		g_qpc_last_present = g_qpc_start;
		g_qpc_inited = true;
	}
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (!g_qpc_main_time_inited)
	{
		g_qpc_main_time_prev = now;
		g_qpc_main_time_inited = true;
		return 1.0 / 60.0;
	}
	double dt = (double)(now.QuadPart - g_qpc_main_time_prev.QuadPart) / (double)g_qpc_freq.QuadPart;
	g_qpc_main_time_prev = now;
	if (dt < 0.00025) dt = 0.00025;
	if (dt > 0.10) dt = 0.10;
	return dt;
}

struct s_cam_interp_state
{
	bool valid;
	long prev_tick;
	long curr_tick;
	real_point3d prev_pos;
	real_point3d curr_pos;
	real_vector3d prev_fwd;
	real_vector3d curr_fwd;
	real_matrix4x3 prev_w2v;
	real_matrix4x3 curr_w2v;
	bool prev_has_pivot;
	bool curr_has_pivot;
	bool prev_third_person;
	bool curr_third_person;
	long prev_unit_index;
	long curr_unit_index;
	real_point3d prev_pivot;
	real_point3d curr_pivot;
	bool prev_is_cin;
	bool curr_is_cin;
	float prev_fov;
	float curr_fov;
	uint32_t prev_cin_cut_serial;
	uint32_t curr_cin_cut_serial;
};
static s_cam_interp_state g_cam_interp[4] = {};
static bool g_active_cam_interp_valid = false;
static real_point3d g_active_cam_interp_pos = {};

static void reset_all_cam_interp(void)
{
	for (int i = 0; i < 4; i++)
	{
		memset(&g_cam_interp[i], 0, sizeof(g_cam_interp[i]));
		g_cam_interp[i].prev_unit_index = NONE;
		g_cam_interp[i].curr_unit_index = NONE;
	}
	g_active_cam_interp_valid = false;
}

struct s_world_xform_interp_entry
{
	long prev_tick;
	long curr_tick;
	long object_index;
	float prev_scale;
	float curr_scale;
	oh2_interp_mat4x3 prev_m;
	oh2_interp_mat4x3 curr_m;
};
static std::unordered_map<uint64_t, s_world_xform_interp_entry> g_world_xform_interp_cache;
static real_matrix4x3 g_world_xform_blend_scratch;
static long g_wx_prune_last_tick = -1;

struct s_obj_origin_interp_entry
{
	long prev_tick;
	long curr_tick;
	oh2_interp_vec3 prev_pos;
	oh2_interp_vec3 curr_pos;
};
static std::unordered_map<uint32_t, s_obj_origin_interp_entry> g_obj_origin_interp_cache;
static long g_obj_origin_prune_last_tick = -1;

struct s_dyn_light_interp_entry
{
	long prev_tick;
	long curr_tick;
	long attached_object_index;
	oh2_interp_vec3 prev_pos;
	oh2_interp_vec3 curr_pos;
	oh2_interp_vec3 prev_fwd;
	oh2_interp_vec3 curr_fwd;
};
static std::unordered_map<uint32_t, s_dyn_light_interp_entry> g_dyn_light_interp_cache;
static long g_dyn_light_prune_last_tick = -1;
static long g_active_attachment_object_index = NONE;

static void record_object_origin_for_interp(long object_index)
{
	port_config const *cfg = port_get_config();
	if (object_index == NONE || !cfg || !cfg->frame_interpolation || cfg->fps_cap == 30 || !game_in_progress())
		return;
	object_datum const *obj = object_try_and_get(object_index);
	if (!obj || obj->object.flags.test(_object_hidden_bit))
		return;

	long cur_tick = game_time_get();
	if (cur_tick != g_obj_origin_prune_last_tick)
	{
		g_obj_origin_prune_last_tick = cur_tick;
		for (auto it = g_obj_origin_interp_cache.begin(); it != g_obj_origin_interp_cache.end(); )
		{
			if (abs(cur_tick - it->second.curr_tick) > 16 || cur_tick < it->second.curr_tick)
				it = g_obj_origin_interp_cache.erase(it);
			else
				++it;
		}
	}

	real_point3d origin = {};
	object_get_origin(object_index, &origin);
	oh2_interp_vec3 p = { origin.x, origin.y, origin.z };
	uint32_t key = (uint32_t)object_index;
	auto it = g_obj_origin_interp_cache.find(key);
	if (it == g_obj_origin_interp_cache.end())
	{
		s_obj_origin_interp_entry e = {};
		e.prev_tick = e.curr_tick = cur_tick;
		e.prev_pos = e.curr_pos = p;
		g_obj_origin_interp_cache[key] = e;
	}
	else if (it->second.curr_tick != cur_tick)
	{
		oh2_interp_vec3 zf = { 1.0f, 0.0f, 0.0f };
		bool cut = oh2_frame_interp_is_cut(it->second.curr_pos, p, zf, zf, it->second.curr_tick, cur_tick, k_oh2_interp_world_max_dist_sq, -2.0f);
		it->second.prev_pos = cut ? p : it->second.curr_pos;
		it->second.curr_pos = p;
		it->second.prev_tick = it->second.curr_tick;
		it->second.curr_tick = cur_tick;
	}
}

static real_matrix4x3 const *maybe_interpolate_world_xform(uint64_t key, real_matrix4x3 const *src, bool cam_local = false, long object_index = NONE)
{
	port_config const *cfg = port_get_config();
	if (key == 0 || !src || !cfg || !cfg->frame_interpolation || cfg->fps_cap == 30 || !game_in_progress())
		return src;
	if (!cam_local && object_index != NONE)
	{
		object_datum const *obj = object_try_and_get(object_index);
		if (obj && obj->object.flags.test(_object_hidden_bit))
			return src;
	}
	long cur_tick = game_time_get();
	if (cur_tick != g_wx_prune_last_tick)
	{
		g_wx_prune_last_tick = cur_tick;
		for (auto it = g_world_xform_interp_cache.begin(); it != g_world_xform_interp_cache.end(); )
		{
			if (abs(cur_tick - it->second.curr_tick) > 16 || cur_tick < it->second.curr_tick)
				it = g_world_xform_interp_cache.erase(it);
			else
				++it;
		}
	}
	oh2_interp_mat4x3 m;
	m.fwd[0] = src->matrix3x3.forward.i; m.fwd[1] = src->matrix3x3.forward.j; m.fwd[2] = src->matrix3x3.forward.k;
	m.left[0] = src->matrix3x3.left.i;   m.left[1] = src->matrix3x3.left.j;   m.left[2] = src->matrix3x3.left.k;
	m.up[0] = src->matrix3x3.up.i;       m.up[1] = src->matrix3x3.up.j;       m.up[2] = src->matrix3x3.up.k;
	m.pos[0] = src->position.x;          m.pos[1] = src->position.y;          m.pos[2] = src->position.z;
	float m_scale = src->scale;

	oh2_interp_vec3 c_raw = {}, c_interp = {}, c_f = {}, c_l = {}, c_u = {};
	if (cam_local)
	{
		c_raw = { render.camera.position.x, render.camera.position.y, render.camera.position.z };
		c_interp = g_active_cam_interp_valid
			? oh2_interp_vec3{ g_active_cam_interp_pos.x, g_active_cam_interp_pos.y, g_active_cam_interp_pos.z }
			: c_raw;
		oh2_interp_vec3 raw_f = { render.camera.forward.i, render.camera.forward.j, render.camera.forward.k };
		oh2_interp_vec3 raw_u = { render.camera.up.i, render.camera.up.j, render.camera.up.k };
		oh2_frame_interp_build_cam_basis(raw_f, raw_u, &c_f, &c_l, &c_u);
		oh2_interp_mat4x3 loc;
		oh2_frame_interp_world_to_cam_local_mat4x3(c_raw, c_f, c_l, c_u, m, &loc);
		m = loc;
	}

	s_world_xform_interp_entry &e = g_world_xform_interp_cache[key];
	if ((e.curr_tick == 0 && e.prev_tick == 0) || (object_index != NONE && e.object_index != object_index))
	{
		e.prev_m = m; e.curr_m = m;
		e.prev_scale = e.curr_scale = m_scale;
		e.prev_tick = e.curr_tick = cur_tick;
		e.object_index = object_index;
	}
	else if (e.curr_tick != cur_tick)
	{
		oh2_interp_vec3 p0 = { e.curr_m.pos[0], e.curr_m.pos[1], e.curr_m.pos[2] };
		oh2_interp_vec3 p1 = { m.pos[0], m.pos[1], m.pos[2] };
		oh2_interp_vec3 f0 = { e.curr_m.fwd[0], e.curr_m.fwd[1], e.curr_m.fwd[2] };
		oh2_interp_vec3 f1 = { m.fwd[0], m.fwd[1], m.fwd[2] };
		float max_d2 = cam_local ? k_oh2_interp_cam_local_max_dist_sq : k_oh2_interp_world_max_dist_sq;
		bool cut = oh2_frame_interp_is_cut(p0, p1, f0, f1, e.curr_tick, cur_tick, max_d2, -2.0f);
		e.prev_m = cut ? m : e.curr_m;
		e.prev_scale = cut ? m_scale : e.curr_scale;
		e.curr_m = m;
		e.curr_scale = m_scale;
		e.prev_tick = e.curr_tick;
		e.curr_tick = cur_tick;
		e.object_index = object_index;
	}
	if (g_interp_alpha >= 0.999f || (e.prev_tick == e.curr_tick && !(cam_local && g_active_cam_interp_valid)))
		return src;

	oh2_interp_mat4x3 bm = (e.prev_tick != e.curr_tick) ? e.curr_m : m;
	float bscale = m_scale;
	if (e.prev_tick != e.curr_tick)
	{
		oh2_frame_interp_blend_mat4x3_ex(e.prev_m, e.prev_scale, e.curr_m, e.curr_scale, g_interp_alpha, &bm, &bscale);
	}
	if (cam_local)
	{
		oh2_interp_mat4x3 wm;
		oh2_frame_interp_cam_local_to_world_mat4x3(c_interp, c_f, c_l, c_u, bm, &wm);
		bm = wm;
	}
	g_world_xform_blend_scratch.matrix3x3.forward = { bm.fwd[0], bm.fwd[1], bm.fwd[2] };
	g_world_xform_blend_scratch.matrix3x3.left = { bm.left[0], bm.left[1], bm.left[2] };
	g_world_xform_blend_scratch.matrix3x3.up = { bm.up[0], bm.up[1], bm.up[2] };
	g_world_xform_blend_scratch.position = { bm.pos[0], bm.pos[1], bm.pos[2] };
	g_world_xform_blend_scratch.scale = bscale;
	return &g_world_xform_blend_scratch;
}

struct s_skin_interp_entry
{
	long prev_tick;
	long curr_tick;
	long object_index;
	std::vector<s_model_skinning_matrix> prev_mats;
	std::vector<s_model_skinning_matrix> curr_mats;
};
static std::unordered_map<uint64_t, s_skin_interp_entry> g_skin_interp_cache;
static std::vector<s_model_skinning_matrix> g_skin_blend_scratch;
static std::vector<s_model_skinning_matrix> g_base_skin_blend_scratch;
static std::vector<s_model_skinning_matrix> g_skin_local_scratch;
static s_model_skinning_matrix g_rigid_blend_scratch;
static long g_skin_prune_last_tick = -1;

static void skin_mat_to_interp(s_model_skinning_matrix const &s, oh2_interp_skin_mat *out)
{
	out->m[0][0] = s.x.i; out->m[0][1] = s.x.j; out->m[0][2] = s.x.k; out->m[0][3] = s.x.l;
	out->m[1][0] = s.y.i; out->m[1][1] = s.y.j; out->m[1][2] = s.y.k; out->m[1][3] = s.y.l;
	out->m[2][0] = s.z.i; out->m[2][1] = s.z.j; out->m[2][2] = s.z.k; out->m[2][3] = s.z.l;
}

static void interp_to_skin_mat(oh2_interp_skin_mat const &in, s_model_skinning_matrix *out)
{
	out->x.i = in.m[0][0]; out->x.j = in.m[0][1]; out->x.k = in.m[0][2]; out->x.l = in.m[0][3];
	out->y.i = in.m[1][0]; out->y.j = in.m[1][1]; out->y.k = in.m[1][2]; out->y.l = in.m[1][3];
	out->z.i = in.m[2][0]; out->z.j = in.m[2][1]; out->z.k = in.m[2][2]; out->z.l = in.m[2][3];
}

static void blend_skinning_matrix(s_model_skinning_matrix const &a, s_model_skinning_matrix const &b, float t, s_model_skinning_matrix *out)
{
	oh2_interp_skin_mat ma, mb, mr;
	skin_mat_to_interp(a, &ma);
	skin_mat_to_interp(b, &mb);
	oh2_frame_interp_blend_skin_mat(ma, mb, t, &mr);
	interp_to_skin_mat(mr, out);
}

static s_model_skinning_matrix const *maybe_interpolate_skinning_mats(
	uint64_t cache_key,
	s_model_skinning_matrix const *src_mats,
	long count,
	s_model_skinning_matrix *single_scratch = NULL,
	std::vector<s_model_skinning_matrix> *vec_scratch = NULL,
	bool cam_local = false,
	long object_index = NONE)
{
	port_config const *cfg = port_get_config();
	if (cache_key == 0 || !cfg || !cfg->frame_interpolation || cfg->fps_cap == 30 || !src_mats || count <= 0 || count > 256 || !game_in_progress())
		return src_mats;
	if (!cam_local && object_index != NONE)
	{
		object_datum const *obj = object_try_and_get(object_index);
		if (obj && obj->object.flags.test(_object_hidden_bit))
			return src_mats;
	}

	long cur_tick = game_time_get();
	if (cur_tick != g_skin_prune_last_tick)
	{
		g_skin_prune_last_tick = cur_tick;
		for (auto it = g_skin_interp_cache.begin(); it != g_skin_interp_cache.end(); )
		{
			if (abs(cur_tick - it->second.curr_tick) > 16 || cur_tick < it->second.curr_tick)
				it = g_skin_interp_cache.erase(it);
			else
				++it;
		}
	}

	s_model_skinning_matrix const *in_mats = src_mats;
	oh2_interp_vec3 c_raw = {}, c_interp = {}, c_f = {}, c_l = {}, c_u = {};
	if (cam_local)
	{
		c_raw = { render.camera.position.x, render.camera.position.y, render.camera.position.z };
		c_interp = g_active_cam_interp_valid
			? oh2_interp_vec3{ g_active_cam_interp_pos.x, g_active_cam_interp_pos.y, g_active_cam_interp_pos.z }
			: c_raw;
		oh2_interp_vec3 raw_f = { render.camera.forward.i, render.camera.forward.j, render.camera.forward.k };
		oh2_interp_vec3 raw_u = { render.camera.up.i, render.camera.up.j, render.camera.up.k };
		oh2_frame_interp_build_cam_basis(raw_f, raw_u, &c_f, &c_l, &c_u);

		g_skin_local_scratch.resize((size_t)count);
		for (long i = 0; i < count; i++)
		{
			oh2_interp_skin_mat wm, lm;
			skin_mat_to_interp(src_mats[i], &wm);
			oh2_frame_interp_world_to_cam_local_skin_mat(c_raw, c_f, c_l, c_u, wm, &lm);
			interp_to_skin_mat(lm, &g_skin_local_scratch[i]);
		}
		in_mats = g_skin_local_scratch.data();
	}

	s_skin_interp_entry &e = g_skin_interp_cache[cache_key];
	if (e.curr_mats.size() != (size_t)count || (object_index != NONE && e.object_index != object_index))
	{
		e.prev_mats.assign(in_mats, in_mats + count);
		e.curr_mats.assign(in_mats, in_mats + count);
		e.prev_tick = cur_tick;
		e.curr_tick = cur_tick;
		e.object_index = object_index;
	}
	else if (e.curr_tick != cur_tick)
	{
		/* Tick jump/revert snaps all nodes; otherwise per-node cut checks happen during blending
		 * (aligned with upstream 1.3248.0.0 halo_frame_interpolator.cpp).
		 */
		bool tick_cut = (abs(cur_tick - e.curr_tick) > 2) || (cur_tick < e.curr_tick);
		if (tick_cut)
		{
			e.prev_mats.assign(in_mats, in_mats + count);
		}
		else
		{
			e.prev_mats = e.curr_mats;
		}
		e.curr_mats.assign(in_mats, in_mats + count);
		e.prev_tick = e.curr_tick;
		e.curr_tick = cur_tick;
		e.object_index = object_index;
	}

	if (g_interp_alpha >= 0.999f || (e.prev_tick == e.curr_tick && !(cam_local && g_active_cam_interp_valid)))
		return src_mats;

	float const max_d2 = cam_local ? k_oh2_interp_cam_local_max_dist_sq : k_oh2_interp_world_max_dist_sq;
	auto blend_node = [&](long idx, s_model_skinning_matrix *dst)
	{
		s_model_skinning_matrix tmp;
		if (e.prev_tick != e.curr_tick)
		{
			float p0[3] = { e.prev_mats[idx].x.l, e.prev_mats[idx].y.l, e.prev_mats[idx].z.l };
			float p1[3] = { e.curr_mats[idx].x.l, e.curr_mats[idx].y.l, e.curr_mats[idx].z.l };
			if (oh2_frame_interp_node_is_cut(p0, p1, max_d2))
				tmp = e.curr_mats[idx];
			else
				blend_skinning_matrix(e.prev_mats[idx], e.curr_mats[idx], g_interp_alpha, &tmp);
		}
		else
		{
			tmp = in_mats[idx];
		}
		if (cam_local)
		{
			oh2_interp_skin_mat lm, wm;
			skin_mat_to_interp(tmp, &lm);
			oh2_frame_interp_cam_local_to_world_skin_mat(c_interp, c_f, c_l, c_u, lm, &wm);
			interp_to_skin_mat(wm, dst);
		}
		else
		{
			*dst = tmp;
		}
	};

	if (count == 1 && single_scratch != NULL)
	{
		blend_node(0, single_scratch);
		return single_scratch;
	}

	std::vector<s_model_skinning_matrix> &out_vec = vec_scratch ? *vec_scratch : g_skin_blend_scratch;
	out_vec.resize((size_t)count);
	for (long i = 0; i < count; i++)
	{
		blend_node(i, &out_vec[i]);
	}
	return out_vec.data();
}

/* Batch 2 runtime interpolation hooks declared in port/port_runtime.h. */
void port_interp_invalidate_object(long object_index)
{
	if (object_index == NONE) return;
	g_obj_origin_interp_cache.erase((uint32_t)object_index);
	for (auto it = g_world_xform_interp_cache.begin(); it != g_world_xform_interp_cache.end(); )
	{
		if (it->second.object_index == object_index)
			it = g_world_xform_interp_cache.erase(it);
		else
			++it;
	}
	for (auto it = g_skin_interp_cache.begin(); it != g_skin_interp_cache.end(); )
	{
		if (it->second.object_index == object_index)
			it = g_skin_interp_cache.erase(it);
		else
			++it;
	}
	for (auto it = g_dyn_light_interp_cache.begin(); it != g_dyn_light_interp_cache.end(); )
	{
		if (it->second.attached_object_index == object_index)
			it = g_dyn_light_interp_cache.erase(it);
		else
			++it;
	}
}

void port_interp_clear_all(void)
{
	reset_all_cam_interp();
	g_skin_interp_cache.clear();
	g_world_xform_interp_cache.clear();
	g_obj_origin_interp_cache.clear();
	g_dyn_light_interp_cache.clear();
	g_active_attachment_object_index = NONE;
}

bool port_interp_get_object_origin(long object_index, float out_origin[3])
{
	if (!out_origin || object_index == NONE) return false;
	port_config const *cfg = port_get_config();
	if (!cfg || !cfg->frame_interpolation || cfg->fps_cap == 30 || !game_in_progress() || g_interp_alpha >= 0.999f)
		return false;
	auto it = g_obj_origin_interp_cache.find((uint32_t)object_index);
	if (it == g_obj_origin_interp_cache.end() || it->second.prev_tick == it->second.curr_tick)
		return false;
	float t = g_interp_alpha, s = 1.0f - t;
	out_origin[0] = it->second.prev_pos.x * s + it->second.curr_pos.x * t;
	out_origin[1] = it->second.prev_pos.y * s + it->second.curr_pos.y * t;
	out_origin[2] = it->second.prev_pos.z * s + it->second.curr_pos.z * t;
	return true;
}

bool port_interp_get_object_delta(long object_index, float out_delta[3])
{
	if (!out_delta || object_index == NONE) return false;
	out_delta[0] = out_delta[1] = out_delta[2] = 0.0f;
	port_config const *cfg = port_get_config();
	if (!cfg || !cfg->frame_interpolation || cfg->fps_cap == 30 || !game_in_progress() || g_interp_alpha >= 0.999f)
		return false;
	auto it = g_obj_origin_interp_cache.find((uint32_t)object_index);
	if (it == g_obj_origin_interp_cache.end() || it->second.prev_tick == it->second.curr_tick)
		return false;
	float back = 1.0f - g_interp_alpha;
	out_delta[0] = -back * (it->second.curr_pos.x - it->second.prev_pos.x);
	out_delta[1] = -back * (it->second.curr_pos.y - it->second.prev_pos.y);
	out_delta[2] = -back * (it->second.curr_pos.z - it->second.prev_pos.z);
	return true;
}

bool port_interp_get_light_position(long light_index, float out_position[3])
{
	if (!out_position || light_index == NONE) return false;
	port_config const *cfg = port_get_config();
	if (!cfg || !cfg->frame_interpolation || cfg->fps_cap == 30 || !game_in_progress() || g_interp_alpha >= 0.999f)
		return false;
	auto it = g_dyn_light_interp_cache.find((uint32_t)light_index);
	if (it == g_dyn_light_interp_cache.end() || it->second.prev_tick == it->second.curr_tick)
		return false;
	float t = g_interp_alpha, s = 1.0f - t;
	out_position[0] = it->second.prev_pos.x * s + it->second.curr_pos.x * t;
	out_position[1] = it->second.prev_pos.y * s + it->second.curr_pos.y * t;
	out_position[2] = it->second.prev_pos.z * s + it->second.curr_pos.z * t;
	return true;
}

/* ---------- Bitmap -> Vulkan texture tracking */

struct s_native_bitmap_entry
{
	int vk_handle;
	bool dirty;
	bool owns_pixels;
	D3DBaseTexture dummy_hw;
	size_t decoded_size;
	int uploaded_mip_shift;
	bool mip0_upgrade_attempted;
	bool is_3d_atlas;
	int atlas_slice_w;
	int atlas_depth;
	int atlas_cols;
	int atlas_rows;
	std::vector<uint8_t> cached_src_copy;
};

struct s_paletted_bm_key
{
	bitmap_data const *bm;
	long palette_index;
	bool operator==(s_paletted_bm_key const &o) const
	{
		return bm == o.bm && palette_index == o.palette_index;
	}
};

struct s_paletted_bm_key_hash
{
	size_t operator()(s_paletted_bm_key const &k) const
	{
		return (size_t)((uintptr_t)k.bm ^ ((uintptr_t)k.palette_index * 2654435761u));
	}
};

static std::unordered_map<bitmap_data const *, s_native_bitmap_entry *> g_bitmap_map;
static std::unordered_map<s_paletted_bm_key, int, s_paletted_bm_key_hash> g_paletted_bm_map;
static std::vector<uint8_t> g_rgba_scratch;
static int g_mip0_upgrades_this_frame = 0;

struct s_cached_shader_mat
{
	int diffuse_vk;
	int bump_vk;
	int detail0_vk;
	int detail1_vk;
	int illum_vk;
	int cc_mask_vk;
	int envmap_vk;
	float base_uv_scale[4];      /* sx, sy, ox, oy */
	float detail_scales[4];      /* d0.x, d0.y, d1.x, d1.y */
	float bump_illum_scales[4];  /* bump.x, bump.y, illum.x, illum.y */
	float spec_color_str[4];     /* rgb, strength */
	float emissive_color[4];     /* rgb, lightmap_scale */
	float trans_tint[4];         /* rgb, alpha for transparent-only shaders */
	float trans_tint2[4];        /* second rgb tint for multi-layer plasma shaders */
	float env_tint[3];           /* perpendicular rgb tint for reflective opaque/visor env shaders */
	float env_tint_para[3];      /* parallel rgb tint for Fresnel env reflections */
	float env_perp_alpha;
	float env_para_alpha;
	float env_strength;
	float vc_alpha_scale;
	std::vector<string_id> overlay_inputs;
	bool is_additive;
	bool is_add_one_one;
	bool is_alpha_blend;
	bool is_premult_alpha;
	bool is_multiplicative;
	bool is_alpha_test;
	bool alpha_test_in_bump;
	bool alpha_test_in_illum;
	bool has_bloom_pass;
	float bloom_emissive_rgb[3];
	int bloom_diffuse_vk;
	bool is_two_sided;
	bool is_transparent_only;
	bool is_overlay;
	bool has_change_color;
	bool has_zero_pixel_constants;
	bool has_overlays;
	bool has_uv_scroll; /* port: true only for shaders with actual UV translation (not color/meter overlays like plasma_rifle_current) */
	bool diffuse_is_luma_only;
	bool detail0_is_luma_only;
	bool is_multi_layer_trans;
	bool is_transparent_lit;
	uint8_t change_color_channels;
	bool has_env_map;
	bool is_high_env_reflect;
	bool has_detail_blend;
	bool has_spec_mask_in_alpha;
	bool is_water;
	int water_fresnel_vk;
	int water_2d_refl_vk;
	int water_2d_plane_vk;
	float water_vc0[4];
	bool is_sun_volume;
	float sun_vol_tint[4];
	bool is_fp_scope_lcd;
	bool skip_render;
	bool illum_green_mask;
	bool is_opaque_unlit_illum;
	float opaque_bloom_scale;
	bool is_illum_3_channel;
	float illum_ch1_rgb[3];
	float illum_ch2_rgb[3];
	bool is_plasma_mask_offset;
	int pmo_t0_vk, pmo_t1_vk, pmo_t2_vk, pmo_t3_vk;
	float pmo_t0_uv[4], pmo_t1_uv[4];
	float pmo_arc_rgb[3], pmo_base_rgb[3];
	float pmo_noise1_scale, pmo_noise0_mix, pmo_power;
	bool det0_is_mask;
	bool is_plasma_shield;
	bool is_overshield;
	bool has_shield_pc;
	float shield_pc_rgb[3][3];
	int shield_atlas_slice_w;
	int shield_atlas_depth;
	int shield_atlas_cols;
	int shield_atlas_rows;
	bool has_addr_states;
	uint8_t slot_addr_u[6];
	uint8_t slot_addr_v[6];
	bool has_z_prepass;
	bool has_holo_base_fresnel;
	float holo_perp_rgb[3];
	float holo_para_rgb[3];
	float holo_perp_alpha;
	float holo_para_alpha;
	float holo_base_alpha_scale;
	bool is_hologram_overlay;
	int holo_t1_vk;
	int holo_t2_vk;
	int holo_t3_vk;
	float holo_pc0_a;
	float holo_pc1_a;
	float holo_pc3_a;
	float holo_pc2_rgb[3];
	float holo_uv_scale[3][2];
	bool has_plasma_iso_pass;
	int plasma_t1_vk;
	int plasma_t2_vk;
	int plasma_mask_vk;
	float plasma_t1_uv[4];
	float plasma_t2_uv[4];
	float plasma_mask_uv[4];
	float plasma_pc5_rgb[3];
	float plasma_pc6_rgb[3];
	float plasma_pc8_rgb[3];
	float plasma_pc7_a;
	bool has_bumped_env_add_pass;
	int benv_bump_vk;
	int benv_env_vk;
	float benv_bump_uv[4];
	float benv_perp_rgb[3];
	float benv_para_rgb[3];
	float benv_perp_alpha;
	float benv_para_alpha;
	bool resolved;
};

static std::unordered_map<long, s_cached_shader_mat> g_shader_mat_cache;
static std::vector<vk_world_vertex> g_world_vert_scratch;
static std::vector<uint32_t> g_world_idx_scratch;

/* HUD / screen-effect immediate-mode triangle-fan / triangle-strip capture */
struct s_se_vertex { float x, y, u, v, r, g, b, a; };
static bool g_se_active = false;
static bool g_se_in_prim = false;
static bool g_se_is_hud_meter = false;
static uint32_t g_se_hud_mode = 0;
static bool g_se_is_emblem_quad = false;
static bool g_se_is_small_emblem_quad = false;
static int g_faberlive_emblem_vk_tex = 0;
static bool g_faberlive_emblem_tried = false;

static int rasterizer_get_faberlive_emblem_vk_tex(void)
{
	port_config const *cfg = port_get_config();
	if (!cfg || cfg->xbox_authentic) return 0;
	if (g_faberlive_emblem_tried) return g_faberlive_emblem_vk_tex;
	g_faberlive_emblem_tried = true;
	uint8_t rgba[64 * 64 * 4];
	if (oh2_faberlive_load_emblem_rgba(rgba))
	{
		g_faberlive_emblem_vk_tex = vk_texture_create_or_update(0, 64, 64, rgba, true, false);
	}
	return g_faberlive_emblem_vk_tex;
}

static int g_faberlive_np_vk_tex = 0;
static int g_faberlive_np_loaded_id = -1;
static int g_faberlive_rk_vk_tex = 0;
static int g_faberlive_rk_key = -1;

static int rasterizer_get_faberlive_nameplate_vk_tex(int np_id)
{
	if (g_faberlive_np_loaded_id == np_id) return g_faberlive_np_vk_tex;
	g_faberlive_np_loaded_id = np_id;
	std::vector<uint8_t> rgba;
	int w = 0, h = 0;
	if (oh2_faberlive_load_nameplate_rgba(np_id, &w, &h, &rgba) && w > 0 && h > 0)
	{
		g_faberlive_np_vk_tex = vk_texture_create_or_update(g_faberlive_np_vk_tex, w, h, rgba.data(), true, false);
	}
	return g_faberlive_np_vk_tex;
}

static int rasterizer_get_faberlive_rank_vk_tex(int tour, int rank)
{
	int key = ((tour & 0xFF) << 8) | (rank & 0xFF);
	if (g_faberlive_rk_key == key && g_faberlive_rk_vk_tex >= VK_TEX_USER_FIRST) return g_faberlive_rk_vk_tex;
	g_faberlive_rk_key = key;
	uint8_t rgba[64 * 64 * 4];
	oh2_faberlive_generate_rank_shield_rgba(tour, rank, rgba);
	g_faberlive_rk_vk_tex = vk_texture_create_or_update(g_faberlive_rk_vk_tex, 64, 64, rgba, true, false);
	return g_faberlive_rk_vk_tex;
}

static void submit_textured_rect(float fw, float fh, int tex_handle, float x, float y, float w, float h, float u0, float v0, float u1, float v1)
{
	vk_ui_quad_cmd q;
	memset(&q, 0, sizeof(q));
	q.tex0_handle = tex_handle;
	q.viewport_w = fw;
	q.viewport_h = fh;
	q.blend_mode = VK_BLEND_ALPHA;
	q.flags = 1u;
	q.tint0[0] = q.tint0[1] = q.tint0[2] = q.tint0[3] = 1.0f;
	q.verts[0] = { x,     y,     u0, v0, u0, v0, 1.0f, 1.0f, 1.0f, 1.0f };
	q.verts[1] = { x + w, y,     u1, v0, u1, v0, 1.0f, 1.0f, 1.0f, 1.0f };
	q.verts[2] = { x + w, y + h, u1, v1, u1, v1, 1.0f, 1.0f, 1.0f, 1.0f };
	q.verts[3] = { x,     y + h, u0, v1, u0, v1, 1.0f, 1.0f, 1.0f, 1.0f };
	q.ignore_pillarbox = true;
	vk_renderer_submit_2d_quad(&q);
}

static void draw_faberlive_main_menu_card(void)
{
	port_config const *cfg = port_get_config();
	if (!cfg || cfg->xbox_authentic) return;
	if (!game_is_ui_shell()) return;
	if (oh2_options_is_visible()) return;
	if (user_interface_active_on_channel_in_window(_user_interface_channel_gameshell_dialog, _console_window)) return;
	if (!vk_renderer_is_initialized()) return;

	oh2_faberlive_sync_profile_once();
	s_oh2_faberlive_profile const *fl = oh2_faberlive_get_cached_profile();
	if (!fl || !fl->has_gamertag || !fl->nameplate_display) return;

	uint32_t win_w = 0, win_h = 0;
	vk_renderer_get_window_size(&win_w, &win_h);
	if (win_w < 320 || win_h < 200) return;

	float fw = (float)win_w;
	float fh = (float)win_h;
	float s = fh / 640.0f;
	if (s < 0.70f) s = 0.70f;
	if (s > 2.50f) s = 2.50f;

	bool is_compact = oh2_browser_is_visible();
	if (is_compact) return; /* port: hide corner nameplate behind Server Browser header */
	float np_w = 286.0f * s;
	float np_h = 40.0f * s;
	float np_m = 8.0f * s;
	float np_top_y = 3.0f * s; /* port: align bottom edge flush with Halo 2's top horizontal shelf line */
	float x0 = fw - np_m - np_w;
	float y0 = np_top_y;
	if (!is_compact)
	{
		if (fl->nameplate_corner == 1) { x0 = np_m; y0 = np_top_y; }
		else if (fl->nameplate_corner == 2) { x0 = np_m; y0 = fh - np_m - np_h; }
		else if (fl->nameplate_corner == 3) { x0 = fw - np_m - np_w; y0 = fh - np_m - np_h; }
	}
	else
	{
		y0 = 6.0f * s;
	}

	int np_id = fl->nameplate >= 0 ? fl->nameplate : 0;
	int np_tex = rasterizer_get_faberlive_nameplate_vk_tex(np_id);
	int em_tex = rasterizer_get_faberlive_emblem_vk_tex();
	int rk_tex = rasterizer_get_faberlive_rank_vk_tex(fl->tour, fl->rank);
	bool animated = oh2_faberlive_nameplate_is_animated(np_id);
	unsigned long ms = GetTickCount();

	/* Canonical trim color (#3FD0FF, subtle pulse when animated) */
	float tr = 0x3F / 255.0f, tg = 0xD0 / 255.0f, tb = 1.0f;
	if (animated && np_tex >= VK_TEX_USER_FIRST)
	{
		float pulse = 0.5f + 0.5f * sinf((float)ms * 0.0055f);
		float t = 0.35f * pulse;
		tr = tr + (1.0f - tr) * t;
		tg = tg + (1.0f - tg) * t;
		tb = tb + (1.0f - tb) * t;
	}

	/* (a) Full-bleed np_XX.png or clean 4-band navy fallback */
	if (np_tex >= VK_TEX_USER_FIRST)
	{
		submit_textured_rect(fw, fh, np_tex, x0, y0, np_w, np_h, 0.0f, 0.0f, 1.0f, 1.0f);
	}
	else
	{
		for (int b = 0; b < 4; b++)
		{
			float frac = (float)b / 3.0f;
			float bx = x0 + (np_w * (float)b) * 0.25f;
			float bw = (b == 3) ? (np_w - (np_w * 0.75f)) : (np_w * 0.25f);
			float r = (11.0f + (15.0f - 11.0f) * frac) / 255.0f;
			float g = (24.0f + (46.0f - 24.0f) * frac) / 255.0f;
			float bl = (40.0f + (64.0f - 40.0f) * frac) / 255.0f;
			oh2_overlay_draw_rect(fw, fh, bx, y0, bw, np_h, r, g, bl, 0.91f);
		}
	}

	/* (b) Live 60 FPS animated nameplate overlays (matches FaberCE / FaberH3) */
	if (np_tex >= VK_TEX_USER_FIRST && animated && !is_compact)
	{
		float cx0 = x0 + 4.0f * s, cy0 = y0 + 1.0f * s, cx1 = x0 + np_w - 1.0f * s, cy1 = y0 + np_h - 1.0f * s;
		auto draw_clip = [&](float rx, float ry, float rw, float rh, float rr, float gg, float bb, float aa) {
			float x_a = rx < cx0 ? cx0 : rx;
			float y_a = ry < cy0 ? cy0 : ry;
			float x_b = (rx + rw) > cx1 ? cx1 : (rx + rw);
			float y_b = (ry + rh) > cy1 ? cy1 : (ry + rh);
			if (x_b > x_a && y_b > y_a) oh2_overlay_draw_rect(fw, fh, x_a, y_a, x_b - x_a, y_b - y_a, rr, gg, bb, aa);
		};
		if (np_id == 10 || np_id == 11 || np_id == 57)
		{
			float phase = (float)(ms % 2200UL) / 2200.0f;
			float beam = x0 - 26.0f * s + phase * (np_w + 80.0f * s);
			for (int k = 0; k < 5; k++)
				draw_clip(beam - (float)k * 5.0f * s, y0 + (2.0f + (float)k * 8.0f) * s, 18.0f * s, 8.0f * s, 1.0f, 0.70f, 0.22f, 0.20f);
		}
		else if (np_id == 12 || np_id == 58)
		{
			float sweep = fmodf((float)ms / 2400.0f, 1.0f);
			float sx = x0 + sweep * np_w;
			draw_clip(sx - 13.0f * s, cy0, 26.0f * s, cy1 - cy0, np_id == 58 ? 0.39f : 0.28f, np_id == 58 ? 0.97f : 0.91f, np_id == 58 ? 0.28f : 1.0f, 0.32f);
			draw_clip(sx - 1.5f * s, cy0, 4.0f * s, cy1 - cy0, 1.0f, 1.0f, 1.0f, 0.45f);
		}
		else if (np_id == 13 || np_id >= 16)
		{
			float p1 = fmodf((float)ms / 2100.0f, 1.0f);
			float bx = x0 - 32.0f * s + p1 * (np_w + 72.0f * s);
			draw_clip(bx, cy0, 24.0f * s, cy1 - cy0, 0.60f, 0.45f, 1.0f, 0.20f);
			draw_clip(bx + 10.0f * s, cy0, 11.0f * s, cy1 - cy0, 0.42f, 0.96f, 1.0f, 0.25f);
		}
		else
		{
			float phase = (float)(ms % 2800UL) / 2800.0f;
			float beam = x0 - 30.0f * s + phase * (np_w + 90.0f * s);
			for (int k = 0; k < 4; k++)
				draw_clip(beam - (float)k * 4.0f * s, y0 + (2.0f + (float)k * 10.0f) * s, 18.0f * s, 10.0f * s, 1.0f, 1.0f, 1.0f, 0.18f);
		}
	}

	/* (c) Readability dark scrim across left 68%, fading smoothly to 88% */
	float bar_w = (is_compact ? 3.0f : 4.0f) * s;
	float sc_a = is_compact ? (0x8A / 255.0f) : (0x5C / 255.0f);
	float sc_end1 = x0 + np_w * 0.68f;
	oh2_overlay_draw_rect(fw, fh, x0 + bar_w, y0 + s, sc_end1 - (x0 + bar_w), np_h - 2.0f * s, 6.0f / 255.0f, 13.0f / 255.0f, 24.0f / 255.0f, sc_a);
	float fade_w = np_w * 0.20f;
	for (int f = 0; f < 6; f++)
	{
		float fa = sc_a * (1.0f - ((float)f + 0.5f) / 6.0f);
		oh2_overlay_draw_rect(fw, fh, sc_end1 + fade_w * (float)f / 6.0f, y0 + s, fade_w / 6.0f + 0.5f, np_h - 2.0f * s,
			6.0f / 255.0f, 13.0f / 255.0f, 24.0f / 255.0f, fa);
	}

	/* (d) Left accent bar + crisp 1px outer trim */
	oh2_overlay_draw_rect(fw, fh, x0, y0, bar_w, np_h, tr, tg, tb, 1.0f);
	oh2_overlay_draw_rect(fw, fh, x0, y0, np_w, s, tr, tg, tb, 1.0f);
	oh2_overlay_draw_rect(fw, fh, x0, y0 + np_h - s, np_w, s, tr, tg, tb, 1.0f);
	oh2_overlay_draw_rect(fw, fh, x0 + np_w - s, y0, s, np_h, tr, tg, tb, 1.0f);

	/* (e) Square composited FaberLive Emblem */
	float em_sz = (is_compact ? 20.0f : 28.0f) * s;
	float em_x = x0 + (is_compact ? 7.0f : 8.0f) * s;
	float em_y = y0 + (np_h - em_sz) * 0.5f;
	if (em_tex >= VK_TEX_USER_FIRST)
	{
		submit_textured_rect(fw, fh, em_tex, em_x, em_y, em_sz, em_sz, 0.0f, 0.0f, 1.0f, 1.0f);
	}

	/* (f) Heraldic Metallic MCC Rank Shield */
	float rk_sz = (is_compact ? 18.0f : 24.0f) * s;
	float rk_x = em_x + em_sz + (is_compact ? 4.0f : 5.0f) * s;
	float rk_y = y0 + (np_h - rk_sz) * 0.5f;
	if (rk_tex >= VK_TEX_USER_FIRST)
	{
		submit_textured_rect(fw, fh, rk_tex, rk_x, rk_y, rk_sz, rk_sz, 0.0f, 0.0f, 1.0f, 1.0f);
	}

	/* (g) Drop-shadowed bold white "[CLAN] Gamertag", vertically centered */
	char label[96];
	if (fl->clan_tag[0])
		_snprintf_s(label, sizeof(label), _TRUNCATE, "[%s] %s", fl->clan_tag, fl->gamertag);
	else
		_snprintf_s(label, sizeof(label), _TRUNCATE, "%s", fl->gamertag);
	float txt_scale = (is_compact ? 1.35f : 1.62f) * s;
	float tx = rk_x + rk_sz + (is_compact ? 5.0f : 6.0f) * s;
	float ty = y0 + np_h * 0.5f - 6.24f * txt_scale; /* port: center TrueType Segoe UI glyph vertically */
	extern void oh2_overlay_draw_text_gradient(float vw, float vh, float x, float y, float scale, char const *text,
		float top_r, float top_g, float top_b, float bot_r, float bot_g, float bot_b, float a);
	bool connected = oh2_faberlive_is_connected();
	oh2_overlay_draw_text(fw, fh, tx + 1.2f * s, ty + 1.2f * s, txt_scale, label, 0.02f, 0.03f, 0.06f, 0.88f);
	if (connected)
		oh2_overlay_draw_text_gradient(fw, fh, tx, ty, txt_scale, label, 0.96f, 0.99f, 1.00f, 0.48f, 0.74f, 0.96f, 1.0f);
	else
		oh2_overlay_draw_text_gradient(fw, fh, tx, ty, txt_scale, label, 0.86f, 0.90f, 0.95f, 0.50f, 0.62f, 0.76f, 0.95f);
}
static uint32_t g_se_hud_params[3] = { 0, 0, 0 };
static float g_se_tint1[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static D3DPRIMITIVETYPE g_se_prim_type = D3DPT_TRIANGLESTRIP;
static int g_se_tex_handle = 0;
static int g_se_tex1_handle = 0;
static int g_se_blend_mode = VK_BLEND_ALPHA;
static float g_se_tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static float g_se_cur_u = 0.0f;
static float g_se_cur_v = 0.0f;
static float g_se_uv_scale_u = 1.0f;
static float g_se_uv_scale_v = 1.0f;
static float g_se_cur_col[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static std::vector<s_se_vertex> g_se_verts;

static s_native_bitmap_entry *get_or_create_bitmap_entry(bitmap_data const *bitmap)
{
	if (!bitmap) return NULL;
	auto it = g_bitmap_map.find(bitmap);
	if (it != g_bitmap_map.end()) return it->second;
	s_native_bitmap_entry *e = new s_native_bitmap_entry();
	e->vk_handle = 0;
	e->dirty = true;
	e->owns_pixels = false;
	memset(&e->dummy_hw, 0, sizeof(e->dummy_hw));
	e->decoded_size = 0;
	e->uploaded_mip_shift = 0;
	e->mip0_upgrade_attempted = false;
	e->is_3d_atlas = false;
	e->atlas_slice_w = 0;
	e->atlas_depth = 0;
	e->atlas_cols = 0;
	e->atlas_rows = 0;
	g_bitmap_map[bitmap] = e;
	return e;
}

static size_t estimate_bitmap_size(bitmap_data const *bitmap)
{
	if (!bitmap || bitmap->width <= 0 || bitmap->height <= 0) return 0;
	long sz = bitmap_get_pixel_data_size(bitmap);
	if (sz > 0) return (size_t)sz;
	short bpp = bitmap_format_get_bits_per_pixel(bitmap->format);
	if (bpp <= 0) bpp = 32;
	return ((size_t)bitmap->width * (size_t)bitmap->height * (size_t)bpp + 7) / 8;
}

struct s_native_bink_frame
{
	uint32_t magic; /* 'BINK' = 0x4B4E4942 */
	int width;
	int height;
	int vk_handle;
	uint8_t *pixels;
};

static const uint32_t k_native_bink_magic = 0x4B4E4942u;
static int g_active_bink_vk_tex = 0;
static std::vector<uint8_t> g_bink_rgba_scratch;

static int resolve_bitmap_vk_texture_ex(bitmap_data const *bitmap, bool linear_filter, bool wrap, uint32_t const *palette_256, long palette_index)
{
	if (!bitmap || bitmap->width <= 0 || bitmap->height <= 0) return 0;
	if (!vk_renderer_is_initialized()) return 0;

	if (bitmap->hardware_format)
	{
		s_native_bink_frame const *bf = reinterpret_cast<s_native_bink_frame const *>(bitmap->hardware_format);
		if (bf->magic == k_native_bink_magic)
		{
			return (bf->vk_handle >= VK_TEX_USER_FIRST) ? bf->vk_handle : 0;
		}
	}

	bool use_palette = (palette_256 != NULL && (bitmap->format == _bitmap_format_p8 || bitmap->format == _bitmap_format_p8_bump));
	if (use_palette)
	{
		s_paletted_bm_key pkey = { bitmap, palette_index };
		auto pit = g_paletted_bm_map.find(pkey);
		if (pit != g_paletted_bm_map.end() && pit->second >= VK_TEX_USER_FIRST)
		{
			return pit->second;
		}
	}

	s_native_bitmap_entry *entry = get_or_create_bitmap_entry(bitmap);
	if (!entry) return 0;

	if (!use_palette && !entry->dirty && entry->vk_handle >= VK_TEX_USER_FIRST)
	{
		if (entry->uploaded_mip_shift > 0 && g_mip0_upgrades_this_frame < 4 && TEST_BIT(bitmap->flags, _bitmap_cached_bit))
		{
			bool mip0_in_mem = (bitmap->cache_base_address[0] != NULL && bitmap->pixels_size[0] > 0);
			bool mip0_on_disk = (!entry->mip0_upgrade_attempted && bitmap->pixels_offset[0] != NONE && bitmap->pixels_size[0] > 0);
			if (mip0_in_mem || mip0_on_disk)
			{
				entry->mip0_upgrade_attempted = true;
				entry->dirty = true;
				g_mip0_upgrades_this_frame++;
			}
			else
			{
				return entry->vk_handle;
			}
		}
		else
		{
			return entry->vk_handle;
		}
	}

	try {
	uint8_t const *src_pixels = NULL;
	size_t src_size = 0;
	int w = bitmap->width;
	int h = bitmap->height;
	int mip_shift = 0;

	if (bitmap->base_address)
	{
		src_pixels = (uint8_t const *)bitmap->base_address;
		src_size = estimate_bitmap_size(bitmap);
		if (TEST_BIT(bitmap->flags, _bitmap_cached_bit) && bitmap->pixels_size[0] > 0 && (size_t)bitmap->pixels_size[0] > src_size)
		{
			src_size = (size_t)bitmap->pixels_size[0];
		}
	}
	else if (mcc_content_is_active() && mcc_content_has_bitmap_resource(bitmap))
	{
		int phys_w = w, phys_h = h;
		if (mcc_content_get_bitmap_resource_dims(bitmap, &phys_w, &phys_h) && phys_w > 0 && phys_h > 0)
		{
			w = phys_w;
			h = phys_h;
		}
		bitmap_data phys_bm = *bitmap;
		phys_bm.width = (short)w;
		phys_bm.height = (short)h;
		size_t est = estimate_bitmap_size(&phys_bm);
		size_t cap = est * 2 + 65536;
		if (cap < 65536) cap = 65536;
		entry->cached_src_copy.resize(cap);
		size_t got = 0;
		if (mcc_content_read_bitmap_pixels(bitmap, entry->cached_src_copy.data(), cap, &got) && got > 0)
		{
			src_pixels = entry->cached_src_copy.data();
			src_size = got;
		}
	}
	else if (TEST_BIT(bitmap->flags, _bitmap_cached_bit))
	{
		/* Always prefer full-res mip 0 first so we never decode a half/quarter mip buffer at full dims. */
		if (bitmap->cache_base_address[0] && bitmap->pixels_size[0] > 0)
		{
			src_pixels = (uint8_t const *)bitmap->cache_base_address[0];
			src_size = (size_t)bitmap->pixels_size[0];
		}
		else if (bitmap->pixels_size[0] > 0 && bitmap->pixels_offset[0] != NONE)
		{
			long rsz = cache_file_round_up_read_size(bitmap->pixels_size[0]);
			if (oh2_safe_bitmap_read_size(rsz))
			{
				entry->cached_src_copy.resize((size_t)rsz);
				long volatile bytes_read = 0;
				bool volatile done = false;
				cache_file_read_ex(0, bitmap->pixels_offset[0], rsz, entry->cached_src_copy.data(), &bytes_read, &done,
					_async_category_cache_file_texture, _async_priority_blocking_generic);
				if (bytes_read >= bitmap->pixels_size[0])
				{
					src_pixels = entry->cached_src_copy.data();
					src_size = (size_t)bitmap->pixels_size[0];
				}
			}
		}

		/* Fall back to lower mips ONLY if mip 0 is genuinely absent, adjusting decode dimensions by mip_shift. */
		if (!src_pixels)
		{
			for (int ts = 1; ts < k_texture_size_count; ts++)
			{
				if (bitmap->cache_base_address[ts] && bitmap->pixels_size[ts] > 0)
				{
					src_pixels = (uint8_t const *)bitmap->cache_base_address[ts];
					src_size = (size_t)bitmap->pixels_size[ts];
					mip_shift = ts;
					break;
				}
				if (bitmap->pixels_size[ts] > 0 && bitmap->pixels_offset[ts] != NONE)
				{
					long rsz = cache_file_round_up_read_size(bitmap->pixels_size[ts]);
					if (oh2_safe_bitmap_read_size(rsz))
					{
						entry->cached_src_copy.resize((size_t)rsz);
						long volatile bytes_read = 0;
						bool volatile done = false;
						cache_file_read_ex(0, bitmap->pixels_offset[ts], rsz, entry->cached_src_copy.data(), &bytes_read, &done,
							_async_category_cache_file_texture, _async_priority_blocking_generic);
						if (bytes_read >= bitmap->pixels_size[ts])
						{
							src_pixels = entry->cached_src_copy.data();
							src_size = (size_t)bitmap->pixels_size[ts];
							mip_shift = ts;
							break;
						}
					}
				}
			}
		}
	}

	if (!src_pixels || src_size == 0)
	{
		return 0;
	}

	if (mip_shift > 0)
	{
		w = std::max<int>(1, bitmap->width >> mip_shift);
		h = std::max<int>(1, bitmap->height >> mip_shift);
	}
	bool swizzled = TEST_BIT(bitmap->flags, _bitmap_swizzled_bit) && !TEST_BIT(bitmap->flags, _bitmap_linear_bit);

	/* 3D volume texture path (e.g. rasterizer\plasma_shield_noise 32x32x32 A8Y8):
	 * unswizzle with 3D Morton order into a padded 2D slice atlas with 1-texel periodic wrap borders. */
	if (!use_palette && bitmap->type == _bitmap_type_3d && bitmap->depth > 1)
	{
		int depth = std::max<int>(1, (int)bitmap->depth >> mip_shift);
		int cols = 1, rows = 1, aw = 0, ah = 0;
		vk_bitmap_3d_atlas_dims(w, h, depth, &cols, &rows, &aw, &ah);
		if (!oh2_safe_bitmap_rgba_dims(aw, ah)) return 0;
		g_rgba_scratch.assign((size_t)aw * (size_t)ah * 4, 0);
		if (vk_decode_bitmap_3d_atlas_to_rgba8(bitmap->format, w, h, depth, swizzled, src_pixels, src_size, &cols, &rows, &aw, &ah, g_rgba_scratch.data()))
		{
			entry->vk_handle = vk_texture_create_or_update_ex(entry->vk_handle, aw, ah, g_rgba_scratch.data(), true, VK_TEX_ADDR_CLAMP, VK_TEX_ADDR_CLAMP, false);
			entry->dirty = false;
			entry->uploaded_mip_shift = mip_shift;
			if (mip_shift == 0) entry->mip0_upgrade_attempted = true;
			entry->is_3d_atlas = true;
			entry->atlas_slice_w = w;
			entry->atlas_depth = depth;
			entry->atlas_cols = cols;
			entry->atlas_rows = rows;
			return entry->vk_handle;
		}
	}

	/* Fast path: upload linear/unswizzled DXT1/DXT3/DXT5 2D bitmaps natively as BC1/BC2/BC3 with authored mip chain */
	if (!use_palette && !swizzled && bitmap->type == _bitmap_type_2d && vk_renderer_supports_bc() &&
		(bitmap->format == _bitmap_format_dxt1 || bitmap->format == _bitmap_format_dxt3 || bitmap->format == _bitmap_format_dxt5))
	{
		vk_tex_format bc_fmt = (bitmap->format == _bitmap_format_dxt1) ? VK_TEX_FMT_BC1
			: ((bitmap->format == _bitmap_format_dxt3) ? VK_TEX_FMT_BC2 : VK_TEX_FMT_BC3);
		size_t bbytes = (bc_fmt == VK_TEX_FMT_BC1) ? 8u : 16u;
		int max_mips = 1 + (bitmap->mipmap_count > 0 ? (int)bitmap->mipmap_count : 0);
		if (max_mips > 12) max_mips = 12;
		vk_tex_mip_level mips[12];
		int mip_count = 0;
		size_t off = 0;
		int mw = w, mh = h;
		for (int lv = 0; lv < max_mips; lv++)
		{
			size_t msz = (size_t)((mw + 3) / 4) * (size_t)((mh + 3) / 4) * bbytes;
			if (off + msz > src_size) break;
			mips[mip_count].width = (uint32_t)mw;
			mips[mip_count].height = (uint32_t)mh;
			mips[mip_count].data = src_pixels + off;
			mips[mip_count].data_size = (uint32_t)msz;
			mip_count++;
			off += msz;
			if (mw == 1 && mh == 1) break;
			if (mw > 1) mw >>= 1;
			if (mh > 1) mh >>= 1;
		}
		if (mip_count > 0)
		{
			int addr = wrap ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
			int h_bc = vk_texture_create_compressed_or_update(entry->vk_handle, bc_fmt, w, h, mips, mip_count, linear_filter, addr, addr);
			if (h_bc >= VK_TEX_USER_FIRST)
			{
				entry->vk_handle = h_bc;
				entry->dirty = false;
				entry->uploaded_mip_shift = mip_shift;
				if (mip_shift == 0) entry->mip0_upgrade_attempted = true;
				return entry->vk_handle;
			}
		}
	}

	if (!oh2_safe_bitmap_rgba_dims(w, h)) return 0;
	g_rgba_scratch.assign((size_t)w * (size_t)h * 4, 0);

	/* On original Xbox caches, linear uncompressed bitmaps (e.g. HUD meters/motion sensor)
	 * use 64-byte-aligned row pitch. Strip padding before decoding when present. */
	uint8_t const *decode_src = src_pixels;
	size_t decode_size = src_size;
	std::vector<uint8_t> depitched_src;
	if (!mcc_content_is_map_open() && TEST_BIT(bitmap->flags, _bitmap_linear_bit) &&
		!TEST_BIT(bitmap->flags, _bitmap_compressed_bit) && !swizzled)
	{
		short bpp_bits = bitmap_format_get_bits_per_pixel(bitmap->format);
		if (bpp_bits >= 8 && (bpp_bits % 8) == 0)
		{
			size_t bpp = (size_t)(bpp_bits / 8);
			size_t raw_row = (size_t)w * bpp;
			size_t aligned_row = (raw_row + 63u) & ~63u;
			size_t avail_sz = src_size;
			if (TEST_BIT(bitmap->flags, _bitmap_cached_bit) && mip_shift >= 0 && mip_shift < k_texture_size_count &&
				bitmap->pixels_size[mip_shift] > 0 && (size_t)bitmap->pixels_size[mip_shift] > avail_sz)
			{
				avail_sz = (size_t)bitmap->pixels_size[mip_shift];
			}
			if (aligned_row > raw_row && avail_sz >= aligned_row * (size_t)h)
			{
				depitched_src.resize(raw_row * (size_t)h);
				for (int ry = 0; ry < h; ry++)
				{
					memcpy(depitched_src.data() + (size_t)ry * raw_row, src_pixels + (size_t)ry * aligned_row, raw_row);
				}
				decode_src = depitched_src.data();
				decode_size = depitched_src.size();
			}
		}
	}

	uint32_t const *decode_pal = use_palette ? palette_256
		: ((bitmap->format == _bitmap_format_p8_bump) ? (uint32_t const *)global_vector_palette : NULL);
	if (!vk_decode_bitmap_to_rgba8_paletted(bitmap->format, w, h, swizzled, decode_src, decode_size, decode_pal, g_rgba_scratch.data()))
	{
		return 0;
	}

	if (use_palette)
	{
		int lm_addr = wrap ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
		int handle = vk_texture_create_or_update_ex(0, w, h, g_rgba_scratch.data(), linear_filter, lm_addr, lm_addr, false);
		if (handle >= VK_TEX_USER_FIRST)
		{
			s_paletted_bm_key pkey = { bitmap, palette_index };
			g_paletted_bm_map[pkey] = handle;
		}
		return handle;
	}

	bool is_text_atlas = (bitmap == rasterizer_text_cache_get_bitmap());
	bool allow_mips = !is_text_atlas && !TEST_BIT(bitmap->flags, _bitmap_linear_bit);
	int addr_mode = (!is_text_atlas && wrap) ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
	entry->vk_handle = vk_texture_create_or_update_ex(entry->vk_handle, w, h, g_rgba_scratch.data(), linear_filter, addr_mode, addr_mode, allow_mips);
	entry->dirty = false;
	entry->uploaded_mip_shift = mip_shift;
	if (mip_shift == 0) entry->mip0_upgrade_attempted = true;
	return entry->vk_handle;
	}
	catch (std::exception const &ex)
	{
		port_log("rasterizer: caught C++ exception in resolve_bitmap_vk_texture_ex: %s", ex.what());
		return 0;
	}
}

static int resolve_bitmap_vk_texture(bitmap_data const *bitmap, bool linear_filter, bool wrap)
{
	return resolve_bitmap_vk_texture_ex(bitmap, linear_filter, wrap, NULL, NONE);
}

static int resolve_bitmap_group_vk_texture_paletted(long bitmap_group_index, long sub_index, bool linear_filter, bool wrap, uint32_t const *palette_256, long palette_index)
{
	if (bitmap_group_index == NONE || !vk_renderer_is_initialized()) return 0;
	bitmap_group const *grp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bitmap_group_index);
	if (!grp || grp->bitmaps.count <= 0) return 0;
	if (sub_index < 0 || sub_index >= grp->bitmaps.count) sub_index = 0;
	bitmap_data const *bm = TAG_BLOCK_GET_ELEMENT(&grp->bitmaps, sub_index, bitmap_data);
	if (!bm) return 0;
	return resolve_bitmap_vk_texture_ex(bm, linear_filter, wrap, palette_256, palette_index);
}

static int resolve_bitmap_group_vk_texture(long bitmap_group_index, long sub_index, bool linear_filter, bool wrap)
{
	return resolve_bitmap_group_vk_texture_paletted(bitmap_group_index, sub_index, linear_filter, wrap, NULL, NONE);
}

static int g_persist_load_tex[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
static bool g_ui_prog_needs_reset = true;

static int upload_persistent_loading_bitmap(long bitmap_group_index, long sub_index, bool wrap = false)
{
	if (bitmap_group_index == NONE || !vk_renderer_is_initialized()) return 0;
	bitmap_group const *grp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bitmap_group_index);
	if (!grp || grp->bitmaps.count <= 0) return 0;
	if (sub_index < 0 || sub_index >= grp->bitmaps.count) sub_index = 0;
	bitmap_data const *bm = TAG_BLOCK_GET_ELEMENT(&grp->bitmaps, sub_index, bitmap_data);
	if (!bm || bm->width <= 0 || bm->height <= 0) return 0;

	uint8_t const *src_pixels = NULL;
	size_t src_size = 0;
	int w = bm->width, h = bm->height, mip_shift = 0;
	std::vector<uint8_t> tmp_src;

	if (bm->base_address)
	{
		src_pixels = (uint8_t const *)bm->base_address;
		src_size = estimate_bitmap_size(bm);
		if (TEST_BIT(bm->flags, _bitmap_cached_bit) && bm->pixels_size[0] > 0 && (size_t)bm->pixels_size[0] > src_size)
		{
			src_size = (size_t)bm->pixels_size[0];
		}
	}
	else if (mcc_content_is_active() && mcc_content_has_bitmap_resource(bm))
	{
		int phys_w = w, phys_h = h;
		if (mcc_content_get_bitmap_resource_dims(bm, &phys_w, &phys_h) && phys_w > 0 && phys_h > 0)
		{
			w = phys_w;
			h = phys_h;
		}
		bitmap_data phys_bm = *bm;
		phys_bm.width = (short)w;
		phys_bm.height = (short)h;
		size_t cap = estimate_bitmap_size(&phys_bm) * 2 + 65536;
		if (cap < 65536) cap = 65536;
		tmp_src.resize(cap);
		size_t got = 0;
		if (mcc_content_read_bitmap_pixels(bm, tmp_src.data(), cap, &got) && got > 0)
		{
			src_pixels = tmp_src.data();
			src_size = got;
		}
	}
	else if (TEST_BIT(bm->flags, _bitmap_cached_bit))
	{
		for (int ts = 0; ts < k_texture_size_count; ts++)
		{
			if (bm->cache_base_address[ts] && bm->pixels_size[ts] > 0)
			{
				src_pixels = (uint8_t const *)bm->cache_base_address[ts];
				src_size = (size_t)bm->pixels_size[ts];
				mip_shift = ts;
				break;
			}
			if (bm->pixels_size[ts] > 0 && bm->pixels_offset[ts] != NONE)
			{
				long rsz = cache_file_round_up_read_size(bm->pixels_size[ts]);
				if (oh2_safe_bitmap_read_size(rsz))
				{
					tmp_src.resize((size_t)rsz);
					long volatile bytes_read = 0;
					bool volatile done = false;
					cache_file_read_ex(0, bm->pixels_offset[ts], rsz, tmp_src.data(), &bytes_read, &done,
						_async_category_cache_file_texture, _async_priority_blocking_generic);
					if (bytes_read >= bm->pixels_size[ts])
					{
						src_pixels = tmp_src.data();
						src_size = (size_t)bm->pixels_size[ts];
						mip_shift = ts;
						break;
					}
				}
			}
		}
	}
	if (!src_pixels || src_size == 0) return 0;

	if (mip_shift > 0)
	{
		w = std::max<int>(1, bm->width >> mip_shift);
		h = std::max<int>(1, bm->height >> mip_shift);
	}
	bool swizzled = TEST_BIT(bm->flags, _bitmap_swizzled_bit) && !TEST_BIT(bm->flags, _bitmap_linear_bit);

	/* Upload into dedicated Vulkan texture slots outside g_bitmap_map so map teardown never frees them. */
	if (!swizzled && bm->type == _bitmap_type_2d && vk_renderer_supports_bc() &&
		(bm->format == _bitmap_format_dxt1 || bm->format == _bitmap_format_dxt3 || bm->format == _bitmap_format_dxt5))
	{
		vk_tex_format bc_fmt = (bm->format == _bitmap_format_dxt1) ? VK_TEX_FMT_BC1
			: ((bm->format == _bitmap_format_dxt3) ? VK_TEX_FMT_BC2 : VK_TEX_FMT_BC3);
		size_t bbytes = (bc_fmt == VK_TEX_FMT_BC1) ? 8u : 16u;
		size_t msz = (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4) * bbytes;
		if (src_size >= msz)
		{
			int addr = wrap ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
			vk_tex_mip_level m0 = { (uint32_t)w, (uint32_t)h, src_pixels, (uint32_t)msz };
			int h_bc = vk_texture_create_compressed_or_update(0, bc_fmt, w, h, &m0, 1, true, addr, addr);
			if (h_bc >= VK_TEX_USER_FIRST) return h_bc;
		}
	}

	uint8_t const *decode_src = src_pixels;
	size_t decode_size = src_size;
	std::vector<uint8_t> depitched;
	if (!mcc_content_is_map_open() && TEST_BIT(bm->flags, _bitmap_linear_bit) &&
		!TEST_BIT(bm->flags, _bitmap_compressed_bit) && !swizzled)
	{
		short bpp_bits = bitmap_format_get_bits_per_pixel(bm->format);
		if (bpp_bits >= 8 && (bpp_bits % 8) == 0)
		{
			size_t bpp = (size_t)(bpp_bits / 8);
			size_t raw_row = (size_t)w * bpp;
			size_t aligned_row = (raw_row + 63u) & ~63u;
			size_t avail_sz = src_size;
			if (TEST_BIT(bm->flags, _bitmap_cached_bit) && mip_shift >= 0 && mip_shift < k_texture_size_count &&
				bm->pixels_size[mip_shift] > 0 && (size_t)bm->pixels_size[mip_shift] > avail_sz)
			{
				avail_sz = (size_t)bm->pixels_size[mip_shift];
			}
			if (aligned_row > raw_row && avail_sz >= aligned_row * (size_t)h)
			{
				depitched.resize(raw_row * (size_t)h);
				for (int ry = 0; ry < h; ry++)
				{
					memcpy(depitched.data() + (size_t)ry * raw_row, src_pixels + (size_t)ry * aligned_row, raw_row);
				}
				decode_src = depitched.data();
				decode_size = depitched.size();
			}
		}
	}

	if (!oh2_safe_bitmap_rgba_dims(w, h)) return 0;
	std::vector<uint8_t> rgba((size_t)w * (size_t)h * 4u, 0);
	uint32_t const *decode_pal = (bm->format == _bitmap_format_p8_bump) ? (uint32_t const *)global_vector_palette : NULL;
	if (!vk_decode_bitmap_to_rgba8_paletted(bm->format, w, h, swizzled, decode_src, decode_size, decode_pal, rgba.data()))
	{
		return 0;
	}
	int addr = wrap ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
	return vk_texture_create_or_update_ex(0, w, h, rgba.data(), true, addr, addr, false);
}

static void ensure_persistent_loading_textures_cached(void)
{
	if (!vk_renderer_is_initialized() || !global_rasterizer_data) return;
	if (g_persist_load_tex[0] >= VK_TEX_USER_FIRST) return;

	g_persist_load_tex[0] = upload_persistent_loading_bitmap(global_rasterizer_data->loading_screen.index, 0, false);
	if (g_persist_load_tex[0] < VK_TEX_USER_FIRST) return;

	g_persist_load_tex[1] = upload_persistent_loading_bitmap(global_rasterizer_data->loading_screen_spinner.index, 0, false);
	g_persist_load_tex[2] = upload_persistent_loading_bitmap(global_rasterizer_data->loading_screen_spinner.index, 1, false);
	g_persist_load_tex[3] = upload_persistent_loading_bitmap(global_rasterizer_data->loading_screen_sweep.index, 0, true);
	g_persist_load_tex[4] = upload_persistent_loading_bitmap(global_rasterizer_data->loading_screen_logos.index, 0, false);
	for (int ti = 0; ti < 5; ti++)
	{
		g_persist_load_tex[5 + ti] = upload_persistent_loading_bitmap(global_rasterizer_data->loading_screen_ticker.index, ti, true);
	}

	vk_renderer_set_loading_textures(
		g_persist_load_tex[0], g_persist_load_tex[1], g_persist_load_tex[2],
		g_persist_load_tex[3], g_persist_load_tex[4], &g_persist_load_tex[5]);
	port_log("rasterizer: cached persistent Halo 2 loading screen textures (%d,%d,%d,%d,%d | tickers %d,%d,%d,%d,%d)",
		g_persist_load_tex[0], g_persist_load_tex[1], g_persist_load_tex[2],
		g_persist_load_tex[3], g_persist_load_tex[4],
		g_persist_load_tex[5], g_persist_load_tex[6], g_persist_load_tex[7],
		g_persist_load_tex[8], g_persist_load_tex[9]);
}

static int resolve_bitmap_vk_cubemap(bitmap_data const *bitmap)
{
	if (!bitmap || bitmap->type != _bitmap_type_cube_map || bitmap->width <= 0 || bitmap->width != bitmap->height)
		return 0;
	if (!vk_renderer_is_initialized()) return 0;

	s_native_bitmap_entry *entry = get_or_create_bitmap_entry(bitmap);
	if (!entry) return 0;
	if (!entry->dirty && entry->vk_handle >= VK_TEX_USER_FIRST)
	{
		return entry->vk_handle;
	}

	try {
	uint8_t const *src_pixels = NULL;
	size_t src_size = 0;
	int mip_shift = 0;
	bool is_cached = TEST_BIT(bitmap->flags, _bitmap_cached_bit);

	if (bitmap->base_address)
	{
		src_pixels = (uint8_t const *)bitmap->base_address;
		src_size = estimate_bitmap_size(bitmap);
		if (TEST_BIT(bitmap->flags, _bitmap_cached_bit) && bitmap->pixels_size[0] > 0 && (size_t)bitmap->pixels_size[0] > src_size)
		{
			src_size = (size_t)bitmap->pixels_size[0];
		}
	}
	else if (mcc_content_is_active() && mcc_content_has_bitmap_resource(bitmap))
	{
		bitmap_data phys_bm = *bitmap;
		int phys_w = bitmap->width, phys_h = bitmap->height;
		if (mcc_content_get_bitmap_resource_dims(bitmap, &phys_w, &phys_h) && phys_w > 0 && phys_h > 0)
		{
			phys_bm.width = (short)phys_w;
			phys_bm.height = (short)phys_h;
		}
		size_t est = estimate_bitmap_size(&phys_bm);
		size_t cap = est * 2 + 65536;
		if (cap < 65536) cap = 65536;
		entry->cached_src_copy.resize(cap);
		size_t got = 0;
		if (mcc_content_read_bitmap_pixels(bitmap, entry->cached_src_copy.data(), cap, &got) && got > 0)
		{
			src_pixels = entry->cached_src_copy.data();
			src_size = got;
		}
	}
	else if (is_cached)
	{
		if (bitmap->cache_base_address[0] && bitmap->pixels_size[0] > 0)
		{
			src_pixels = (uint8_t const *)bitmap->cache_base_address[0];
			src_size = (size_t)bitmap->pixels_size[0];
		}
		else if (bitmap->pixels_size[0] > 0 && bitmap->pixels_offset[0] != NONE)
		{
			long rsz = cache_file_round_up_read_size(bitmap->pixels_size[0]);
			if (oh2_safe_bitmap_read_size(rsz))
			{
				entry->cached_src_copy.resize((size_t)rsz);
				long volatile bytes_read = 0;
				bool volatile done = false;
				cache_file_read_ex(0, bitmap->pixels_offset[0], rsz, entry->cached_src_copy.data(), &bytes_read, &done,
					_async_category_cache_file_texture, _async_priority_blocking_generic);
				if (bytes_read >= bitmap->pixels_size[0])
				{
					src_pixels = entry->cached_src_copy.data();
					src_size = (size_t)bitmap->pixels_size[0];
				}
			}
		}
		if (!src_pixels)
		{
			for (int ts = 1; ts < k_texture_size_count; ts++)
			{
				if (bitmap->cache_base_address[ts] && bitmap->pixels_size[ts] > 0)
				{
					src_pixels = (uint8_t const *)bitmap->cache_base_address[ts];
					src_size = (size_t)bitmap->pixels_size[ts];
					mip_shift = ts;
					break;
				}
				if (bitmap->pixels_size[ts] > 0 && bitmap->pixels_offset[ts] != NONE)
				{
					long rsz = cache_file_round_up_read_size(bitmap->pixels_size[ts]);
					if (oh2_safe_bitmap_read_size(rsz))
					{
						entry->cached_src_copy.resize((size_t)rsz);
						long volatile bytes_read = 0;
						bool volatile done = false;
						cache_file_read_ex(0, bitmap->pixels_offset[ts], rsz, entry->cached_src_copy.data(), &bytes_read, &done,
							_async_category_cache_file_texture, _async_priority_blocking_generic);
						if (bytes_read >= bitmap->pixels_size[ts])
						{
							src_pixels = entry->cached_src_copy.data();
							src_size = (size_t)bitmap->pixels_size[ts];
							mip_shift = ts;
							break;
						}
					}
				}
			}
		}
	}

	if (!src_pixels || src_size < 6) return 0;

	int face_dim = std::max<int>(1, bitmap->width >> mip_shift);
	if (!oh2_safe_bitmap_rgba_dims(face_dim, face_dim)) return 0;
	size_t face_rgba_bytes = (size_t)face_dim * (size_t)face_dim * 4;
	std::vector<uint8_t> faces_buf(face_rgba_bytes * 6, 0);
	uint8_t const *face_ptrs[6] = {};
	bool swizzled = TEST_BIT(bitmap->flags, _bitmap_swizzled_bit) && !TEST_BIT(bitmap->flags, _bitmap_linear_bit);

	if (is_cached)
	{
		/* Verified on retail Xbox caches: 64x64 DXT1 cubemaps store 16896 = 6 * 2816 face-major bytes. */
		size_t face_stride = src_size / 6;
		if (face_stride == 0) return 0;
		for (int f = 0; f < 6; f++)
		{
			uint8_t *dst = faces_buf.data() + (size_t)f * face_rgba_bytes;
			vk_decode_bitmap_to_rgba8_paletted(bitmap->format, face_dim, face_dim, swizzled,
				src_pixels + (size_t)f * face_stride, face_stride, NULL, dst);
			face_ptrs[f] = dst;
		}
	}
	else
	{
		/* Non-cached in-memory bitmaps follow bitmap_cube_map_address(): mip-major with H2 face ordering. */
		static int const k_h2_to_vk_face[6] = { 0, 2, 1, 3, 4, 5 };
		short bpp = bitmap_format_get_bits_per_pixel(bitmap->format);
		if (bpp <= 0) bpp = 4;
		size_t face_mip0 = ((size_t)face_dim * (size_t)face_dim * (size_t)bpp + 7) / 8;
		if (face_mip0 * 6 > src_size) face_mip0 = src_size / 6;
		if (face_mip0 == 0) return 0;
		for (int f = 0; f < 6; f++)
		{
			int vk_layer = k_h2_to_vk_face[f];
			uint8_t *dst = faces_buf.data() + (size_t)vk_layer * face_rgba_bytes;
			vk_decode_bitmap_to_rgba8_paletted(bitmap->format, face_dim, face_dim, swizzled,
				src_pixels + (size_t)f * face_mip0, face_mip0, NULL, dst);
			face_ptrs[vk_layer] = dst;
		}
	}

	entry->vk_handle = vk_cubemap_create_or_update(entry->vk_handle, face_dim, face_ptrs);
	entry->dirty = false;
	return entry->vk_handle;
	}
	catch (std::exception const &ex)
	{
		port_log("rasterizer: caught C++ exception in resolve_bitmap_vk_cubemap: %s", ex.what());
		return 0;
	}
}

static int resolve_bitmap_group_vk_cubemap(long bitmap_group_index, long sub_index)
{
	if (bitmap_group_index == NONE || !vk_renderer_is_initialized()) return 0;
	bitmap_group const *grp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bitmap_group_index);
	if (!grp || grp->bitmaps.count <= 0) return 0;
	if (sub_index < 0 || sub_index >= grp->bitmaps.count) sub_index = 0;
	bitmap_data const *bm = TAG_BLOCK_GET_ELEMENT(&grp->bitmaps, sub_index, bitmap_data);
	if (!bm || bm->type != _bitmap_type_cube_map) return 0;
	return resolve_bitmap_vk_cubemap(bm);
}

static int map_blend_mode(short halo_blend)
{
	switch (halo_blend)
	{
	case _shader_framebuffer_blend_function_alpha_blend:
	case _shader_framebuffer_blend_function_constant_color_blend:
	case _shader_framebuffer_blend_function_inverse_constant_color_blend:
		return VK_BLEND_ALPHA;
	case _shader_framebuffer_blend_function_add:
	case _shader_framebuffer_blend_function_alpha_multiply_add:
		return VK_BLEND_ADDITIVE;
	case _shader_framebuffer_blend_function_multiply:
	case _shader_framebuffer_blend_function_double_multiply:
		return VK_BLEND_MULTIPLY;
	case _shader_framebuffer_blend_function_none:
		return VK_BLEND_OPAQUE;
	default:
		return VK_BLEND_ALPHA;
	}
}

static void unpack_pixel32(pixel32 c, float &r, float &g, float &b, float &a)
{
	a = (float)((c >> 24) & 0xFFu) / 255.0f;
	r = (float)((c >> 16) & 0xFFu) / 255.0f;
	g = (float)((c >> 8) & 0xFFu) / 255.0f;
	b = (float)(c & 0xFFu) / 255.0f;
}

static bool str_contains_ci(char const *haystack, char const *needle);

static void submit_screen_quad(rasterizer_dynamic_screen_geometry_parameters const *parameters, dynamic_screen_vertex const *vertices, bool is_text)
{
	if (!parameters || !vertices) return;

	short vp_w = global_window_parameters.camera.viewport_bounds.x1 - global_window_parameters.camera.viewport_bounds.x0;
	short vp_h = global_window_parameters.camera.viewport_bounds.y1 - global_window_parameters.camera.viewport_bounds.y0;
	if (vp_w <= 0) vp_w = 640;
	if (vp_h <= 0) vp_h = 480;

	float ox = parameters->offset ? parameters->offset->i : 0.0f;
	float oy = parameters->offset ? parameters->offset->j : 0.0f;

	bitmap_data const *bm0 = parameters->map[0];
	bitmap_data const *bm1 = parameters->map[1];

	int t0 = bm0 ? resolve_bitmap_vk_texture(bm0, !parameters->point_sampled, parameters->map_wrapped[0]) : 0;
	int t1 = bm1 ? resolve_bitmap_vk_texture(bm1, !parameters->point_sampled, parameters->map_wrapped[1]) : 0;

	vk_ui_quad_cmd cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.tex0_handle = t0;
	cmd.tex1_handle = t1;
	cmd.viewport_w = (float)vp_w;
	cmd.viewport_h = (float)vp_h;
	if (!render.is_ui_view && render_globals.player_window_count > 1)
	{
		compute_active_vp_norm(cmd.vp_norm);
	}
	cmd.blend_mode = map_blend_mode(parameters->framebuffer_blend_function);
	cmd.point_sampled = parameters->point_sampled;
	cmd.wrap0 = parameters->map_wrapped[0];
	cmd.wrap1 = parameters->map_wrapped[1];
	cmd.is_text = is_text;

	cmd.flags = 0;
	if (bm0 && t0 > 0) cmd.flags |= 1u;
	if (bm1 && t1 > 0)
	{
		cmd.flags |= 2u;
		uint32_t m = (uint32_t)(parameters->map0_to_1_blend_function & 7);
		cmd.flags |= (m << 2u);
	}
	if (cmd.blend_mode == VK_BLEND_MULTIPLY) cmd.flags |= 128u;

	real_rgb_color const *tc0 = parameters->map_tint[0][0];
	real_rgb_color const *tc1 = parameters->map_tint[1][0];
	cmd.tint0[0] = tc0 ? tc0->red : 1.0f;
	cmd.tint0[1] = tc0 ? tc0->green : 1.0f;
	cmd.tint0[2] = tc0 ? tc0->blue : 1.0f;
	cmd.tint0[3] = parameters->map_fade[0] ? *parameters->map_fade[0] : 1.0f;

	cmd.tint1[0] = tc1 ? tc1->red : 1.0f;
	cmd.tint1[1] = tc1 ? tc1->green : 1.0f;
	cmd.tint1[2] = tc1 ? tc1->blue : 1.0f;
	cmd.tint1[3] = parameters->map_fade[1] ? *parameters->map_fade[1] : 1.0f;

	float ts0x = parameters->map_texture_scale[0].i != 0.0f ? parameters->map_texture_scale[0].i : 1.0f;
	float ts0y = parameters->map_texture_scale[0].j != 0.0f ? parameters->map_texture_scale[0].j : 1.0f;
	float s0x = parameters->map_scale[0].i != 0.0f ? parameters->map_scale[0].i : 1.0f;
	float s0y = parameters->map_scale[0].j != 0.0f ? parameters->map_scale[0].j : 1.0f;

	float inv_w0 = (bm0 && TEST_BIT(bm0->flags, _bitmap_linear_bit) && bm0->width > 0) ? (1.0f / (float)bm0->width) : 1.0f;
	float inv_h0 = (bm0 && TEST_BIT(bm0->flags, _bitmap_linear_bit) && bm0->height > 0) ? (1.0f / (float)bm0->height) : 1.0f;

	float ts1x = parameters->map_texture_scale[1].i != 0.0f ? parameters->map_texture_scale[1].i : 1.0f;
	float ts1y = parameters->map_texture_scale[1].j != 0.0f ? parameters->map_texture_scale[1].j : 1.0f;
	float s1x = parameters->map_scale[1].i != 0.0f ? parameters->map_scale[1].i : 1.0f;
	float s1y = parameters->map_scale[1].j != 0.0f ? parameters->map_scale[1].j : 1.0f;
	float inv_w1 = (bm1 && TEST_BIT(bm1->flags, _bitmap_linear_bit) && bm1->width > 0) ? (1.0f / (float)bm1->width) : 1.0f;
	float inv_h1 = (bm1 && TEST_BIT(bm1->flags, _bitmap_linear_bit) && bm1->height > 0) ? (1.0f / (float)bm1->height) : 1.0f;

	for (int i = 0; i < 4; i++)
	{
		float px = vertices[i].position.x + ox;
		float py = vertices[i].position.y + oy;

		float u0 = parameters->map_anchor_screen[0] ? (px / (float)vp_w) : vertices[i].texcoord.u;
		float v0 = parameters->map_anchor_screen[0] ? (py / (float)vp_h) : vertices[i].texcoord.v;
		u0 = (u0 * ts0x * s0x) * inv_w0;
		v0 = (v0 * ts0y * s0y) * inv_h0;
		if (parameters->map_offset[0])
		{
			u0 += parameters->map_offset[0]->x;
			v0 += parameters->map_offset[0]->y;
		}

		float u1 = parameters->map_anchor_screen[1] ? (px / (float)vp_w) : vertices[i].texcoord.u;
		float v1 = parameters->map_anchor_screen[1] ? (py / (float)vp_h) : vertices[i].texcoord.v;
		u1 = (u1 * ts1x * s1x) * inv_w1;
		v1 = (v1 * ts1y * s1y) * inv_h1;
		if (parameters->map_offset[1])
		{
			u1 += parameters->map_offset[1]->x;
			v1 += parameters->map_offset[1]->y;
		}

		float r, g, b, a;
		unpack_pixel32(vertices[i].color, r, g, b, a);
		if (is_text && vertices[i].color == 0) { r = g = b = a = 1.0f; }

		cmd.verts[i].x = px;
		cmd.verts[i].y = py;
		cmd.verts[i].u0 = u0;
		cmd.verts[i].v0 = v0;
		cmd.verts[i].u1 = u1;
		cmd.verts[i].v1 = v1;
		cmd.verts[i].r = r;
		cmd.verts[i].g = g;
		cmd.verts[i].b = b;
		cmd.verts[i].a = a;
	}

	vk_renderer_submit_2d_quad(&cmd);
	/* port: capture Halo 2's native xbox_live_menu top-right header badge (bungie.net) so the
	 * World Population Map can layer it cleanly on top of the map's upper edge. */
	if (game_is_ui_shell() && bm0 && bm0->tag_index != NONE &&
		!(port_get_config() && port_get_config()->xbox_authentic))
	{
		char const *bname = tag_get_name(bm0->tag_index);
		if (bname && str_contains_ci(bname, "xbox_live_menu"))
		{
			float qmin_x = cmd.verts[0].x, qmax_x = cmd.verts[0].x;
			float qmin_y = cmd.verts[0].y, qmax_y = cmd.verts[0].y;
			for (int qi = 1; qi < 4; qi++)
			{
				if (cmd.verts[qi].x < qmin_x) qmin_x = cmd.verts[qi].x;
				if (cmd.verts[qi].x > qmax_x) qmax_x = cmd.verts[qi].x;
				if (cmd.verts[qi].y < qmin_y) qmin_y = cmd.verts[qi].y;
				if (cmd.verts[qi].y > qmax_y) qmax_y = cmd.verts[qi].y;
			}
			/* Match the lower-right panel header graphic (frame 7 is 512x256 = 0.533*vp_h; exclude top-right corner chrome) */
			if (qmin_x > (float)vp_w * 0.40f && qmin_y > (float)vp_h * 0.40f &&
				(qmax_x - qmin_x) > 32.0f && (qmax_y - qmin_y) > 16.0f)
			{
				oh2_mp_set_bungie_logo_quad(&cmd);
			}
		}
	}
}

static void submit_solid_screen_rect(float x0, float y0, float x1, float y1, float r, float g, float b, float a)
{
	short vp_w = global_window_parameters.camera.viewport_bounds.x1 - global_window_parameters.camera.viewport_bounds.x0;
	short vp_h = global_window_parameters.camera.viewport_bounds.y1 - global_window_parameters.camera.viewport_bounds.y0;
	if (vp_w <= 0) vp_w = 640;
	if (vp_h <= 0) vp_h = 480;

	vk_ui_quad_cmd cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.viewport_w = (float)vp_w;
	cmd.viewport_h = (float)vp_h;
	if (!render.is_ui_view && render_globals.player_window_count > 1)
	{
		compute_active_vp_norm(cmd.vp_norm);
	}
	cmd.tint0[0] = cmd.tint0[1] = cmd.tint0[2] = cmd.tint0[3] = 1.0f;
	cmd.tint1[0] = cmd.tint1[1] = cmd.tint1[2] = cmd.tint1[3] = 1.0f;
	cmd.blend_mode = VK_BLEND_ALPHA;
	cmd.flags = 0;

	float xs[4] = { x0, x1, x1, x0 };
	float ys[4] = { y0, y0, y1, y1 };
	for (int i = 0; i < 4; i++)
	{
		cmd.verts[i].x = xs[i];
		cmd.verts[i].y = ys[i];
		cmd.verts[i].r = r;
		cmd.verts[i].g = g;
		cmd.verts[i].b = b;
		cmd.verts[i].a = a;
	}
	vk_renderer_submit_2d_quad(&cmd);
}

/* ---------- 3D Vulkan World Rendering Helpers */

static bool str_contains_ci(char const *haystack, char const *needle)
{
	if (!haystack || !needle || !needle[0]) return false;
	size_t nlen = strlen(needle);
	for (char const *p = haystack; *p; p++)
	{
		size_t i = 0;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return true;
	}
	return false;
}

static bool is_finite_float(float v)
{
	return _finite(v) != 0;
}

static bool resolve_gameplay_camera_pivot(int vp_slot, real_point3d *out_pivot, long *out_unit_index, bool *out_third_person = NULL)
{
	if (out_unit_index) *out_unit_index = NONE;
	if (out_third_person) *out_third_person = false;
	if (!out_pivot) return false;
	long user_index = NONE;
	int seen = 0;
	for (long u = 0; u < k_number_of_users; u++)
	{
		if (players_user_is_active(u))
		{
			if (seen == vp_slot)
			{
				user_index = u;
				break;
			}
			seen++;
		}
	}
	if (user_index == NONE) user_index = players_first_active_user();
	if (user_index == NONE) return false;

	e_director_perspective persp = director_get_perspective(user_index);
	if (out_third_person) *out_third_person = (persp == _director_perspective_third_person);
	if (persp == _director_perspective_third_person)
	{
		s_unit_camera_info cinfo = {};
		player_control_get_unit_camera_info(user_index, &cinfo);
		if (cinfo.unit_index != NONE &&
			is_finite_float(cinfo.unit_origin.x) &&
			is_finite_float(cinfo.unit_origin.y) &&
			is_finite_float(cinfo.unit_origin.z))
		{
			*out_pivot = cinfo.unit_origin;
			if (out_unit_index) *out_unit_index = cinfo.unit_index;
			return true;
		}
	}
	else if (persp == _director_perspective_first_person)
	{
		long pi = player_index_from_user_index(user_index);
		long unit_idx = (pi != NONE) ? player_get(pi)->unit_index : NONE;
		if (unit_idx != NONE && object_try_and_get(unit_idx) != NULL)
		{
			real_point3d pos = {};
			unit_get_camera_position(unit_idx, &pos);
			if (is_finite_float(pos.x) && is_finite_float(pos.y) && is_finite_float(pos.z))
			{
				*out_pivot = pos;
				if (out_unit_index) *out_unit_index = unit_idx;
				return true;
			}
		}
	}
	return false;
}

static bool build_view_proj_matrix(float out_vp[16], float out_cam_origin[3])
{
	real_matrix4x3 w2v = render.projection.world_to_view;
	real_point3d cam_origin = render.camera.position;
	port_config const *cfg_fps = port_get_config();
	g_active_cam_interp_valid = false;
	if (!render.is_ui_view && cfg_fps && cfg_fps->frame_interpolation && cfg_fps->fps_cap != 30 && game_in_progress())
	{
		bool const is_cin = cinematic_in_progress();
		uint32_t const cur_cin_serial = port_get_cinematic_camera_cut_serial();
		float const cur_fov = render.camera.vertical_field_of_view;
		int vp_slot = oh2_frame_interp_viewport_slot(
			(float)render.camera.viewport_bounds.x0,
			(float)render.camera.viewport_bounds.y0,
			(float)render.camera.viewport_bounds.x1,
			(float)render.camera.viewport_bounds.y1,
			g_full_screen_w, g_full_screen_h);
		s_cam_interp_state &ci = g_cam_interp[vp_slot];
		long cur_tick = game_time_get();
		if (game_state_reverted())
		{
			port_interp_clear_all();
		}
		if (!ci.valid)
		{
			real_point3d piv = {};
			long punit = NONE;
			bool tp = false;
			bool hpiv = (!is_cin) && resolve_gameplay_camera_pivot(vp_slot, &piv, &punit, &tp);
			ci.valid = true;
			ci.prev_tick = ci.curr_tick = cur_tick;
			ci.prev_pos = ci.curr_pos = render.camera.position;
			ci.prev_fwd = ci.curr_fwd = render.camera.forward;
			ci.prev_w2v = ci.curr_w2v = w2v;
			ci.prev_has_pivot = ci.curr_has_pivot = hpiv;
			ci.prev_third_person = ci.curr_third_person = tp;
			ci.prev_unit_index = ci.curr_unit_index = punit;
			ci.prev_pivot = ci.curr_pivot = piv;
			ci.prev_is_cin = ci.curr_is_cin = is_cin;
			ci.prev_fov = ci.curr_fov = cur_fov;
			ci.prev_cin_cut_serial = ci.curr_cin_cut_serial = cur_cin_serial;
		}
		else if (ci.curr_tick != cur_tick || ci.curr_cin_cut_serial != cur_cin_serial || ci.curr_is_cin != is_cin)
		{
			oh2_interp_vec3 p0 = { ci.curr_pos.x, ci.curr_pos.y, ci.curr_pos.z };
			oh2_interp_vec3 p1 = { render.camera.position.x, render.camera.position.y, render.camera.position.z };
			oh2_interp_vec3 f0 = { ci.curr_fwd.i, ci.curr_fwd.j, ci.curr_fwd.k };
			oh2_interp_vec3 f1 = { render.camera.forward.i, render.camera.forward.j, render.camera.forward.k };
			/* port: resolve third-person state before cut checks so fast Banshee dives/rolls/boosts
			 * never trigger a 1-frame camera snap while the vehicle model stays interpolated. */
			real_point3d piv = {};
			long punit = NONE;
			bool tp = false;
			bool hpiv = (!is_cin) && resolve_gameplay_camera_pivot(vp_slot, &piv, &punit, &tp);
			bool const tp_gameplay = (!is_cin && tp);
			bool cut = (is_cin || ci.curr_is_cin)
				? oh2_frame_interp_is_cinematic_cut(p0, p1, f0, f1, ci.curr_fov, cur_fov, ci.curr_tick, cur_tick, ci.curr_cin_cut_serial, cur_cin_serial, ci.curr_is_cin, is_cin)
				: oh2_frame_interp_is_cut(p0, p1, f0, f1, ci.curr_tick, cur_tick, tp_gameplay ? k_oh2_interp_world_max_dist_sq : 16.0f, tp_gameplay ? -2.0f : -0.50f);
			if ((is_cin || ci.curr_is_cin) && cut)
			{
				/* Flush object/skin/light caches on hard cinematic camera cuts to prevent single-frame smearing. */
				g_skin_interp_cache.clear();
				g_world_xform_interp_cache.clear();
				g_obj_origin_interp_cache.clear();
				g_dyn_light_interp_cache.clear();
			}
			oh2_interp_vec3 pv0 = { ci.curr_pivot.x, ci.curr_pivot.y, ci.curr_pivot.z };
			oh2_interp_vec3 pv1 = { piv.x, piv.y, piv.z };
			oh2_interp_vec3 zf = { 1.0f, 0.0f, 0.0f };
			float const piv_cut_sq = tp_gameplay ? k_oh2_interp_world_max_dist_sq : 16.0f;
			bool piv_cut = (!ci.curr_has_pivot || !hpiv || ci.curr_unit_index != punit || ci.curr_third_person != tp ||
				oh2_frame_interp_is_cut(pv0, pv1, zf, zf, ci.curr_tick, cur_tick, piv_cut_sq, -2.0f));
			bool cam_cut = cut || (!is_cin && ci.curr_third_person != tp) || (!is_cin && tp && piv_cut);

			ci.prev_w2v = cam_cut ? w2v : ci.curr_w2v;
			ci.prev_pos = cam_cut ? render.camera.position : ci.curr_pos;
			ci.prev_fwd = cam_cut ? render.camera.forward : ci.curr_fwd;
			ci.curr_w2v = w2v;
			ci.curr_pos = render.camera.position;
			ci.curr_fwd = render.camera.forward;

			ci.prev_pivot = piv_cut ? piv : ci.curr_pivot;
			ci.prev_has_pivot = piv_cut ? hpiv : ci.curr_has_pivot;
			ci.prev_third_person = piv_cut ? tp : ci.curr_third_person;
			ci.prev_unit_index = piv_cut ? punit : ci.curr_unit_index;
			ci.curr_pivot = piv;
			ci.curr_has_pivot = hpiv;
			ci.curr_third_person = tp;
			ci.curr_unit_index = punit;

			ci.prev_is_cin = cam_cut ? is_cin : ci.curr_is_cin;
			ci.prev_fov = cam_cut ? cur_fov : ci.curr_fov;
			ci.prev_cin_cut_serial = cam_cut ? cur_cin_serial : ci.curr_cin_cut_serial;
			ci.curr_is_cin = is_cin;
			ci.curr_fov = cur_fov;
			ci.curr_cin_cut_serial = cur_cin_serial;

			ci.prev_tick = cam_cut ? cur_tick : ci.curr_tick;
			ci.curr_tick = cur_tick;
		}
		if (g_interp_alpha < 0.999f && ci.prev_tick != ci.curr_tick)
		{
			float t = g_interp_alpha, s = 1.0f - t;
			real_vector3d f = w2v.matrix3x3.forward;
			real_vector3d l = w2v.matrix3x3.left;
			real_vector3d u = w2v.matrix3x3.up;
			if (is_cin)
			{
				oh2_interp_quat qa, qb, qout;
				float a0[3] = { ci.prev_w2v.matrix3x3.forward.i, ci.prev_w2v.matrix3x3.forward.j, ci.prev_w2v.matrix3x3.forward.k };
				float a1[3] = { ci.prev_w2v.matrix3x3.left.i,    ci.prev_w2v.matrix3x3.left.j,    ci.prev_w2v.matrix3x3.left.k };
				float a2[3] = { ci.prev_w2v.matrix3x3.up.i,      ci.prev_w2v.matrix3x3.up.j,      ci.prev_w2v.matrix3x3.up.k };
				float b0[3] = { ci.curr_w2v.matrix3x3.forward.i, ci.curr_w2v.matrix3x3.forward.j, ci.curr_w2v.matrix3x3.forward.k };
				float b1[3] = { ci.curr_w2v.matrix3x3.left.i,    ci.curr_w2v.matrix3x3.left.j,    ci.curr_w2v.matrix3x3.left.k };
				float b2[3] = { ci.curr_w2v.matrix3x3.up.i,      ci.curr_w2v.matrix3x3.up.j,      ci.curr_w2v.matrix3x3.up.k };
				float o0[3], o1[3], o2[3];
				oh2_frame_interp_mat3_to_quat(a0, a1, a2, &qa);
				oh2_frame_interp_mat3_to_quat(b0, b1, b2, &qb);
				oh2_frame_interp_quat_nlerp(qa, qb, t, &qout);
				oh2_frame_interp_quat_to_mat3(qout, o0, o1, o2);
				f = { o0[0], o0[1], o0[2] };
				l = { o1[0], o1[1], o1[2] };
				u = { o2[0], o2[1], o2[2] };
				w2v.matrix3x3.forward = f;
				w2v.matrix3x3.left = l;
				w2v.matrix3x3.up = u;
				real_point3d cam_p = {
					ci.prev_pos.x * s + ci.curr_pos.x * t,
					ci.prev_pos.y * s + ci.curr_pos.y * t,
					ci.prev_pos.z * s + ci.curr_pos.z * t
				};
				cam_origin = cam_p;
				w2v.position.x = -(f.i * cam_p.x + l.i * cam_p.y + u.i * cam_p.z);
				w2v.position.y = -(f.j * cam_p.x + l.j * cam_p.y + u.j * cam_p.z);
				w2v.position.z = -(f.k * cam_p.x + l.k * cam_p.y + u.k * cam_p.z);
			}
			else if (ci.prev_has_pivot && ci.curr_has_pivot && ci.prev_third_person && ci.curr_third_person)
			{
				/* Third-person / vehicle camera: smoothly interpolate pivot, polar orbit offset, and
				 * orientation quaternion so vehicle turns arc smoothly at 60+ FPS instead of stepping at 30 Hz. */
				oh2_interp_vec3 p_pos = { ci.prev_pos.x, ci.prev_pos.y, ci.prev_pos.z };
				oh2_interp_vec3 p_piv = { ci.prev_pivot.x, ci.prev_pivot.y, ci.prev_pivot.z };
				oh2_interp_vec3 c_pos = { ci.curr_pos.x, ci.curr_pos.y, ci.curr_pos.z };
				oh2_interp_vec3 c_piv = { ci.curr_pivot.x, ci.curr_pivot.y, ci.curr_pivot.z };
				float pf[3] = { ci.prev_w2v.matrix3x3.forward.i, ci.prev_w2v.matrix3x3.forward.j, ci.prev_w2v.matrix3x3.forward.k };
				float pl[3] = { ci.prev_w2v.matrix3x3.left.i,    ci.prev_w2v.matrix3x3.left.j,    ci.prev_w2v.matrix3x3.left.k };
				float pu[3] = { ci.prev_w2v.matrix3x3.up.i,      ci.prev_w2v.matrix3x3.up.j,      ci.prev_w2v.matrix3x3.up.k };
				float cf[3] = { ci.curr_w2v.matrix3x3.forward.i, ci.curr_w2v.matrix3x3.forward.j, ci.curr_w2v.matrix3x3.forward.k };
				float cl[3] = { ci.curr_w2v.matrix3x3.left.i,    ci.curr_w2v.matrix3x3.left.j,    ci.curr_w2v.matrix3x3.left.k };
				float cu[3] = { ci.curr_w2v.matrix3x3.up.i,      ci.curr_w2v.matrix3x3.up.j,      ci.curr_w2v.matrix3x3.up.k };
				oh2_interp_vec3 out_pos = {};
				float of[3], ol[3], ou[3];
				if (oh2_frame_interp_blend_third_person_camera(
					p_pos, p_piv, pf, pl, pu,
					c_pos, c_piv, cf, cl, cu,
					g_interp_alpha, &out_pos, of, ol, ou))
				{
					f = { of[0], of[1], of[2] };
					l = { ol[0], ol[1], ol[2] };
					u = { ou[0], ou[1], ou[2] };
					w2v.matrix3x3.forward = f;
					w2v.matrix3x3.left = l;
					w2v.matrix3x3.up = u;
					real_point3d cam_p = { out_pos.x, out_pos.y, out_pos.z };
					cam_origin = cam_p;
					g_active_cam_interp_valid = true;
					g_active_cam_interp_pos = cam_p;
					w2v.position.x = -(f.i * cam_p.x + l.i * cam_p.y + u.i * cam_p.z);
					w2v.position.y = -(f.j * cam_p.x + l.j * cam_p.y + u.j * cam_p.z);
					w2v.position.z = -(f.k * cam_p.x + l.k * cam_p.y + u.k * cam_p.z);
				}
			}
			else if (ci.prev_has_pivot && ci.curr_has_pivot)
			{
				/* First-person: keep orientation 100% live for zero mouse-look latency.
				 * Only shift by pivot delta when render.camera.position is tracking ci.curr_pivot
				 * to avoid double-shifting during smooth observer camera sweeps (e.g., 3P->1P seat exit). */
				float const cdx = render.camera.position.x - ci.curr_pivot.x;
				float const cdy = render.camera.position.y - ci.curr_pivot.y;
				float const cdz = render.camera.position.z - ci.curr_pivot.z;
				float const cam_piv_d2 = cdx * cdx + cdy * cdy + cdz * cdz;
				if (cam_piv_d2 < 0.25f)
				{
					oh2_interp_vec3 live_p = { render.camera.position.x, render.camera.position.y, render.camera.position.z };
					oh2_interp_vec3 p_prev = { ci.prev_pivot.x, ci.prev_pivot.y, ci.prev_pivot.z };
					oh2_interp_vec3 p_curr = { ci.curr_pivot.x, ci.curr_pivot.y, ci.curr_pivot.z };
					oh2_interp_vec3 blended_p = oh2_frame_interp_apply_pivot_delta(live_p, p_prev, p_curr, g_interp_alpha);
					real_point3d cam_p = { blended_p.x, blended_p.y, blended_p.z };
					cam_origin = cam_p;
					g_active_cam_interp_valid = true;
					g_active_cam_interp_pos = cam_p;
					w2v.position.x = -(f.i * cam_p.x + l.i * cam_p.y + u.i * cam_p.z);
					w2v.position.y = -(f.j * cam_p.x + l.j * cam_p.y + u.j * cam_p.z);
					w2v.position.z = -(f.k * cam_p.x + l.k * cam_p.y + u.k * cam_p.z);
				}
			}
		}
	}
	real const (*P)[4] = render.projection.projection_matrix;
	float const w2v_fwd[3]  = { w2v.matrix3x3.forward.i, w2v.matrix3x3.forward.j, w2v.matrix3x3.forward.k };
	float const w2v_left[3] = { w2v.matrix3x3.left.i,    w2v.matrix3x3.left.j,    w2v.matrix3x3.left.k };
	float const w2v_up[3]   = { w2v.matrix3x3.up.i,      w2v.matrix3x3.up.j,      w2v.matrix3x3.up.k };
	float const w2v_pos[3]  = { w2v.position.x,          w2v.position.y,          w2v.position.z };
	float const origin[3]   = { cam_origin.x,            cam_origin.y,            cam_origin.z };
	if (!oh2_build_camera_relative_view_proj(w2v.scale, w2v_fwd, w2v_left, w2v_up, w2v_pos, origin, &P[0][0], true, out_vp))
		return false;
	if (out_cam_origin)
	{
		out_cam_origin[0] = origin[0];
		out_cam_origin[1] = origin[1];
		out_cam_origin[2] = origin[2];
	}
	return true;
}

static bool bitmap_group_is_normal_map(bitmap_group const *bg, bitmap_data const *bd)
{
	if (!bg || !bd) return false;
	if (bg->usage == _bitmap_group_usage_height_map ||
		bg->usage == _bitmap_group_usage_vector_map ||
		bg->usage == _bitmap_group_usage_height_map_blue_255 ||
		bg->usage == _bitmap_group_usage_embm ||
		bg->usage == _bitmap_group_usage_height_map_a8l8 ||
		bg->usage == _bitmap_group_usage_height_map_g8b8 ||
		bg->usage == _bitmap_group_usage_height_map_g8b8_with_alpha)
	{
		return true;
	}
	if (bd->format == _bitmap_format_v8u8 || bd->format == _bitmap_format_g8b8 || bd->format == _bitmap_format_p8_bump)
	{
		return true;
	}
	return false;
}

static uint8_t xbox_d3dtaddress_to_vk_addr(byte d3d_addr)
{
	switch (d3d_addr)
	{
	case XBOX_D3DTADDRESS_WRAP:        return (uint8_t)VK_TEX_ADDR_WRAP;
	case XBOX_D3DTADDRESS_MIRROR:      return (uint8_t)VK_TEX_ADDR_MIRROR;
	case XBOX_D3DTADDRESS_CLAMP:       return (uint8_t)VK_TEX_ADDR_CLAMP;
	case XBOX_D3DTADDRESS_BORDER:      return (uint8_t)VK_TEX_ADDR_BORDER;
	case XBOX_D3DTADDRESS_CLAMPTOEDGE: return (uint8_t)VK_TEX_ADDR_CLAMP;
	default:                           return (uint8_t)VK_TEX_ADDR_WRAP;
	}
}

/* port: MCC v13 spas tags store standard D3D9 D3DTADDRESS (1=WRAP, 2=MIRROR, 3=CLAMP, 4=BORDER, 5=MIRRORONCE). */
static uint8_t mcc_d3dtaddress_to_vk_addr(byte d3d_addr)
{
	switch (d3d_addr)
	{
	case 1:  return (uint8_t)VK_TEX_ADDR_WRAP;
	case 2:  return (uint8_t)VK_TEX_ADDR_MIRROR;
	case 3:  return (uint8_t)VK_TEX_ADDR_CLAMP;
	case 4:  return (uint8_t)VK_TEX_ADDR_BORDER;
	case 5:  return (uint8_t)VK_TEX_ADDR_MIRROR;
	default: return (uint8_t)VK_TEX_ADDR_WRAP;
	}
}

static bool is_placeholder_bitmap_name(char const *name)
{
	if (!name || !name[0]) return false;
	return str_contains_ci(name, "default_detail") ||
		str_contains_ci(name, "default_bump") ||
		str_contains_ci(name, "default_black") ||
		str_contains_ci(name, "default_white") ||
		str_contains_ci(name, "default_multiplicative") ||
		str_contains_ci(name, "default_additive") ||
		str_contains_ci(name, "default_vector") ||
		str_contains_ci(name, "color_white") ||
		str_contains_ci(name, "linear_corner_fade") ||
		str_contains_ci(name, "flat_normal");
}

struct s_vc_uv_remap
{
	byte source_index;
	byte transform_index;
	byte texture_stage_index;
	byte component_mask;
	byte constant_bank;
	byte constant_index;
};

struct s_pc_remap
{
	byte source_index;
	byte component_mask;
	byte combiner_stage_index;
	byte constant_index;
};

struct s_stem_pass_info
{
	bool is_depth_only;
	bool has_blend;
	bool is_additive;
	bool is_add_one_one;
	bool is_alpha_blend;
	bool is_premult_alpha;
	bool is_multiplicative;
	bool is_two_sided;
	std::vector<std::pair<byte, byte>> bm_remaps;
	std::vector<s_vc_uv_remap> vc_remaps;
	std::vector<s_pc_remap> pc_remaps;
	std::unordered_map<int, std::pair<uint8_t, uint8_t>> bm_addr;
};

static bool get_stem_layer_pass_info(
	s_shader_template const *stem,
	long layer_index,
	bool &out_alpha_test,
	bool &out_alpha_blend,
	bool &out_additive,
	bool &out_add_one_one,
	std::vector<std::pair<byte, byte>> &out_bm_remaps,
	std::unordered_map<int, std::pair<uint8_t, uint8_t>> *out_bm_addr = NULL,
	std::vector<s_vc_uv_remap> *out_vc_remaps = NULL,
	bool *out_premult_alpha = NULL,
	bool *out_two_sided = NULL,
	bool *out_multiplicative = NULL,
	std::vector<s_stem_pass_info> *out_passes = NULL,
	bool *out_all_depth_only = NULL)
{
	out_bm_remaps.clear();
	if (out_vc_remaps) out_vc_remaps->clear();
	if (out_multiplicative) *out_multiplicative = false;
	if (out_passes) out_passes->clear();
	if (out_all_depth_only) *out_all_depth_only = false;
	if (!stem || stem->postprocess_definition.count <= 0 || !stem->postprocess_definition.address) return false;
	s_shader_template_postprocess_definition_new const *tpp =
		TAG_BLOCK_GET_ELEMENT(&stem->postprocess_definition, 0, s_shader_template_postprocess_definition_new);
	if (!tpp || tpp->levels_of_detail.count <= 0 || !tpp->levels_of_detail.address) return false;
	s_shader_template_postprocess_level_of_detail_new const *lod = tpp->get_level_of_detail(0);
	if (!lod || !TEST_BIT(lod->available_layer_flags, layer_index)) return false;

	long lay_pos = (long)lod->layers.start_index + layer_index;
	if (lay_pos < 0 || lay_pos >= tpp->layers.count || !tpp->layers.address) return false;
	s_tag_block_index const *lay_idx = tpp->get_layer(lay_pos);
	if (!lay_idx || lay_idx->count == 0) return false;
	if ((long)lay_idx->start_index >= tpp->passes.count || !tpp->passes.address) return false;

	long pass_count = 0;
	long depth_only_count = 0;
	for (long pass_i = 0; pass_i < (long)lay_idx->count; pass_i++)
	{
		long ppos = (long)lay_idx->start_index + pass_i;
		if (ppos < 0 || ppos >= tpp->passes.count) break;
		s_shader_template_postprocess_pass_new const *tp = tpp->get_pass(ppos);
		if (!tp) continue;
		pass_count++;

		s_stem_pass_info pinfo = {};
		bool pass_color_write_zero = false;
		bool pass_zwrite = true;

		if (tp->pass.index != NONE)
		{
			s_shader_pass const *spas = (s_shader_pass const *)safe_tag_get(SHADER_PASS_DEFINITION_TAG, tp->pass.index);
			if (spas && spas->postprocess_definition.count > 0 && spas->postprocess_definition.address)
			{
				s_shader_pass_postprocess_definition_new const *ppp =
					TAG_BLOCK_GET_ELEMENT(&spas->postprocess_definition, 0, s_shader_pass_postprocess_definition_new);
				if (ppp && ppp->implementations.count > 0 && ppp->implementations.address && ppp->render_states.address)
				{
					s_shader_pass_postprocess_implementation_new const *pi = ppp->get_implementation(0);
					auto scan_rs = [&](s_tag_block_index const &idx)
					{
						bool const is_mcc_spas = mcc_content_is_map_open();
						bool has_blend = false;
						unsigned long src_b = is_mcc_spas ? 5u : (unsigned long)XBOX_D3DBLEND_SRCALPHA;
						unsigned long dst_b = is_mcc_spas ? 6u : (unsigned long)XBOX_D3DBLEND_INVSRCALPHA;
						unsigned long blend_op = is_mcc_spas ? 1u : (unsigned long)XBOX_D3DBLENDOP_ADD;
						for (long ri = 0; ri < (long)idx.count; ri++)
						{
							long pos = (long)idx.start_index + ri;
							if (pos < 0 || pos >= ppp->render_states.count) break;
							s_render_state const *rs = ppp->get_render_state(pos);
							if (!rs) continue;
							if (is_mcc_spas)
							{
								/* port: MCC v13 spas stores D3D9 render state IDs (0x0E..0xAB). */
								if (rs->state_index == 0xA8u && rs->value == 0) pass_color_write_zero = true;
								if (rs->state_index == 0x0Eu) pass_zwrite = (rs->value != 0);
								if (rs->state_index == 0x0Fu && rs->value != 0) out_alpha_test = true;
								if (rs->state_index == 0x16u && rs->value == 1u /* D3DCULL_NONE */)
								{
									pinfo.is_two_sided = true;
									if (out_two_sided) *out_two_sided = true;
								}
								if (rs->state_index == 0x1Bu && rs->value != 0) has_blend = true;
								if (rs->state_index == 0x13u) src_b = rs->value;
								if (rs->state_index == 0x14u) dst_b = rs->value;
								if (rs->state_index == 0xABu) blend_op = rs->value;
							}
							else
							{
								if (rs->state_index == (byte)XBOX_D3DRS_COLORWRITEENABLE && rs->value == 0)
								{
									pass_color_write_zero = true;
								}
								if (rs->state_index == (byte)XBOX_D3DRS_ZWRITEENABLE)
								{
									pass_zwrite = (rs->value != 0);
								}
								if (rs->state_index == (byte)XBOX_D3DRS_ALPHATESTENABLE && rs->value != 0)
								{
									out_alpha_test = true;
								}
								if (rs->state_index == (byte)XBOX_D3DRS_CULLMODE && rs->value == (unsigned long)XBOX_D3DCULL_NONE)
								{
									pinfo.is_two_sided = true;
									if (out_two_sided) *out_two_sided = true;
								}
								if (rs->state_index == (byte)XBOX_D3DRS_ALPHABLENDENABLE && rs->value != 0)
								{
									has_blend = true;
								}
								if (rs->state_index == (byte)XBOX_D3DRS_SRCBLEND) src_b = rs->value;
								if (rs->state_index == (byte)XBOX_D3DRS_DESTBLEND) dst_b = rs->value;
								if (rs->state_index == (byte)XBOX_D3DRS_BLENDOP) blend_op = rs->value;
							}
						}
						(void)blend_op;
						pinfo.has_blend = has_blend;
						if (has_blend)
						{
							if (is_mcc_spas)
							{
								/* D3D9: ZERO=1, ONE=2, SRCCOLOR=3, DESTCOLOR=9 */
								if ((src_b == 9u && dst_b == 1u) || (src_b == 1u && dst_b == 3u))
								{
									pinfo.is_multiplicative = true;
								}
								else if (dst_b == 2u)
								{
									pinfo.is_additive = true;
									if (src_b == 2u) pinfo.is_add_one_one = true;
								}
								else
								{
									pinfo.is_alpha_blend = true;
									if (src_b == 2u) pinfo.is_premult_alpha = true;
								}
							}
							else
							{
								if ((src_b == (unsigned long)XBOX_D3DBLEND_DESTCOLOR && dst_b == (unsigned long)XBOX_D3DBLEND_ZERO) ||
									(src_b == (unsigned long)XBOX_D3DBLEND_ZERO && dst_b == (unsigned long)XBOX_D3DBLEND_SRCCOLOR))
								{
									pinfo.is_multiplicative = true;
								}
								else if (dst_b == (unsigned long)XBOX_D3DBLEND_ONE)
								{
									pinfo.is_additive = true;
									if (src_b == (unsigned long)XBOX_D3DBLEND_ONE) pinfo.is_add_one_one = true;
								}
								else
								{
									pinfo.is_alpha_blend = true;
									if (src_b == (unsigned long)XBOX_D3DBLEND_ONE) pinfo.is_premult_alpha = true;
								}
							}
						}
						bool allow_layer_blend_update = (layer_index == _render_layer_transparent)
							? (pass_i == 0)
							: true;
						if (allow_layer_blend_update && has_blend &&
							(layer_index == _render_layer_transparent ||
							layer_index == _render_layer_selfillumination ||
							layer_index == _render_layer_hologram))
						{
							if (pinfo.is_multiplicative)
							{
								if (out_multiplicative) *out_multiplicative = true;
							}
							else if (pinfo.is_additive)
							{
								out_additive = true;
								if (pinfo.is_add_one_one) out_add_one_one = true;
							}
							else
							{
								out_alpha_blend = true;
								if (out_premult_alpha && pinfo.is_premult_alpha)
								{
									*out_premult_alpha = true;
								}
							}
						}
					};
					if (pi)
					{
						/* Only inspect render_states (pass enable values); default_render_states holds restore=0 values. */
						scan_rs(pi->render_states);
						/* Extract per-stage D3DTADDRESS (CLAMP/WRAP/MIRROR/BORDER/CLAMPTOEDGE) and ALPHAKILL from spas texture_states */
						if (pi->texture_states.count > 0 && ppp->texture_states.address &&
							pi->textures.count > 0 && ppp->textures.address)
						{
							for (long ti = 0; ti < (long)pi->textures.count; ti++)
							{
								long tpos = (long)pi->textures.start_index + ti;
								if (tpos < 0 || tpos >= ppp->textures.count) break;
								s_shader_pass_postprocess_texture_new const *pt = ppp->get_texture(tpos);
								if (!pt || pt->bitmap_parameter_index < 0) continue;
								byte st_idx = pt->texture_stage_index;
								long tspos = (long)pi->texture_states.start_index + ((st_idx < (long)pi->texture_states.count) ? st_idx : ti);
								if (tspos < 0 || tspos >= ppp->texture_states.count) continue;
								s_shader_pass_postprocess_texture_state const *ts = ppp->get_texture_state(tspos);
								if (!ts) continue;
								if (ts->alpha_kill == (byte)XBOX_D3DTALPHAKILL_ENABLE)
								{
									out_alpha_test = true;
								}
								if (mcc_content_is_map_open())
								{
									if (ts->address_u >= 1 && ts->address_u <= 5 && ts->address_v >= 1 && ts->address_v <= 5)
									{
										std::pair<uint8_t, uint8_t> ap = std::make_pair(
											mcc_d3dtaddress_to_vk_addr(ts->address_u),
											mcc_d3dtaddress_to_vk_addr(ts->address_v));
										pinfo.bm_addr[(int)pt->bitmap_parameter_index] = ap;
										if (out_bm_addr && pass_i == 0)
										{
											(*out_bm_addr)[(int)pt->bitmap_parameter_index] = ap;
										}
									}
								}
								else if (ts->address_u >= XBOX_D3DTADDRESS_WRAP && ts->address_u <= XBOX_D3DTADDRESS_CLAMPTOEDGE &&
									ts->address_v >= XBOX_D3DTADDRESS_WRAP && ts->address_v <= XBOX_D3DTADDRESS_CLAMPTOEDGE)
								{
									std::pair<uint8_t, uint8_t> ap = std::make_pair(
										xbox_d3dtaddress_to_vk_addr(ts->address_u),
										xbox_d3dtaddress_to_vk_addr(ts->address_v));
									pinfo.bm_addr[(int)pt->bitmap_parameter_index] = ap;
									if (out_bm_addr && pass_i == 0)
									{
										(*out_bm_addr)[(int)pt->bitmap_parameter_index] = ap;
									}
								}
							}
						}
					}
				}
			}
		}

		pinfo.is_depth_only = (pass_color_write_zero && pass_zwrite);
		if (pinfo.is_depth_only) depth_only_count++;

		if (tp->implementations.count > 0 && tpp->implementations.address && tpp->remappings.address)
		{
			long impl_pos = (long)tp->implementations.start_index;
			if (impl_pos >= 0 && impl_pos < tpp->implementations.count)
			{
				s_shader_template_postprocess_implementation_new const *ti = tpp->get_implementation(impl_pos);
				if (ti && ti->bitmaps.count > 0)
				{
					for (long bi = 0; bi < (long)ti->bitmaps.count; bi++)
					{
						long rpos = (long)ti->bitmaps.start_index + bi;
						if (rpos < 0 || rpos >= tpp->remappings.count) break;
						s_shader_template_postprocess_remapping_new const *rm = tpp->get_remapping(rpos);
						if (rm)
						{
							pinfo.bm_remaps.push_back(std::make_pair(rm->bitmap.source_index, rm->bitmap.transform_index));
							if (pass_i == 0)
							{
								out_bm_remaps.push_back(std::make_pair(rm->bitmap.source_index, rm->bitmap.transform_index));
							}
						}
					}
				}
				if (ti && ti->pixel_constants.count > 0)
				{
					for (long pi = 0; pi < (long)ti->pixel_constants.count; pi++)
					{
						long rpos = (long)ti->pixel_constants.start_index + pi;
						if (rpos < 0 || rpos >= tpp->remappings.count) break;
						s_shader_template_postprocess_remapping_new const *rm = tpp->get_remapping(rpos);
						if (rm)
						{
							s_pc_remap pr;
							pr.source_index = rm->pixel_constant.source_index;
							pr.component_mask = (byte)rm->pixel_constant.component_mask;
							pr.combiner_stage_index = (byte)rm->pixel_constant.combiner_stage_index;
							pr.constant_index = (byte)rm->pixel_constant.constant_index;
							pinfo.pc_remaps.push_back(pr);
						}
					}
				}
				if (ti && ti->vertex_constants.count > 0)
				{
					for (long vi = 0; vi < (long)ti->vertex_constants.count; vi++)
					{
						long rpos = (long)ti->vertex_constants.start_index + vi;
						if (rpos < 0 || rpos >= tpp->remappings.count) break;
						s_shader_template_postprocess_remapping_new const *rm = tpp->get_remapping(rpos);
						if (rm)
						{
							s_vc_uv_remap vr;
							vr.source_index = rm->vertex_constant.source_index;
							vr.transform_index = (byte)rm->vertex_constant.transform_index;
							vr.texture_stage_index = (byte)rm->vertex_constant.texture_stage_index;
							vr.component_mask = (byte)rm->vertex_constant.component_mask;
							vr.constant_bank = (byte)rm->vertex_constant.register_bank;
							vr.constant_index = (byte)rm->vertex_constant.constant_index;
							pinfo.vc_remaps.push_back(vr);
							if (out_vc_remaps && pass_i == 0)
							{
								out_vc_remaps->push_back(vr);
							}
						}
					}
				}
			}
		}

		if (out_passes) out_passes->push_back(pinfo);
	}
	if (out_all_depth_only) *out_all_depth_only = (pass_count > 0 && depth_only_count == pass_count);
	return true;
}

static bool resolve_slot_uv_xform(
	s_shader_postprocess_definition_new const *pp,
	std::vector<s_vc_uv_remap> const &vc_remaps,
	int bm_slot,
	float &out_sx,
	float &out_sy,
	float &out_ox,
	float &out_oy)
{
	if (!pp || !pp->vertex_constants.address || vc_remaps.empty()) return false;
	float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
	bool matched = false;
	auto scan_mode = [&](bool use_stage) {
		for (size_t i = 0; i < vc_remaps.size(); i++)
		{
			s_vc_uv_remap const &vr = vc_remaps[i];
			int key = use_stage ? (int)vr.texture_stage_index : (int)vr.transform_index;
			if (key != bm_slot) continue;
			if ((long)vr.source_index >= pp->vertex_constants.count) continue;
			real_vector4d const *src = pp->get_vertex_constant(vr.source_index);
			if (!src || !is_finite_float(src->i) || !is_finite_float(src->j) || !is_finite_float(src->k) || !is_finite_float(src->l))
				continue;
			switch (vr.component_mask)
			{
			case _shader_component_mask_xyzw_2d_simple_transform:
				sx = src->i; sy = src->j; ox = src->k; oy = src->l; matched = true; break;
			case _shader_component_mask_xyw_row1_2d_affine_transform:
				sx = src->i; ox = src->l; matched = true; break;
			case _shader_component_mask_xyw_row2_2d_affine_transform:
				sy = src->j; oy = src->l; matched = true; break;
			case _shader_component_mask_xy_2d_scale:
				sx = src->i; sy = src->j; matched = true; break;
			case _shader_component_mask_zw_2d_scale:
				sx = src->k; sy = src->l; matched = true; break;
			case _shader_component_mask_xy_2d_translation:
				ox = src->i; oy = src->j; matched = true; break;
			case _shader_component_mask_zw_2d_translation:
				ox = src->k; oy = src->l; matched = true; break;
			case _shader_component_mask_x_uniform_scale:
				sx = sy = src->i; matched = true; break;
			case _shader_component_mask_y_uniform_scale:
				sx = sy = src->j; matched = true; break;
			case _shader_component_mask_z_uniform_scale:
				sx = sy = src->k; matched = true; break;
			case _shader_component_mask_w_uniform_scale:
				sx = sy = src->l; matched = true; break;
			default:
				break;
			}
		}
	};
	scan_mode(false);
	if (!matched) scan_mode(true);
	if (!matched) return false;
	if (!is_finite_float(sx) || !is_finite_float(sy) || !is_finite_float(ox) || !is_finite_float(oy)) return false;
	if (fabsf(sx) < 0.001f || fabsf(sy) < 0.001f || fabsf(sx) > 256.0f || fabsf(sy) > 256.0f) return false;
	out_sx = sx; out_sy = sy; out_ox = ox; out_oy = oy;
	return true;
}

static bool get_vc_scale(s_shader_postprocess_definition_new const *pp, int tr_idx, float &out_sx, float &out_sy, float &out_ox, float &out_oy)
{
	if (!pp || tr_idx < 0 || tr_idx >= pp->vertex_constants.count || !pp->vertex_constants.address) return false;
	real_vector4d const *vc = pp->get_vertex_constant(tr_idx);
	if (!vc) return false;
	if (!is_finite_float(vc->i) || !is_finite_float(vc->j) || !is_finite_float(vc->k) || !is_finite_float(vc->l)) return false;
	/* Support 2-row 2D affine UV transforms: row0=(sx,0,0,tx), row1=(0,sy,0,ty) (e.g. coag_cloudcover, coag_sun_volume) */
	if (fabsf(vc->i) > 0.001f && fabsf(vc->j) < 1e-4f && fabsf(vc->k) < 1e-4f && tr_idx + 1 < pp->vertex_constants.count)
	{
		real_vector4d const *vc1 = pp->get_vertex_constant(tr_idx + 1);
		if (vc1 && is_finite_float(vc1->i) && is_finite_float(vc1->j) && is_finite_float(vc1->k) && is_finite_float(vc1->l) &&
			fabsf(vc1->i) < 1e-4f && fabsf(vc1->j) > 0.001f && fabsf(vc1->k) < 1e-4f &&
			fabsf(vc->i) <= 256.0f && fabsf(vc1->j) <= 256.0f)
		{
			out_sx = vc->i;
			out_sy = vc1->j;
			out_ox = vc->l;
			out_oy = vc1->l;
			return true;
		}
	}
	/* Standard 1-row packed (sx, sy, ox, oy) */
	if (fabsf(vc->i) < 0.001f || fabsf(vc->j) < 0.001f) return false;
	if (fabsf(vc->i) > 256.0f || fabsf(vc->j) > 256.0f) return false;
	out_sx = vc->i;
	out_sy = vc->j;
	out_ox = vc->k;
	out_oy = vc->l;
	return true;
}

static void unpack_pixel32_rgb(unsigned long c, float out_rgb[3])
{
	out_rgb[0] = (float)((c >> 16) & 0xFFu) / 255.0f;
	out_rgb[1] = (float)((c >> 8) & 0xFFu) / 255.0f;
	out_rgb[2] = (float)(c & 0xFFu) / 255.0f;
}

static s_cached_shader_mat const *resolve_shader_material(long shader_index, long part_type, bool is_sky, int &out_pipe_mode, uint32_t &out_flags)
{
	if (global_scenario_index != g_cached_scenario_index)
	{
		g_shader_mat_cache.clear();
		for (auto &kv : g_paletted_bm_map)
		{
			if (kv.second >= VK_TEX_USER_FIRST) vk_texture_destroy(kv.second);
		}
		g_paletted_bm_map.clear();
		g_cached_scenario_index = global_scenario_index;
	}

	s_cached_shader_mat *mat = NULL;
	if (shader_index != NONE)
	{
		auto it = g_shader_mat_cache.find(shader_index);
		if (it != g_shader_mat_cache.end() && it->second.resolved)
		{
			mat = &it->second;
		}
		else
		{
			s_cached_shader_mat entry = {};
			entry.base_uv_scale[0] = 1.0f; entry.base_uv_scale[1] = 1.0f;
			entry.detail_scales[0] = 1.0f; entry.detail_scales[1] = 1.0f;
			entry.detail_scales[2] = 1.0f; entry.detail_scales[3] = 1.0f;
			entry.bump_illum_scales[0] = 1.0f; entry.bump_illum_scales[1] = 1.0f;
			entry.bump_illum_scales[2] = 1.0f; entry.bump_illum_scales[3] = 1.0f;
			entry.spec_color_str[0] = 1.0f; entry.spec_color_str[1] = 1.0f; entry.spec_color_str[2] = 1.0f; entry.spec_color_str[3] = 0.0f;
			entry.emissive_color[0] = 1.0f; entry.emissive_color[1] = 1.0f; entry.emissive_color[2] = 1.0f; entry.emissive_color[3] = 1.35f;
			entry.trans_tint[0] = 1.0f; entry.trans_tint[1] = 1.0f; entry.trans_tint[2] = 1.0f; entry.trans_tint[3] = 1.0f;
			entry.trans_tint2[0] = 1.0f; entry.trans_tint2[1] = 1.0f; entry.trans_tint2[2] = 1.0f; entry.trans_tint2[3] = 1.0f;
			entry.vc_alpha_scale = 1.0f;
			entry.opaque_bloom_scale = 1.0f;
			entry.holo_base_alpha_scale = 1.0f;
			entry.holo_pc0_a = 77.0f / 255.0f;
			entry.holo_pc1_a = 128.0f / 255.0f;
			entry.holo_pc3_a = 127.0f / 255.0f;
			entry.holo_pc2_rgb[0] = 97.0f / 255.0f;
			entry.holo_pc2_rgb[1] = 170.0f / 255.0f;
			entry.holo_pc2_rgb[2] = 254.0f / 255.0f;
			entry.holo_uv_scale[0][0] = 5.0f; entry.holo_uv_scale[0][1] = 5.0f;
			entry.holo_uv_scale[1][0] = 8.0f; entry.holo_uv_scale[1][1] = 8.0f;
			entry.holo_uv_scale[2][0] = 8.0f; entry.holo_uv_scale[2][1] = 8.0f;
			for (int ai = 0; ai < 6; ai++) { entry.slot_addr_u[ai] = VK_TEX_ADDR_WRAP; entry.slot_addr_v[ai] = VK_TEX_ADDR_WRAP; }
			entry.slot_addr_u[1] = VK_TEX_ADDR_CLAMP;
			entry.slot_addr_v[1] = VK_TEX_ADDR_CLAMP;
			entry.resolved = true;

			s_shader_definition const *sh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index);
			if (sh)
			{
				/* port: detect Sniper Rifle first-person back LCD scope display shader */
				{
					char const *sh_tname = tag_get_name(shader_index);
					if (sh_tname &&
						str_contains_ci(sh_tname, "sniper") &&
						(str_contains_ci(sh_tname, "scope") || str_contains_ci(sh_tname, "screen") || str_contains_ci(sh_tname, "display")))
					{
						entry.is_fp_scope_lcd = true;
					}
				}
				entry.is_water = TEST_BIT(sh->flags, _shader_water_bit);
				s_shader_template const *stem = (sh->shader_template.index != NONE)
					? (s_shader_template const *)safe_tag_get(SHADER_TEMPLATE_DEFINITION_TAG, sh->shader_template.index) : NULL;

				std::vector<std::pair<byte, byte>> rm_texaccum, rm_lm, rm_illum, rm_trans, rm_env, rm_overlay, rm_holo, rm_bloom;
				std::vector<s_vc_uv_remap> vc_texaccum, vc_lm, vc_illum, vc_trans, vc_env, vc_overlay, vc_holo, vc_bloom;
				std::unordered_map<int, std::pair<uint8_t, uint8_t>> addr_texaccum, addr_lm, addr_illum, addr_trans, addr_env, addr_overlay, addr_holo, addr_bloom;
				std::vector<s_stem_pass_info> trans_passes;
				std::vector<s_stem_pass_info> illum_passes;
				std::vector<s_stem_pass_info> env_passes;
				bool dummy_at = false, dummy_ab = false, dummy_add = false, dummy_one_one = false;
				bool illum_ab = false, illum_add = false, illum_one_one = false, illum_premult = false;
				bool holo_ab = false, holo_add = false, holo_one_one = false, holo_premult = false;
				bool lm_all_depth_only = false;
				bool illum_all_depth_only = false;
				bool has_opaque_base = false;
				bool has_texaccum = false, has_lm = false, has_illum = false, has_trans = false, has_env = false, has_overlay = false, has_hologram = false, has_bloom_layer = false;
				if (stem)
				{
					has_texaccum = get_stem_layer_pass_info(stem, _render_layer_texaccum, entry.is_alpha_test, dummy_ab, dummy_add, dummy_one_one, rm_texaccum, &addr_texaccum, &vc_texaccum, NULL, &entry.is_two_sided);
					has_lm = get_stem_layer_pass_info(stem, _render_layer_lightmap_indirect, entry.is_alpha_test, dummy_ab, dummy_add, dummy_one_one, rm_lm, &addr_lm, &vc_lm, NULL, &entry.is_two_sided, NULL, NULL, &lm_all_depth_only);
					has_illum = get_stem_layer_pass_info(stem, _render_layer_selfillumination, dummy_at, illum_ab, illum_add, illum_one_one, rm_illum, &addr_illum, &vc_illum, &illum_premult, &entry.is_two_sided, NULL, &illum_passes, &illum_all_depth_only);
					has_env = get_stem_layer_pass_info(stem, _render_layer_environment_map, dummy_at, dummy_ab, dummy_add, dummy_one_one, rm_env, &addr_env, &vc_env, NULL, NULL, NULL, &env_passes);
					has_overlay = get_stem_layer_pass_info(stem, _render_layer_overlay, dummy_at, dummy_ab, dummy_add, dummy_one_one, rm_overlay, &addr_overlay, &vc_overlay, NULL, &entry.is_two_sided);
					has_trans = get_stem_layer_pass_info(stem, _render_layer_transparent, dummy_at, entry.is_alpha_blend, entry.is_additive, entry.is_add_one_one, rm_trans, &addr_trans, &vc_trans, &entry.is_premult_alpha, &entry.is_two_sided, &entry.is_multiplicative, &trans_passes);
					has_hologram = get_stem_layer_pass_info(stem, _render_layer_hologram, dummy_at, holo_ab, holo_add, holo_one_one, rm_holo, &addr_holo, &vc_holo, &holo_premult, &entry.is_two_sided);
					has_bloom_layer = get_stem_layer_pass_info(stem, _render_layer_selfibloomination, dummy_at, dummy_ab, dummy_add, dummy_one_one, rm_bloom, &addr_bloom, &vc_bloom, NULL, &entry.is_two_sided);
					if (has_bloom_layer)
					{
						entry.has_bloom_pass = true;
						entry.bloom_emissive_rgb[0] = 1.0f;
						entry.bloom_emissive_rgb[1] = 1.0f;
						entry.bloom_emissive_rgb[2] = 1.0f;
					}
					if ((has_lm && lm_all_depth_only) || (has_illum && illum_all_depth_only))
					{
						entry.has_z_prepass = true;
					}
					has_opaque_base = (has_texaccum || (has_lm && !lm_all_depth_only));
					entry.has_env_map = has_env;
					entry.is_transparent_only = (has_trans && !has_opaque_base);
					entry.is_overlay = (has_overlay && !has_opaque_base && !has_trans);
					if (!has_opaque_base && !has_trans && !has_overlay)
					{
						if (has_illum && (illum_add || illum_ab))
						{
							entry.is_transparent_only = true;
							entry.is_additive = illum_add;
							entry.is_add_one_one = illum_one_one;
							entry.is_alpha_blend = illum_ab;
							entry.is_premult_alpha = illum_premult;
						}
						else if (has_illum && !illum_all_depth_only)
						{
							/* port: opaque self-illumination-only shaders (illum, illum_bloom_opaque, illum_3_channel_opaque) */
							entry.is_opaque_unlit_illum = true;
						}
						else if (has_hologram)
						{
							entry.is_transparent_only = true;
							entry.is_additive = holo_add;
							entry.is_add_one_one = holo_one_one;
							entry.is_alpha_blend = holo_ab || !holo_add;
							entry.is_premult_alpha = holo_premult;
						}
					}
				}

				char const *stem_name = (sh->shader_template.index != NONE) ? tag_get_name(sh->shader_template.index) : NULL;
				bool stem_is_change_color = stem_name && str_contains_ci(stem_name, "change_color");
				bool stem_is_transparent_lit = stem_name && !is_sky && str_contains_ci(stem_name, "transparent_lit");
				if (stem_is_transparent_lit)
				{
					entry.is_transparent_lit = true;
					entry.is_two_sided = true;
					entry.is_alpha_blend = true;
				}
				if (oh2_is_opaque_unlit_illum_template(stem_name))
				{
					entry.is_opaque_unlit_illum = true;
					if (!has_opaque_base && !has_trans && !has_overlay)
					{
						entry.is_transparent_only = false;
						entry.is_additive = false;
						entry.is_add_one_one = false;
						entry.is_alpha_blend = false;
					}
				}
				if (stem_is_change_color)
				{
					if (str_contains_ci(stem_name, "one_change_color")) entry.change_color_channels = 1;
					else if (str_contains_ci(stem_name, "two_change_color")) entry.change_color_channels = 2;
					else if (str_contains_ci(stem_name, "three_change_color")) entry.change_color_channels = 3;
					else if (str_contains_ci(stem_name, "four_change_color")) entry.change_color_channels = 4;
					else entry.change_color_channels = 3;
				}
				bool stem_is_one_alpha_env = stem_name && !is_sky && str_contains_ci(stem_name, "one_alpha_env");
				bool stem_is_two_add_env_illum = stem_name && !is_sky && str_contains_ci(stem_name, "two_add_env_illum");
				bool stem_is_3_channel = stem_name && str_contains_ci(stem_name, "3_channel");
				bool stem_is_meter_illum = stem_name && str_contains_ci(stem_name, "meter_illum");
				bool stem_is_two_alpha_env_mc = stem_name && !is_sky && str_contains_ci(stem_name, "two_alpha_env_multichannel");
				bool stem_is_plasma_mask_offset = stem_name && !is_sky && str_contains_ci(stem_name, "plasma_mask_offset");
				bool stem_is_one_add_illum_detail = stem_name && str_contains_ci(stem_name, "one_add_illum_detail");
				if (stem_name && str_contains_ci(stem_name, "alpha_test")) entry.is_alpha_test = true;
				if (stem_name && (str_contains_ci(stem_name, "water_pool") || str_contains_ci(stem_name, "water_static") || str_contains_ci(stem_name, "ocean_static") || str_contains_ci(stem_name, "water_ocean"))) entry.is_water = true;
				if (stem_name && str_contains_ci(stem_name, "water_edge_blend")) entry.skip_render = true;
				bool stem_is_plasma_one_ch = stem_name && str_contains_ci(stem_name, "plasma_one_channel_illum");
				if (stem_is_plasma_one_ch) entry.illum_green_mask = true;
				if (stem_name && (str_contains_ci(stem_name, "plasma_shield") || str_contains_ci(stem_name, "overshield")))
				{
					entry.is_plasma_shield = true;
					entry.is_overshield = str_contains_ci(stem_name, "overshield");
					entry.is_transparent_only = true;
					entry.is_additive = true;
					entry.is_add_one_one = true;
				}

				s_shader_postprocess_definition_new const *pp =
					(sh->postprocess_definition.count > 0 && sh->postprocess_definition.address)
						? TAG_BLOCK_GET_ELEMENT(&sh->postprocess_definition, 0, s_shader_postprocess_definition_new) : NULL;

				long diff_grp = NONE, diff_sub = 0;
				long bump_grp = NONE, bump_sub = 0;
				long det0_grp = NONE, det0_sub = 0;
				long det1_grp = NONE, det1_sub = 0;
				long illum_grp = NONE, illum_sub = 0;
				long cc_grp = NONE, cc_sub = 0;

				auto get_pp_bm = [&](int idx, long &og, long &os, bitmap_group const **obg, bitmap_data const **obd) -> bool
				{
					if (!pp || idx < 0 || idx >= pp->bitmaps.count || !pp->bitmaps.address) return false;
					s_shader_postprocess_bitmap_new const *b = pp->get_bitmap(idx);
					if (!b || b->bitmap_group_index == NONE) return false;
					if (is_placeholder_bitmap_name(tag_get_name(b->bitmap_group_index))) return false;
					bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, b->bitmap_group_index);
					if (!bg || bg->bitmaps.count <= 0) return false;
					long si = (b->bitmap_index >= 0 && b->bitmap_index < bg->bitmaps.count) ? b->bitmap_index : 0;
					bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, si, bitmap_data);
					if (!bd || (bd->type != _bitmap_type_2d && !(entry.is_plasma_shield && bd->type == _bitmap_type_3d))) return false;
					if (stem_is_one_alpha_env)
					{
						char const *bnm = tag_get_name(b->bitmap_group_index);
						if (bnm && (str_contains_ci(bnm, "_specular") || str_contains_ci(bnm, "_spec"))) return false;
					}
					og = b->bitmap_group_index;
					os = si;
					if (obg) *obg = bg;
					if (obd) *obd = bd;
					return true;
				};

				/* 1) Diffuse from pp->bitmap_properties[diffuse_map] or sh->runtime_properties[0] */
				if (pp && pp->bitmap_properties.count > _shader_bitmap_property_diffuse_map && pp->bitmap_properties.address)
				{
					s_shader_postprocess_bitmap_property const *bp = pp->get_bitmap_property(_shader_bitmap_property_diffuse_map);
					if (bp && bp->bitmap_index >= 0)
					{
						bitmap_group const *bg = NULL;
						bitmap_data const *bd = NULL;
						long g = NONE, s = 0;
						if (get_pp_bm(bp->bitmap_index, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd))
						{
							diff_grp = g; diff_sub = s;
						}
					}
				}
				if (diff_grp == NONE && sh->runtime_properties.count > 0 && sh->runtime_properties.address)
				{
					tag_reference const *rt_diff = (tag_reference const *)sh->runtime_properties.address;
					if (rt_diff->group_tag == BITMAP_GROUP_TAG && rt_diff->index != NONE)
					{
						bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, rt_diff->index);
						if (bg && bg->bitmaps.count > 0)
						{
							bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, 0, bitmap_data);
							if (bd && bd->type == _bitmap_type_2d && !bitmap_group_is_normal_map(bg, bd))
							{
								diff_grp = rt_diff->index; diff_sub = 0;
							}
						}
					}
				}

				/* Track per-layer address modes so environment_map never clobbers diffuse/bump/detail/illum to CLAMP. */
				int diff_bm_slot = -1, bump_bm_slot = -1, det0_bm_slot = -1, det1_bm_slot = -1, illum_bm_slot = -1;
				auto apply_addr_from_layer = [&](std::unordered_map<int, std::pair<uint8_t, uint8_t>> const &amap, int pass_tr, int slot_idx)
				{
					if (amap.empty() || pass_tr < 0 || slot_idx < 0 || slot_idx >= 6) return;
					auto ait = amap.find(pass_tr);
					if (ait != amap.end())
					{
						entry.slot_addr_u[slot_idx] = ait->second.first;
						entry.slot_addr_v[slot_idx] = ait->second.second;
						entry.has_addr_states = true;
					}
				};
				if (entry.is_water && entry.is_transparent_only)
				{
					entry.trans_tint[0] = 0.28f; entry.trans_tint[1] = 0.44f; entry.trans_tint[2] = 0.56f; entry.trans_tint[3] = 0.72f;
					entry.has_env_map = true;
					entry.has_overlays = true;
					entry.has_uv_scroll = true;
				}
				/* 2) Extract bump, detail0, detail1, and exact component-masked UV scales from template pass remappings */
				if (pp)
				{
					auto is_illum_bitmap = [&](long grp) -> bool
					{
						if (grp == NONE) return false;
						char const *gn = tag_get_name(grp);
						if (gn && (str_contains_ci(gn, "illum") || str_contains_ci(gn, "emissive"))) return true;
						for (size_t iri = 0; iri < rm_illum.size(); iri++)
						{
							long ig = NONE, is = 0;
							if (get_pp_bm(rm_illum[iri].first, ig, is, NULL, NULL) && ig == grp) return true;
						}
						return false;
					};
					bool diff_has_uv = false, bump_has_uv = false, det0_has_uv = false, det1_has_uv = false;
					/* Scan texaccum remappings by bitmap usage (never positional; avoids false detail-blend on env/change-color shaders). */
					for (size_t ri = 0; ri < rm_texaccum.size(); ri++)
					{
						long g = NONE, s = 0;
						bitmap_group const *bg = NULL;
						bitmap_data const *bd = NULL;
						if (!get_pp_bm(rm_texaccum[ri].first, g, s, &bg, &bd)) continue;
						float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
						bool has_sc = resolve_slot_uv_xform(pp, vc_texaccum, (int)rm_texaccum[ri].second, sx, sy, ox, oy);
						if (g == diff_grp)
						{
							diff_bm_slot = (int)rm_texaccum[ri].second;
							apply_addr_from_layer(addr_texaccum, (int)rm_texaccum[ri].second, 0);
							if (has_sc)
							{
								entry.base_uv_scale[0] = sx; entry.base_uv_scale[1] = sy;
								entry.base_uv_scale[2] = ox; entry.base_uv_scale[3] = oy;
								diff_has_uv = true;
							}
						}
						else if (!bitmap_group_is_normal_map(bg, bd) && !is_illum_bitmap(g) &&
							(bg->usage == _bitmap_group_usage_detail_map || (has_sc && (fabsf(sx) > 1.01f || fabsf(sy) > 1.01f))) &&
							bd->width >= 16)
						{
							if (det0_grp == NONE)
							{
								det0_grp = g; det0_sub = s;
								det0_bm_slot = (int)rm_texaccum[ri].second;
								apply_addr_from_layer(addr_texaccum, (int)rm_texaccum[ri].second, 3);
								if (has_sc) { entry.detail_scales[0] = sx; entry.detail_scales[1] = sy; det0_has_uv = true; }
							}
							else if (det1_grp == NONE && g != det0_grp && !stem_is_change_color)
							{
								det1_grp = g; det1_sub = s;
								det1_bm_slot = (int)rm_texaccum[ri].second;
								apply_addr_from_layer(addr_texaccum, (int)rm_texaccum[ri].second, 4);
								if (has_sc) { entry.detail_scales[2] = sx; entry.detail_scales[3] = sy; det1_has_uv = true; }
							}
						}
					}
					entry.has_detail_blend = (!stem_is_change_color && det0_grp != NONE && det1_grp != NONE && det0_grp != det1_grp);

					/* Scan lightmap_indirect remappings for bump, diffuse UV scale, and detail0 */
					for (size_t ri = 0; ri < rm_lm.size(); ri++)
					{
						long g = NONE, s = 0;
						bitmap_group const *bg = NULL;
						bitmap_data const *bd = NULL;
						if (!get_pp_bm(rm_lm[ri].first, g, s, &bg, &bd)) continue;
						float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
						bool has_sc = resolve_slot_uv_xform(pp, vc_lm, (int)rm_lm[ri].second, sx, sy, ox, oy);
						if (bitmap_group_is_normal_map(bg, bd))
						{
							if (bump_grp == NONE)
							{
								bump_grp = g; bump_sub = s;
								bump_bm_slot = (int)rm_lm[ri].second;
								apply_addr_from_layer(addr_lm, (int)rm_lm[ri].second, 2);
								if (has_sc) { entry.bump_illum_scales[0] = sx; entry.bump_illum_scales[1] = sy; bump_has_uv = true; }
							}
						}
						else if (g == diff_grp)
						{
							if (diff_bm_slot < 0)
							{
								diff_bm_slot = (int)rm_lm[ri].second;
								apply_addr_from_layer(addr_lm, (int)rm_lm[ri].second, 0);
							}
							if (has_sc && !diff_has_uv && !entry.has_detail_blend)
							{
								entry.base_uv_scale[0] = sx; entry.base_uv_scale[1] = sy;
								entry.base_uv_scale[2] = ox; entry.base_uv_scale[3] = oy;
								diff_has_uv = true;
							}
						}
						else if (det0_grp == NONE && bd->width >= 16 && bd->height >= 16)
						{
							if (diff_grp == NONE)
							{
								diff_grp = g; diff_sub = s;
								diff_bm_slot = (int)rm_lm[ri].second;
								apply_addr_from_layer(addr_lm, (int)rm_lm[ri].second, 0);
								if (has_sc) { entry.base_uv_scale[0] = sx; entry.base_uv_scale[1] = sy; entry.base_uv_scale[2] = ox; entry.base_uv_scale[3] = oy; diff_has_uv = true; }
							}
							else if (!is_illum_bitmap(g) && (bg->usage == _bitmap_group_usage_detail_map || (has_sc && (fabsf(sx) > 1.01f || fabsf(sy) > 1.01f))))
							{
								det0_grp = g; det0_sub = s;
								det0_bm_slot = (int)rm_lm[ri].second;
								apply_addr_from_layer(addr_lm, (int)rm_lm[ri].second, 3);
								if (has_sc) { entry.detail_scales[0] = sx; entry.detail_scales[1] = sy; det0_has_uv = true; }
							}
						}
					}

					/* Conservative detail scale fallback ONLY when remapping did not provide a UV transform
					 * and the candidate vertex constant is NOT bound to diffuse or bump. */
					if (det0_grp != NONE && !det0_has_uv &&
						fabsf(entry.detail_scales[0] - 1.0f) < 0.01f &&
						fabsf(entry.detail_scales[1] - 1.0f) < 0.01f &&
						pp->vertex_constants.address)
					{
						int const vc_cands[2] = { 0, 2 };
						for (int ci = 0; ci < 2; ci++)
						{
							int vi = vc_cands[ci];
							if (vi >= pp->vertex_constants.count) continue;
							bool used_elsewhere = false;
							for (size_t ri = 0; ri < vc_texaccum.size(); ri++)
							{
								if ((int)vc_texaccum[ri].source_index == vi &&
									((int)vc_texaccum[ri].transform_index == diff_bm_slot || (int)vc_texaccum[ri].transform_index == bump_bm_slot))
									used_elsewhere = true;
							}
							for (size_t ri = 0; ri < vc_lm.size(); ri++)
							{
								if ((int)vc_lm[ri].source_index == vi &&
									((int)vc_lm[ri].transform_index == diff_bm_slot || (int)vc_lm[ri].transform_index == bump_bm_slot))
									used_elsewhere = true;
							}
							if (used_elsewhere) continue;
							real_vector4d const *vc = pp->get_vertex_constant(vi);
							if (vc && is_finite_float(vc->i) && is_finite_float(vc->j) &&
								vc->i > 1.5f && vc->j > 1.5f && vc->i <= 32.0f && vc->j <= 32.0f &&
								fabsf(vc->k) < 0.01f && fabsf(vc->l) < 0.01f)
							{
								entry.detail_scales[0] = vc->i;
								entry.detail_scales[1] = vc->j;
								break;
							}
						}
					}
					(void)bump_has_uv; (void)det1_has_uv;

					/* Self-illumination map from bitmap_properties or selfillumination pass */
					if (pp->bitmap_properties.count > _shader_bitmap_property_lightmap_emissive_map && pp->bitmap_properties.address)
					{
						s_shader_postprocess_bitmap_property const *ep = pp->get_bitmap_property(_shader_bitmap_property_lightmap_emissive_map);
						if (ep && ep->bitmap_index >= 0)
						{
							long g = NONE, s = 0;
							if (get_pp_bm(ep->bitmap_index, g, s, NULL, NULL))
							{
								illum_grp = g; illum_sub = s;
							}
						}
					}
					if (illum_grp == NONE && !rm_illum.empty())
					{
						long g = NONE, s = 0;
						bitmap_group const *bg = NULL;
						bitmap_data const *bd = NULL;
						if (get_pp_bm(rm_illum[0].first, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd))
						{
							illum_grp = g; illum_sub = s;
							illum_bm_slot = (int)rm_illum[0].second;
							apply_addr_from_layer(addr_illum, (int)rm_illum[0].second, 5);
							float dummy_ox = 0.0f, dummy_oy = 0.0f;
							resolve_slot_uv_xform(pp, vc_illum, (int)rm_illum[0].second, entry.bump_illum_scales[2], entry.bump_illum_scales[3], dummy_ox, dummy_oy);
						}
					}

					/* Fallback diffuse from overlay / transparent / illum / hologram pass or pp->bitmaps[] */
					if (diff_grp == NONE && entry.is_overlay)
					{
						for (size_t ri = 0; ri < rm_overlay.size() && diff_grp == NONE; ri++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (get_pp_bm(rm_overlay[ri].first, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd) && bd->width >= 16)
							{
								diff_grp = g; diff_sub = s;
								apply_addr_from_layer(addr_overlay, (int)rm_overlay[ri].second, 0);
							}
						}
					}
					if (diff_grp == NONE)
					{
						for (size_t ri = 0; ri < rm_trans.size() && diff_grp == NONE; ri++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (get_pp_bm(rm_trans[ri].first, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd) && bd->width >= 16)
							{
								diff_grp = g; diff_sub = s;
								apply_addr_from_layer(addr_trans, (int)rm_trans[ri].second, 0);
								float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
								if (resolve_slot_uv_xform(pp, vc_trans, (int)rm_trans[ri].second, sx, sy, ox, oy))
								{
									entry.base_uv_scale[0] = sx;
									entry.base_uv_scale[1] = sy;
									entry.base_uv_scale[2] = ox;
									entry.base_uv_scale[3] = oy;
								}
							}
						}
					}
					if (diff_grp == NONE && (entry.is_transparent_only || entry.is_opaque_unlit_illum))
					{
						for (size_t ri = 0; ri < rm_illum.size() && diff_grp == NONE; ri++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (get_pp_bm(rm_illum[ri].first, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd) && bd->width >= 16)
							{
								diff_grp = g; diff_sub = s;
								apply_addr_from_layer(addr_illum, (int)rm_illum[ri].second, 0);
							}
						}
						for (size_t ri = 0; ri < rm_holo.size() && diff_grp == NONE; ri++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (get_pp_bm(rm_holo[ri].first, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd) && bd->width >= 16)
							{
								diff_grp = g; diff_sub = s;
								apply_addr_from_layer(addr_holo, (int)rm_holo[ri].second, 0);
							}
						}
						if (diff_grp == NONE && illum_grp != NONE)
						{
							diff_grp = illum_grp;
							diff_sub = illum_sub;
						}
					}
					if (entry.is_plasma_shield && diff_grp == NONE && pp->bitmaps.count > 0 && pp->bitmaps.address)
					{
						long g = NONE, s = 0;
						if (get_pp_bm(0, g, s, NULL, NULL))
						{
							diff_grp = g; diff_sub = s;
						}
					}
					if (diff_grp == NONE && pp->bitmaps.count > 0 && pp->bitmaps.address)
					{
						for (long bi = 0; bi < pp->bitmaps.count && diff_grp == NONE; bi++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (get_pp_bm(bi, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd) && bd->width >= 16)
							{
								diff_grp = g; diff_sub = s;
							}
						}
					}

					/* Change-color mask bitmap on change_color shader templates (e.g. masterchief_cc, fp_arms_cc, helmet_change_color) */
					if (stem_is_change_color && pp->bitmaps.count > 0 && pp->bitmaps.address)
					{
						for (long bi = 0; bi < pp->bitmaps.count; bi++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (!get_pp_bm(bi, g, s, &bg, &bd)) continue;
							if (g == diff_grp || g == bump_grp || g == det0_grp || g == illum_grp) continue;
							if (bitmap_group_is_normal_map(bg, bd)) continue;
							if (bg->usage == _bitmap_group_usage_detail_map) continue;
							char const *cbnm = tag_get_name(g);
							bool name_is_cc = cbnm && str_contains_ci(cbnm, "change_color");
							if (bd->width < 4 || bd->height < 4) continue;
							if (!name_is_cc && !entry.is_transparent_lit && (bd->width < 64 || bd->height < 64)) continue;
							if (bd->format == _bitmap_format_ay8 || bd->format == _bitmap_format_a8) continue;
							if (bg->usage == 6) continue;
							cc_grp = g; cc_sub = s;
							break;
						}
						if (cc_grp != NONE)
						{
							entry.has_change_color = true;
							entry.has_detail_blend = false;
						}
					}

					/* Check whether resolved diffuse bitmap is single-channel luminance/alpha only (y8/a8) */
					if (diff_grp != NONE)
					{
						bitmap_group const *dbg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, diff_grp);
						if (dbg && dbg->bitmaps.count > 0)
						{
							long dsi = (diff_sub >= 0 && diff_sub < dbg->bitmaps.count) ? diff_sub : 0;
							bitmap_data const *dbd = TAG_BLOCK_GET_ELEMENT(&dbg->bitmaps, dsi, bitmap_data);
							if (dbd && (dbd->format == _bitmap_format_y8 || dbd->format == _bitmap_format_a8))
							{
								entry.diffuse_is_luma_only = true;
							}
						}
						if ((is_sky || entry.is_transparent_only) && !rm_trans.empty())
						{
							for (size_t ri = 0; ri < rm_trans.size(); ri++)
							{
								long g = NONE, s = 0;
								if (!get_pp_bm(rm_trans[ri].first, g, s, NULL, NULL) || g != diff_grp) continue;
								int pass_tr = (int)rm_trans[ri].second;
								apply_addr_from_layer(addr_trans, pass_tr, 0);
								if (fabsf(entry.base_uv_scale[0] - 1.0f) < 0.001f &&
									fabsf(entry.base_uv_scale[1] - 1.0f) < 0.001f &&
									fabsf(entry.base_uv_scale[2]) < 0.001f &&
									fabsf(entry.base_uv_scale[3]) < 0.001f)
								{
									float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
									if (resolve_slot_uv_xform(pp, vc_trans, pass_tr, sx, sy, ox, oy))
									{
										entry.base_uv_scale[0] = sx;
										entry.base_uv_scale[1] = sy;
										entry.base_uv_scale[2] = ox;
										entry.base_uv_scale[3] = oy;
									}
								}
								break;
							}
						}
					}

					/* Multi-layer transparent & sky mask bindings (e.g. plasma_alpha, sky_two_alpha_clouds, two_add_clouds) */
					if ((entry.is_transparent_only || is_sky) && !entry.is_transparent_lit && !stem_is_one_alpha_env && !stem_is_two_alpha_env_mc && !stem_is_plasma_mask_offset && !stem_is_one_add_illum_detail && pp->bitmaps.count >= 2 && pp->bitmaps.address)
					{
						for (long bi = 0; bi < pp->bitmaps.count; bi++)
						{
							if (det0_grp != NONE && illum_grp != NONE) break;
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (!get_pp_bm((int)bi, g, s, &bg, &bd) || bitmap_group_is_normal_map(bg, bd) || bd->width < 16)
								continue;
							if (g == diff_grp || g == det0_grp || g == illum_grp) continue;
							int pass_tr = (int)bi;
							for (size_t ri = 0; ri < rm_trans.size(); ri++)
							{
								if ((int)rm_trans[ri].first == (int)bi)
								{
									pass_tr = (int)rm_trans[ri].second;
									break;
								}
							}
							if (det0_grp == NONE)
							{
								det0_grp = g; det0_sub = s;
								entry.detail0_is_luma_only = (bd->format == _bitmap_format_y8 || bd->format == _bitmap_format_a8);
								float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
								if (resolve_slot_uv_xform(pp, vc_trans, pass_tr, sx, sy, ox, oy) ||
									resolve_slot_uv_xform(pp, vc_trans, (int)bi, sx, sy, ox, oy) ||
									((int)bi * 2 + 1 < pp->vertex_constants.count && get_vc_scale(pp, (int)bi * 2, sx, sy, ox, oy)))
								{
									entry.detail_scales[0] = sx;
									entry.detail_scales[1] = sy;
								}
								apply_addr_from_layer(addr_trans, pass_tr, 3);
							}
							else if (illum_grp == NONE)
							{
								illum_grp = g; illum_sub = s;
								float sx = 1.0f, sy = 1.0f, ox = 0.0f, oy = 0.0f;
								if (resolve_slot_uv_xform(pp, vc_trans, pass_tr, sx, sy, ox, oy) ||
									resolve_slot_uv_xform(pp, vc_trans, (int)bi, sx, sy, ox, oy) ||
									((int)bi * 2 + 1 < pp->vertex_constants.count && get_vc_scale(pp, (int)bi * 2, sx, sy, ox, oy)))
								{
									entry.bump_illum_scales[2] = sx;
									entry.bump_illum_scales[3] = sy;
								}
								apply_addr_from_layer(addr_trans, pass_tr, 5);
							}
						}
						if (det0_grp != NONE)
						{
							entry.is_multi_layer_trans = true;
							char const *d0nm = tag_get_name(det0_grp);
							if ((d0nm && (str_contains_ci(d0nm, "mask") || str_contains_ci(d0nm, "fade"))) ||
								entry.slot_addr_u[3] == VK_TEX_ADDR_CLAMP || entry.slot_addr_v[3] == VK_TEX_ADDR_CLAMP)
							{
								entry.det0_is_mask = true;
							}
						}
					}

					/* Collect shader overlay function input names for dynamic runtime evaluation (e.g. grav_lift_control) */
					if (pp->overlays.count > 0 && pp->overlays.address)
					{
						entry.has_overlays = true;
						for (long oi = 0; oi < pp->overlays.count && entry.overlay_inputs.size() < 8; oi++)
						{
							s_shader_postprocess_overlay_new const *ov = pp->get_overlay(oi);
							if (!ov || ov->input_name == _string_id_empty_string || ov->input_name == 0) continue;
							bool dup = false;
							for (size_t ui = 0; ui < entry.overlay_inputs.size(); ui++)
							{
								if (entry.overlay_inputs[ui] == ov->input_name) { dup = true; break; }
							}
							if (!dup) entry.overlay_inputs.push_back(ov->input_name);
						}
					}
					/* port: gate automatic UV scrolling so weapon shaders with non-scrolling overlays
					 * (e.g. plasma_rifle_current / plasma_rifle_gauge) stay anchored in place. */
					{
						bool has_uv_anim = false;
						if (sh->parameters.count > 0 && sh->parameters.address)
						{
							for (long pai = 0; pai < sh->parameters.count && !has_uv_anim; pai++)
							{
								s_shader_parameter const *sp = TAG_BLOCK_GET_ELEMENT(&sh->parameters, pai, s_shader_parameter);
								if (!sp || sp->animation_properties.count <= 0 || !sp->animation_properties.address) continue;
								for (long api = 0; api < sp->animation_properties.count; api++)
								{
									s_shader_animation_property const *ap = TAG_BLOCK_GET_ELEMENT(&sp->animation_properties, api, s_shader_animation_property);
									if (ap && (ap->type == _shader_animation_type_bitmap_translation_x ||
										ap->type == _shader_animation_type_bitmap_translation_y ||
										ap->type == _shader_animation_type_bitmap_translation_z))
									{
										has_uv_anim = true;
										break;
									}
								}
							}
						}
						char const *sh_nm_sc = tag_get_name(shader_index);
						bool is_weapon_glow = (sh_nm_sc && (str_contains_ci(sh_nm_sc, "plasma_rifle_current") || str_contains_ci(sh_nm_sc, "plasma_rifle_gauge")));
						bool is_scroll_hint = (stem_name && (str_contains_ci(stem_name, "clouds") || str_contains_ci(stem_name, "water"))) ||
							(sh_nm_sc && (str_contains_ci(sh_nm_sc, "wave") || str_contains_ci(sh_nm_sc, "cloud")));
						entry.has_uv_scroll = !is_weapon_glow && (entry.is_water || has_uv_anim || is_scroll_hint);
					}

					/* Alpha scale from vertex_constants[6].w on transparent-only shaders (e.g. soft volumetric cones) */
					if (entry.is_transparent_only && pp->vertex_constants.count > 6 && pp->vertex_constants.address)
					{
						real_vector4d const *vc6 = pp->get_vertex_constant(6);
						if (vc6 && is_finite_float(vc6->l) &&
							fabsf(vc6->i) < 0.001f && fabsf(vc6->j) < 0.001f && fabsf(vc6->k) < 0.001f &&
							vc6->l > 0.001f && vc6->l < 0.99f)
						{
							entry.vc_alpha_scale = vc6->l;
						}
					}

					/* Specular & emissive tint from pixel_constants */
					if (pp->pixel_constants.count > 0 && pp->pixel_constants.address)
					{
						unpack_pixel32_rgb(*pp->get_pixel_constant(0), entry.spec_color_str);
						if (illum_grp != NONE || entry.is_opaque_unlit_illum)
						{
							bool found_em = false;
							/* Prefer explicit RGB color remapping from the self-illumination pass */
							if (!illum_passes.empty())
							{
								for (size_t ri = 0; ri < illum_passes[0].pc_remaps.size(); ri++)
								{
									s_pc_remap const &pr = illum_passes[0].pc_remaps[ri];
									if (pr.component_mask == _shader_component_mask_xyz_rgb_color && (long)pr.source_index < pp->pixel_constants.count)
									{
										float rgb[3] = {};
										unpack_pixel32_rgb(*pp->get_pixel_constant(pr.source_index), rgb);
										if (rgb[0] > 0.02f || rgb[1] > 0.02f || rgb[2] > 0.02f)
										{
											entry.emissive_color[0] = rgb[0];
											entry.emissive_color[1] = rgb[1];
											entry.emissive_color[2] = rgb[2];
											found_em = true;
											break;
										}
									}
								}
							}
							/* Fallback scan including index 0 (e.g. c_bloom_purplight pc[0]=0x009769d3, elite_honor_inset_lights pc[0]=0x00ff5300) */
							long min_pi = entry.is_opaque_unlit_illum ? 0 : 1;
							if (!found_em && pp->pixel_constants.count > min_pi)
							{
								for (long pi = pp->pixel_constants.count - 1; pi >= min_pi; pi--)
								{
									float rgb[3] = {};
									unpack_pixel32_rgb(*pp->get_pixel_constant(pi), rgb);
									if (rgb[0] > 0.02f || rgb[1] > 0.02f || rgb[2] > 0.02f)
									{
										entry.emissive_color[0] = rgb[0];
										entry.emissive_color[1] = rgb[1];
										entry.emissive_color[2] = rgb[2];
										found_em = true;
										break;
									}
								}
							}
							if (!found_em)
							{
								entry.emissive_color[0] = 1.0f;
								entry.emissive_color[1] = 1.0f;
								entry.emissive_color[2] = 1.0f;
							}
							if (entry.is_opaque_unlit_illum && pp->pixel_constants.count >= 2)
							{
								for (long pi = 0; pi < pp->pixel_constants.count; pi++)
								{
									unsigned long c = *pp->get_pixel_constant(pi);
									unsigned long r = (c >> 16) & 0xFFu;
									unsigned long g = (c >> 8) & 0xFFu;
									unsigned long b = c & 0xFFu;
									unsigned long a = (c >> 24) & 0xFFu;
									if (r == 0 && g == 0 && b == 0 && a > 0)
									{
										entry.opaque_bloom_scale = (float)a / 255.0f;
										break;
									}
								}
							}
							if (entry.has_bloom_pass)
							{
								entry.bloom_emissive_rgb[0] = entry.emissive_color[0];
								entry.bloom_emissive_rgb[1] = entry.emissive_color[1];
								entry.bloom_emissive_rgb[2] = entry.emissive_color[2];
							}
						}
					}
					if (stem_is_3_channel && pp->pixel_constants.count > 0 && pp->pixel_constants.address)
					{
						auto read_pc_channel_scale = [](unsigned long c, byte mask) -> float {
							unsigned long v = 0;
							if (mask == 0) v = (c >> 16) & 0xFFu;
							else if (mask == 1) v = (c >> 8) & 0xFFu;
							else if (mask == 2) v = c & 0xFFu;
							else if (mask == 3) v = (c >> 24) & 0xFFu;
							if (v == 0)
							{
								unsigned long r = (c >> 16) & 0xFFu;
								unsigned long g = (c >> 8) & 0xFFu;
								unsigned long b = c & 0xFFu;
								unsigned long a = (c >> 24) & 0xFFu;
								v = std::max<unsigned long>(std::max<unsigned long>(r, g), std::max<unsigned long>(b, a));
							}
							return std::min<float>(1.0f, (float)v / 255.0f);
						};
						std::vector<s_pc_remap> const *remaps = !illum_passes.empty()
							? &illum_passes[0].pc_remaps
							: (!trans_passes.empty() ? &trans_passes[0].pc_remaps : NULL);
						float ch_col[3][3] = {};
						float ch_scale[3] = { 1.0f, 1.0f, 1.0f };
						int col_cnt = 0;
						int scl_cnt = 0;
						if (remaps)
						{
							for (size_t ri = 0; ri < remaps->size(); ri++)
							{
								s_pc_remap const &pr = (*remaps)[ri];
								if ((long)pr.source_index >= pp->pixel_constants.count) continue;
								unsigned long pc_val = *pp->get_pixel_constant(pr.source_index);
								if (pr.component_mask == _shader_component_mask_xyz_rgb_color && col_cnt < 3)
								{
									unpack_pixel32_rgb(pc_val, ch_col[col_cnt]);
									col_cnt++;
								}
								else if (pr.component_mask <= 3 && scl_cnt < 3)
								{
									ch_scale[scl_cnt] = read_pc_channel_scale(pc_val, pr.component_mask);
									scl_cnt++;
								}
							}
						}
						if (scl_cnt == 1)
						{
							ch_scale[1] = ch_scale[0];
							ch_scale[2] = ch_scale[0];
						}
						else if (col_cnt == 0 && pp->pixel_constants.count >= 6)
						{
							/* Fallback layout matching multichannel_self_illumination (PC[0..5] or PC[2..7]) */
							long base_i = (pp->pixel_constants.count >= 8) ? 2 : 0;
							ch_scale[0] = read_pc_channel_scale(*pp->get_pixel_constant(base_i + 0), 0);
							ch_scale[1] = read_pc_channel_scale(*pp->get_pixel_constant(base_i + 1), 1);
							unpack_pixel32_rgb(*pp->get_pixel_constant(base_i + 2), ch_col[0]);
							unpack_pixel32_rgb(*pp->get_pixel_constant(base_i + 3), ch_col[1]);
							ch_scale[2] = read_pc_channel_scale(*pp->get_pixel_constant(base_i + 4), 3);
							unpack_pixel32_rgb(*pp->get_pixel_constant(base_i + 5), ch_col[2]);
							col_cnt = 3;
							scl_cnt = 3;
						}
						if (col_cnt > 0)
						{
							for (int k = 0; k < 3; k++)
							{
								entry.emissive_color[k] = std::min<float>(1.0f, std::max<float>(0.0f, ch_col[0][k] * ch_scale[0]));
								entry.illum_ch1_rgb[k]  = std::min<float>(1.0f, std::max<float>(0.0f, ch_col[1][k] * ch_scale[1]));
								entry.illum_ch2_rgb[k]  = std::min<float>(1.0f, std::max<float>(0.0f, ch_col[2][k] * ch_scale[2]));
							}
							entry.is_illum_3_channel = true;
							entry.illum_green_mask = false;
							if (entry.is_transparent_only)
							{
								entry.is_multi_layer_trans = false;
								bool any_nz = false;
								for (int k = 0; k < 3; k++)
								{
									if (entry.emissive_color[k] > 0.004f || entry.illum_ch1_rgb[k] > 0.004f || entry.illum_ch2_rgb[k] > 0.004f)
										any_nz = true;
								}
								if (any_nz) entry.has_zero_pixel_constants = false;
							}
						}
					}
					else if (stem_is_meter_illum && pp->pixel_constants.count > 0 && pp->pixel_constants.address)
					{
						bool found_meter = false;
						if (!illum_passes.empty())
						{
							for (size_t ri = 0; ri < illum_passes[0].pc_remaps.size(); ri++)
							{
								s_pc_remap const &pr = illum_passes[0].pc_remaps[ri];
								if (pr.component_mask == _shader_component_mask_xyz_rgb_color && (long)pr.source_index < pp->pixel_constants.count)
								{
									float mcol[3] = {};
									unpack_pixel32_rgb(*pp->get_pixel_constant(pr.source_index), mcol);
									if (mcol[0] > 0.01f || mcol[1] > 0.01f || mcol[2] > 0.01f)
									{
										memcpy(entry.emissive_color, mcol, sizeof(mcol));
										found_meter = true;
										break;
									}
								}
							}
						}
						if (!found_meter)
						{
							entry.emissive_color[0] = 0.0f;
							entry.emissive_color[1] = 0.22f;
							entry.emissive_color[2] = 0.05f;
						}
						entry.illum_green_mask = true;
					}
					else if (stem_is_plasma_one_ch && pp->pixel_constants.count >= 3 && pp->pixel_constants.address)
					{
						/* PC[4] holds the plasma_one_channel emissive color (e.g. door red/green); PC[2].a scales intensity. */
						oh2_select_plasma_one_channel_emissive(pp->get_pixel_constant(0), pp->pixel_constants.count, entry.emissive_color);
						if (entry.has_bloom_pass)
						{
							entry.bloom_emissive_rgb[0] = entry.emissive_color[0];
							entry.bloom_emissive_rgb[1] = entry.emissive_color[1];
							entry.bloom_emissive_rgb[2] = entry.emissive_color[2];
						}
					}
					if (sh->lightmap_specular_brightness > 0.0f && is_finite_float(sh->lightmap_specular_brightness))
					{
						entry.spec_color_str[3] = sh->lightmap_specular_brightness;
					}
					else if (!entry.is_alpha_test && !entry.is_transparent_lit && !entry.has_detail_blend && bump_grp != NONE)
					{
						entry.spec_color_str[3] = 0.28f;
						entry.has_spec_mask_in_alpha = true;
					}
					if (entry.has_env_map && entry.spec_color_str[3] < 0.40f)
					{
						entry.spec_color_str[3] = 0.40f;
					}
					/* Scan pp->bitmaps[] for cubemap reflection map */
					for (long bi = 0; bi < pp->bitmaps.count; bi++)
					{
						s_shader_postprocess_bitmap_new const *b = pp->get_bitmap(bi);
						if (!b || b->bitmap_group_index == NONE) continue;
						if (is_placeholder_bitmap_name(tag_get_name(b->bitmap_group_index))) continue;
						bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, b->bitmap_group_index);
						if (!bg || bg->bitmaps.count <= 0) continue;
						long si = (b->bitmap_index >= 0 && b->bitmap_index < bg->bitmaps.count) ? b->bitmap_index : 0;
						bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, si, bitmap_data);
						if (bd && bd->type == _bitmap_type_cube_map)
						{
							entry.envmap_vk = resolve_bitmap_group_vk_cubemap(b->bitmap_group_index, si);
							if (entry.envmap_vk >= VK_TEX_USER_FIRST)
							{
								entry.has_env_map = true;
							}
							break;
						}
					}

					if (entry.has_env_map && pp->pixel_constants.count >= 2 && pp->pixel_constants.address)
					{
						/* Unpack perpendicular/parallel env brightness (alpha-only constants) and Fresnel tint colors.
						 * Extract alphas for BOTH standard and change-color shaders (e.g. Elite/Arbiter gold armor).
						 * Prefer RGB tint constants appearing AFTER the alpha constants (e.g. Prophet gold crowns pc[5..6]). */
						float max_alpha_env = 0.0f;
						int found_alpha_cnt = 0;
						int found_pre_tint_cnt = 0;
						int found_post_tint_cnt = 0;
						float pre_tint[2][3] = {};
						float post_tint[2][3] = {};
						bool env_remapped = false;
						if (!entry.has_change_color && !env_passes.empty())
						{
							for (size_t ri = 0; ri < env_passes[0].pc_remaps.size(); ri++)
							{
								s_pc_remap const &pr = env_passes[0].pc_remaps[ri];
								if ((long)pr.source_index >= pp->pixel_constants.count) continue;
								unsigned long c = *pp->get_pixel_constant(pr.source_index);
								unsigned long r = (c >> 16) & 0xFFu;
								unsigned long g = (c >> 8) & 0xFFu;
								unsigned long b = c & 0xFFu;
								unsigned long a = (c >> 24) & 0xFFu;
								if (pr.component_mask == _shader_component_mask_w_value && a > 0 && found_alpha_cnt < 2)
								{
									float av = (float)a / 255.0f;
									if (found_alpha_cnt == 0) entry.env_perp_alpha = av;
									else entry.env_para_alpha = av;
									found_alpha_cnt++;
									if (av > max_alpha_env) max_alpha_env = av;
									env_remapped = true;
								}
								else if (pr.component_mask == _shader_component_mask_xyz_rgb_color && (r > 8 || g > 8 || b > 8) && found_post_tint_cnt < 2)
								{
									post_tint[found_post_tint_cnt][0] = (float)r / 255.0f;
									post_tint[found_post_tint_cnt][1] = (float)g / 255.0f;
									post_tint[found_post_tint_cnt][2] = (float)b / 255.0f;
									found_post_tint_cnt++;
									env_remapped = true;
								}
							}
						}
						if (!env_remapped)
						{
							for (long pi = 1; pi < pp->pixel_constants.count; pi++)
							{
								unsigned long c = *pp->get_pixel_constant(pi);
								unsigned long r = (c >> 16) & 0xFFu;
								unsigned long g = (c >> 8) & 0xFFu;
								unsigned long b = c & 0xFFu;
								unsigned long a = (c >> 24) & 0xFFu;
								if (r == 0 && g == 0 && b == 0 && a > 0)
								{
									float av = (float)a / 255.0f;
									if (found_alpha_cnt == 0) entry.env_perp_alpha = av;
									else if (found_alpha_cnt == 1) entry.env_para_alpha = av;
									found_alpha_cnt++;
									if (av > max_alpha_env) max_alpha_env = av;
								}
								else if (!entry.has_change_color && (r > 8 || g > 8 || b > 8))
								{
									if (found_alpha_cnt > 0 && found_post_tint_cnt < 2)
									{
										post_tint[found_post_tint_cnt][0] = (float)r / 255.0f;
										post_tint[found_post_tint_cnt][1] = (float)g / 255.0f;
										post_tint[found_post_tint_cnt][2] = (float)b / 255.0f;
										found_post_tint_cnt++;
									}
									else if (found_alpha_cnt == 0 && found_pre_tint_cnt < 2)
									{
										pre_tint[found_pre_tint_cnt][0] = (float)r / 255.0f;
										pre_tint[found_pre_tint_cnt][1] = (float)g / 255.0f;
										pre_tint[found_pre_tint_cnt][2] = (float)b / 255.0f;
										found_pre_tint_cnt++;
									}
								}
							}
						}
						if (found_alpha_cnt == 1) entry.env_para_alpha = entry.env_perp_alpha;
						if (!entry.has_change_color)
						{
							int use_cnt = (found_post_tint_cnt > 0) ? found_post_tint_cnt : found_pre_tint_cnt;
							float (*use_tint)[3] = (found_post_tint_cnt > 0) ? post_tint : pre_tint;
							if (use_cnt >= 1)
							{
								memcpy(entry.env_tint, use_tint[0], sizeof(entry.env_tint));
								memcpy(entry.env_tint_para, (use_cnt >= 2) ? use_tint[1] : use_tint[0], sizeof(entry.env_tint_para));
								entry.env_strength = (max_alpha_env >= 0.65f) ? 0.85f : 0.45f;
								if (max_alpha_env >= 0.70f)
								{
									entry.is_high_env_reflect = true;
								}
							}
						}
						else if (max_alpha_env > 0.01f)
						{
							entry.env_strength = (max_alpha_env >= 0.65f) ? 0.72f : 0.42f;
						}
					}
					if (entry.is_transparent_only && pp->pixel_constants.count > 0 && pp->pixel_constants.address)
					{
						int found_tints = 0;
						unsigned long max_alpha_only = 0;
						for (long pi = 0; pi < pp->pixel_constants.count; pi++)
						{
							unsigned long raw_pc = *pp->get_pixel_constant(pi);
							unsigned long pc_a = (raw_pc >> 24) & 0xFFu;
							if (pc_a > max_alpha_only) max_alpha_only = pc_a;
							float rgb[3] = {};
							unpack_pixel32_rgb(raw_pc, rgb);
							if (rgb[0] > 0.02f || rgb[1] > 0.02f || rgb[2] > 0.02f)
							{
								if (found_tints == 0)
								{
									entry.trans_tint[0] = rgb[0];
									entry.trans_tint[1] = rgb[1];
									entry.trans_tint[2] = rgb[2];
									entry.trans_tint[3] = 1.0f;
								}
								else if (found_tints == 1)
								{
									entry.trans_tint2[0] = rgb[0];
									entry.trans_tint2[1] = rgb[1];
									entry.trans_tint2[2] = rgb[2];
									entry.trans_tint2[3] = 1.0f;
								}
								found_tints++;
							}
						}
						if (found_tints == 0)
						{
							if (max_alpha_only > 0)
							{
								/* Alpha-only pixel constant (e.g. 0xff000000 on space matte paintings) means full RGB visibility. */
								entry.has_zero_pixel_constants = false;
								entry.trans_tint[0] = entry.trans_tint[1] = entry.trans_tint[2] = 1.0f;
								entry.trans_tint[3] = (float)max_alpha_only / 255.0f;
							}
							else
							{
								entry.has_zero_pixel_constants = true;
								entry.trans_tint[0] = entry.trans_tint[1] = entry.trans_tint[2] = entry.trans_tint[3] = 0.0f;
							}
						}
						else if (found_tints == 1)
						{
							memcpy(entry.trans_tint2, entry.trans_tint, sizeof(entry.trans_tint2));
						}
					}
					if (entry.is_water && pp->bitmaps.count > 0 && pp->bitmaps.address)
					{
						for (long bi = 0; bi < pp->bitmaps.count; bi++)
						{
							long g = NONE, s = 0;
							bitmap_group const *bg = NULL;
							bitmap_data const *bd = NULL;
							if (!get_pp_bm((int)bi, g, s, &bg, &bd)) continue;
							char const *bnm = tag_get_name(g);
							if (bump_grp == NONE && bitmap_group_is_normal_map(bg, bd))
							{
								bump_grp = g; bump_sub = s;
							}
							else if (bnm && str_contains_ci(bnm, "fresnel"))
							{
								entry.water_fresnel_vk = resolve_bitmap_group_vk_texture(g, s, true, false);
							}
							else if (bi == 1 && bd->type == _bitmap_type_2d &&
								(!bnm || (!str_contains_ci(bnm, "default_2d") && !str_contains_ci(bnm, "gradients"))))
							{
								entry.water_2d_refl_vk = resolve_bitmap_group_vk_texture(g, s, true, false);
							}
							else if (bi == 2 && bd->type == _bitmap_type_2d &&
								(!bnm || (!str_contains_ci(bnm, "default_2d") && !str_contains_ci(bnm, "gradients") && !str_contains_ci(bnm, "specmask"))))
							{
								entry.water_2d_plane_vk = resolve_bitmap_group_vk_texture(g, s, true, false);
							}
						}
						if (pp->vertex_constants.count > 0 && pp->vertex_constants.address)
						{
							real_vector4d const *vc0 = pp->get_vertex_constant(0);
							if (vc0 && is_finite_float(vc0->i) && is_finite_float(vc0->j) && is_finite_float(vc0->k) && is_finite_float(vc0->l))
							{
								entry.water_vc0[0] = vc0->i;
								entry.water_vc0[1] = vc0->j;
								entry.water_vc0[2] = vc0->k;
								entry.water_vc0[3] = vc0->l;
							}
						}
						float wsx = 1.0f, wsy = 1.0f, wox = 0.0f, woy = 0.0f;
						if (fabsf(entry.water_vc0[0]) >= 0.5f || fabsf(entry.water_vc0[1]) >= 0.5f)
						{
							entry.bump_illum_scales[0] = entry.water_vc0[0];
							entry.bump_illum_scales[1] = entry.water_vc0[1];
						}
						else if (get_vc_scale(pp, 0, wsx, wsy, wox, woy) && (fabsf(wsx) >= 0.5f || fabsf(wsy) >= 0.5f))
						{
							entry.bump_illum_scales[0] = wsx;
							entry.bump_illum_scales[1] = wsy;
						}
						else if (fabsf(entry.water_vc0[2]) > 0.5f)
						{
							float tile = std::max<float>(1.5f, fabsf(entry.water_vc0[2]) * 0.45f);
							entry.bump_illum_scales[0] = tile;
							entry.bump_illum_scales[1] = tile;
						}
						else if (fabsf(entry.bump_illum_scales[0] - 1.0f) < 0.01f && fabsf(entry.bump_illum_scales[1] - 1.0f) < 0.01f)
						{
							entry.bump_illum_scales[0] = 3.5f;
							entry.bump_illum_scales[1] = 3.5f;
						}
					}
					if (stem_is_one_add_illum_detail && pp->bitmaps.count > 0 && pp->bitmaps.address)
					{
						entry.is_sun_volume = true;
						entry.is_multi_layer_trans = false;
						entry.is_additive = true;
						entry.is_add_one_one = true;
						entry.is_two_sided = true;
						entry.has_zero_pixel_constants = false;
						entry.sun_vol_tint[0] = 0.97f;
						entry.sun_vol_tint[1] = 0.95f;
						entry.sun_vol_tint[2] = 0.89f;
						entry.sun_vol_tint[3] = 0.50f;
						long g0 = NONE, s0 = 0, g1 = NONE, s1 = 0;
						bitmap_group const *bg0 = NULL, *bg1 = NULL;
						bitmap_data const *bd0 = NULL, *bd1 = NULL;
						if (get_pp_bm(0, g0, s0, &bg0, &bd0) && !bitmap_group_is_normal_map(bg0, bd0))
						{
							diff_grp = g0; diff_sub = s0;
							entry.diffuse_is_luma_only = (bd0->format == _bitmap_format_y8 || bd0->format == _bitmap_format_a8);
							float sx0 = 1.0f, sy0 = 1.0f, ox0 = 0.0f, oy0 = 0.0f;
							if (get_vc_scale(pp, 0, sx0, sy0, ox0, oy0) && (fabsf(sx0) > 0.01f || fabsf(sy0) > 0.01f))
							{
								entry.base_uv_scale[0] = sx0; entry.base_uv_scale[1] = sy0;
								entry.base_uv_scale[2] = ox0; entry.base_uv_scale[3] = oy0;
							}
						}
						if (pp->bitmaps.count >= 2 && get_pp_bm(1, g1, s1, &bg1, &bd1) && !bitmap_group_is_normal_map(bg1, bd1))
						{
							/* Allow bm[1] == bm[0] (e.g. ww_sunlight_volume uses the same texture twice with different UV scales). */
							det0_grp = g1; det0_sub = s1;
							entry.detail0_is_luma_only = (bd1->format == _bitmap_format_y8 || bd1->format == _bitmap_format_a8);
							float sx1 = 1.0f, sy1 = 1.0f, ox1 = 0.0f, oy1 = 0.0f;
							if (pp->vertex_constants.count > 3 && get_vc_scale(pp, 2, sx1, sy1, ox1, oy1) && (fabsf(sx1) > 0.01f || fabsf(sy1) > 0.01f))
							{
								entry.detail_scales[0] = sx1;
								entry.detail_scales[1] = sy1;
							}
							else
							{
								entry.detail_scales[0] = 3.0f;
								entry.detail_scales[1] = 3.0f;
							}
						}
						if (pp->vertex_constants.count > 4 && pp->vertex_constants.address)
						{
							real_vector4d const *vc4 = pp->get_vertex_constant(4);
							if (vc4 && is_finite_float(vc4->i) && is_finite_float(vc4->j) && is_finite_float(vc4->k) &&
								(vc4->i > 0.02f || vc4->j > 0.02f || vc4->k > 0.02f))
							{
								entry.sun_vol_tint[0] = std::min<float>(1.0f, std::max<float>(0.0f, vc4->i));
								entry.sun_vol_tint[1] = std::min<float>(1.0f, std::max<float>(0.0f, vc4->j));
								entry.sun_vol_tint[2] = std::min<float>(1.0f, std::max<float>(0.0f, vc4->k));
							}
						}
						if (pp->pixel_constants.count > 0 && pp->pixel_constants.address)
						{
							float pcrgb[3] = {};
							unpack_pixel32_rgb(*pp->get_pixel_constant(0), pcrgb);
							float lum = pcrgb[0] * 0.299f + pcrgb[1] * 0.587f + pcrgb[2] * 0.114f;
							if (lum > 0.02f)
							{
								entry.sun_vol_tint[3] = std::min<float>(1.0f, std::max<float>(0.15f, lum));
							}
						}
					}
					if (entry.is_plasma_shield && pp->pixel_constants.count > 0 && pp->pixel_constants.address)
					{
						bool any_nz = false;
						for (int pi = 0; pi < 3 && pi < (int)pp->pixel_constants.count; pi++)
						{
							unpack_pixel32_rgb(*pp->get_pixel_constant(pi), entry.shield_pc_rgb[pi]);
							if (entry.shield_pc_rgb[pi][0] > 0.02f || entry.shield_pc_rgb[pi][1] > 0.02f || entry.shield_pc_rgb[pi][2] > 0.02f)
								any_nz = true;
						}
						entry.has_shield_pc = any_nz;
					}
					if (stem_is_two_alpha_env_mc)
					{
						entry.is_multi_layer_trans = false;
						entry.is_premult_alpha = false;
						entry.is_alpha_blend = true;
						entry.has_zero_pixel_constants = false;
						entry.trans_tint[0] = 0.65f;
						entry.trans_tint[1] = 0.72f;
						entry.trans_tint[2] = 0.80f;
						entry.trans_tint[3] = 0.35f;
						if (pp->pixel_constants.count >= 1 && pp->pixel_constants.address)
						{
							float gcol[3] = {};
							unpack_pixel32_rgb(*pp->get_pixel_constant(0), gcol);
							if (gcol[0] > 0.02f || gcol[1] > 0.02f || gcol[2] > 0.02f)
							{
								entry.trans_tint[0] = gcol[0];
								entry.trans_tint[1] = gcol[1];
								entry.trans_tint[2] = gcol[2];
							}
						}
						if (entry.envmap_vk >= VK_TEX_USER_FIRST && !entry.has_bumped_env_add_pass)
						{
							entry.has_bumped_env_add_pass = true;
							entry.benv_env_vk = entry.envmap_vk;
							entry.benv_bump_vk = (bump_grp != NONE) ? resolve_bitmap_group_vk_texture(bump_grp, bump_sub, true, true) : 0;
							entry.benv_bump_uv[0] = entry.bump_illum_scales[0];
							entry.benv_bump_uv[1] = entry.bump_illum_scales[1];
							entry.benv_perp_rgb[0] = entry.benv_perp_rgb[1] = entry.benv_perp_rgb[2] = 1.0f;
							entry.benv_para_rgb[0] = entry.benv_para_rgb[1] = entry.benv_para_rgb[2] = 1.0f;
							entry.benv_perp_alpha = 0.25f;
							entry.benv_para_alpha = 0.72f;
						}
					}
					if (stem_is_plasma_mask_offset)
					{
						entry.is_plasma_mask_offset = true;
						entry.is_multi_layer_trans = false;
						entry.is_additive = true;
						entry.is_add_one_one = true;
						entry.is_two_sided = true;
						entry.has_zero_pixel_constants = false;
						entry.pmo_t0_uv[0] = entry.pmo_t0_uv[1] = 1.0f; entry.pmo_t0_uv[2] = entry.pmo_t0_uv[3] = 0.0f;
						entry.pmo_t1_uv[0] = entry.pmo_t1_uv[1] = 1.0f; entry.pmo_t1_uv[2] = entry.pmo_t1_uv[3] = 0.0f;
						entry.pmo_noise1_scale = 0.5f;
						entry.pmo_noise0_mix = 0.5f;
						entry.pmo_arc_rgb[0] = 0.40f; entry.pmo_arc_rgb[1] = 0.90f; entry.pmo_arc_rgb[2] = 1.0f;
						entry.pmo_base_rgb[0] = 0.08f; entry.pmo_base_rgb[1] = 0.02f; entry.pmo_base_rgb[2] = 0.10f;
						entry.pmo_power = 0.0f;
						int pmo_slots[4] = { -1, -1, -1, -1 };
						int pmo_trs[4] = { 0, 1, 2, 3 };
						if (!trans_passes.empty() && !trans_passes[0].bm_remaps.empty())
						{
							for (size_t ri = 0; ri < trans_passes[0].bm_remaps.size() && ri < 4; ri++)
							{
								pmo_slots[ri] = (int)trans_passes[0].bm_remaps[ri].first;
								pmo_trs[ri] = (int)trans_passes[0].bm_remaps[ri].second;
							}
						}
						else
						{
							for (int bi = 0; bi < 4 && bi < pp->bitmaps.count; bi++) pmo_slots[bi] = bi;
						}
						int *dst_vk[4] = { &entry.pmo_t0_vk, &entry.pmo_t1_vk, &entry.pmo_t2_vk, &entry.pmo_t3_vk };
						bool slot_wrap[4] = { true, true, false, false };
						for (int si = 0; si < 4; si++)
						{
							long g = NONE, s = 0;
							if (pmo_slots[si] >= 0 && get_pp_bm(pmo_slots[si], g, s, NULL, NULL))
							{
								*dst_vk[si] = resolve_bitmap_group_vk_texture(g, s, true, slot_wrap[si]);
								if (si == 0)
									resolve_slot_uv_xform(pp, vc_trans, pmo_trs[si], entry.pmo_t0_uv[0], entry.pmo_t0_uv[1], entry.pmo_t0_uv[2], entry.pmo_t0_uv[3]);
								else if (si == 1)
									resolve_slot_uv_xform(pp, vc_trans, pmo_trs[si], entry.pmo_t1_uv[0], entry.pmo_t1_uv[1], entry.pmo_t1_uv[2], entry.pmo_t1_uv[3]);
							}
						}
						if (pp->pixel_constants.address)
						{
							if (pp->pixel_constants.count >= 1)
							{
								unsigned long pc0 = *pp->get_pixel_constant(0);
								float s1 = (float)(pc0 & 0xFFu) / 255.0f;
								if (s1 > 0.01f) entry.pmo_noise1_scale = s1;
							}
							if (pp->pixel_constants.count >= 2)
							{
								unsigned long pc1 = *pp->get_pixel_constant(1);
								entry.pmo_noise0_mix = (float)((pc1 >> 24) & 0xFFu) / 255.0f;
							}
							if (pp->pixel_constants.count >= 3)
							{
								float c2[3] = {};
								unpack_pixel32_rgb(*pp->get_pixel_constant(2), c2);
								if (c2[0] > 0.01f || c2[1] > 0.01f || c2[2] > 0.01f)
									memcpy(entry.pmo_arc_rgb, c2, sizeof(c2));
							}
							if (pp->pixel_constants.count >= 4)
							{
								unpack_pixel32_rgb(*pp->get_pixel_constant(3), entry.pmo_base_rgb);
							}
							if (pp->pixel_constants.count >= 5)
							{
								unsigned long pc4 = *pp->get_pixel_constant(4);
								entry.pmo_power = (float)((pc4 >> 24) & 0xFFu) / 255.0f;
							}
						}
					}
					if (stem_is_one_alpha_env)
					{
						entry.is_multi_layer_trans = false;
						if (pp->pixel_constants.count >= 3 && pp->pixel_constants.address)
						{
							float gcol[3] = {};
							unpack_pixel32_rgb(*pp->get_pixel_constant(2), gcol);
							if (gcol[0] > 0.02f || gcol[1] > 0.02f || gcol[2] > 0.02f)
							{
								entry.trans_tint[0] = gcol[0];
								entry.trans_tint[1] = gcol[1];
								entry.trans_tint[2] = gcol[2];
								entry.trans_tint[3] = 0.38f;
							}
						}
						if (entry.envmap_vk >= VK_TEX_USER_FIRST && !entry.has_bumped_env_add_pass)
						{
							entry.has_bumped_env_add_pass = true;
							entry.benv_env_vk = entry.envmap_vk;
							entry.benv_bump_vk = (bump_grp != NONE) ? resolve_bitmap_group_vk_texture(bump_grp, bump_sub, true, true) : 0;
							entry.benv_bump_uv[0] = entry.bump_illum_scales[0];
							entry.benv_bump_uv[1] = entry.bump_illum_scales[1];
							entry.benv_perp_rgb[0] = entry.benv_perp_rgb[1] = entry.benv_perp_rgb[2] = 1.0f;
							entry.benv_para_rgb[0] = entry.benv_para_rgb[1] = entry.benv_para_rgb[2] = 1.0f;
							entry.benv_perp_alpha = 0.22f;
							entry.benv_para_alpha = 0.65f;
						}
					}
					if (entry.is_transparent_only && entry.is_additive && !is_sky &&
						(stem_is_two_add_env_illum || (diff_grp != NONE && diff_grp == illum_grp)))
					{
						if (entry.emissive_color[0] > 0.02f || entry.emissive_color[1] > 0.02f || entry.emissive_color[2] > 0.02f)
						{
							entry.trans_tint[0] = entry.emissive_color[0];
							entry.trans_tint[1] = entry.emissive_color[1];
							entry.trans_tint[2] = entry.emissive_color[2];
						}
						entry.trans_tint[3] = 0.20f;
						entry.has_bloom_pass = false;
						if (diff_grp != NONE)
						{
							bitmap_group const *dbg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, diff_grp);
							if (dbg && dbg->bitmaps.count > 0)
							{
								long dsi = (diff_sub >= 0 && diff_sub < dbg->bitmaps.count) ? diff_sub : 0;
								bitmap_data const *dbd = TAG_BLOCK_GET_ELEMENT(&dbg->bitmaps, dsi, bitmap_data);
								if (dbd && dbd->format != _bitmap_format_dxt1 && dbd->format != _bitmap_format_r5g6b5 && dbd->format != _bitmap_format_x8r8g8b8)
								{
									entry.is_add_one_one = false;
								}
							}
						}
					}
				}

				/* 3) Fallback: first bitmap parameter in sh->parameters[] */
				if (diff_grp == NONE && sh->parameters.count > 0 && sh->parameters.address)
				{
					for (long pi = 0; pi < sh->parameters.count; pi++)
					{
						s_shader_parameter const *p = TAG_BLOCK_GET_ELEMENT(&sh->parameters, pi, s_shader_parameter);
						if (p && p->type == _shader_parameter_type_bitmap && p->bitmap.index != NONE)
						{
							diff_grp = p->bitmap.index;
							diff_sub = 0;
							break;
						}
					}
				}

				if (entry.is_alpha_test && bump_grp != NONE)
				{
					bool bump_is_p8_bump = false;
					bitmap_group const *bbg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bump_grp);
					if (bbg && bbg->bitmaps.count > 0 && bbg->bitmaps.address)
					{
						long bsi = (bump_sub >= 0 && bump_sub < bbg->bitmaps.count) ? bump_sub : 0;
						bitmap_data const *bbd = TAG_BLOCK_GET_ELEMENT(&bbg->bitmaps, bsi, bitmap_data);
						if (bbd && bbd->format == _bitmap_format_p8_bump)
						{
							bump_is_p8_bump = true;
						}
					}
					bool explicit_diff_alphatest = false;
					bool explicit_bump_alphatest = false;
					bool explicit_third_alphatest = false;
					long third_at_grp = NONE, third_at_sub = 0;
					if (pp && pp->bitmap_properties.count > _shader_bitmap_property_lightmap_alphatest_map && pp->bitmap_properties.address)
					{
						s_shader_postprocess_bitmap_property const *at_bp = pp->get_bitmap_property(_shader_bitmap_property_lightmap_alphatest_map);
						if (at_bp && at_bp->bitmap_index >= 0)
						{
							long at_grp = NONE, at_sub = 0;
							if (get_pp_bm(at_bp->bitmap_index, at_grp, at_sub, NULL, NULL) && at_grp != NONE)
							{
								char const *at_nm = tag_get_name(at_grp);
								if (!at_nm || !str_contains_ci(at_nm, "color_black"))
								{
									if (at_grp == diff_grp && at_grp != bump_grp) explicit_diff_alphatest = true;
									else if (at_grp == bump_grp && at_grp != diff_grp) explicit_bump_alphatest = true;
									else if (at_grp != diff_grp && at_grp != bump_grp)
									{
										explicit_third_alphatest = true;
										third_at_grp = at_grp;
										third_at_sub = at_sub;
									}
								}
							}
						}
					}
					/* Retail grates (e.g. spindle_grate, foun_grate) store their 1-bit cutout mask in a separate 3rd
					 * bitmap referenced by lightmap_alphatest_map (distinct from both diffuse and bump).
					 * Bind it into uIllumTex when self-illumination is unused. */
					if (explicit_third_alphatest && illum_grp == NONE)
					{
						illum_grp = third_at_grp;
						illum_sub = third_at_sub;
						entry.alpha_test_in_illum = true;
						entry.alpha_test_in_bump = false;
						entry.bump_illum_scales[2] = entry.base_uv_scale[0];
						entry.bump_illum_scales[3] = entry.base_uv_scale[1];
					}
					/* Retail tex_bump_*alpha_test* shaders store their 1-bit cutout mask in P8_BUMP palette index 255
					 * (alpha=0 in global_vector_palette[255]), leaving DXT5 diffuse alpha for the specular mask
					 * (e.g. colonial_cross ribbon, medals, pins, hair, teeth, grates), unless lightmap_alphatest_map
					 * explicitly selects the diffuse map (e.g. cov_grate_dif). */
					else if (explicit_bump_alphatest || (bump_is_p8_bump && !explicit_diff_alphatest))
					{
						entry.alpha_test_in_bump = true;
					}
				}

				/* 3b) Structural multi-pass transparent extraction (premult Fresnel base, plasma iso-contour, bumped env add) */
				if (entry.is_transparent_only && !is_sky && !entry.is_plasma_shield && !stem_is_two_alpha_env_mc && !stem_is_plasma_mask_offset && !trans_passes.empty() && pp)
				{
					/* Pass 0: premultiplied Fresnel transparent base (e.g. cortana_default_transparent_one_sided) */
					if (trans_passes[0].is_premult_alpha && pp->vertex_constants.address)
					{
						int rgb_cnt = 0, w_cnt = 0;
						float perp_rgb[3] = { 1.0f, 1.0f, 1.0f }, para_rgb[3] = { 1.0f, 1.0f, 1.0f };
						float perp_a = 1.0f, para_a = 1.0f;
						for (size_t vi = 0; vi < trans_passes[0].vc_remaps.size(); vi++)
						{
							s_vc_uv_remap const &vr = trans_passes[0].vc_remaps[vi];
							if (vr.constant_bank != 0 || (long)vr.source_index >= pp->vertex_constants.count) continue;
							real_vector4d const *src = pp->get_vertex_constant(vr.source_index);
							if (!src || !is_finite_float(src->i) || !is_finite_float(src->j) || !is_finite_float(src->k) || !is_finite_float(src->l))
								continue;
							if (vr.component_mask == _shader_component_mask_xyz_rgb_color && rgb_cnt < 2)
							{
								float *dst = (rgb_cnt == 0) ? perp_rgb : para_rgb;
								dst[0] = std::min<float>(1.0f, std::max<float>(0.0f, src->i));
								dst[1] = std::min<float>(1.0f, std::max<float>(0.0f, src->j));
								dst[2] = std::min<float>(1.0f, std::max<float>(0.0f, src->k));
								rgb_cnt++;
							}
							else if (vr.component_mask == _shader_component_mask_w_value && w_cnt < 2)
							{
								float wv = std::min<float>(1.0f, std::max<float>(0.0f, src->l));
								if (w_cnt == 0) perp_a = wv;
								else para_a = wv;
								w_cnt++;
							}
						}
						bool has_fres_diff =
							fabsf(perp_rgb[0] - para_rgb[0]) > 0.01f ||
							fabsf(perp_rgb[1] - para_rgb[1]) > 0.01f ||
							fabsf(perp_rgb[2] - para_rgb[2]) > 0.01f ||
							fabsf(perp_a - para_a) > 0.01f;
						if (rgb_cnt >= 2 && w_cnt >= 2 && has_fres_diff)
						{
							entry.has_holo_base_fresnel = true;
							memcpy(entry.holo_perp_rgb, perp_rgb, sizeof(perp_rgb));
							memcpy(entry.holo_para_rgb, para_rgb, sizeof(para_rgb));
							entry.holo_perp_alpha = perp_a;
							entry.holo_para_alpha = para_a;
							entry.holo_base_alpha_scale = 1.0f;
							entry.is_multi_layer_trans = false;
							if (pp->pixel_constants.address)
							{
								for (size_t pi = 0; pi < trans_passes[0].pc_remaps.size(); pi++)
								{
									s_pc_remap const &pr = trans_passes[0].pc_remaps[pi];
									if (pr.component_mask == _shader_component_mask_w_value && (long)pr.source_index < pp->pixel_constants.count)
									{
										unsigned long pc_val = *pp->get_pixel_constant(pr.source_index);
										float pa = (float)((pc_val >> 24) & 0xFFu) / 255.0f;
										if (pa > 0.01f) entry.holo_base_alpha_scale = pa;
										break;
									}
								}
							}
							/* Ensure base diffuse comes from pass 0's last remapped non-placeholder, non-color_black 2D bitmap */
							for (int ri = (int)trans_passes[0].bm_remaps.size() - 1; ri >= 0; ri--)
							{
								long g = NONE, s = 0;
								bitmap_group const *bg = NULL;
								bitmap_data const *bd = NULL;
								if (get_pp_bm(trans_passes[0].bm_remaps[ri].first, g, s, &bg, &bd) && !bitmap_group_is_normal_map(bg, bd))
								{
									char const *gn = tag_get_name(g);
									if (gn && str_contains_ci(gn, "color_black")) continue;
									diff_grp = g; diff_sub = s;
									break;
								}
							}
						}
					}

					/* Secondary additive passes (pass_i >= 1) */
					for (size_t pass_i = 1; pass_i < trans_passes.size(); pass_i++)
					{
						s_stem_pass_info const &sp = trans_passes[pass_i];
						if (!sp.is_additive) continue;

						/* Check whether pass references a cubemap bitmap */
						int cube_vk = 0;
						long bump_g = NONE, bump_s = 0;
						int bump_tr = -1;
						std::vector<std::tuple<long, long, int>> bm2d;
						for (size_t ri = 0; ri < sp.bm_remaps.size(); ri++)
						{
							int bidx = (int)sp.bm_remaps[ri].first;
							int btr = (int)sp.bm_remaps[ri].second;
							if (bidx < 0 || bidx >= pp->bitmaps.count || !pp->bitmaps.address) continue;
							s_shader_postprocess_bitmap_new const *b = pp->get_bitmap(bidx);
							if (!b || b->bitmap_group_index == NONE) continue;
							if (is_placeholder_bitmap_name(tag_get_name(b->bitmap_group_index))) continue;
							bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, b->bitmap_group_index);
							if (!bg || bg->bitmaps.count <= 0) continue;
							long si = (b->bitmap_index >= 0 && b->bitmap_index < bg->bitmaps.count) ? b->bitmap_index : 0;
							bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, si, bitmap_data);
							if (!bd) continue;
							if (bd->type == _bitmap_type_cube_map && cube_vk == 0)
							{
								cube_vk = resolve_bitmap_group_vk_cubemap(b->bitmap_group_index, si);
							}
							else if (bd->type == _bitmap_type_2d)
							{
								if (bitmap_group_is_normal_map(bg, bd))
								{
									bump_g = b->bitmap_group_index; bump_s = si; bump_tr = btr;
								}
								else
								{
									bm2d.push_back(std::make_tuple(b->bitmap_group_index, si, btr));
								}
							}
						}

						if (cube_vk >= VK_TEX_USER_FIRST && !entry.has_bumped_env_add_pass)
						{
							/* Case B: bumped_environment_additive */
							entry.benv_env_vk = cube_vk;
							entry.benv_bump_vk = (bump_g != NONE) ? resolve_bitmap_group_vk_texture(bump_g, bump_s, true, true) : 0;
							entry.benv_bump_uv[0] = 1.0f; entry.benv_bump_uv[1] = 1.0f;
							entry.benv_bump_uv[2] = 0.0f; entry.benv_bump_uv[3] = 0.0f;
							if (pp->vertex_constants.address)
							{
								if (bump_tr >= 0)
								{
									resolve_slot_uv_xform(pp, sp.vc_remaps, bump_tr,
										entry.benv_bump_uv[0], entry.benv_bump_uv[1], entry.benv_bump_uv[2], entry.benv_bump_uv[3]);
								}
								int rgb_cnt = 0, w_cnt = 0;
								entry.benv_perp_rgb[0] = entry.benv_perp_rgb[1] = entry.benv_perp_rgb[2] = 1.0f;
								entry.benv_para_rgb[0] = entry.benv_para_rgb[1] = entry.benv_para_rgb[2] = 1.0f;
								entry.benv_perp_alpha = 0.15f;
								entry.benv_para_alpha = 0.25f;
								for (size_t vi = 0; vi < sp.vc_remaps.size(); vi++)
								{
									s_vc_uv_remap const &vr = sp.vc_remaps[vi];
									if (vr.constant_bank != 0 || (long)vr.source_index >= pp->vertex_constants.count) continue;
									real_vector4d const *src = pp->get_vertex_constant(vr.source_index);
									if (!src || !is_finite_float(src->i) || !is_finite_float(src->j) || !is_finite_float(src->k) || !is_finite_float(src->l))
										continue;
									if (vr.component_mask == _shader_component_mask_xyz_rgb_color && rgb_cnt < 2)
									{
										float *dst = (rgb_cnt == 0) ? entry.benv_perp_rgb : entry.benv_para_rgb;
										dst[0] = std::min<float>(1.0f, std::max<float>(0.0f, src->i));
										dst[1] = std::min<float>(1.0f, std::max<float>(0.0f, src->j));
										dst[2] = std::min<float>(1.0f, std::max<float>(0.0f, src->k));
										rgb_cnt++;
									}
									else if (vr.component_mask == _shader_component_mask_w_value && w_cnt < 2)
									{
										float wv = std::min<float>(1.0f, std::max<float>(0.0f, src->l));
										if (w_cnt == 0) entry.benv_perp_alpha = wv;
										else entry.benv_para_alpha = wv;
										w_cnt++;
									}
								}
							}
							entry.has_bumped_env_add_pass = true;
							entry.is_multi_layer_trans = false;
						}
						else if (bm2d.size() >= 3 && sp.pc_remaps.size() >= 3 && pp->pixel_constants.address && !entry.has_plasma_iso_pass)
						{
							/* Case A: 2D iso-contour additive pass (plasma_alpha) */
							int rgb_pc = 0;
							float pc_rgb[3][3] = {};
							float pc_a = 1.0f;
							bool found_a = false;
							for (size_t pi = 0; pi < sp.pc_remaps.size(); pi++)
							{
								s_pc_remap const &pr = sp.pc_remaps[pi];
								if ((long)pr.source_index >= pp->pixel_constants.count) continue;
								unsigned long c = *pp->get_pixel_constant(pr.source_index);
								if (pr.component_mask == _shader_component_mask_w_value && !found_a)
								{
									pc_a = (float)((c >> 24) & 0xFFu) / 255.0f;
									found_a = true;
								}
								else if (rgb_pc < 3)
								{
									unpack_pixel32_rgb(c, pc_rgb[rgb_pc]);
									rgb_pc++;
								}
							}
							float max_c = 0.0f;
							for (int ci = 0; ci < rgb_pc; ci++)
								for (int ch = 0; ch < 3; ch++)
									if (pc_rgb[ci][ch] > max_c) max_c = pc_rgb[ci][ch];
							if (rgb_pc >= 2 && max_c > 0.01f)
							{
								entry.plasma_t1_vk = resolve_bitmap_group_vk_texture(std::get<0>(bm2d[0]), std::get<1>(bm2d[0]), true, true);
								entry.plasma_t2_vk = resolve_bitmap_group_vk_texture(std::get<0>(bm2d[1]), std::get<1>(bm2d[1]), true, true);
								entry.plasma_mask_vk = resolve_bitmap_group_vk_texture(std::get<0>(bm2d[2]), std::get<1>(bm2d[2]), true, true);
								entry.plasma_t1_uv[0] = entry.plasma_t1_uv[1] = 1.0f; entry.plasma_t1_uv[2] = entry.plasma_t1_uv[3] = 0.0f;
								entry.plasma_t2_uv[0] = entry.plasma_t2_uv[1] = 1.0f; entry.plasma_t2_uv[2] = entry.plasma_t2_uv[3] = 0.0f;
								entry.plasma_mask_uv[0] = entry.plasma_mask_uv[1] = 1.0f; entry.plasma_mask_uv[2] = entry.plasma_mask_uv[3] = 0.0f;
								resolve_slot_uv_xform(pp, sp.vc_remaps, std::get<2>(bm2d[0]),
									entry.plasma_t1_uv[0], entry.plasma_t1_uv[1], entry.plasma_t1_uv[2], entry.plasma_t1_uv[3]);
								resolve_slot_uv_xform(pp, sp.vc_remaps, std::get<2>(bm2d[1]),
									entry.plasma_t2_uv[0], entry.plasma_t2_uv[1], entry.plasma_t2_uv[2], entry.plasma_t2_uv[3]);
								resolve_slot_uv_xform(pp, sp.vc_remaps, std::get<2>(bm2d[2]),
									entry.plasma_mask_uv[0], entry.plasma_mask_uv[1], entry.plasma_mask_uv[2], entry.plasma_mask_uv[3]);
								memcpy(entry.plasma_pc5_rgb, pc_rgb[0], sizeof(entry.plasma_pc5_rgb));
								memcpy(entry.plasma_pc6_rgb, pc_rgb[1], sizeof(entry.plasma_pc6_rgb));
								if (rgb_pc >= 3) memcpy(entry.plasma_pc8_rgb, pc_rgb[2], sizeof(entry.plasma_pc8_rgb));
								entry.plasma_pc7_a = pc_a;
								entry.has_plasma_iso_pass = true;
								entry.is_multi_layer_trans = false;
							}
						}
					}
				}

				/* 3c) Authentic Xbox hologram_simple screen-space overlay shader extraction */
				if (has_hologram && pp && ((stem_name && str_contains_ci(stem_name, "hologram")) || pp->bitmaps.count >= 3))
				{
					entry.is_hologram_overlay = true;
					entry.is_multi_layer_trans = false;
					long h_g[3] = { NONE, NONE, NONE };
					long h_s[3] = { 0, 0, 0 };
					for (int hi = 0; hi < 3 && hi < pp->bitmaps.count; hi++)
					{
						get_pp_bm(hi, h_g[hi], h_s[hi], NULL, NULL);
					}
					if (h_g[0] != NONE) entry.holo_t1_vk = resolve_bitmap_group_vk_texture(h_g[0], h_s[0], true, true);
					if (h_g[1] != NONE) entry.holo_t2_vk = resolve_bitmap_group_vk_texture(h_g[1], h_s[1], true, true);
					if (h_g[2] != NONE) entry.holo_t3_vk = resolve_bitmap_group_vk_texture(h_g[2], h_s[2], true, true);
					if (pp->pixel_constants.count >= 4 && pp->pixel_constants.address)
					{
						unsigned long c0 = *pp->get_pixel_constant(0);
						unsigned long c1 = *pp->get_pixel_constant(1);
						unsigned long c2 = *pp->get_pixel_constant(2);
						unsigned long c3 = *pp->get_pixel_constant(3);
						entry.holo_pc0_a = (float)((c0 >> 24) & 0xFFu) / 255.0f;
						entry.holo_pc1_a = (float)((c1 >> 24) & 0xFFu) / 255.0f;
						unpack_pixel32_rgb(c2, entry.holo_pc2_rgb);
						entry.holo_pc3_a = (float)((c3 >> 24) & 0xFFu) / 255.0f;
					}
					if (pp->vertex_constants.address)
					{
						for (int hi = 0; hi < 3 && hi < pp->vertex_constants.count; hi++)
						{
							real_vector4d const *vc = pp->get_vertex_constant(hi);
							if (vc && is_finite_float(vc->i) && is_finite_float(vc->j))
							{
								float sx = fabsf(vc->i);
								float sy = fabsf(vc->j);
								if (sx >= 0.5f && sx <= 32.0f) entry.holo_uv_scale[hi][0] = sx;
								if (sy >= 0.5f && sy <= 32.0f) entry.holo_uv_scale[hi][1] = sy;
							}
						}
					}
				}

				if (diff_grp != NONE)
				{
					entry.diffuse_vk = resolve_bitmap_group_vk_texture(diff_grp, diff_sub, true, true);
					if (entry.is_plasma_shield)
					{
						bitmap_group const *dgrp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, diff_grp);
						if (dgrp && dgrp->bitmaps.count > 0)
						{
							long si = (diff_sub >= 0 && diff_sub < dgrp->bitmaps.count) ? diff_sub : 0;
							bitmap_data const *dbm = TAG_BLOCK_GET_ELEMENT(&dgrp->bitmaps, si, bitmap_data);
							auto bmit = dbm ? g_bitmap_map.find(dbm) : g_bitmap_map.end();
							if (bmit != g_bitmap_map.end() && bmit->second && bmit->second->is_3d_atlas)
							{
								entry.shield_atlas_slice_w = bmit->second->atlas_slice_w;
								entry.shield_atlas_depth = bmit->second->atlas_depth;
								entry.shield_atlas_cols = bmit->second->atlas_cols;
								entry.shield_atlas_rows = bmit->second->atlas_rows;
							}
						}
					}
				}
				if (bump_grp != NONE) entry.bump_vk = resolve_bitmap_group_vk_texture(bump_grp, bump_sub, true, true);
				if (det0_grp != NONE) entry.detail0_vk = resolve_bitmap_group_vk_texture(det0_grp, det0_sub, true, true);
				if (det1_grp != NONE) entry.detail1_vk = resolve_bitmap_group_vk_texture(det1_grp, det1_sub, true, true);
				if (cc_grp != NONE) entry.cc_mask_vk = resolve_bitmap_group_vk_texture(cc_grp, cc_sub, true, true);
				if (illum_grp != NONE) entry.illum_vk = resolve_bitmap_group_vk_texture(illum_grp, illum_sub, true, true);
			}
			g_shader_mat_cache[shader_index] = entry;
			mat = &g_shader_mat_cache[shader_index];
		}
	}

	bool add_hint = mat ? mat->is_additive : false;
	bool add_one_one = mat ? mat->is_add_one_one : false;
	bool alpha_blend_hint = mat ? mat->is_alpha_blend : false;
	bool premult_hint = mat ? mat->is_premult_alpha : false;
	bool mul_hint = mat ? mat->is_multiplicative : false;
	bool trans_only = mat ? mat->is_transparent_only : false;
	bool is_ovl = mat ? mat->is_overlay : false;
	bool at_hint = mat ? mat->is_alpha_test : false;
	bool water = mat ? mat->is_water : false;

	out_flags = 0;
	if (mat)
	{
		if (mat->diffuse_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_DIFFUSE;
		if (mat->bump_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_BUMP;
		if (mat->detail0_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_DETAIL0;
		if (mat->has_detail_blend && mat->detail0_vk >= VK_TEX_USER_FIRST && mat->detail1_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_DETAIL_BLEND;
		if (mat->has_change_color && mat->cc_mask_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_CHANGE_COLOR;
		if (mat->illum_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_ILLUM;
		if (mat->has_spec_mask_in_alpha) out_flags |= VK_WFLAG_SPEC_MASK_IN_ALPHA;
		if (mat->has_env_map) out_flags |= VK_WFLAG_HAS_ENV_MAP;
		if (mat->is_high_env_reflect) out_flags |= VK_WFLAG_HIGH_ENV_REFLECT;
		if (mat->envmap_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_HAS_CUBE_MAP;
		if (mat->alpha_test_in_bump && mat->bump_vk >= VK_TEX_USER_FIRST) out_flags |= VK_WFLAG_ALPHA_TEST_IN_BUMP;
	}

	bool two_sided = mat ? mat->is_two_sided : false;
	if (is_sky)
	{
		out_flags |= VK_WFLAG_IS_SKY;
		if (add_hint)
		{
			out_pipe_mode = VK_WORLD_SKY_ADD;
			out_flags |= VK_WFLAG_IS_ADDITIVE;
			if (add_one_one) out_flags |= VK_WFLAG_ADD_ONE_ONE;
		}
		else if (premult_hint)
		{
			out_pipe_mode = VK_WORLD_SKY_PREMULT;
			out_flags |= VK_WFLAG_PREMULT_ALPHA;
		}
		else if (alpha_blend_hint || geometry_part_type_is_transparent(part_type))
		{
			out_pipe_mode = VK_WORLD_SKY;
		}
		else
		{
			out_pipe_mode = VK_WORLD_SKY_OPAQUE;
		}
	}
	else if (is_ovl)
	{
		out_pipe_mode = two_sided ? VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA;
		out_flags |= VK_WFLAG_IS_EMBLEM_OVERLAY | VK_WFLAG_UNLIT;
	}
	else if (geometry_part_type_is_transparent(part_type) || water || trans_only)
	{
		if (add_hint)
		{
			out_pipe_mode = two_sided ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ADD;
			out_flags |= VK_WFLAG_IS_ADDITIVE;
			if (add_one_one) out_flags |= VK_WFLAG_ADD_ONE_ONE;
		}
		else if (mul_hint)
		{
			out_pipe_mode = VK_WORLD_TRANSPARENT_MUL;
		}
		else if (premult_hint)
		{
			out_pipe_mode = two_sided ? VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED : VK_WORLD_TRANSPARENT_PREMULT;
			out_flags |= VK_WFLAG_PREMULT_ALPHA;
		}
		else
		{
			out_pipe_mode = two_sided ? VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA;
		}
		if (trans_only && !(mat && mat->is_transparent_lit))
		{
			out_flags |= VK_WFLAG_UNLIT;
		}
	}
	else if (at_hint)
	{
		out_pipe_mode = VK_WORLD_ALPHA_TEST;
		out_flags |= VK_WFLAG_ALPHA_TEST;
	}
	else
	{
		out_pipe_mode = two_sided ? VK_WORLD_OPAQUE_TWOSIDED : VK_WORLD_OPAQUE;
	}

	return mat;
}

static void transform_point_skinning_matrix(s_model_skinning_matrix const *m, real_point3d const *in, real_point3d *out)
{
	float x = in->x, y = in->y, z = in->z;
	out->x = m->x.i * x + m->x.j * y + m->x.k * z + m->x.l;
	out->y = m->y.i * x + m->y.j * y + m->y.k * z + m->y.l;
	out->z = m->z.i * x + m->z.j * y + m->z.k * z + m->z.l;
}

static void transform_normal_skinning_matrix(s_model_skinning_matrix const *m, real_vector3d const *in, real_vector3d *out)
{
	float x = in->i, y = in->j, z = in->k;
	out->i = m->x.i * x + m->x.j * y + m->x.k * z;
	out->j = m->y.i * x + m->y.j * y + m->y.k * z;
	out->k = m->z.i * x + m->z.j * y + m->z.k * z;
}

static void normalize_vec3(real_vector3d &v, float fx, float fy, float fz)
{
	float len = sqrtf(v.i * v.i + v.j * v.j + v.k * v.k);
	if (len > 0.0001f) { v.i /= len; v.j /= len; v.k /= len; }
	else { v.i = fx; v.j = fy; v.k = fz; }
}

static bool unpack_geometry_section_vertices(
	geometry_section const *sec,
	geometry_section_info const *sinfo,
	geometry_compression_info const *comp,
	real_matrix4x3 const *world_xform,
	s_model_skinning const *skinning,
	long rigid_node_index,
	long region_index,
	rasterizer_vertex_buffer const *bucket_incident_vb,
	long bucket_incident_vert_offset,
	rasterizer_vertex_buffer const *bucket_color_vb,
	long bucket_color_vert_offset,
	float const probe_rgb[3],
	float const probe_dir[3],
	bool &out_has_vtx_light,
	bool &out_has_incident_dir,
	std::vector<vk_world_vertex> &out_verts,
	uint64_t skin_interp_key = 0,
	bool cam_local_interp = false,
	bool force_mcc_bounds_decomp = false,
	long interp_object_index = NONE)
{
	out_verts.clear();
	out_has_vtx_light = false;
	out_has_incident_dir = false;
	if (!sec || sec->vertex_buffers.count <= 0 || !sec->vertex_buffers.address) return false;

	rasterizer_vertex_buffer const *vbs = (rasterizer_vertex_buffer const *)sec->vertex_buffers.address;
	long vb_count = sec->vertex_buffers.count;

	rasterizer_vertex_buffer const *vb0 = &vbs[0];
	if (!vb0->base_address || vb0->stride == 0 || !oh2_safe_vb_vertex_count((long)vb0->count)) return false;

	rasterizer_vertex_buffer const *vb1 = (vb_count > 1 && vbs[1].base_address && vbs[1].stride > 0 && vbs[1].count > 0) ? &vbs[1] : NULL;
	rasterizer_vertex_buffer const *vb2 = (vb_count > 2 && vbs[2].base_address && vbs[2].stride > 0 && vbs[2].count > 0) ? &vbs[2] : NULL;
	rasterizer_vertex_buffer const *vb3 = NULL;
	rasterizer_vertex_buffer const *vb_inc_sec = NULL;
	rasterizer_vertex_buffer const *vb_col_sec = NULL;

	for (long bi = 3; bi < vb_count; bi++)
	{
		if (!vbs[bi].base_address || vbs[bi].stride == 0 || vbs[bi].count == 0) continue;
		short vt = vbs[bi].type;
		if (!vb3 && (vt == _rasterizer_vertex_declaration_secondary_texcoord || vt == _rasterizer_vertex_declaration_secondary_texcoord_compressed))
		{
			vb3 = &vbs[bi];
		}
		else if (!vb_inc_sec && vt == _rasterizer_vertex_declaration_incident_radiosity_compressed)
		{
			vb_inc_sec = &vbs[bi];
		}
		else if (!vb_col_sec && (vt == _rasterizer_vertex_declaration_color || vt == _rasterizer_vertex_declaration_color_compressed))
		{
			vb_col_sec = &vbs[bi];
		}
	}
	if (!vb3 && vb_count > 3 && vbs[3].base_address && vbs[3].count > 0)
	{
		short vt3 = vbs[3].type;
		if (vt3 != _rasterizer_vertex_declaration_pca_weights &&
			vt3 != _rasterizer_vertex_declaration_pca_weights_compressed &&
			(vbs[3].stride == 8 ||
			 (vbs[3].stride == 4 &&
			  vt3 != _rasterizer_vertex_declaration_incident_radiosity_compressed &&
			  vt3 != _rasterizer_vertex_declaration_color &&
			  vt3 != _rasterizer_vertex_declaration_color_compressed)))
		{
			vb3 = &vbs[3];
		}
	}
	if (!vb_inc_sec && vb_count > 4 && vbs[4].base_address && (vbs[4].stride == 12 || vbs[4].stride == 4) && vbs[4].count > 0 &&
		vbs[4].type != _rasterizer_vertex_declaration_pca_weights &&
		vbs[4].type != _rasterizer_vertex_declaration_pca_weights_compressed &&
		&vbs[4] != vb3 && &vbs[4] != vb_col_sec)
	{
		vb_inc_sec = &vbs[4];
	}

	rasterizer_vertex_buffer const *inc_vb = (bucket_incident_vb && bucket_incident_vb->base_address && (bucket_incident_vb->stride == 12 || bucket_incident_vb->stride == 4)) ? bucket_incident_vb : vb_inc_sec;
	long inc_off = (inc_vb == bucket_incident_vb && inc_vb != NULL) ? (bucket_incident_vert_offset * (long)inc_vb->stride) : (inc_vb ? inc_vb->default_vertex_offset_bytes : 0);
	rasterizer_vertex_buffer const *col_vb = (bucket_color_vb && bucket_color_vb->base_address && (bucket_color_vb->stride == 4 || bucket_color_vb->stride == 3)) ? bucket_color_vb : vb_col_sec;
	bool has_bcolor = (col_vb != NULL && col_vb->base_address && (col_vb->stride == 4 || col_vb->stride == 3));
	long col_off = (col_vb == bucket_color_vb && has_bcolor) ? (bucket_color_vert_offset * (long)col_vb->stride) : (has_bcolor ? col_vb->default_vertex_offset_bytes : 0);

	uint32_t vcount = (uint32_t)vb0->count;
	out_verts.resize(vcount);

	s_model_skinning_matrix const *rigid_mat = NULL;
	s_model_skinning_matrix const *region_mats = NULL;
	s_model_skinning_matrix const *base_mats = skinning ? skinning->matrices : NULL;
	long region_mat_count = 0;
	if (skinning)
	{
		if (region_index >= 0 && region_index < skinning->region_count)
		{
			region_mats = model_skinning_get_region_matrices(skinning, region_index, &region_mat_count);
			if (region_mats && region_mat_count > 0 && skin_interp_key != 0)
			{
				region_mats = maybe_interpolate_skinning_mats(skin_interp_key, region_mats, region_mat_count, NULL, &g_skin_blend_scratch, cam_local_interp, interp_object_index);
			}
			if (region_mat_count == 1 && region_mats) rigid_mat = region_mats;
		}
		if (!region_mats && skinning->base_node_matrix_count > 0 && skin_interp_key != 0)
		{
			base_mats = maybe_interpolate_skinning_mats(skin_interp_key ^ 0xB500ULL, skinning->matrices, skinning->base_node_matrix_count, NULL, &g_base_skin_blend_scratch, cam_local_interp, interp_object_index);
		}
		if (!rigid_mat && rigid_node_index >= 0 && rigid_node_index < skinning->base_node_matrix_count)
		{
			rigid_mat = model_skinning_get_node_matrix(skinning, rigid_node_index, NULL);
			if (rigid_mat && skin_interp_key != 0)
			{
				uint64_t rkey = skin_interp_key ^ 0x5A00ULL ^ (uint64_t)(rigid_node_index & 0xFF);
				rigid_mat = maybe_interpolate_skinning_mats(rkey, rigid_mat, 1, &g_rigid_blend_scratch, NULL, cam_local_interp, interp_object_index);
			}
		}
		if (!rigid_mat && skinning->base_node_matrix_count > 0)
		{
			rigid_mat = &skinning->matrices[0];
			if (rigid_mat && skin_interp_key != 0)
			{
				uint64_t rkey = skin_interp_key ^ 0x5A00ULL;
				rigid_mat = maybe_interpolate_skinning_mats(rkey, rigid_mat, 1, &g_rigid_blend_scratch, NULL, cam_local_interp, interp_object_index);
			}
		}
	}

	uint8_t const *p0 = (uint8_t const *)vb0->base_address + vb0->default_vertex_offset_bytes;
	uint8_t const *p1 = vb1 ? ((uint8_t const *)vb1->base_address + vb1->default_vertex_offset_bytes) : NULL;
	uint8_t const *p2 = vb2 ? ((uint8_t const *)vb2->base_address + vb2->default_vertex_offset_bytes) : NULL;
	uint8_t const *p3 = vb3 ? ((uint8_t const *)vb3->base_address + vb3->default_vertex_offset_bytes) : NULL;
	uint8_t const *p_inc = inc_vb ? ((uint8_t const *)inc_vb->base_address + inc_off) : NULL;
	uint8_t const *p_col = has_bcolor ? ((uint8_t const *)col_vb->base_address + col_off) : NULL;

	unsigned long cflags = sinfo ? sinfo->geometry_compression_flags : 0;
	bool has_pos_bounds = comp && (
		(comp->position_bounds.x1 > comp->position_bounds.x0) ||
		(comp->position_bounds.y1 > comp->position_bounds.y0) ||
		(comp->position_bounds.z1 > comp->position_bounds.z0));
	bool has_uv0_bounds = comp && (
		(comp->texcoord_bounds.x1 > comp->texcoord_bounds.x0) ||
		(comp->texcoord_bounds.y1 > comp->texcoord_bounds.y0));
	bool decomp_pos = TEST_BIT(cflags, _geometry_compression_position_bit) && has_pos_bounds;
	bool decomp_uv0 = TEST_BIT(cflags, _geometry_compression_texcoord_bit) && has_uv0_bounds;
	/* port: MCC mode sections clear geometry_compression_flags while keeping normalized [-1,+1] floats */
	bool mcc_decomp_pos = mcc_content_is_map_open() && has_pos_bounds && (decomp_pos || force_mcc_bounds_decomp);
	bool mcc_decomp_uv0 = mcc_content_is_map_open() && has_uv0_bounds && (decomp_uv0 || force_mcc_bounds_decomp);

	if (p_inc) out_has_incident_dir = true;
	else if (probe_dir) out_has_incident_dir = true;
	if (p_col || probe_rgb) out_has_vtx_light = true;

	/* Parse vb0 position & skinning attribute layout from Halo 2's authoritative vertex declaration table.
	 * Xbox compressed 2/3/4-node skinned declarations have stride >= 12 while storing normalized_short3 positions. */
	int pos_off = -1;
	bool pos_is_short3 = (vb0->stride < 12);
	int ni_off = -1, ni_count = 0;
	int nw_off = -1, nw_count = 0;
	if (vb0->type > _rasterizer_vertex_declaration_none && vb0->type < NUMBER_OF_RASTERIZER_VERTEX_DECLARATIONS)
	{
		rasterizer_vertex_declaration const *decl = rasterizer_vertex_get_declaration(vb0->type);
		if (decl)
		{
			int cursor = 0;
			for (int mi = 0; mi < MAXIMUM_REGISTER_MAPPINGS_PER_VERTEX_DECLARATION; mi++)
			{
				rasterizer_vertex_register_mapping const &m = decl->register_mappings[mi];
				if (m.attribute == _rasterizer_vertex_attribute_terminator) break;
				if (m.attribute == _rasterizer_vertex_attribute_skip_bytes)
				{
					cursor += (int)m.format;
					continue;
				}
				int elem_sz = 0;
				int byte_cnt = 0;
				switch (m.format)
				{
				case _vertex_element_type_float1: elem_sz = 4; break;
				case _vertex_element_type_float2: elem_sz = 8; break;
				case _vertex_element_type_float3: elem_sz = 12; break;
				case _vertex_element_type_float4: elem_sz = 16; break;
				case _vertex_element_type_byte1: elem_sz = 1; byte_cnt = 1; break;
				case _vertex_element_type_byte2: elem_sz = 2; byte_cnt = 2; break;
				case _vertex_element_type_byte3: elem_sz = 3; byte_cnt = 3; break;
				case _vertex_element_type_byte4: elem_sz = 4; byte_cnt = 4; break;
				case _vertex_element_type_short1:
				case _vertex_element_type_normalized_short1: elem_sz = 2; break;
				case _vertex_element_type_short2:
				case _vertex_element_type_normalized_short2: elem_sz = 4; break;
				case _vertex_element_type_short3:
				case _vertex_element_type_normalized_short3: elem_sz = 6; break;
				case _vertex_element_type_short4:
				case _vertex_element_type_normalized_short4: elem_sz = 8; break;
				case _vertex_element_type_normalized_packed3:
				case _vertex_element_type_color: elem_sz = 4; break;
				default: elem_sz = 0; break;
				}
				if (m.attribute == _rasterizer_vertex_attribute_position && pos_off < 0)
				{
					pos_off = cursor;
					pos_is_short3 = (m.format == _vertex_element_type_normalized_short3 || m.format == _vertex_element_type_short3);
				}
				else if (m.attribute == _rasterizer_vertex_attribute_node_indices && ni_off < 0)
				{
					ni_off = cursor;
					ni_count = byte_cnt;
				}
				else if (m.attribute == _rasterizer_vertex_attribute_node_weights && nw_off < 0)
				{
					nw_off = cursor;
					nw_count = byte_cnt;
				}
				cursor += elem_sz;
			}
		}
	}
	if (pos_off < 0)
	{
		pos_off = 0;
		pos_is_short3 = (vb0->stride < 12);
	}
	nw_off = mcc_resolve_node_weights_offset(mcc_content_is_map_open(), (int)vb0->type, (int)vb0->stride, ni_off, nw_off);

	for (uint32_t i = 0; i < vcount; i++)
	{
		vk_world_vertex &v = out_verts[i];
		v.px = v.py = v.pz = 0.0f;
		v.nx = 0.0f; v.ny = 0.0f; v.nz = 1.0f;
		v.tx = 1.0f; v.ty = 0.0f; v.tz = 0.0f;
		v.bx = 0.0f; v.by = 1.0f; v.bz = 0.0f;
		v.u0 = v.v0 = 0.0f;
		v.u1 = v.v1 = 0.0f;
		v.lx = 0.0f; v.ly = 0.0f; v.lz = 0.0f;
		v.r = v.g = v.b = v.a = 1.0f;

		uint8_t const *vp0 = p0 + (size_t)i * vb0->stride;
		real_point3d pos = { 0.0f, 0.0f, 0.0f };
		real_vector3d nrm = { 0.0f, 0.0f, 1.0f };
		real_vector3d bin = { 0.0f, 1.0f, 0.0f };
		real_vector3d tan = { 1.0f, 0.0f, 0.0f };

		/* Normal, Binormal, Tangent decode (Halo 2 vertex decl stores normal +0, binormal +12/+4, tangent +24/+8) */
		if (p2 && i < vb2->count)
		{
			uint8_t const *vp2 = p2 + (size_t)i * vb2->stride;
			if (vb2->stride >= 36)
			{
				memcpy(&nrm.i, vp2 + 0, 4);  memcpy(&nrm.j, vp2 + 4, 4);  memcpy(&nrm.k, vp2 + 8, 4);
				memcpy(&bin.i, vp2 + 12, 4); memcpy(&bin.j, vp2 + 16, 4); memcpy(&bin.k, vp2 + 20, 4);
				memcpy(&tan.i, vp2 + 24, 4); memcpy(&tan.j, vp2 + 28, 4); memcpy(&tan.k, vp2 + 32, 4);
			}
			else if (vb2->stride >= 12)
			{
				unsigned long pk0 = 0, pk1 = 0, pk2 = 0;
				memcpy(&pk0, vp2 + 0, 4);
				memcpy(&pk1, vp2 + 4, 4);
				memcpy(&pk2, vp2 + 8, 4);
				uncompress_int32_to_real_vector3d(pk0, &nrm);
				uncompress_int32_to_real_vector3d(pk1, &bin);
				uncompress_int32_to_real_vector3d(pk2, &tan);
			}
		}

		/* Position decode from declaration layout */
		if (pos_is_short3)
		{
			if ((uint32_t)(pos_off + 6) <= (uint32_t)vb0->stride)
			{
				short sx = 0, sy = 0, sz = 0;
				memcpy(&sx, vp0 + pos_off + 0, 2);
				memcpy(&sy, vp0 + pos_off + 2, 2);
				memcpy(&sz, vp0 + pos_off + 4, 2);
				float nx = (float)sx / 32767.0f;
				float ny = (float)sy / 32767.0f;
				float nz = (float)sz / 32767.0f;
				if (decomp_pos || has_pos_bounds)
				{
					pos.x = comp->position_bounds.x0 + (nx * 0.5f + 0.5f) * (comp->position_bounds.x1 - comp->position_bounds.x0);
					pos.y = comp->position_bounds.y0 + (ny * 0.5f + 0.5f) * (comp->position_bounds.y1 - comp->position_bounds.y0);
					pos.z = comp->position_bounds.z0 + (nz * 0.5f + 0.5f) * (comp->position_bounds.z1 - comp->position_bounds.z0);
				}
				else
				{
					pos.x = nx; pos.y = ny; pos.z = nz;
				}
			}
		}
		else if ((uint32_t)(pos_off + 12) <= (uint32_t)vb0->stride)
		{
			memcpy(&pos.x, vp0 + pos_off + 0, 4);
			memcpy(&pos.y, vp0 + pos_off + 4, 4);
			memcpy(&pos.z, vp0 + pos_off + 8, 4);
			if (mcc_decomp_pos)
			{
				mcc_decompress_float3_position(
					pos.x, pos.y, pos.z,
					comp->position_bounds.x0, comp->position_bounds.x1,
					comp->position_bounds.y0, comp->position_bounds.y1,
					comp->position_bounds.z0, comp->position_bounds.z1,
					&pos.x, &pos.y, &pos.z);
			}
		}

		/* Declaration-driven bone skinning (handling Halo 2's 255 sentinel final weight) */
		if (skinning)
		{
			if (ni_count == 1 && ni_off >= 0 && (uint32_t)(ni_off + 1) <= (uint32_t)vb0->stride)
			{
				byte ni = vp0[ni_off];
				s_model_skinning_matrix const *sm = (region_mats && ni < region_mat_count) ? &region_mats[ni]
					: ((base_mats && ni < skinning->base_node_matrix_count) ? &base_mats[ni] : rigid_mat);
				if (sm)
				{
					real_point3d tp;
					real_vector3d tn, tt, tb;
					transform_point_skinning_matrix(sm, &pos, &tp);
					transform_normal_skinning_matrix(sm, &nrm, &tn);
					transform_normal_skinning_matrix(sm, &tan, &tt);
					transform_normal_skinning_matrix(sm, &bin, &tb);
					pos = tp; nrm = tn; tan = tt; bin = tb;
				}
			}
			else if (ni_count >= 2 && ni_off >= 0 && (uint32_t)(ni_off + ni_count) <= (uint32_t)vb0->stride)
			{
				float bw[4] = {};
				if (nw_off >= 0 && nw_count >= 2 && (uint32_t)(nw_off + nw_count) <= (uint32_t)vb0->stride)
				{
					float prev_sum = 0.0f;
					for (int k = 0; k < ni_count - 1; k++)
					{
						bw[k] = (float)vp0[nw_off + k] / 255.0f;
						prev_sum += bw[k];
					}
					bw[ni_count - 1] = (prev_sum < 1.0f) ? (1.0f - prev_sum) : 0.0f;
				}
				else
				{
					bw[0] = 1.0f;
				}
				float wsum = 0.0f;
				real_point3d bpos = { 0.0f, 0.0f, 0.0f };
				real_vector3d bnrm = { 0.0f, 0.0f, 0.0f };
				real_vector3d btan = { 0.0f, 0.0f, 0.0f };
				real_vector3d bbin = { 0.0f, 0.0f, 0.0f };
				for (int k = 0; k < ni_count; k++)
				{
					float w = bw[k];
					if (w <= 0.0001f) continue;
					byte ni = vp0[ni_off + k];
					s_model_skinning_matrix const *sm = (region_mats && ni < region_mat_count) ? &region_mats[ni]
						: ((base_mats && ni < skinning->base_node_matrix_count) ? &base_mats[ni] : rigid_mat);
					if (!sm) continue;
					real_point3d tp;
					real_vector3d tn, tt, tb;
					transform_point_skinning_matrix(sm, &pos, &tp);
					transform_normal_skinning_matrix(sm, &nrm, &tn);
					transform_normal_skinning_matrix(sm, &tan, &tt);
					transform_normal_skinning_matrix(sm, &bin, &tb);
					bpos.x += tp.x * w; bpos.y += tp.y * w; bpos.z += tp.z * w;
					bnrm.i += tn.i * w; bnrm.j += tn.j * w; bnrm.k += tn.k * w;
					btan.i += tt.i * w; btan.j += tt.j * w; btan.k += tt.k * w;
					bbin.i += tb.i * w; bbin.j += tb.j * w; bbin.k += tb.k * w;
					wsum += w;
				}
				if (wsum > 0.001f)
				{
					float inv = 1.0f / wsum;
					pos.x = bpos.x * inv; pos.y = bpos.y * inv; pos.z = bpos.z * inv;
					nrm.i = bnrm.i * inv; nrm.j = bnrm.j * inv; nrm.k = bnrm.k * inv;
					tan.i = btan.i * inv; tan.j = btan.j * inv; tan.k = btan.k * inv;
					bin.i = bbin.i * inv; bin.j = bbin.j * inv; bin.k = bbin.k * inv;
				}
				else if (rigid_mat)
				{
					real_point3d tp;
					real_vector3d tn, tt, tb;
					transform_point_skinning_matrix(rigid_mat, &pos, &tp);
					transform_normal_skinning_matrix(rigid_mat, &nrm, &tn);
					transform_normal_skinning_matrix(rigid_mat, &tan, &tt);
					transform_normal_skinning_matrix(rigid_mat, &bin, &tb);
					pos = tp; nrm = tn; tan = tt; bin = tb;
				}
			}
			else if (rigid_mat)
			{
				real_point3d tp;
				real_vector3d tn, tt, tb;
				transform_point_skinning_matrix(rigid_mat, &pos, &tp);
				transform_normal_skinning_matrix(rigid_mat, &nrm, &tn);
				transform_normal_skinning_matrix(rigid_mat, &tan, &tt);
				transform_normal_skinning_matrix(rigid_mat, &bin, &tb);
				pos = tp; nrm = tn; tan = tt; bin = tb;
			}
		}

		if (world_xform)
		{
			real_point3d wp;
			real_vector3d wn, wt, wb;
			matrix4x3_transform_point(world_xform, &pos, &wp);
			matrix4x3_transform_vector(world_xform, &nrm, &wn);
			matrix4x3_transform_vector(world_xform, &tan, &wt);
			matrix4x3_transform_vector(world_xform, &bin, &wb);
			pos = wp; nrm = wn; tan = wt; bin = wb;
		}

		normalize_vec3(nrm, 0.0f, 0.0f, 1.0f);
		normalize_vec3(tan, 1.0f, 0.0f, 0.0f);
		normalize_vec3(bin, 0.0f, 1.0f, 0.0f);

		v.px = pos.x; v.py = pos.y; v.pz = pos.z;
		v.nx = nrm.i; v.ny = nrm.j; v.nz = nrm.k;
		v.tx = tan.i; v.ty = tan.j; v.tz = tan.k;
		v.bx = bin.i; v.by = bin.j; v.bz = bin.k;

		/* UV0 decode (stride >= 8 is already uncompressed float2; compression bounds only apply to int16 stride == 4) */
		if (p1 && i < vb1->count)
		{
			uint8_t const *vp1 = p1 + (size_t)i * vb1->stride;
			if (vb1->stride >= 8)
			{
				memcpy(&v.u0, vp1 + 0, 4);
				memcpy(&v.v0, vp1 + 4, 4);
				if (mcc_decomp_uv0)
				{
					mcc_decompress_float2_uv(
						v.u0, v.v0,
						comp->texcoord_bounds.x0, comp->texcoord_bounds.x1,
						comp->texcoord_bounds.y0, comp->texcoord_bounds.y1,
						&v.u0, &v.v0);
				}
			}
			else if (vb1->stride >= 4)
			{
				short su = 0, sv = 0;
				memcpy(&su, vp1 + 0, 2);
				memcpy(&sv, vp1 + 2, 2);
				float nu = (float)su / 32767.0f;
				float nv = (float)sv / 32767.0f;
				if (decomp_uv0 || has_uv0_bounds)
				{
					v.u0 = comp->texcoord_bounds.x0 + (nu * 0.5f + 0.5f) * (comp->texcoord_bounds.x1 - comp->texcoord_bounds.x0);
					v.v0 = comp->texcoord_bounds.y0 + (nv * 0.5f + 0.5f) * (comp->texcoord_bounds.y1 - comp->texcoord_bounds.y0);
				}
				else
				{
					v.u0 = nu * 0.5f + 0.5f;
					v.v0 = nv * 0.5f + 0.5f;
				}
			}
		}

		/* UV1 lightmap decode (stride >= 8 is already uncompressed float2; compression bounds only apply to int16 stride == 4) */
		if (p3 && i < vb3->count)
		{
			uint8_t const *vp3 = p3 + (size_t)i * vb3->stride;
			if (vb3->stride >= 8)
			{
				memcpy(&v.u1, vp3 + 0, 4);
				memcpy(&v.v1, vp3 + 4, 4);
			}
			else if (vb3->stride >= 4)
			{
				short su = 0, sv = 0;
				memcpy(&su, vp3 + 0, 2);
				memcpy(&sv, vp3 + 2, 2);
				v.u1 = uncompress_int16_to_real(su);
				v.v1 = uncompress_int16_to_real(sv);
			}
		}

		/* Incident radiosity direction */
		if (p_inc)
		{
			uint8_t const *vi_ptr = p_inc + (size_t)i * inc_vb->stride;
			real_vector3d ld = { 0.0f, 0.0f, 1.0f };
			if (inc_vb->stride == 12)
			{
				memcpy(&ld.i, vi_ptr + 0, 4);
				memcpy(&ld.j, vi_ptr + 4, 4);
				memcpy(&ld.k, vi_ptr + 8, 4);
			}
			else
			{
				unsigned long pk = 0;
				memcpy(&pk, vi_ptr, 4);
				uncompress_int32_to_real_vector3d(pk, &ld);
			}
			if (world_xform && inc_vb == bucket_incident_vb)
			{
				real_vector3d wld;
				matrix4x3_transform_vector(world_xform, &ld, &wld);
				ld = wld;
			}
			v.lx = ld.i; v.ly = ld.j; v.lz = ld.k;
		}
		else if (probe_dir)
		{
			v.lx = probe_dir[0]; v.ly = probe_dir[1]; v.lz = probe_dir[2];
		}

		/* Per-vertex lightmap color or SH light probe */
		if (p_col)
		{
			uint8_t const *vc_ptr = p_col + (size_t)i * col_vb->stride;
			if (col_vb->stride == 4)
			{
				v.b = (float)vc_ptr[0] / 255.0f;
				v.g = (float)vc_ptr[1] / 255.0f;
				v.r = (float)vc_ptr[2] / 255.0f;
			}
			else
			{
				v.r = (float)vc_ptr[0] / 255.0f;
				v.g = (float)vc_ptr[1] / 255.0f;
				v.b = (float)vc_ptr[2] / 255.0f;
			}
		}
		else if (probe_rgb)
		{
			v.r = probe_rgb[0];
			v.g = probe_rgb[1];
			v.b = probe_rgb[2];
		}
	}

	return true;
}

static void expand_part_indices(
	word const *all_indices,
	long total_index_count,
	word strip_start,
	word strip_length,
	bool is_strip,
	uint32_t vert_count,
	std::vector<uint32_t> &out_indices)
{
	out_indices.clear();
	if (!all_indices || strip_length < 3) return;
	if ((long)strip_start + (long)strip_length > total_index_count) return;

	word const *src = all_indices + strip_start;
	if (is_strip)
	{
		out_indices.reserve((size_t)(strip_length - 2) * 3);
		for (uint32_t k = 0; k + 2 < strip_length; k++)
		{
			uint32_t a = src[k];
			uint32_t b = src[(k & 1u) ? (k + 2) : (k + 1)];
			uint32_t c = src[(k & 1u) ? (k + 1) : (k + 2)];
			if (a == b || b == c || a == c) continue;
			if (a >= vert_count || b >= vert_count || c >= vert_count) continue;
			out_indices.push_back(a);
			out_indices.push_back(b);
			out_indices.push_back(c);
		}
	}
	else
	{
		out_indices.reserve(strip_length);
		for (uint32_t k = 0; k + 2 < strip_length; k += 3)
		{
			uint32_t a = src[k];
			uint32_t b = src[k + 1];
			uint32_t c = src[k + 2];
			if (a >= vert_count || b >= vert_count || c >= vert_count) continue;
			out_indices.push_back(a);
			out_indices.push_back(b);
			out_indices.push_back(c);
		}
	}
}

static void get_lightmap_bucket_vbs(
	structure_lightmap_group const *lm_group,
	long ref_index,
	bool is_instance,
	long section_index,
	rasterizer_vertex_buffer const **out_inc_vb,
	long *out_inc_voff,
	rasterizer_vertex_buffer const **out_col_vb,
	long *out_col_voff)
{
	*out_inc_vb = NULL; *out_inc_voff = 0;
	*out_col_vb = NULL; *out_col_voff = 0;
	if (!lm_group || ref_index < 0) return;

	tag_block const *refs = is_instance ? &lm_group->instance_bucket_references : &lm_group->scenery_object_bucket_references;
	if (!refs->address || ref_index >= refs->count) return;
	structure_lightmap_bucket_reference const *bref = TAG_BLOCK_GET_ELEMENT(refs, ref_index, structure_lightmap_bucket_reference);
	if (!bref || !bref->section_offsets.address || bref->section_offsets.count <= 0) return;
	long off_idx = is_instance ? 0 : section_index;
	if (off_idx < 0 || off_idx >= bref->section_offsets.count) return;
	word voff = *TAG_BLOCK_GET_ELEMENT(&bref->section_offsets, off_idx, word);

	if (!lm_group->geometry_buckets.address || bref->bucket_index >= lm_group->geometry_buckets.count) return;
	structure_lightmap_geometry_bucket *bucket = TAG_BLOCK_GET_ELEMENT(&lm_group->geometry_buckets, bref->bucket_index, structure_lightmap_geometry_bucket);
	if (!bucket || bucket->block_info.geometry_block_offset == NONE || bucket->block_info.geometry_block_size <= 0) return;
	if (!geometry_cache_block_load(&bucket->block_info) || bucket->bucket_data.count <= 0 || !bucket->bucket_data.address) return;
	structure_lightmap_geometry_bucket_data const *bdata = TAG_BLOCK_GET_ELEMENT(&bucket->bucket_data, 0, structure_lightmap_geometry_bucket_data);
	if (!bdata || !bdata->vertex_buffers.address) return;

	if (TEST_BIT(bucket->flags, _structure_lightmap_geometry_bucket_incident_direction_bit) && bdata->vertex_buffers.count > k_lightmap_vb_incident_radiosity)
	{
		rasterizer_vertex_buffer const *vb = TAG_BLOCK_GET_ELEMENT(&bdata->vertex_buffers, k_lightmap_vb_incident_radiosity, rasterizer_vertex_buffer);
		if (vb && vb->base_address && (vb->stride == 12 || vb->stride == 4))
		{
			*out_inc_vb = vb;
			*out_inc_voff = (long)voff;
		}
	}
	if (TEST_BIT(bucket->flags, _structure_lightmap_geometry_bucket_color_bit) && bdata->vertex_buffers.count > k_lightmap_vb_color)
	{
		rasterizer_vertex_buffer const *vb = TAG_BLOCK_GET_ELEMENT(&bdata->vertex_buffers, k_lightmap_vb_color, rasterizer_vertex_buffer);
		if (vb && vb->base_address && (vb->stride == 4 || vb->stride == 3))
		{
			*out_col_vb = vb;
			*out_col_voff = (long)voff;
		}
	}
}

static bool eval_nearest_light_probe(
	structure_lightmap_group const *lm_group,
	real_point3d const &pos,
	float out_rgb[3],
	float out_dir[3])
{
	if (!lm_group || lm_group->lighting_environments.count <= 0 || !lm_group->lighting_environments.address) return false;
	long best = 0;
	float best_d2 = 1e30f;
	for (long i = 0; i < lm_group->lighting_environments.count; i++)
	{
		structure_lightmap_lighting_environment const *env =
			TAG_BLOCK_GET_ELEMENT(&lm_group->lighting_environments, i, structure_lightmap_lighting_environment);
		if (!env) continue;
		float dx = env->sample_point.x - pos.x;
		float dy = env->sample_point.y - pos.y;
		float dz = env->sample_point.z - pos.z;
		float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < best_d2) { best_d2 = d2; best = i; }
	}
	structure_lightmap_lighting_environment const *e =
		TAG_BLOCK_GET_ELEMENT(&lm_group->lighting_environments, best, structure_lightmap_lighting_environment);
	if (!e) return false;
	/* Convert Halo 2 pre-scaled SH DC coefficient to Lambertian diffuse using
	 * Y_0^0 = 1/sqrt(4*pi) = 0.282095f (not pi*Y_0^0 = 0.886227f).
	 */
	/* Full L0 (DC) + L1 (directional X/Y/Z RGB) Spherical Harmonics light probe evaluation */
	float r = e->red_coefficients[0] * 0.282095f;
	float g = e->green_coefficients[0] * 0.282095f;
	float b = e->blue_coefficients[0] * 0.282095f;
	if (!is_finite_float(r) || r < 0.0f) r = 0.0f;
	if (!is_finite_float(g) || g < 0.0f) g = 0.0f;
	if (!is_finite_float(b) || b < 0.0f) b = 0.0f;

	/* Derive dominant directional irradiance from L1 SH bands when present */
	float l1_r_y = e->red_coefficients[1], l1_r_z = e->red_coefficients[2], l1_r_x = e->red_coefficients[3];
	float l1_g_y = e->green_coefficients[1], l1_g_z = e->green_coefficients[2], l1_g_x = e->green_coefficients[3];
	float l1_b_y = e->blue_coefficients[1], l1_b_z = e->blue_coefficients[2], l1_b_x = e->blue_coefficients[3];
	float sh_dx = 0.299f * l1_r_x + 0.587f * l1_g_x + 0.114f * l1_b_x;
	float sh_dy = 0.299f * l1_r_y + 0.587f * l1_g_y + 0.114f * l1_b_y;
	float sh_dz = 0.299f * l1_r_z + 0.587f * l1_g_z + 0.114f * l1_b_z;
	float sh_dlen = sqrtf(sh_dx * sh_dx + sh_dy * sh_dy + sh_dz * sh_dz);
	float l1_boost = (is_finite_float(sh_dlen) && sh_dlen > 0.01f) ? (sh_dlen * 0.488603f * 0.5f) : 0.0f;
	r += l1_boost; g += l1_boost; b += l1_boost;

	float ir = is_finite_float(e->incoming_light_intensity.x) ? e->incoming_light_intensity.x * 0.30f : 0.0f;
	float ig = is_finite_float(e->incoming_light_intensity.y) ? e->incoming_light_intensity.y * 0.30f : 0.0f;
	float ib = is_finite_float(e->incoming_light_intensity.z) ? e->incoming_light_intensity.z * 0.30f : 0.0f;
	if (ir > r) r = ir;
	if (ig > g) g = ig;
	if (ib > b) b = ib;

	if (is_finite_float(e->color_tint.red) && e->color_tint.red > 0.01f) r *= e->color_tint.red;
	if (is_finite_float(e->color_tint.green) && e->color_tint.green > 0.01f) g *= e->color_tint.green;
	if (is_finite_float(e->color_tint.blue) && e->color_tint.blue > 0.01f) b *= e->color_tint.blue;

	auto compress_probe = [](float v) -> float {
		if (!is_finite_float(v) || v < 0.20f) return 0.20f;
		if (v > 0.75f) v = 0.75f + (v - 0.75f) / (1.0f + (v - 0.75f) * 1.5f);
		return std::min<float>(0.95f, v);
	};
	r = compress_probe(r);
	g = compress_probe(g);
	b = compress_probe(b);

	out_rgb[0] = r; out_rgb[1] = g; out_rgb[2] = b;
	if (is_finite_float(sh_dlen) && sh_dlen > 0.02f)
	{
		out_dir[0] = sh_dx / sh_dlen;
		out_dir[1] = sh_dy / sh_dlen;
		out_dir[2] = sh_dz / sh_dlen;
	}
	else
	{
		out_dir[0] = e->mean_incoming_light_direction.i;
		out_dir[1] = e->mean_incoming_light_direction.j;
		out_dir[2] = e->mean_incoming_light_direction.k;
	}
	return true;
}

static void evaluate_hologram_shader_animation(
	long shader_index,
	float t_sec,
	s_cached_shader_mat const *mat,
	float out_rgb[3],
	float &out_alpha_c1,
	float out_uv0[4],
	float out_uv1[4],
	float out_uv2[4])
{
	out_rgb[0] = mat->holo_pc2_rgb[0];
	out_rgb[1] = mat->holo_pc2_rgb[1];
	out_rgb[2] = mat->holo_pc2_rgb[2];
	out_alpha_c1 = mat->holo_pc3_a;
	float *uvs[3] = { out_uv0, out_uv1, out_uv2 };
	for (int s = 0; s < 3; s++)
	{
		uvs[s][0] = mat->holo_uv_scale[s][0];
		uvs[s][1] = mat->holo_uv_scale[s][1];
		uvs[s][2] = 0.0f;
		uvs[s][3] = 0.0f;
	}
	if (shader_index == NONE) return;
	s_shader_definition const *sh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index);
	if (!sh || sh->postprocess_definition.count <= 0 || !sh->postprocess_definition.address) return;
	s_shader_postprocess_definition_new const *pp =
		TAG_BLOCK_GET_ELEMENT(&sh->postprocess_definition, 0, s_shader_postprocess_definition_new);
	if (!pp || pp->parameters.count <= 0 || !pp->parameters.address ||
		pp->overlays.count <= 0 || !pp->overlays.address ||
		pp->overlay_references.count <= 0 || !pp->overlay_references.address)
		return;

	auto eval_ov = [&](s_shader_postprocess_overlay_new const *ov, float &out_val) -> bool
	{
		if (!ov) return false;
		float period = (is_finite_float(ov->time_period) && ov->time_period > 0.0001f) ? ov->time_period : 1.0f;
		float input = fmodf(t_sec / period, 1.0f);
		if (input < 0.0f) input += 1.0f;
		float v = ov->function.evaluate_and_map_to_output_range(input, 0.0f);
		if (!is_finite_float(v)) return false;
		out_val = v;
		return true;
	};

	/* Param 0: Stage 2 color curve (C0.rgb) */
	if (pp->parameters.count > 0)
	{
		s_shader_postprocess_animated_parameter const *ap = pp->get_parameter(0);
		if (ap && ap->overlay_references.count > 0 && (long)ap->overlay_references.start_index < pp->overlay_references.count)
		{
			s_shader_postprocess_overlay_reference const *or0 = pp->get_overlay_reference(ap->overlay_references.start_index);
			if (or0 && or0->overlay_index >= 0 && or0->overlay_index < pp->overlays.count)
			{
				s_shader_postprocess_overlay_new const *ov = pp->get_overlay(or0->overlay_index);
				float period = (ov && is_finite_float(ov->time_period) && ov->time_period > 0.0001f) ? ov->time_period : 1.0f;
				float input = fmodf(t_sec / period, 1.0f);
				if (input < 0.0f) input += 1.0f;
				real_rgb_color c = {};
				ov->function.evaluate_color(input, &c);
				if (is_finite_float(c.red) && is_finite_float(c.green) && is_finite_float(c.blue) &&
					(c.red + c.green + c.blue) > 0.05f)
				{
					out_rgb[0] = std::min<float>(1.0f, std::max<float>(0.0f, c.red));
					out_rgb[1] = std::min<float>(1.0f, std::max<float>(0.0f, c.green));
					out_rgb[2] = std::min<float>(1.0f, std::max<float>(0.0f, c.blue));
				}
			}
		}
	}

	/* Param 1: Stage 2 opacity pulse (C1.a) */
	if (pp->parameters.count > 1)
	{
		s_shader_postprocess_animated_parameter const *ap = pp->get_parameter(1);
		if (ap && ap->overlay_references.count > 0 && (long)ap->overlay_references.start_index < pp->overlay_references.count)
		{
			s_shader_postprocess_overlay_reference const *or1 = pp->get_overlay_reference(ap->overlay_references.start_index);
			if (or1 && or1->overlay_index >= 0 && or1->overlay_index < pp->overlays.count)
			{
				float a_val = out_alpha_c1;
				if (eval_ov(pp->get_overlay(or1->overlay_index), a_val))
				{
					out_alpha_c1 = std::min<float>(0.85f, std::max<float>(0.15f, a_val));
				}
			}
		}
	}

	/* Map animated_parameters -> bitmap slots 0..2 via animated_parameter_references */
	long slot_to_param[3] = { -1, -1, -1 };
	if (pp->animated_parameter_references.count > 0 && pp->animated_parameter_references.address)
	{
		for (long ri = 0; ri < pp->animated_parameter_references.count; ri++)
		{
			s_shader_postprocess_animated_parameter_reference const *apr = pp->get_parameter_reference(ri);
			if (!apr) continue;
			unsigned long raw = 0;
			memcpy(&raw, apr, sizeof(raw));
			if ((raw & 0x00FFFF00u) == 0u && apr->bitmap.transform_index < 3 && apr->bitmap.parameter_index < pp->parameters.count)
			{
				slot_to_param[apr->bitmap.transform_index] = (long)apr->bitmap.parameter_index;
			}
		}
	}
	if (slot_to_param[0] < 0 && pp->parameters.count > 2) slot_to_param[0] = 2;
	if (slot_to_param[1] < 0 && pp->parameters.count > 4) slot_to_param[1] = 4;
	if (slot_to_param[2] < 0 && pp->parameters.count > 3) slot_to_param[2] = 3;

	for (int s = 0; s < 3; s++)
	{
		long pidx = slot_to_param[s];
		if (pidx < 0 || pidx >= pp->parameters.count) continue;
		s_shader_postprocess_animated_parameter const *ap = pp->get_parameter(pidx);
		if (!ap || ap->overlay_references.count == 0) continue;
		for (long oi = 0; oi < (long)ap->overlay_references.count; oi++)
		{
			long rpos = (long)ap->overlay_references.start_index + oi;
			if (rpos < 0 || rpos >= pp->overlay_references.count) break;
			s_shader_postprocess_overlay_reference const *or_p = pp->get_overlay_reference(rpos);
			if (!or_p || or_p->overlay_index < 0 || or_p->overlay_index >= pp->overlays.count) continue;
			float v = 0.0f;
			if (!eval_ov(pp->get_overlay(or_p->overlay_index), v)) continue;
			switch (or_p->type)
			{
			case _shader_animation_type_bitmap_scale_x:
				if (fabsf(v) >= 0.5f && fabsf(v) <= 32.0f) uvs[s][0] = fabsf(v);
				break;
			case _shader_animation_type_bitmap_scale_y:
				if (fabsf(v) >= 0.5f && fabsf(v) <= 32.0f) uvs[s][1] = fabsf(v);
				break;
			case _shader_animation_type_bitmap_translation_x:
				uvs[s][2] = fmodf(v, 1.0f);
				break;
			case _shader_animation_type_bitmap_translation_y:
				uvs[s][3] = fmodf(v, 1.0f);
				break;
			default:
				break;
			}
		}
	}
}

static void submit_geometry_section_parts(
	geometry_section const *gsec,
	tag_block const *materials,
	vk_world_draw_params const &base_params,
	bool is_sky,
	bool is_object_strip_default,
	int lightmap_vk_tex,
	bool has_vtx_light,
	bool has_incident_dir,
	byte alpha_byte,
	bool to_ui_pass = false,
	shader_extern_info const *extern_info = NULL,
	bool is_active_camo = false,
	long effect_shader_index = NONE,
	bool check_breakable_surface = false,
	long breakable_instance_index = NONE,
	bool is_hologram_sec = false)
{
	if (!gsec || !materials || gsec->parts.count <= 0 || !gsec->parts.address || !gsec->indices.address) return;
	if (g_world_vert_scratch.empty()) return;

	word const *indices = (word const *)gsec->indices.address;
	long total_idx = gsec->indices.count;
	uint32_t vcount = (uint32_t)g_world_vert_scratch.size();
	float alpha = (float)alpha_byte / 255.0f;
	int32_t shared_base_v = -1;
	bool uploaded_shared = false;

	for (long pi = 0; pi < gsec->parts.count; pi++)
	{
		geometry_part const *part = TAG_BLOCK_GET_ELEMENT(&gsec->parts, pi, geometry_part);
		if (!part || !geometry_part_type_is_renderable(part->type) || geometry_part_type_is_shadow_only(part->type))
			continue;

		long shader_index = NONE;
		if (effect_shader_index != NONE)
		{
			shader_index = effect_shader_index;
		}
		else if (part->material_index >= 0 && part->material_index < materials->count && materials->address)
		{
			geometry_material const *gm = TAG_BLOCK_GET_ELEMENT(materials, part->material_index, geometry_material);
			if (gm)
			{
				if (check_breakable_surface)
				{
					long bsi = ((byte)gm->breakable_surface_index == UNSIGNED_CHAR_MAX) ? NONE : (long)(byte)gm->breakable_surface_index;
					if (bsi != NONE && !breakable_surface_extant(breakable_instance_index, bsi))
					{
						continue;
					}
				}
				shader_index = gm->shader.index;
			}
		}

		int pipe_mode = VK_WORLD_OPAQUE;
		uint32_t flags = 0;
		s_cached_shader_mat const *mat = resolve_shader_material(shader_index, part->type, is_sky, pipe_mode, flags);
		if (mat && mat->skip_render) continue;

		/* Suppress inactive emblem overlay parts in Campaign (preserving MP Spartan emblems) */
		if (mat && mat->is_overlay && effect_shader_index == NONE)
		{
			if (extern_info && extern_info->context_interface)
			{
				real emb_active = extern_info->context_interface(extern_info->context, _string_id_emblem_active);
				if (!is_finite_float(emb_active) || emb_active <= 0.01f) continue;
			}
			else if (global_scenario && global_scenario->type == _scenario_type_solo)
			{
				continue;
			}
		}

		/* Evaluate zeroed animated transparent shaders (e.g. disabled gravity lifts) via object function interface.
		 * Never skip plasma_shield / overshield shaders: they carry empty/zero pixel constants and drive intensity from object shield state. */
		float dyn_ctrl_val = 1.0f;
		if (mat && mat->is_transparent_only && mat->has_zero_pixel_constants && !mat->is_plasma_shield)
		{
			float max_val = 0.0f;
			if (extern_info && extern_info->context_interface)
			{
				for (size_t ui = 0; ui < mat->overlay_inputs.size(); ui++)
				{
					float v = extern_info->context_interface(extern_info->context, mat->overlay_inputs[ui]);
					if (is_finite_float(v) && v > max_val) max_val = v;
				}
			}
			if (max_val <= 0.001f) continue;
			dyn_ctrl_val = max_val > 1.0f ? 1.0f : max_val;
		}

		bool is_strip = is_object_strip_default && !TEST_BIT(part->flags, k_geometry_part_no_strips_bit);
		expand_part_indices(indices, total_idx, part->indices_start_index, part->indices_length, is_strip, vcount, g_world_idx_scratch);
		if (g_world_idx_scratch.size() < 3) continue;

		vk_world_draw_params dp = base_params;
		dp.tex_diffuse = (mat && mat->diffuse_vk >= VK_TEX_USER_FIRST) ? mat->diffuse_vk : 0;
		dp.tex_lightmap = (!is_sky && lightmap_vk_tex >= VK_TEX_USER_FIRST) ? lightmap_vk_tex : 0;
		dp.tex_bump = (mat && mat->bump_vk >= VK_TEX_USER_FIRST) ? mat->bump_vk : 0;
		dp.tex_detail0 = (mat && mat->detail0_vk >= VK_TEX_USER_FIRST) ? mat->detail0_vk : 0;
		dp.tex_detail1 = (mat && mat->has_change_color && mat->cc_mask_vk >= VK_TEX_USER_FIRST)
			? mat->cc_mask_vk
			: ((mat && mat->detail1_vk >= VK_TEX_USER_FIRST) ? mat->detail1_vk : 0);
		dp.tex_illum = (mat && mat->illum_vk >= VK_TEX_USER_FIRST) ? mat->illum_vk : 0;
		dp.tex_envmap = (mat && mat->envmap_vk >= VK_TEX_USER_FIRST) ? mat->envmap_vk : 0;
		dp.pipeline_mode = pipe_mode;
		dp.flags = flags;
		dp.env_tint_para = 0;
		dp.env_fresnel_packed = 0;
		dp.sampler_addr_packed = 0;
		if (mat && mat->has_addr_states)
		{
			uint32_t packed = 0x80000000u;
			for (int ai = 0; ai < 6; ai++)
			{
				uint32_t nibble = ((uint32_t)(mat->slot_addr_u[ai] & 3u)) | (((uint32_t)(mat->slot_addr_v[ai] & 3u)) << 2);
				packed |= (nibble << (ai * 4));
			}
			dp.sampler_addr_packed = packed;
		}
		dp.change_colors_packed[0] = 0x00FFFFFFu;
		dp.change_colors_packed[1] = 0x00FFFFFFu;
		dp.change_colors_packed[2] = 0x00000000u;
		if (mat && mat->has_change_color)
		{
			if (extern_info && extern_info->change_color_count > 0)
			{
				for (int ci = 0; ci < 3; ci++)
				{
					dp.change_colors_packed[ci] = (ci < (int)extern_info->change_color_count)
						? (extern_info->change_colors[ci] & 0x00FFFFFFu)
						: 0x00000000u;
				}
			}
			else
			{
				dp.change_colors_packed[0] = 0x00566A4Au;
				dp.change_colors_packed[1] = 0x004E5C45u;
				dp.change_colors_packed[2] = 0x00808080u;
			}
			if (mat->change_color_channels == 1)
			{
				dp.extra_flags |= VK_WEXTRA_ONE_CHANGE_COLOR;
			}
			else if (mat->change_color_channels == 2)
			{
				dp.extra_flags |= VK_WEXTRA_TWO_CHANGE_COLOR;
			}
		}
		bool emblem_flip_u = false;
		if (mat && mat->is_overlay)
		{
			if (extern_info && extern_info->change_color_count >= 4)
			{
				dp.change_colors_packed[0] = extern_info->change_colors[2] & 0x00FFFFFFu;
				dp.change_colors_packed[1] = extern_info->change_colors[3] & 0x00FFFFFFu;
			}
			else if (extern_info && extern_info->change_color_count >= 2)
			{
				dp.change_colors_packed[0] = extern_info->change_colors[0] & 0x00FFFFFFu;
				dp.change_colors_packed[1] = extern_info->change_colors[1] & 0x00FFFFFFu;
			}
			if (extern_info && extern_info->context_interface)
			{
				real toggle_fg = extern_info->context_interface(extern_info->context, _string_id_emblem_toggle_foreground);
				if (is_finite_float(toggle_fg) && toggle_fg <= 0.5f)
				{
					dp.flags |= VK_WFLAG_EMBLEM_ALT_OFF;
				}
				real flip_fg = extern_info->context_interface(extern_info->context, _string_id_emblem_foreground_map_scale_x);
				if (is_finite_float(flip_fg) && flip_fg < 0.0f)
				{
					emblem_flip_u = true;
				}
				real fg_idx_r = extern_info->context_interface(extern_info->context, _string_id_emblem_foreground_index);
				if (is_finite_float(fg_idx_r) && shader_index != NONE)
				{
					s_shader_definition const *osh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index);
					if (osh && osh->postprocess_definition.count > 0 && osh->postprocess_definition.address)
					{
						s_shader_postprocess_definition_new const *opp =
							TAG_BLOCK_GET_ELEMENT(&osh->postprocess_definition, 0, s_shader_postprocess_definition_new);
						if (opp && opp->bitmaps.count > 0 && opp->bitmaps.address)
						{
							long fg_grp = opp->get_bitmap(0)->bitmap_group_index;
							if (fg_grp != NONE)
							{
								bitmap_group const *fbg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, fg_grp);
								if (fbg && fbg->bitmaps.count > 0)
								{
									long fi = (long)(fg_idx_r * 64.0f + 0.5f);
									if (fi < 0) fi = 0;
									if (fi >= fbg->bitmaps.count) fi = fbg->bitmaps.count - 1;
									int fg_vk = resolve_bitmap_group_vk_texture(fg_grp, fi, true, false);
									if (fg_vk >= VK_TEX_USER_FIRST)
									{
										dp.tex_diffuse = fg_vk;
									}
								}
							}
						}
					}
				}
			}
		}
		else if (mat && mat->has_env_map && (mat->env_strength > 0.01f || mat->envmap_vk >= VK_TEX_USER_FIRST))
		{
			auto to_u8 = [](float x) -> uint32_t {
				return (uint32_t)(std::min<float>(1.0f, std::max<float>(0.0f, x)) * 255.0f + 0.5f);
			};
			if (mat->env_tint[0] > 0.01f || mat->env_tint[1] > 0.01f || mat->env_tint[2] > 0.01f)
			{
				dp.change_colors_packed[2] = (to_u8(mat->env_tint[0]) << 16) | (to_u8(mat->env_tint[1]) << 8) | to_u8(mat->env_tint[2]);
			}
			if (mat->env_tint_para[0] > 0.01f || mat->env_tint_para[1] > 0.01f || mat->env_tint_para[2] > 0.01f)
			{
				dp.env_tint_para = (to_u8(mat->env_tint_para[0]) << 16) | (to_u8(mat->env_tint_para[1]) << 8) | to_u8(mat->env_tint_para[2]);
			}
			dp.env_fresnel_packed = to_u8(mat->env_perp_alpha) | (to_u8(mat->env_para_alpha) << 8) | (to_u8(mat->env_strength) << 16);
		}
		if (mat && mat->is_illum_3_channel && !mat->has_change_color && !mat->is_overlay)
		{
			auto to_u8_c = [](float x) -> uint32_t {
				return (uint32_t)(std::min<float>(1.0f, std::max<float>(0.0f, x)) * 255.0f + 0.5f);
			};
			dp.change_colors_packed[0] = (to_u8_c(mat->illum_ch1_rgb[0]) << 16) | (to_u8_c(mat->illum_ch1_rgb[1]) << 8) | to_u8_c(mat->illum_ch1_rgb[2]);
			dp.change_colors_packed[1] = (to_u8_c(mat->illum_ch2_rgb[0]) << 16) | (to_u8_c(mat->illum_ch2_rgb[1]) << 8) | to_u8_c(mat->illum_ch2_rgb[2]);
			dp.extra_flags |= VK_WEXTRA_ILLUM_3_CHANNEL;
		}
		if (mat && mat->is_transparent_only)
		{
			if (mat->has_zero_pixel_constants)
			{
				dp.tint[0] = dyn_ctrl_val;
				dp.tint[1] = dyn_ctrl_val;
				dp.tint[2] = dyn_ctrl_val;
				dp.tint[3] = dyn_ctrl_val * alpha * mat->vc_alpha_scale;
			}
			else
			{
				dp.tint[0] = mat->trans_tint[0];
				dp.tint[1] = mat->trans_tint[1];
				dp.tint[2] = mat->trans_tint[2];
				dp.tint[3] = mat->trans_tint[3] * alpha * mat->vc_alpha_scale;
			}
		}
		else
		{
			dp.tint[0] = dp.tint[1] = dp.tint[2] = 1.0f;
			dp.tint[3] = alpha * (mat ? mat->vc_alpha_scale : 1.0f);
		}
		if (mat)
		{
			memcpy(dp.base_uv_scale, mat->base_uv_scale, sizeof(dp.base_uv_scale));
			if (emblem_flip_u)
			{
				dp.base_uv_scale[0] = -fabsf(dp.base_uv_scale[0] != 0.0f ? dp.base_uv_scale[0] : 1.0f);
				dp.base_uv_scale[2] = 1.0f;
			}
			memcpy(dp.detail_scales, mat->detail_scales, sizeof(dp.detail_scales));
			memcpy(dp.bump_illum_scales, mat->bump_illum_scales, sizeof(dp.bump_illum_scales));
			memcpy(dp.spec_color_str, mat->spec_color_str, sizeof(dp.spec_color_str));
			if (mat->has_env_map && !mat->has_change_color && mat->env_strength > dp.spec_color_str[3])
			{
				dp.spec_color_str[3] = mat->env_strength;
			}
			memcpy(dp.emissive_color, mat->emissive_color, sizeof(dp.emissive_color));
			if (mat->diffuse_is_luma_only && (is_sky || mat->is_transparent_only || geometry_part_type_is_transparent(part->type)))
			{
				dp.flags |= VK_WFLAG_LUMA_ALPHA;
			}
			if (mat->detail0_is_luma_only && (is_sky || mat->is_transparent_only || geometry_part_type_is_transparent(part->type)))
			{
				dp.flags |= VK_WFLAG_DETAIL0_LUMA_ALPHA;
			}
			if (mat->is_multi_layer_trans && !mat->has_holo_base_fresnel && !mat->has_plasma_iso_pass && (is_sky || mat->is_transparent_only))
			{
				dp.flags |= VK_WFLAG_MULTI_LAYER_TRANS;
				dp.emissive_color[0] = mat->trans_tint2[0];
				dp.emissive_color[1] = mat->trans_tint2[1];
				dp.emissive_color[2] = mat->trans_tint2[2];
				/* In multiLayer mode, detail_scales[2..3] carries the t1 (uDetail0Tex) UV offset
				 * (there is no detail1 texture in multiLayer). Zero it before optional scroll. */
				dp.detail_scales[2] = 0.0f;
				dp.detail_scales[3] = 0.0f;
				if (mat->has_uv_scroll)
				{
					float scroll = fmodf((float)render_time_get() * 0.045f, 1.0f);
					bool has_mask_layer3 = ((dp.flags & VK_WFLAG_HAS_ILLUM) != 0u);
					bool base_is_unit = (fabsf(mat->base_uv_scale[0] - 1.0f) < 0.02f && fabsf(mat->base_uv_scale[1] - 1.0f) < 0.02f);
					bool det0_is_unit = (fabsf(mat->detail_scales[0] - 1.0f) < 0.02f && fabsf(mat->detail_scales[1] - 1.0f) < 0.02f);
					if (has_mask_layer3 || (!base_is_unit && !det0_is_unit))
					{
						/* 3-layer plasma_alpha (static mask in uIllumTex) or dual-tiled layers: scroll both layers */
						dp.base_uv_scale[2] += scroll;
						dp.base_uv_scale[3] += scroll * 0.35f;
						dp.detail_scales[2] = -scroll * 0.7f;
						dp.detail_scales[3] = -scroll * 0.35f * 0.7f;
					}
					else if (mat->det0_is_mask || (!base_is_unit && det0_is_unit))
					{
						/* Tiled scrolling base + static 1x1 mask in det0 (e.g. zanzibar_waves) */
						dp.base_uv_scale[2] += scroll;
						dp.base_uv_scale[3] += scroll * 0.35f;
					}
					else
					{
						/* Static 1x1 alpha mask / matte painting in base (e.g. sky_two_alpha_clouds), scrolling tile in det0 */
						dp.detail_scales[2] = scroll;
						dp.detail_scales[3] = scroll * 0.35f;
					}
				}
			}
		}
		else
		{
			dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
			dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
			dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
			dp.emissive_color[0] = dp.emissive_color[1] = dp.emissive_color[2] = 1.0f;
			dp.emissive_color[3] = 1.35f;
		}

		bool not_sky = !is_sky && pipe_mode != VK_WORLD_SKY && pipe_mode != VK_WORLD_SKY_PREMULT && pipe_mode != VK_WORLD_SKY_OPAQUE && pipe_mode != VK_WORLD_SKY_ADD;
		if (dp.tex_lightmap >= VK_TEX_USER_FIRST && not_sky) dp.flags |= VK_WFLAG_HAS_LIGHTMAP_2D;
		if (has_vtx_light && not_sky) dp.flags |= VK_WFLAG_USE_VERTEX_LIGHT;
		if (has_incident_dir && not_sky) dp.flags |= VK_WFLAG_HAS_INCIDENT_DIR;
		if (is_active_camo && not_sky)
		{
			dp.pipeline_mode = VK_WORLD_TRANSPARENT_ALPHA;
			dp.flags |= VK_WFLAG_ACTIVE_CAMO;
			dp.tint[3] = std::max<float>(0.25f, std::min<float>(1.0f, alpha));
		}
		else if (mat && mat->is_plasma_shield && not_sky)
		{
			object_datum const *sobj = (extern_info && extern_info->context != NONE) ? object_try_and_get(extern_info->context) : NULL;
			bool sobj_is_unit = (sobj != NULL && extern_info != NULL && extern_info->context != NONE) &&
				((FLAG(object_get_type(extern_info->context)) & _object_mask_unit) != 0);
			float shield_vit = sobj ? sobj->object.shield_vitality : (extern_info ? ((float)extern_info->effect_amount / 255.0f) : 0.5f);
			float shield_dmg = sobj ? sobj->object.current_shield_damage : 0.65f;
			if (!is_finite_float(shield_vit)) shield_vit = 0.5f;
			if (!is_finite_float(shield_dmg)) shield_dmg = 0.0f;
			if (sobj_is_unit && !mat->is_overshield && shield_dmg <= 0.001f && shield_vit <= 1.0f)
			{
				continue;
			}
			char const *sh_nm = (shader_index != NONE) ? tag_get_name(shader_index) : "";
			bool is_elite_sh = sh_nm && (str_contains_ci(sh_nm, "elite") || str_contains_ci(sh_nm, "dervish"));
			bool is_hunter_sh = sh_nm && str_contains_ci(sh_nm, "hunter");
			float outer_r = 1.0f, outer_g = 0.58f, outer_b = 0.06f;
			float inner_r = 1.0f, inner_g = 0.86f, inner_b = 0.22f;
			float core_r = 1.0f, core_g = 0.98f, core_b = 0.85f;
			float strength = 0.5f;
			if (!sobj_is_unit)
			{
				if (mat->is_overshield || (sh_nm && (str_contains_ci(sh_nm, "overshield") || str_contains_ci(sh_nm, "powerup"))))
				{
					/* Overshield pickup: translucent clearish outer crystal with glowing red-tinted inner core */
					strength = 0.30f;
					outer_r = 0.78f; outer_g = 0.88f; outer_b = 0.98f;
					inner_r = 1.00f; inner_g = 0.16f; inner_b = 0.10f;
					core_r  = 1.00f; core_g  = 0.48f; core_b  = 0.32f;
				}
				else
				{
					strength = 0.72f;
					if (mat->has_shield_pc)
					{
						outer_r = mat->shield_pc_rgb[0][0]; outer_g = mat->shield_pc_rgb[0][1]; outer_b = mat->shield_pc_rgb[0][2];
						inner_r = mat->shield_pc_rgb[1][0]; inner_g = mat->shield_pc_rgb[1][1]; inner_b = mat->shield_pc_rgb[1][2];
						core_r  = mat->shield_pc_rgb[2][0]; core_g  = mat->shield_pc_rgb[2][1]; core_b  = mat->shield_pc_rgb[2][2];
					}
				}
			}
			else if (mat->is_overshield || shield_vit > 1.0f)
			{
				strength = std::min<float>(0.85f, std::max<float>(0.30f, (shield_vit - 1.0f) * 0.85f + 0.35f)) * (base_params.is_first_person ? 0.42f : 1.0f);
				if (is_elite_sh)
				{
					outer_r = 0.14f; outer_g = 0.56f; outer_b = 1.0f;
					inner_r = 0.48f; inner_g = 0.88f; inner_b = 1.0f;
					core_r = 0.88f; core_g = 0.97f; core_b = 1.0f;
				}
				else
				{
					outer_r = 1.0f; outer_g = 0.68f; outer_b = 0.12f;
					inner_r = 1.0f; inner_g = 0.90f; inner_b = 0.38f;
					core_r = 1.0f; core_g = 0.98f; core_b = 0.85f;
				}
			}
			else
			{
				strength = std::min<float>(1.0f, std::max<float>(0.24f, shield_dmg * 1.45f)) * (base_params.is_first_person ? 0.55f : 1.0f);
				float low_t = std::min<float>(1.0f, std::max<float>(0.0f, 1.0f - shield_vit));
				if (is_elite_sh)
				{
					outer_r = 0.10f + (0.42f - 0.10f) * low_t;
					outer_g = 0.45f + (0.60f - 0.45f) * low_t;
					outer_b = 1.0f;
					inner_r = 0.38f; inner_g = 0.84f; inner_b = 1.0f;
					core_r = 0.88f; core_g = 0.97f; core_b = 1.0f;
				}
				else if (is_hunter_sh)
				{
					outer_r = 1.0f; outer_g = 0.42f; outer_b = 0.06f;
					inner_r = 1.0f; inner_g = 0.78f; inner_b = 0.22f;
					core_r = 1.0f; core_g = 0.95f; core_b = 0.70f;
				}
				else
				{
					outer_r = 1.0f;
					outer_g = 0.58f + (0.28f - 0.58f) * low_t;
					outer_b = 0.06f + (0.04f - 0.06f) * low_t;
					inner_r = 1.0f; inner_g = 0.86f; inner_b = 0.22f;
					core_r = 1.0f; core_g = 0.98f; core_b = 0.85f;
				}
			}
			real_point3d obj_org = sobj ? sobj->object.bounding_sphere_center : render.camera.position;
			if (!is_finite_float(obj_org.x) || !is_finite_float(obj_org.y) || !is_finite_float(obj_org.z))
			{
				obj_org = render.camera.position;
			}
			float s0 = !sobj_is_unit ? 8.0f : (mat->is_overshield ? 7.5f : 15.0f);
			float s1 = !sobj_is_unit ? 5.5f : (mat->is_overshield ? 5.0f : 10.0f);
			float t_sh = (float)render_time_get();
			dp.pipeline_mode = mat->is_two_sided ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ADD;
			dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE | VK_WFLAG_PLASMA_SHIELD |
				((dp.tex_diffuse >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u);
			dp.casts_shadow = false;
			dp.tint[0] = outer_r; dp.tint[1] = outer_g; dp.tint[2] = outer_b; dp.tint[3] = strength * alpha;
			dp.emissive_color[0] = inner_r; dp.emissive_color[1] = inner_g; dp.emissive_color[2] = inner_b; dp.emissive_color[3] = !sobj_is_unit ? 0.65f : (mat->is_overshield ? 0.45f : 0.90f);
			dp.spec_color_str[0] = core_r; dp.spec_color_str[1] = core_g; dp.spec_color_str[2] = core_b; dp.spec_color_str[3] = mat->is_overshield ? 2.6f : 2.0f;
			dp.bump_illum_scales[0] = obj_org.x; dp.bump_illum_scales[1] = obj_org.y; dp.bump_illum_scales[2] = obj_org.z; dp.bump_illum_scales[3] = t_sh;
			dp.base_uv_scale[0] = s0; dp.base_uv_scale[1] = s1;
			dp.base_uv_scale[2] = (float)mat->shield_atlas_depth;
			dp.base_uv_scale[3] = (float)mat->shield_atlas_cols;
			dp.detail_scales[0] = (float)mat->shield_atlas_slice_w;
			dp.detail_scales[1] = (float)mat->shield_atlas_rows;
			dp.detail_scales[2] = shield_vit;
			dp.detail_scales[3] = base_params.is_first_person ? 1.0f : 0.0f;
			dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
		}

		/* Upload section vertices ONCE and share vertex_offset across all material parts */
		if (!uploaded_shared)
		{
			shared_base_v = vk_renderer_upload_3d_vertices(g_world_vert_scratch.data(), vcount);
			uploaded_shared = true;
			if (shared_base_v < 0) return;
		}
		auto submit_part = [&](vk_world_draw_params const &part_dp)
		{
			if (to_ui_pass)
			{
				vk_renderer_submit_ui_3d_indexed_part(&part_dp, shared_base_v, vcount,
					g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
			}
			else
			{
				vk_renderer_submit_3d_indexed_part(&part_dp, shared_base_v, vcount,
					g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
			}
		};

		if (mat && mat->alpha_test_in_illum && mat->illum_vk >= VK_TEX_USER_FIRST)
		{
			dp.extra_flags |= VK_WEXTRA_ALPHA_TEST_IN_ILLUM;
			dp.flags &= ~VK_WFLAG_ALPHA_TEST_IN_BUMP;
		}
		if (mat && mat->illum_green_mask)
		{
			dp.extra_flags |= VK_WEXTRA_ILLUM_GREEN_MASK;
			/* port: evaluate runtime color overlay on plasma_one_channel_illum (e.g. 01b doors_large red locked vs green open). */
			if (mat->has_overlays && shader_index != NONE && !mat->is_illum_3_channel)
			{
				s_shader_definition const *osh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index);
				s_shader_postprocess_definition_new const *opp = (osh && osh->postprocess_definition.count > 0 && osh->postprocess_definition.address)
					? TAG_BLOCK_GET_ELEMENT(&osh->postprocess_definition, 0, s_shader_postprocess_definition_new) : NULL;
				if (opp && opp->overlays.count > 0 && opp->overlays.address)
				{
					s_shader_postprocess_overlay_new const *ov0 = opp->get_overlay(0);
					if (ov0 && ov0->function.get_color_graph_type() != 0)
					{
						float in_val = 0.0f;
						if (extern_info && extern_info->context_interface && ov0->input_name != 0)
						{
							float ev = extern_info->context_interface(extern_info->context, ov0->input_name);
							if (is_finite_float(ev)) in_val = std::min<float>(1.0f, std::max<float>(0.0f, ev));
						}
						real_rgb_color oc = {};
						ov0->function.evaluate_color(in_val, &oc);
						if (is_finite_float(oc.red) && is_finite_float(oc.green) && is_finite_float(oc.blue) &&
							(oc.red + oc.green + oc.blue) > 0.02f)
						{
							dp.emissive_color[0] = std::min<float>(1.0f, std::max<float>(0.0f, oc.red));
							dp.emissive_color[1] = std::min<float>(1.0f, std::max<float>(0.0f, oc.green));
							dp.emissive_color[2] = std::min<float>(1.0f, std::max<float>(0.0f, oc.blue));
						}
					}
				}
			}
		}
		if (mat && mat->is_illum_3_channel && !mat->has_change_color && !mat->is_overlay)
		{
			dp.extra_flags |= VK_WEXTRA_ILLUM_3_CHANNEL;
		}
		dp.render_time = (float)render_time_get();

		if (mat && mat->is_fp_scope_lcd)
		{
			dp.pipeline_mode = VK_WORLD_OPAQUE;
			dp.extra_flags = VK_WEXTRA_FP_SCOPE_LCD;
			dp.flags = VK_WFLAG_UNLIT;
			dp.casts_shadow = false;
			submit_part(dp);
			continue;
		}

		if (mat && mat->is_sun_volume)
		{
			dp.pipeline_mode = not_sky ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_SKY_ADD;
			dp.extra_flags = VK_WEXTRA_SUN_VOLUME;
			dp.flags = (not_sky ? 0u : VK_WFLAG_IS_SKY) | VK_WFLAG_UNLIT | VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE |
				((mat->diffuse_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u) |
				((mat->detail0_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DETAIL0 : 0u) |
				(mat->diffuse_is_luma_only ? VK_WFLAG_LUMA_ALPHA : 0u) |
				(mat->detail0_is_luma_only ? VK_WFLAG_DETAIL0_LUMA_ALPHA : 0u);
			dp.tex_diffuse = mat->diffuse_vk;
			dp.tex_detail0 = mat->detail0_vk;
			dp.base_uv_scale[0] = mat->base_uv_scale[0];
			dp.base_uv_scale[1] = mat->base_uv_scale[1];
			dp.base_uv_scale[2] = mat->base_uv_scale[2];
			dp.base_uv_scale[3] = mat->base_uv_scale[3];
			dp.detail_scales[0] = mat->detail_scales[0];
			dp.detail_scales[1] = mat->detail_scales[1];
			dp.tint[0] = mat->sun_vol_tint[0];
			dp.tint[1] = mat->sun_vol_tint[1];
			dp.tint[2] = mat->sun_vol_tint[2];
			dp.tint[3] = mat->sun_vol_tint[3] * alpha * mat->vc_alpha_scale;
			dp.casts_shadow = false;
			submit_part(dp);
			continue;
		}

		/* port: Xbox hologram_simple screen-space animated overlay pass */
		if (mat && mat->is_hologram_overlay && not_sky)
		{
			float h_rgb[3], h_alpha_c1, h_uv0[4], h_uv1[4], h_uv2[4];
			evaluate_hologram_shader_animation(shader_index, (float)render_time_get(), mat, h_rgb, h_alpha_c1, h_uv0, h_uv1, h_uv2);
			float eff_scale = 1.0f;
			if (extern_info && extern_info->effect_amount > 0)
				eff_scale = (float)extern_info->effect_amount / 255.0f;
			else if (alpha > 0.01f && alpha < 0.99f)
				eff_scale = alpha;
			dp.pipeline_mode = mat->is_two_sided ? VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA;
			dp.extra_flags = VK_WEXTRA_HOLOGRAM_OVERLAY;
			dp.flags = VK_WFLAG_UNLIT |
				((mat->holo_t1_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u) |
				((mat->holo_t2_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DETAIL0 : 0u) |
				((mat->holo_t3_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DETAIL_BLEND : 0u);
			dp.tex_diffuse = mat->holo_t1_vk;
			dp.tex_detail0 = mat->holo_t2_vk;
			dp.tex_detail1 = mat->holo_t3_vk;
			memcpy(dp.base_uv_scale, h_uv0, sizeof(dp.base_uv_scale));
			memcpy(dp.detail_scales, h_uv1, sizeof(dp.detail_scales));
			dp.bump_illum_scales[0] = h_uv2[0];
			dp.bump_illum_scales[1] = h_uv2[1];
			dp.bump_illum_scales[2] = h_uv2[2];
			dp.bump_illum_scales[3] = h_uv2[3];
			dp.tint[0] = h_rgb[0];
			dp.tint[1] = h_rgb[1];
			dp.tint[2] = h_rgb[2];
			dp.tint[3] = h_alpha_c1 * eff_scale;
			dp.spec_color_str[0] = mat->holo_pc0_a;
			dp.spec_color_str[1] = mat->holo_pc1_a;
			uint32_t w_n = (uint32_t)VK_TEX_ADDR_WRAP | ((uint32_t)VK_TEX_ADDR_WRAP << 2);
			dp.sampler_addr_packed = 0x80000000u | (w_n << 0) | (w_n << 12) | (w_n << 16);
			dp.casts_shadow = false;
			submit_part(dp);
			continue;
		}

		/* port: opaque self-illumination-only shaders (illum_bloom_opaque, illum, illum_bloom_3_channel_opaque) */
		if (mat && mat->is_opaque_unlit_illum && not_sky)
		{
			dp.flags |= VK_WFLAG_UNLIT;
			dp.extra_flags |= VK_WEXTRA_OPAQUE_BLOOM_ALPHA;
			dp.emissive_color[3] = mat->opaque_bloom_scale > 0.01f ? mat->opaque_bloom_scale : 1.0f;
			if (!mat->is_illum_3_channel)
			{
				dp.tint[0] = mat->emissive_color[0];
				dp.tint[1] = mat->emissive_color[1];
				dp.tint[2] = mat->emissive_color[2];
			}
			else
			{
				auto to_u8_3c = [](float x) -> uint32_t {
					return (uint32_t)(std::min<float>(1.0f, std::max<float>(0.0f, x)) * 255.0f + 0.5f);
				};
				dp.extra_flags |= VK_WEXTRA_ILLUM_3_CHANNEL;
				dp.emissive_color[0] = mat->emissive_color[0];
				dp.emissive_color[1] = mat->emissive_color[1];
				dp.emissive_color[2] = mat->emissive_color[2];
				dp.change_colors_packed[0] = (to_u8_3c(mat->illum_ch1_rgb[0]) << 16) | (to_u8_3c(mat->illum_ch1_rgb[1]) << 8) | to_u8_3c(mat->illum_ch1_rgb[2]);
				dp.change_colors_packed[1] = (to_u8_3c(mat->illum_ch2_rgb[0]) << 16) | (to_u8_3c(mat->illum_ch2_rgb[1]) << 8) | to_u8_3c(mat->illum_ch2_rgb[2]);
			}
			if (dp.tex_diffuse < VK_TEX_USER_FIRST && mat->illum_vk >= VK_TEX_USER_FIRST)
			{
				dp.tex_diffuse = mat->illum_vk;
				dp.flags |= VK_WFLAG_HAS_DIFFUSE;
			}
		}

		/* port: base model draw for a hologram group runs in Pass 2 after clean background capture */
		if (is_hologram_sec && effect_shader_index == NONE && not_sky)
		{
			dp.extra_flags |= VK_WEXTRA_HOLOGRAM_BASE;
			dp.casts_shadow = false;
		}

		if (not_sky && !is_active_camo && mat && !mat->is_plasma_shield)
		{
			/* DX6 EMBM water refraction + dual-scrolling signed bumps + Fresnel LUT/cubemap/sky reflection */
			if (mat->is_water)
			{
				float embm_m[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
				oh2_water_compute_bump_matrix(render.camera.forward.i, render.camera.forward.j, 0.0f, embm_m);
				dp.pipeline_mode = mat->is_two_sided ? VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA;
				dp.extra_flags |= VK_WEXTRA_WATER_REFRACT;
				dp.flags &= ~(VK_WFLAG_UNLIT | VK_WFLAG_MULTI_LAYER_TRANS | VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE | VK_WFLAG_PREMULT_ALPHA);
				dp.tex_bump = mat->bump_vk;
				dp.tex_envmap = mat->envmap_vk;
				dp.tex_detail0 = mat->water_fresnel_vk;
				dp.tex_diffuse = (mat->water_2d_refl_vk >= VK_TEX_USER_FIRST) ? mat->water_2d_refl_vk : mat->water_2d_plane_vk;
				if (mat->bump_vk >= VK_TEX_USER_FIRST) dp.flags |= VK_WFLAG_HAS_BUMP;
				if (mat->envmap_vk >= VK_TEX_USER_FIRST) dp.flags |= VK_WFLAG_HAS_CUBE_MAP;
				dp.detail_scales[0] = embm_m[0];
				dp.detail_scales[1] = embm_m[1];
				dp.detail_scales[2] = 0.25f;
				dp.detail_scales[3] = 0.08f;
				dp.emissive_color[0] = 1.0f;
				dp.emissive_color[1] = 1.0f;
				dp.emissive_color[2] = 1.0f;
				dp.emissive_color[3] = 0.25f;
				dp.spec_color_str[0] = 1.0f;
				dp.spec_color_str[1] = 0.96f;
				dp.spec_color_str[2] = 0.88f;
				dp.spec_color_str[3] = 32.0f;
				uint32_t wbits = 0u;
				if (mat->water_2d_refl_vk >= VK_TEX_USER_FIRST) wbits |= 1u;
				else if (mat->water_2d_plane_vk >= VK_TEX_USER_FIRST) wbits |= 2u;
				if (mat->water_fresnel_vk >= VK_TEX_USER_FIRST) wbits |= 4u;
				dp.env_fresnel_packed = wbits;
				{
					uint32_t w_n = (uint32_t)VK_TEX_ADDR_WRAP | ((uint32_t)VK_TEX_ADDR_WRAP << 2);
					uint32_t c_n = (uint32_t)VK_TEX_ADDR_CLAMP | ((uint32_t)VK_TEX_ADDR_CLAMP << 2);
					dp.sampler_addr_packed = 0x80000000u | (w_n << 0) | (c_n << 4) | (w_n << 8) | (c_n << 12) | (w_n << 16) | (c_n << 20);
				}
				dp.casts_shadow = false;
			}
			/* Opaque/alpha-test self-illumination bloom mask into scene_image.a */
			if (dp.pipeline_mode == VK_WORLD_OPAQUE || dp.pipeline_mode == VK_WORLD_OPAQUE_TWOSIDED || dp.pipeline_mode == VK_WORLD_ALPHA_TEST)
			{
				dp.extra_flags |= VK_WEXTRA_OPAQUE_BLOOM_ALPHA;
			}
			if (mat->is_transparent_lit)
			{
				dp.casts_shadow = false;
			}

			/* Optional depth-only z_prepass (writes front surface depth before transparent layers) */
			if (mat->has_z_prepass && mat->is_transparent_only)
			{
				vk_world_draw_params dp_z = dp;
				dp_z.pipeline_mode = mat->is_two_sided ? VK_WORLD_Z_PREPASS_TWOSIDED : VK_WORLD_Z_PREPASS;
				dp_z.extra_flags = VK_WEXTRA_Z_PREPASS;
				dp_z.casts_shadow = false;
				submit_part(dp_z);
			}

			/* Base pass (optional premultiplied Fresnel hologram base or plasma_mask_offset Energy Sword) */
			if (mat->is_plasma_mask_offset)
			{
				float pmo_pow = mat->pmo_power;
				if (pmo_pow <= 0.01f)
				{
					pmo_pow = 1.0f;
					if (extern_info && extern_info->context_interface && extern_info->context != NONE)
					{
						float ton = extern_info->context_interface(extern_info->context, _string_id_turned_on);
						if (is_finite_float(ton))
						{
							if (ton > 0.001f)
							{
								pmo_pow = std::min<float>(1.0f, ton);
							}
							else
							{
								float max_ov = 0.0f;
								for (size_t ui = 0; ui < mat->overlay_inputs.size(); ui++)
								{
									float ov = extern_info->context_interface(extern_info->context, mat->overlay_inputs[ui]);
									if (is_finite_float(ov) && ov > max_ov) max_ov = ov;
								}
								if (max_ov > 0.001f) pmo_pow = std::min<float>(1.0f, max_ov);
								else if (!mat->overlay_inputs.empty()) pmo_pow = 0.0f;
							}
						}
					}
				}
				if (pmo_pow <= 0.001f) continue;
				float t_pmo = (float)render_time_get();
				dp.pipeline_mode = VK_WORLD_TRANSPARENT_ADD_TWOSIDED;
				dp.extra_flags = VK_WEXTRA_PLASMA_MASK_OFFSET;
				dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE |
					((mat->pmo_t0_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u) |
					((mat->pmo_t1_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DETAIL0 : 0u) |
					((mat->pmo_t2_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DETAIL_BLEND : 0u) |
					((mat->pmo_t3_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_ILLUM : 0u);
				dp.tex_diffuse = mat->pmo_t0_vk;
				dp.tex_detail0 = mat->pmo_t1_vk;
				dp.tex_detail1 = mat->pmo_t2_vk;
				dp.tex_illum = mat->pmo_t3_vk;
				dp.base_uv_scale[0] = mat->pmo_t0_uv[0];
				dp.base_uv_scale[1] = mat->pmo_t0_uv[1];
				dp.base_uv_scale[2] = mat->pmo_t0_uv[2] + fmodf(t_pmo * 0.42f, 1.0f);
				dp.base_uv_scale[3] = mat->pmo_t0_uv[3] + fmodf(t_pmo * 0.27f, 1.0f);
				dp.detail_scales[0] = mat->pmo_t1_uv[0];
				dp.detail_scales[1] = mat->pmo_t1_uv[1];
				dp.detail_scales[2] = mat->pmo_t1_uv[2] - fmodf(t_pmo * 0.31f, 1.0f);
				dp.detail_scales[3] = mat->pmo_t1_uv[3] + fmodf(t_pmo * 0.19f, 1.0f);
				dp.tint[0] = mat->pmo_arc_rgb[0];
				dp.tint[1] = mat->pmo_arc_rgb[1];
				dp.tint[2] = mat->pmo_arc_rgb[2];
				dp.tint[3] = alpha * pmo_pow;
				dp.emissive_color[0] = mat->pmo_base_rgb[0];
				dp.emissive_color[1] = mat->pmo_base_rgb[1];
				dp.emissive_color[2] = mat->pmo_base_rgb[2];
				dp.emissive_color[3] = 1.0f;
				dp.spec_color_str[0] = mat->pmo_noise1_scale;
				dp.spec_color_str[1] = mat->pmo_noise0_mix;
				dp.spec_color_str[2] = 0.0f;
				dp.spec_color_str[3] = 1.0f;
				uint32_t w_n = (uint32_t)VK_TEX_ADDR_WRAP | ((uint32_t)VK_TEX_ADDR_WRAP << 2);
				uint32_t c_n = (uint32_t)VK_TEX_ADDR_CLAMP | ((uint32_t)VK_TEX_ADDR_CLAMP << 2);
				dp.sampler_addr_packed = 0x80000000u | (w_n << 0) | (c_n << 4) | (w_n << 8) | (w_n << 12) | (c_n << 16) | (c_n << 20);
				dp.casts_shadow = false;
			}
			else if (mat->has_holo_base_fresnel)
			{
				dp.pipeline_mode = mat->is_two_sided ? VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED : VK_WORLD_TRANSPARENT_PREMULT;
				dp.extra_flags = VK_WEXTRA_HOLO_BASE_FRESNEL;
				dp.flags |= VK_WFLAG_UNLIT | VK_WFLAG_PREMULT_ALPHA;
				dp.flags &= ~(VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE | VK_WFLAG_MULTI_LAYER_TRANS);
				dp.tint[0] = mat->holo_perp_rgb[0];
				dp.tint[1] = mat->holo_perp_rgb[1];
				dp.tint[2] = mat->holo_perp_rgb[2];
				dp.tint[3] = alpha * mat->holo_base_alpha_scale;
				dp.emissive_color[0] = mat->holo_para_rgb[0];
				dp.emissive_color[1] = mat->holo_para_rgb[1];
				dp.emissive_color[2] = mat->holo_para_rgb[2];
				dp.spec_color_str[0] = mat->holo_perp_alpha;
				dp.spec_color_str[1] = mat->holo_para_alpha;
				dp.casts_shadow = false;
			}
			submit_part(dp);

			/* Secondary pass: NV2A 7-stage 2D iso-contour additive (plasma_alpha) */
			if (mat->has_plasma_iso_pass)
			{
				vk_world_draw_params dp_p = dp;
				dp_p.pipeline_mode = mat->is_two_sided ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ADD;
				dp_p.extra_flags = VK_WEXTRA_PLASMA_ISO_CONTOUR;
				dp_p.flags = VK_WFLAG_UNLIT | VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE |
					((mat->plasma_t1_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u) |
					((mat->plasma_t2_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DETAIL0 : 0u) |
					((mat->plasma_mask_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_ILLUM : 0u);
				dp_p.tex_diffuse = mat->plasma_t1_vk;
				dp_p.tex_detail0 = mat->plasma_t2_vk;
				dp_p.tex_illum = mat->plasma_mask_vk;
				memcpy(dp_p.base_uv_scale, mat->plasma_t1_uv, sizeof(dp_p.base_uv_scale));
				memcpy(dp_p.detail_scales, mat->plasma_t2_uv, sizeof(dp_p.detail_scales));
				dp_p.bump_illum_scales[2] = mat->plasma_mask_uv[0];
				dp_p.bump_illum_scales[3] = mat->plasma_mask_uv[1];
				float t_iso = (float)render_time_get();
				dp_p.base_uv_scale[3] += fmodf(t_iso * 0.3333f, 1.0f);
				dp_p.detail_scales[3] -= fmodf(t_iso * 0.1000f, 1.0f);
				dp_p.tint[0] = mat->plasma_pc5_rgb[0];
				dp_p.tint[1] = mat->plasma_pc5_rgb[1];
				dp_p.tint[2] = mat->plasma_pc5_rgb[2];
				dp_p.tint[3] = alpha;
				dp_p.emissive_color[0] = mat->plasma_pc6_rgb[0];
				dp_p.emissive_color[1] = mat->plasma_pc6_rgb[1];
				dp_p.emissive_color[2] = mat->plasma_pc6_rgb[2];
				dp_p.spec_color_str[0] = mat->plasma_pc8_rgb[0];
				dp_p.spec_color_str[1] = mat->plasma_pc8_rgb[1];
				dp_p.spec_color_str[2] = mat->plasma_pc8_rgb[2];
				dp_p.spec_color_str[3] = mat->plasma_pc7_a;
				dp_p.sampler_addr_packed = 0;
				dp_p.casts_shadow = false;
				submit_part(dp_p);
			}

			/* Secondary pass: NV2A 4-stage bumped cubemap additive (bumped_environment_additive) */
			if (mat->has_bumped_env_add_pass)
			{
				vk_world_draw_params dp_e = dp;
				dp_e.pipeline_mode = mat->is_two_sided ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ADD;
				dp_e.extra_flags = VK_WEXTRA_BUMPED_ENV_ADD;
				dp_e.flags = VK_WFLAG_UNLIT | VK_WFLAG_IS_ADDITIVE | VK_WFLAG_ADD_ONE_ONE |
					((mat->benv_env_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_CUBE_MAP : 0u) |
					((mat->benv_bump_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_BUMP : 0u);
				dp_e.tex_bump = mat->benv_bump_vk;
				dp_e.tex_envmap = mat->benv_env_vk;
				dp_e.bump_illum_scales[0] = mat->benv_bump_uv[0];
				dp_e.bump_illum_scales[1] = mat->benv_bump_uv[1];
				dp_e.tint[0] = mat->benv_perp_rgb[0];
				dp_e.tint[1] = mat->benv_perp_rgb[1];
				dp_e.tint[2] = mat->benv_perp_rgb[2];
				dp_e.tint[3] = alpha;
				dp_e.emissive_color[0] = mat->benv_para_rgb[0];
				dp_e.emissive_color[1] = mat->benv_para_rgb[1];
				dp_e.emissive_color[2] = mat->benv_para_rgb[2];
				dp_e.spec_color_str[0] = mat->benv_perp_alpha;
				dp_e.spec_color_str[1] = mat->benv_para_alpha;
				dp_e.sampler_addr_packed = 0;
				dp_e.casts_shadow = false;
				submit_part(dp_e);
			}

			/* Optional per-material Xbox bloom-alpha pass (Layer 17: _render_layer_selfibloomination) */
			if (mat->has_bloom_pass)
			{
				vk_world_draw_params dp_b = dp;
				dp_b.pipeline_mode = mat->is_two_sided ? VK_WORLD_BLOOM_ALPHA_TWOSIDED : VK_WORLD_BLOOM_ALPHA;
				uint32_t preserve_at_flags = dp.flags & (VK_WFLAG_ALPHA_TEST | VK_WFLAG_ALPHA_TEST_IN_BUMP);
				uint32_t preserve_at_extra = dp.extra_flags & (VK_WEXTRA_ALPHA_TEST_IN_ILLUM | VK_WEXTRA_ILLUM_GREEN_MASK | VK_WEXTRA_ILLUM_3_CHANNEL | VK_WEXTRA_PLASMA_MASK_OFFSET);
				dp_b.extra_flags = VK_WEXTRA_BLOOM_ALPHA | preserve_at_extra;
				if (mat->is_plasma_mask_offset)
				{
					dp_b.tex_illum = mat->pmo_t3_vk;
					dp_b.flags = VK_WFLAG_UNLIT | ((mat->pmo_t3_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_ILLUM : 0u);
				}
				else if (mat->illum_vk >= VK_TEX_USER_FIRST && !mat->alpha_test_in_illum && preserve_at_flags == 0u && (preserve_at_extra & VK_WEXTRA_ALPHA_TEST_IN_ILLUM) == 0u)
				{
					/* Opaque Layer 17 material: bloom strictly from self-illumination mask */
					dp_b.tex_diffuse = mat->illum_vk;
					dp_b.base_uv_scale[0] = mat->bump_illum_scales[2];
					dp_b.base_uv_scale[1] = mat->bump_illum_scales[3];
					dp_b.base_uv_scale[2] = 0.0f;
					dp_b.base_uv_scale[3] = 0.0f;
					dp_b.emissive_color[0] = mat->emissive_color[0];
					dp_b.emissive_color[1] = mat->emissive_color[1];
					dp_b.emissive_color[2] = mat->emissive_color[2];
					dp_b.flags = VK_WFLAG_UNLIT | preserve_at_flags | ((dp_b.tex_diffuse >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u);
				}
				else
				{
					/* Transparent/alpha-tested bloom shader: keep diffuse + alpha-test mask */
					dp_b.emissive_color[0] = mat->is_transparent_only ? mat->trans_tint[0] : mat->bloom_emissive_rgb[0];
					dp_b.emissive_color[1] = mat->is_transparent_only ? mat->trans_tint[1] : mat->bloom_emissive_rgb[1];
					dp_b.emissive_color[2] = mat->is_transparent_only ? mat->trans_tint[2] : mat->bloom_emissive_rgb[2];
					dp_b.flags = VK_WFLAG_UNLIT | preserve_at_flags | ((dp_b.tex_diffuse >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u);
				}
				dp_b.casts_shadow = false;
				submit_part(dp_b);
			}
		}
		else
		{
			submit_part(dp);
		}
	}
}

static void submit_visible_object_attachments_recurse(short collection_type, long object_index, unsigned long flags, int depth)
{
	if (object_index == NONE || depth >= 32) return;
	object_datum *object = object_try_and_get(object_index);
	if (!object) return;

	long prev_attach = g_active_attachment_object_index;
	g_active_attachment_object_index = object_index;
	record_object_origin_for_interp(object_index);
	widgets_submit(collection_type, object_index, flags);
	render_submit_lens_flares_and_light_volumes(collection_type, object_index);
	g_active_attachment_object_index = prev_attach;

	if (object->object.first_child_object_index != NONE)
	{
		submit_visible_object_attachments_recurse(collection_type, object->object.first_child_object_index, flags, depth + 1);
	}
	if (object->object.next_object_index != NONE)
	{
		submit_visible_object_attachments_recurse(collection_type, object->object.next_object_index, flags, depth + 1);
	}
}

static void submit_3d_scene(void)
{
	structure_bsp *sbsp = global_structure_bsp;
	if (!sbsp) return;

	vk_world_draw_params base = {};
	base.obj_light_index = -1;
	base.render_time = (float)render_time_get();
	if (!build_view_proj_matrix(base.view_proj, base.camera_pos)) return;

	/* Clear color & atmospheric fog */
	float clear_rgb[3] = { 0.02f, 0.03f, 0.06f };
	float cr = render.fog.clear_color.red;
	float cg = render.fog.clear_color.green;
	float cb = render.fog.clear_color.blue;
	if (cr > 0.0f || cg > 0.0f || cb > 0.0f)
	{
		clear_rgb[0] = cr;
		clear_rgb[1] = cg;
		clear_rgb[2] = cb;
	}
	vk_renderer_set_clear_color(clear_rgb[0], clear_rgb[1], clear_rgb[2]);

	real_vector3d cam_fwd = render.camera.forward;
	normalize_vec3(cam_fwd, 1.0f, 0.0f, 0.0f);
	base.camera_forward_planar_min[0] = cam_fwd.i;
	base.camera_forward_planar_min[1] = cam_fwd.j;
	base.camera_forward_planar_min[2] = cam_fwd.k;
	base.camera_forward_planar_min[3] = render.fog.planar_min_distance;

	base.fog_start = render.fog.atmospheric_min_distance;
	base.fog_color[0] = render.fog.atmospheric_color.red;
	base.fog_color[1] = render.fog.atmospheric_color.green;
	base.fog_color[2] = render.fog.atmospheric_color.blue;
	if (render.fog.atmospheric_max_density > 0.001f)
	{
		float atmo_range = render.fog.atmospheric_max_distance - render.fog.atmospheric_min_distance;
		if (atmo_range < 0.0001f) atmo_range = 0.0001f;
		base.fog_density = render.fog.atmospheric_max_density / atmo_range;
	}
	else
	{
		base.fog_density = 0.0f;
	}
	base.light_dir[0] = 0.35f;
	base.light_dir[1] = 0.45f;
	base.light_dir[2] = 0.82f;
	base.tint[0] = base.tint[1] = base.tint[2] = base.tint[3] = 1.0f;

	/* Secondary atmospheric fog band (exact Xbox s_render_fog fields) */
	base.secondary_fog_params[0] = render.fog.secondary_min_distance;
	base.secondary_fog_params[1] = render.fog.secondary_max_distance;
	base.secondary_fog_params[2] = (render.fog.atmospheric_secondary_max_density > 0.001f) ? render.fog.atmospheric_secondary_max_density : 0.0f;
	base.secondary_fog_params[3] = 0.0f;
	base.secondary_fog_color[0] = render.fog.secondary_color.red;
	base.secondary_fog_color[1] = render.fog.secondary_color.green;
	base.secondary_fog_color[2] = render.fog.secondary_color.blue;
	base.secondary_fog_color[3] = (float)render.fog.mode;

	/* Planar & Sky fog parameters from render.fog (exact Xbox rasterizer_xbox_fog.cpp formulas) */
	if (g_planar_fog_enabled && render.fog.fog_plane_valid && render.fog.planar_max_density > 0.001f)
	{
		float max_depth = render.fog.planar_max_depth > 0.0001f ? render.fog.planar_max_depth : 0.0001f;
		float eye_depth_f = -render.fog.planar_eye_distance_to_plane / max_depth;
		if (eye_depth_f < 0.0f) eye_depth_f = 0.0f;
		if (eye_depth_f > 1.0f) eye_depth_f = 1.0f;
		base.fog_plane[0] = render.fog.fog_plane.n.i;
		base.fog_plane[1] = render.fog.fog_plane.n.j;
		base.fog_plane[2] = render.fog.fog_plane.n.k;
		base.fog_plane[3] = render.fog.fog_plane.d;
		base.planar_fog_color[0] = render.fog.planar_color.red;
		base.planar_fog_color[1] = render.fog.planar_color.green;
		base.planar_fog_color[2] = render.fog.planar_color.blue;
		base.planar_fog_color[3] = render.fog.planar_max_density;
		base.planar_fog_params[0] = max_depth;
		base.planar_fog_params[1] = render.fog.planar_max_distance > 0.0001f ? render.fog.planar_max_distance : 0.0001f;
		base.secondary_fog_params[3] = eye_depth_f;
	}
	base.planar_fog_params[2] = render.fog.draw_sky_fog ? render.fog.sky_fog_alpha : 0.0f;
	base.planar_fog_params[3] = render.fog.atmospheric_max_density;
	base.sky_fog_color[0] = render.fog.sky_fog_color_adjusted.red;
	base.sky_fog_color[1] = render.fog.sky_fog_color_adjusted.green;
	base.sky_fog_color[2] = render.fog.sky_fog_color_adjusted.blue;
	base.sky_fog_color[3] = 0.0f;

	/* Collect up to k_max_vk_dyn_lights active dynamic world lights (scored by brightness & distance) */
	struct s_dyn_light_cand { float score; vk_dyn_light dl; };
	s_dyn_light_cand top_lights[k_max_vk_dyn_lights];
	uint32_t top_count = 0;
	port_config const *dl_cfg = port_get_config();
	bool const dl_interp_active = (dl_cfg && dl_cfg->frame_interpolation && dl_cfg->fps_cap != 30 && game_in_progress());
	long const dl_cur_tick = dl_interp_active ? game_time_get() : 0;
	if (dl_interp_active && dl_cur_tick != g_dyn_light_prune_last_tick)
	{
		g_dyn_light_prune_last_tick = dl_cur_tick;
		for (auto it = g_dyn_light_interp_cache.begin(); it != g_dyn_light_interp_cache.end(); )
		{
			if (abs(dl_cur_tick - it->second.curr_tick) > 16 || dl_cur_tick < it->second.curr_tick)
				it = g_dyn_light_interp_cache.erase(it);
			else
				++it;
		}
	}
	if (light_data != NULL)
	{
		for (long li = lights_iterate_first_index(); li != NONE; li = lights_iterate_next_index(li))
		{
			light_datum const *ld = light_get(li);
			if (!ld || !TEST_BIT(ld->flags, _light_active_bit) || ld->definition_index == NONE) continue;
			float eff = ld->state.brightness * ld->state.fade;
			if (ld->state.illumination_fade > 0.001f) eff *= ld->state.illumination_fade;
			if (!is_finite_float(eff) || eff <= 0.01f) continue;

			light_definition const *def = (light_definition const *)safe_tag_get(LIGHT_DEFINITION_TAG, ld->definition_index);
			if (def && TEST_BIT(def->flags, _light_no_illumination_bit)) continue;

			float radius = ld->bounding_radius > 0.2f
				? ld->bounding_radius
				: (def ? (light_type_is_spherical(def->geometry.geometry_type) ? def->geometry.spherical.diffuse_radius : def->geometry.frustum.cutoff_distance) : 4.0f);
			if (def && !light_type_is_spherical(def->geometry.geometry_type))
			{
				float fr_cut = def->geometry.frustum.cutoff_distance;
				if (is_finite_float(fr_cut) && fr_cut > radius) radius = fr_cut;
			}
			if (!is_finite_float(radius) || radius < 0.5f) radius = 4.0f;
			if (radius > 35.0f) radius = 35.0f;

			float dr = ld->state.diffuse_color.red;
			float dg = ld->state.diffuse_color.green;
			float db = ld->state.diffuse_color.blue;
			if (!is_finite_float(dr) || !is_finite_float(dg) || !is_finite_float(db)) continue;
			if (dr + dg + db <= 0.01f) continue;

			real_vector3d fwd = ld->state.forward;
			normalize_vec3(fwd, 1.0f, 0.0f, 0.0f);
			oh2_interp_vec3 lp = { ld->state.position.x, ld->state.position.y, ld->state.position.z };
			oh2_interp_vec3 lf = { fwd.i, fwd.j, fwd.k };
			if (dl_interp_active)
			{
				s_dyn_light_interp_entry &dle = g_dyn_light_interp_cache[(uint32_t)li];
				if ((dle.curr_tick == 0 && dle.prev_tick == 0) || dle.attached_object_index != ld->attached_object_index)
				{
					dle.prev_pos = dle.curr_pos = lp;
					dle.prev_fwd = dle.curr_fwd = lf;
					dle.prev_tick = dle.curr_tick = dl_cur_tick;
					dle.attached_object_index = ld->attached_object_index;
				}
				else if (dle.curr_tick != dl_cur_tick)
				{
					bool lcut = oh2_frame_interp_is_cut(dle.curr_pos, lp, dle.curr_fwd, lf, dle.curr_tick, dl_cur_tick, k_oh2_interp_world_max_dist_sq, -2.0f);
					dle.prev_pos = lcut ? lp : dle.curr_pos;
					dle.prev_fwd = lcut ? lf : dle.curr_fwd;
					dle.curr_pos = lp;
					dle.curr_fwd = lf;
					dle.prev_tick = dle.curr_tick;
					dle.curr_tick = dl_cur_tick;
				}
				if (g_interp_alpha < 0.999f && dle.prev_tick != dle.curr_tick)
				{
					float t = g_interp_alpha, s = 1.0f - t;
					lp.x = dle.prev_pos.x * s + dle.curr_pos.x * t;
					lp.y = dle.prev_pos.y * s + dle.curr_pos.y * t;
					lp.z = dle.prev_pos.z * s + dle.curr_pos.z * t;
					oh2_interp_vec3 bf;
					oh2_frame_interp_blend_direction(dle.prev_fwd, dle.curr_fwd, t, &bf);
					lf = bf;
				}
			}

			float dx = lp.x - render.camera.position.x;
			float dy = lp.y - render.camera.position.y;
			float dz = lp.z - render.camera.position.z;
			float dist = sqrtf(dx * dx + dy * dy + dz * dz);
			float max_dl_dist = radius + (cinematic_in_progress() ? 160.0f : 90.0f);
			if (dist > max_dl_dist) continue;

			float gain = eff > 2.4f ? 2.4f : eff;
			float cr_l = std::min<float>(2.4f, std::max<float>(0.0f, dr * gain));
			float cg_l = std::min<float>(2.4f, std::max<float>(0.0f, dg * gain));
			float cb_l = std::min<float>(2.4f, std::max<float>(0.0f, db * gain));
			float score = eff * (dr + dg + db) / (1.0f + dist * 0.12f);

			uint32_t ins = top_count;
			if (top_count < k_max_vk_dyn_lights)
			{
				top_count++;
			}
			else if (score <= top_lights[k_max_vk_dyn_lights - 1].score)
			{
				continue;
			}
			else
			{
				ins = k_max_vk_dyn_lights - 1;
			}

			s_dyn_light_cand cand = {};
			cand.score = score;
			cand.dl.pos_inv_radius[0] = lp.x;
			cand.dl.pos_inv_radius[1] = lp.y;
			cand.dl.pos_inv_radius[2] = lp.z;
			cand.dl.pos_inv_radius[3] = 1.0f / radius;
			cand.dl.color_type[0] = cr_l;
			cand.dl.color_type[1] = cg_l;
			cand.dl.color_type[2] = cb_l;
			bool is_spot = (def && !light_type_is_spherical(def->geometry.geometry_type));
			cand.dl.color_type[3] = is_spot ? 1.0f : 0.0f;
			cand.dl.dir_spot_cos[0] = lf.x;
			cand.dl.dir_spot_cos[1] = lf.y;
			cand.dl.dir_spot_cos[2] = lf.z;
			if (is_spot)
			{
				float fov = def->geometry.frustum.field_of_view;
				float half_fov = (is_finite_float(fov) && fov > 0.05f && fov < 3.10f) ? (fov * 0.5f) : 0.7854f;
				if (is_finite_float(def->geometry.frustum.near_width) && def->geometry.frustum.near_width > 0.05f)
					half_fov = std::min<float>(1.45f, half_fov + 0.25f);
				float spot_cos = cosf(std::min<float>(1.48f, half_fov * 1.15f));
				cand.dl.dir_spot_cos[3] = std::max<float>(-0.2f, std::min<float>(0.92f, spot_cos));
			}
			else
			{
				cand.dl.dir_spot_cos[3] = 0.65f;
			}

			while (ins > 0 && score > top_lights[ins - 1].score)
			{
				top_lights[ins] = top_lights[ins - 1];
				ins--;
			}
			top_lights[ins] = cand;
		}
	}
	vk_dyn_light dyn_lights_packed[k_max_vk_dyn_lights];
	for (uint32_t i = 0; i < top_count; i++) dyn_lights_packed[i] = top_lights[i].dl;

	float view_vp_norm[4];
	compute_active_vp_norm(view_vp_norm);
	vk_renderer_begin_world_view(&base, view_vp_norm, clear_rgb, dyn_lights_packed, top_count);

	/* 1) Sky Pass */
	if (render_sky_visible())
	{
		s_sky_definition *sky = scenario_get_sky_definition((short)render.visible_sky_index, NULL);
		if (sky && sky->render_model.index != NONE)
		{
			render_model_definition const *sky_model = (render_model_definition const *)safe_tag_get(RENDER_MODEL_DEFINITION_TAG, sky->render_model.index);
			if (sky_model && sky_model->regions.count > 0 && sky_model->nodes.count > 0 && sky_model->nodes.count < MAXIMUM_NODES_PER_MODEL)
			{
				byte region_section_indices[MAXIMUM_REGIONS_PER_MODEL];
				memset(region_section_indices, 0xFF, sizeof(region_section_indices));
				render_model_compute_region_section_indices(NONE, sky->render_model.index, _geometry_detail_super_high, region_section_indices);
				if (render_model_load(sky->render_model.index, region_section_indices))
				{
					real_orientation node_orients[MAXIMUM_NODES_PER_MODEL];
					real_matrix4x3 raw_mats[MAXIMUM_NODES_PER_MODEL];
					real_matrix4x3 sky_mats[MAXIMUM_NODES_PER_MODEL];
					model_get_node_orientations(sky_model, sky_model->nodes.count, node_orients);
					model_node_matrices_from_orientations(sky_model, sky_model->nodes.count, raw_mats, sky_model->nodes.count, node_orients, global_origin3d, global_forward3d, global_up3d);
					render_sky_modify_node_matrices(global_zero_vector3d, raw_mats, sky_mats, sky_model->nodes.count);

					geometry_compression_info const *comp = (sky_model->compression_info.count > 0)
						? TAG_BLOCK_GET_ELEMENT(&sky_model->compression_info, 0, geometry_compression_info) : NULL;

					for (long ri = 0; ri < sky_model->regions.count; ri++)
					{
						long si = region_section_indices[ri];
						if (si == UNSIGNED_CHAR_MAX || si >= sky_model->sections.count) continue;
						render_model_section const *sec = TAG_BLOCK_GET_ELEMENT(&sky_model->sections, si, render_model_section);
						if (!sec || sec->section_info.total_vertex_count == 0) continue;
						render_model_section_data const *sdata = render_model_section_get_cached_section_data(sec);
						if (!sdata) continue;

						long node_idx = (sec->rigid_node_index >= 0 && sec->rigid_node_index < sky_model->nodes.count) ? sec->rigid_node_index : 0;
						real_matrix4x3 sky_xform = sky_mats[node_idx];
						render_model_node const *sky_node = TAG_BLOCK_GET_ELEMENT(&sky_model->nodes, node_idx, render_model_node);
						if (sky_node)
						{
							matrix4x3_multiply(&sky_mats[node_idx], &sky_node->default_inverse_matrix, &sky_xform);
						}
						bool hvl = false, hid = false;
						if (unpack_geometry_section_vertices(&sdata->section, &sec->section_info, comp, &sky_xform, NULL, NONE, ri, NULL, 0, NULL, 0, NULL, NULL, hvl, hid, g_world_vert_scratch, 0, false, true))
						{
							submit_geometry_section_parts(&sdata->section, &sky_model->materials, base, true, true, 0, false, false, 255);
						}
					}
				}
			}
		}
	}

	/* Optional lightmap group reference */
	structure_lightmap *sltmp = global_structure_lightmap_get();
	structure_lightmap_group const *lm_group = (sltmp && sltmp->groups.count > 0 && sltmp->groups.address)
		? TAG_BLOCK_GET_ELEMENT(&sltmp->groups, 0, structure_lightmap_group) : NULL;
	long lm_bm_group = (lm_group && lm_group->bitmap_group.index != NONE) ? lm_group->bitmap_group.index : NONE;

	/* 2) Visible BSP Clusters, Instanced Geometry, Objects & First-Person Models */
	unsigned short vis_count = render_visible_geometry_get_section_count_private(_visibility_collection_type_camera);
	if (vis_count == 0 && render_section_visibility_get_collection() != NULL)
	{
		render_visible_geometry_create_sections_from_visibility(true);
		vis_count = render_visible_geometry_get_section_count_private(_visibility_collection_type_camera);
	}

	static long s_diag_scenario = NONE;
	static long s_diag_frame_counter = 0;
	if (global_scenario_index != s_diag_scenario)
	{
		s_diag_scenario = global_scenario_index;
		s_diag_frame_counter = 0;
	}
	s_diag_frame_counter++;
	if (s_diag_frame_counter == 5 || s_diag_frame_counter == 60 || s_diag_frame_counter == 120 || s_diag_frame_counter == 180)
	{
		port_log("3d_diag: f=%ld gt=%ld cam=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f,%.2f) z=(%.2f,%.1f) cl=%ld vis=%u sky_vis=%d(idx=%ld) sbsp_cl=%ld sbsp_ig=%ld pend=%ld ltmp_bm=%ld",
			s_diag_frame_counter,
			game_in_progress() ? game_time_get() : -1L,
			render.camera.position.x, render.camera.position.y, render.camera.position.z,
			render.camera.forward.i, render.camera.forward.j, render.camera.forward.k,
			render.camera.z_near, render.camera.z_far,
			render.camera_cluster_index,
			(unsigned)vis_count,
			(int)render_sky_visible(),
			render.visible_sky_index,
			sbsp->clusters.count,
			sbsp->instanced_geometry_instances.count,
			geometry_cache_get_structure_block_pending_count(),
			lm_bm_group);
	}

	/* Track dominant directional light for 1024x1024 shadow mapping */
	real_vector3d shadow_dir_acc = { 0.0f, 0.0f, 0.0f };
	float shadow_dir_weight = 0.0f;
	/* Deduplicate vk_obj_light entries per object so large scenes (e.g. High Charity council) never overflow 128 slots. */
	std::unordered_map<shader_extern_info const *, int32_t> frame_obj_light_map;
	long bsp_clusters_drawn = 0;
	std::vector<uint8_t> inst_drawn((size_t)(sbsp->instanced_geometry_instances.count > 0 ? sbsp->instanced_geometry_instances.count : 0), 0);

	for (short vi = 0; vi < (short)vis_count; vi++)
	{
		s_render_visible_section const *vs = render_visible_geometry_get_section(vi);
		if (!vs) continue;

		bool is_inst = TEST_BIT(vs->flags, _render_visible_section_instanced_geometry_bit);
		bool is_obj = (vs->geometry_index != NONE);
		bool is_fp = TEST_BIT(vs->flags, _render_visible_section_first_person_bit);
		bool is_sky_sec = TEST_BIT(vs->flags, _render_visible_section_sky_bit);
		long effect_shader_index = is_obj ? render_visible_geometry_get_section_effect_private(vi) : NONE;

		geometry_section *gsec = render_visible_geometry_get_geometry_section(vi, is_inst, true);
		if (!gsec) continue;
		if (!is_obj)
		{
			if (!is_inst)
			{
				bsp_clusters_drawn++;
			}
			else if ((size_t)vs->lightmap_instance_index < inst_drawn.size())
			{
				inst_drawn[vs->lightmap_instance_index] = 1;
			}
		}

		geometry_section_info const *sinfo = render_visible_geometry_get_geometry_section_info(vi, is_inst);
		geometry_compression_info const *comp = NULL;
		tag_block const *materials = &sbsp->materials;
		s_model_skinning const *skinning = NULL;
		long rigid_node_idx = NONE;
		real_matrix4x3 const *world_xform = vs->world_transform;
		int lm_vk = 0;
		rasterizer_vertex_buffer const *b_inc_vb = NULL;
		rasterizer_vertex_buffer const *b_col_vb = NULL;
		long b_inc_voff = 0, b_col_voff = 0;
		float probe_rgb[3] = {}, probe_dir[3] = {};
		float const *p_probe_rgb = NULL;
		float const *p_probe_dir = NULL;

		if (is_obj)
		{
			render_model_definition const *rm = (render_model_definition const *)safe_tag_get(RENDER_MODEL_DEFINITION_TAG, vs->geometry_index);
			if (!rm) continue;
			materials = &rm->materials;
			if (rm->compression_info.count > 0)
			{
				comp = TAG_BLOCK_GET_ELEMENT(&rm->compression_info, 0, geometry_compression_info);
			}
			if (vs->skinning_memory_index != NONE)
			{
				skinning = (s_model_skinning const *)rasterizer_memory_get(vs->skinning_memory_index);
			}
			if (vs->section_index < (unsigned long)rm->sections.count)
			{
				rigid_node_idx = TAG_BLOCK_GET_ELEMENT(&rm->sections, vs->section_index, render_model_section)->rigid_node_index;
			}
			if (lm_group)
			{
				if (vs->lightmap_instance_index != k_render_visible_section_lightmap_instance_none && vs->lighting_model != _lighting_model_light_probe)
				{
					get_lightmap_bucket_vbs(lm_group, (long)vs->lightmap_instance_index, false, (long)vs->section_index, &b_inc_vb, &b_inc_voff, &b_col_vb, &b_col_voff);
				}
				if (!b_col_vb)
				{
					real_point3d opos = render.camera.position;
					if (world_xform) opos = world_xform->position;
					else if (skinning && skinning->base_node_matrix_count > 0)
					{
						opos.x = skinning->matrices[0].x.l;
						opos.y = skinning->matrices[0].y.l;
						opos.z = skinning->matrices[0].z.l;
					}
					if (eval_nearest_light_probe(lm_group, opos, probe_rgb, probe_dir))
					{
						p_probe_rgb = probe_rgb;
						p_probe_dir = probe_dir;
					}
				}
			}
		}
		else
		{
			if (sinfo && sinfo->compression_info.count > 0)
			{
				comp = TAG_BLOCK_GET_ELEMENT(&sinfo->compression_info, 0, geometry_compression_info);
			}
			if (lm_group && lm_bm_group != NONE)
			{
				if (is_inst && vs->lightmap_instance_index < (unsigned long)lm_group->instance_render_infos.count)
				{
					structure_lightmap_render_info const *ri = TAG_BLOCK_GET_ELEMENT(&lm_group->instance_render_infos, vs->lightmap_instance_index, structure_lightmap_render_info);
					if (vs->lighting_model != _lighting_model_vertex && ri && ri->bitmap_index >= 0)
					{
						uint32_t const *pal = NULL;
						if (ri->palette_index >= 0 && ri->palette_index < lm_group->section_palettes.count && lm_group->section_palettes.address)
						{
							pal = &((uint32_t const *)lm_group->section_palettes.address)[(long)ri->palette_index * 256];
						}
						lm_vk = resolve_bitmap_group_vk_texture_paletted(lm_bm_group, ri->bitmap_index, true, false, pal, (long)ri->palette_index);
					}
					get_lightmap_bucket_vbs(lm_group, (long)vs->lightmap_instance_index, true, 0, &b_inc_vb, &b_inc_voff, &b_col_vb, &b_col_voff);
				}
				else if (!is_inst && vs->section_index < (unsigned long)lm_group->cluster_render_infos.count)
				{
					structure_lightmap_render_info const *ri = TAG_BLOCK_GET_ELEMENT(&lm_group->cluster_render_infos, vs->section_index, structure_lightmap_render_info);
					if (ri && ri->bitmap_index >= 0)
					{
						uint32_t const *pal = NULL;
						if (ri->palette_index >= 0 && ri->palette_index < lm_group->section_palettes.count && lm_group->section_palettes.address)
						{
							pal = &((uint32_t const *)lm_group->section_palettes.address)[(long)ri->palette_index * 256];
						}
						lm_vk = resolve_bitmap_group_vk_texture_paletted(lm_bm_group, ri->bitmap_index, true, false, pal, (long)ri->palette_index);
					}
				}
			}
		}

		bool const is_fp_gameplay = (is_fp && !cinematic_in_progress());
		long ctx_obj_idx = (vs->extern_info != NULL) ? vs->extern_info->context : NONE;
		if (is_obj && !is_fp && ctx_obj_idx != NONE)
		{
			record_object_origin_for_interp(ctx_obj_idx);
		}
		uint64_t obj_interp_id = 0;
		if (!is_fp && vs->extern_info != NULL)
		{
			obj_interp_id = (ctx_obj_idx != NONE)
				? (uint64_t)(uint32_t)ctx_obj_idx
				: (uint64_t)(uintptr_t)vs->extern_info;
		}
		uint64_t skin_interp_key = 0;
		if (is_obj && skinning)
		{
			if (is_fp)
			{
				uint64_t fp_ctx = (ctx_obj_idx != NONE) ? (uint64_t)(uint32_t)ctx_obj_idx : 0ULL;
				skin_interp_key = 0xF100000000000000ULL ^
					((fp_ctx & 0xFFFFULL) << 40) ^
					((uint64_t)(vs->geometry_index & 0xFFFF) << 24) ^
					((uint64_t)(vs->section_index & 0xFF) << 16) ^
					((uint64_t)(vs->region_index & 0xFF) << 8) ^
					(uint64_t)(vs->flags & 0xFF);
			}
			else if (obj_interp_id != 0)
			{
				skin_interp_key = (obj_interp_id << 24) ^
					((uint64_t)(vs->geometry_index & 0xFFFF) << 16) ^
					((uint64_t)(vs->section_index & 0xFF) << 8) ^
					(uint64_t)(vs->region_index & 0xFF);
			}
		}

		bool hvl = false, hid = false;
		real_matrix4x3 const *eff_world_xform = world_xform;
		if (is_obj && !skinning && world_xform)
		{
			uint64_t wx_key = 0;
			if (is_fp)
			{
				uint64_t fp_ctx = (ctx_obj_idx != NONE) ? (uint64_t)(uint32_t)ctx_obj_idx : 0ULL;
				wx_key = 0xF200000000000000ULL ^
					((fp_ctx & 0xFFFFULL) << 40) ^
					((uint64_t)(vs->geometry_index & 0xFFFF) << 24) ^
					((uint64_t)(vs->section_index & 0xFF) << 16) ^
					((uint64_t)(vs->region_index & 0xFF) << 8);
			}
			else if (obj_interp_id != 0)
			{
				wx_key = 0xE200000000000000ULL ^
					(obj_interp_id << 20) ^
					((uint64_t)(vs->geometry_index & 0xFFFF) << 8) ^
					(uint64_t)(vs->section_index & 0xFF);
			}
			eff_world_xform = maybe_interpolate_world_xform(wx_key, world_xform, is_fp_gameplay, ctx_obj_idx);
		}
		if (unpack_geometry_section_vertices(gsec, sinfo, comp, eff_world_xform, skinning, rigid_node_idx, vs->region_index, b_inc_vb, b_inc_voff, b_col_vb, b_col_voff, p_probe_rgb, p_probe_dir, hvl, hid, g_world_vert_scratch, skin_interp_key, is_fp_gameplay, is_obj, ctx_obj_idx))
		{
			vk_world_draw_params sec_params = base;
			sec_params.is_first_person = is_fp;
			sec_params.casts_shadow = (is_obj && !is_fp && !is_sky_sec && effect_shader_index == NONE);
			sec_params.obj_light_index = -1;
			if (is_obj && vs->extern_info != NULL)
			{
				auto ol_it = !is_fp ? frame_obj_light_map.find(vs->extern_info) : frame_obj_light_map.end();
				if (ol_it != frame_obj_light_map.end())
				{
					sec_params.obj_light_index = ol_it->second;
				}
				else
				{
					render_lighting const &rl = vs->extern_info->lighting;
					auto finite_rgb = [](real_rgb_color const &c) -> bool {
						return is_finite_float(c.red) && is_finite_float(c.green) && is_finite_float(c.blue);
					};
					if (finite_rgb(rl.ambient_color) &&
						finite_rgb(rl.distant_lights[0].color) &&
						finite_rgb(rl.distant_lights[1].color) &&
						is_finite_float(rl.distant_lights[0].direction.i) &&
						is_finite_float(rl.distant_lights[0].direction.j) &&
						is_finite_float(rl.distant_lights[0].direction.k) &&
						is_finite_float(rl.distant_lights[1].direction.i) &&
						is_finite_float(rl.distant_lights[1].direction.j) &&
						is_finite_float(rl.distant_lights[1].direction.k))
					{
						float amb_sum = std::max<float>(0.0f, rl.ambient_color.red) + std::max<float>(0.0f, rl.ambient_color.green) + std::max<float>(0.0f, rl.ambient_color.blue);
						float key_sum = std::max<float>(0.0f, rl.distant_lights[0].color.red) + std::max<float>(0.0f, rl.distant_lights[0].color.green) + std::max<float>(0.0f, rl.distant_lights[0].color.blue);
						float rim_sum = std::max<float>(0.0f, rl.distant_lights[1].color.red) + std::max<float>(0.0f, rl.distant_lights[1].color.green) + std::max<float>(0.0f, rl.distant_lights[1].color.blue);
						if (amb_sum + key_sum + rim_sum > 0.01f)
						{
							vk_obj_light ol = {};
							float ar = std::max<float>(0.0f, rl.ambient_color.red);
							float ag = std::max<float>(0.0f, rl.ambient_color.green);
							float ab = std::max<float>(0.0f, rl.ambient_color.blue);
							/* Gentle readability floor ONLY when non-cinematic unlit fallback */
							if (p_probe_rgb && amb_sum < 0.08f && key_sum < 0.15f)
							{
								ar = std::max<float>(ar, p_probe_rgb[0] * 0.25f);
								ag = std::max<float>(ag, p_probe_rgb[1] * 0.25f);
								ab = std::max<float>(ab, p_probe_rgb[2] * 0.25f);
							}
							if (is_fp)
							{
								float pr = p_probe_rgb ? p_probe_rgb[0] : 0.45f;
								float pg = p_probe_rgb ? p_probe_rgb[1] : 0.45f;
								float pb = p_probe_rgb ? p_probe_rgb[2] : 0.48f;
								ar = std::min<float>(0.85f, std::max<float>(0.26f, std::max<float>(ar, pr * 0.52f)));
								ag = std::min<float>(0.85f, std::max<float>(0.26f, std::max<float>(ag, pg * 0.52f)));
								ab = std::min<float>(0.85f, std::max<float>(0.26f, std::max<float>(ab, pb * 0.52f)));
							}
							ol.ambient[0] = std::min<float>(1.5f, ar);
							ol.ambient[1] = std::min<float>(1.5f, ag);
							ol.ambient[2] = std::min<float>(1.5f, ab);
							ol.ambient[3] = 1.0f;

							/* Halo 2 distant_lights[].direction points FROM light TOWARD surface -> negate for L vector */
							real_vector3d l0 = { -rl.distant_lights[0].direction.i, -rl.distant_lights[0].direction.j, -rl.distant_lights[0].direction.k };
							real_vector3d l1 = { -rl.distant_lights[1].direction.i, -rl.distant_lights[1].direction.j, -rl.distant_lights[1].direction.k };
							normalize_vec3(l0, 0.35f, 0.45f, 0.82f);
							normalize_vec3(l1, -0.35f, -0.45f, 0.40f);
							if (!is_fp && !is_sky_sec && key_sum > 0.05f)
							{
								shadow_dir_acc.i += l0.i * key_sum;
								shadow_dir_acc.j += l0.j * key_sum;
								shadow_dir_acc.k += l0.k * key_sum;
								shadow_dir_weight += key_sum;
							}
							ol.key_dir[0] = l0.i; ol.key_dir[1] = l0.j; ol.key_dir[2] = l0.k;
							float kr = std::min<float>(2.0f, std::max<float>(0.0f, rl.distant_lights[0].color.red));
							float kg = std::min<float>(2.0f, std::max<float>(0.0f, rl.distant_lights[0].color.green));
							float kb = std::min<float>(2.0f, std::max<float>(0.0f, rl.distant_lights[0].color.blue));
							if (is_fp && (kr + kg + kb) < 0.35f)
							{
								kr = std::max<float>(kr, 0.38f);
								kg = std::max<float>(kg, 0.38f);
								kb = std::max<float>(kb, 0.40f);
							}
							ol.key_col[0] = kr; ol.key_col[1] = kg; ol.key_col[2] = kb;
							ol.rim_dir[0] = l1.i; ol.rim_dir[1] = l1.j; ol.rim_dir[2] = l1.k;
							ol.rim_col[0] = std::min<float>(1.5f, std::max<float>(0.0f, rl.distant_lights[1].color.red));
							ol.rim_col[1] = std::min<float>(1.5f, std::max<float>(0.0f, rl.distant_lights[1].color.green));
							ol.rim_col[2] = std::min<float>(1.5f, std::max<float>(0.0f, rl.distant_lights[1].color.blue));
							sec_params.obj_light_index = vk_renderer_add_world_obj_light(&ol);
							if (!is_fp && sec_params.obj_light_index >= 0)
							{
								frame_obj_light_map[vs->extern_info] = sec_params.obj_light_index;
							}
						}
					}
				}
			}
			else if (is_fp)
			{
				vk_obj_light ol = {};
				float pr = p_probe_rgb ? p_probe_rgb[0] : 0.42f;
				float pg = p_probe_rgb ? p_probe_rgb[1] : 0.42f;
				float pb = p_probe_rgb ? p_probe_rgb[2] : 0.44f;
				ol.ambient[0] = std::min<float>(0.75f, std::max<float>(0.22f, pr * 0.55f));
				ol.ambient[1] = std::min<float>(0.75f, std::max<float>(0.22f, pg * 0.55f));
				ol.ambient[2] = std::min<float>(0.75f, std::max<float>(0.22f, pb * 0.55f));
				ol.ambient[3] = 1.0f;
				ol.key_dir[0] = 0.35f; ol.key_dir[1] = 0.45f; ol.key_dir[2] = 0.82f;
				ol.key_col[0] = 0.52f; ol.key_col[1] = 0.52f; ol.key_col[2] = 0.55f;
				ol.rim_dir[0] = -0.35f; ol.rim_dir[1] = -0.45f; ol.rim_dir[2] = 0.40f;
				ol.rim_col[0] = 0.25f; ol.rim_col[1] = 0.28f; ol.rim_col[2] = 0.34f;
				sec_params.obj_light_index = vk_renderer_add_world_obj_light(&ol);
			}
			bool strip_default = TEST_BIT(vs->flags, _render_visible_section_object_bit);
			bool is_camo_sec = false;
			bool is_hologram_sec = false;
			if (is_obj && vs->model_group_index != k_render_visible_section_model_group_none)
			{
				long mg_type = render_section_visibility_get_model_group_type((long)vs->model_group_index);
				if (mg_type == _model_group_type_active_camouflage)
				{
					is_camo_sec = true;
				}
				else if (mg_type == _model_group_type_hologram)
				{
					is_hologram_sec = true;
				}
			}
			submit_geometry_section_parts(gsec, materials, sec_params, is_sky_sec, strip_default, lm_vk, hvl, hid, vs->alpha, false, vs->extern_info, is_camo_sec, effect_shader_index, !is_obj, is_inst ? (long)vs->lightmap_instance_index : NONE, is_hologram_sec);
		}
	}

	/* 3) Safety fallback: if visibility collected 0 BSP clusters (e.g., camera outside BSP leaves or overlap seam), draw all resident BSP clusters & remaining instanced geometry */
	if (bsp_clusters_drawn == 0 && sbsp->clusters.count > 0)
	{
		for (long ci = 0; ci < sbsp->clusters.count; ci++)
		{
			structure_cluster *cl = TAG_BLOCK_GET_ELEMENT(&sbsp->clusters, ci, structure_cluster);
			if (!cl || !geometry_cache_block_load(&cl->block_info) || cl->cluster_data.count <= 0) continue;
			structure_cluster_data const *cdata = TAG_BLOCK_GET_ELEMENT(&cl->cluster_data, 0, structure_cluster_data);
			if (!cdata) continue;
			geometry_compression_info const *comp = (cl->section_info.compression_info.count > 0)
				? TAG_BLOCK_GET_ELEMENT(&cl->section_info.compression_info, 0, geometry_compression_info) : NULL;
			int lm_vk = 0;
			if (lm_group && lm_bm_group != NONE && ci < lm_group->cluster_render_infos.count)
			{
				structure_lightmap_render_info const *ri = TAG_BLOCK_GET_ELEMENT(&lm_group->cluster_render_infos, ci, structure_lightmap_render_info);
				if (ri && ri->bitmap_index >= 0)
				{
					uint32_t const *pal = NULL;
					if (ri->palette_index >= 0 && ri->palette_index < lm_group->section_palettes.count && lm_group->section_palettes.address)
					{
						pal = &((uint32_t const *)lm_group->section_palettes.address)[(long)ri->palette_index * 256];
					}
					lm_vk = resolve_bitmap_group_vk_texture_paletted(lm_bm_group, ri->bitmap_index, true, false, pal, (long)ri->palette_index);
				}
			}
			bool hvl = false, hid = false;
			if (unpack_geometry_section_vertices(&cdata->section, &cl->section_info, comp, NULL, NULL, NONE, 0, NULL, 0, NULL, 0, NULL, NULL, hvl, hid, g_world_vert_scratch))
			{
				submit_geometry_section_parts(&cdata->section, &sbsp->materials, base, false, false, lm_vk, hvl, hid, 255, false, NULL, false, NONE, true, NONE);
			}
		}

		for (long ii = 0; ii < sbsp->instanced_geometry_instances.count; ii++)
		{
			if ((size_t)ii < inst_drawn.size() && inst_drawn[ii]) continue;
			structure_instanced_geometry_instance const *inst =
				TAG_BLOCK_GET_ELEMENT(&sbsp->instanced_geometry_instances, ii, structure_instanced_geometry_instance);
			if (!inst || inst->definition_block_index < 0 || inst->definition_block_index >= sbsp->instanced_geometry_definitions.count)
				continue;
			structure_instanced_geometry_definition *def =
				TAG_BLOCK_GET_ELEMENT(&sbsp->instanced_geometry_definitions, inst->definition_block_index, structure_instanced_geometry_definition);
			if (!def || !geometry_cache_block_load(&def->block_info) || def->render_data.count <= 0)
				continue;
			structure_cluster_data const *rdata =
				TAG_BLOCK_GET_ELEMENT(&def->render_data, 0, structure_cluster_data);
			if (!rdata) continue;
			geometry_compression_info const *comp = (def->section_info.compression_info.count > 0)
				? TAG_BLOCK_GET_ELEMENT(&def->section_info.compression_info, 0, geometry_compression_info) : NULL;
			int lm_vk = 0;
			rasterizer_vertex_buffer const *b_inc_vb = NULL, *b_col_vb = NULL;
			long b_inc_voff = 0, b_col_voff = 0;
			if (lm_group && lm_bm_group != NONE && ii < lm_group->instance_render_infos.count)
			{
				structure_lightmap_render_info const *ri = TAG_BLOCK_GET_ELEMENT(&lm_group->instance_render_infos, ii, structure_lightmap_render_info);
				if (ri && ri->bitmap_index >= 0)
				{
					uint32_t const *pal = NULL;
					if (ri->palette_index >= 0 && ri->palette_index < lm_group->section_palettes.count && lm_group->section_palettes.address)
					{
						pal = &((uint32_t const *)lm_group->section_palettes.address)[(long)ri->palette_index * 256];
					}
					lm_vk = resolve_bitmap_group_vk_texture_paletted(lm_bm_group, ri->bitmap_index, true, false, pal, (long)ri->palette_index);
				}
				get_lightmap_bucket_vbs(lm_group, ii, true, 0, &b_inc_vb, &b_inc_voff, &b_col_vb, &b_col_voff);
			}
			bool hvl = false, hid = false;
			if (unpack_geometry_section_vertices(&rdata->section, &def->section_info, comp, &inst->world_transform, NULL, NONE, 0, b_inc_vb, b_inc_voff, b_col_vb, b_col_voff, NULL, NULL, hvl, hid, g_world_vert_scratch))
			{
				submit_geometry_section_parts(&rdata->section, &sbsp->materials, base, false, false, lm_vk, hvl, hid, 255, false, NULL, false, NONE, true, ii);
			}
		}
	}

	/* 4) Interpolated remote multiplayer Spartans (OH2S UDP sync; suppressed when native TU1.5 remote players are active) */
	struct s_remote_nameplate { float sx, sy, r, g, b; char name[32]; };
	static std::vector<s_remote_nameplate> s_remote_nameplates;
	s_remote_nameplates.clear();
	if (oh2_mp_client_is_active() && !oh2_native_session_has_remote_players())
	{
		std::vector<oh2_mp_player_state> remotes;
		oh2_mp_client_get_remote_players(&remotes);
		if (!remotes.empty())
		{
			/* Resolve local player's biped render_model_definition for authentic Halo 2 Spartan geometry. */
			render_model_definition const *biped_rm = NULL;
			if (player_data != NULL)
			{
				c_data_iterator<player_datum> pit;
				pit.begin(player_data);
				while (pit.next())
				{
					player_datum const *pd = pit.get_datum();
					if (!pd || pd->unit_index == NONE) continue;
					object_datum const *obj = object_try_and_get(pd->unit_index);
					if (!obj || obj->definition_index == NONE) continue;
					object_definition const *odev = object_definition_get(obj->definition_index);
					if (!odev || odev->object.model.index == NONE) continue;
					s_model_definition const *mdef = (s_model_definition const *)safe_tag_get(MODEL_DEFINITION_TAG, odev->object.model.index);
					if (!mdef || mdef->render_model.index == NONE) continue;
					biped_rm = (render_model_definition const *)safe_tag_get(RENDER_MODEL_DEFINITION_TAG, mdef->render_model.index);
					if (biped_rm && biped_rm->sections.count > 0) break;
					biped_rm = NULL;
				}
			}

			auto append_box = [&](std::vector<vk_world_vertex> &vs, std::vector<uint32_t> &is,
				float cx, float cy, float cz, float hx, float hy, float hz, float cyaw, float syaw, float cr, float cg, float cb)
			{
				static float const dirs[6][3] = { {0,0,1},{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0} };
				static float const faces[6][4][3] = {
					{ {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1} },
					{ {-1, 1,-1}, { 1, 1,-1}, { 1,-1,-1}, {-1,-1,-1} },
					{ { 1,-1,-1}, { 1, 1,-1}, { 1, 1, 1}, { 1,-1, 1} },
					{ {-1, 1,-1}, {-1,-1,-1}, {-1,-1, 1}, {-1, 1, 1} },
					{ { 1, 1,-1}, {-1, 1,-1}, {-1, 1, 1}, { 1, 1, 1} },
					{ {-1,-1,-1}, { 1,-1,-1}, { 1,-1, 1}, {-1,-1, 1} }
				};
				for (int f = 0; f < 6; f++)
				{
					uint32_t b = (uint32_t)vs.size();
					float nx = dirs[f][0] * cyaw - dirs[f][1] * syaw;
					float ny = dirs[f][0] * syaw + dirs[f][1] * cyaw;
					float nz = dirs[f][2];
					for (int k = 0; k < 4; k++)
					{
						float lx = faces[f][k][0] * hx;
						float ly = faces[f][k][1] * hy;
						float lz = faces[f][k][2] * hz;
						vk_world_vertex v = {};
						v.px = cx + lx * cyaw - ly * syaw;
						v.py = cy + lx * syaw + ly * cyaw;
						v.pz = cz + lz;
						v.nx = nx; v.ny = ny; v.nz = nz;
						v.tx = 1.0f; v.by = 1.0f;
						v.r = cr; v.g = cg; v.b = cb; v.a = 1.0f;
						vs.push_back(v);
					}
					is.push_back(b + 0); is.push_back(b + 1); is.push_back(b + 2);
					is.push_back(b + 0); is.push_back(b + 2); is.push_back(b + 3);
				}
			};
			for (size_t ri = 0; ri < remotes.size(); ri++)
			{
				oh2_mp_player_state const &rs = remotes[ri];
				float cr = (rs.team == 0) ? 0.85f : 0.25f;
				float cg = (rs.team == 0) ? 0.25f : 0.48f;
				float cb = (rs.team == 0) ? 0.22f : 0.90f;
				float cy = cosf(rs.yaw), sy = sinf(rs.yaw);
				float dx = rs.pos[0] - base.camera_pos[0];
				float dy = rs.pos[1] - base.camera_pos[1];
				float dz = rs.pos[2] - base.camera_pos[2];
				float dist_sq = dx * dx + dy * dy + dz * dz;

				bool drew_real_biped = false;
				if (biped_rm != NULL && biped_rm->regions.count > 0)
				{
					real_matrix4x3 rxform = {};
					rxform.scale = 1.0f;
					rxform.matrix3x3.forward.i = cy; rxform.matrix3x3.forward.j = sy; rxform.matrix3x3.forward.k = 0.0f;
					rxform.matrix3x3.left.i = -sy;   rxform.matrix3x3.left.j = cy;    rxform.matrix3x3.left.k = 0.0f;
					rxform.matrix3x3.up.i = 0.0f;    rxform.matrix3x3.up.j = 0.0f;    rxform.matrix3x3.up.k = 1.0f;
					rxform.position.x = rs.pos[0];
					rxform.position.y = rs.pos[1];
					rxform.position.z = rs.pos[2];
					geometry_compression_info const *bcomp = (biped_rm->compression_info.count > 0)
						? TAG_BLOCK_GET_ELEMENT(&biped_rm->compression_info, 0, geometry_compression_info) : NULL;
					int lod = (dist_sq > 400.0f) ? 2 : 0; /* LOD2 beyond 20 WU */
					vk_world_draw_params rdp = base;
					rdp.tint[0] = cr; rdp.tint[1] = cg; rdp.tint[2] = cb; rdp.tint[3] = 1.0f;
					for (long rgi = 0; rgi < biped_rm->regions.count; rgi++)
					{
						render_model_region const *reg = TAG_BLOCK_GET_ELEMENT(&biped_rm->regions, rgi, render_model_region);
						if (!reg || reg->permutations.count <= 0) continue;
						render_model_permutation const *perm = TAG_BLOCK_GET_ELEMENT(&reg->permutations, 0, render_model_permutation);
						if (!perm) continue;
						short sidx = perm->section_indices[lod];
						if (sidx < 0 || sidx >= biped_rm->sections.count) sidx = perm->section_indices[0];
						if (sidx < 0 || sidx >= biped_rm->sections.count) continue;
						render_model_section *rsec = TAG_BLOCK_GET_ELEMENT(&biped_rm->sections, sidx, render_model_section);
						if (!rsec || !geometry_cache_block_load(&rsec->block_info) || rsec->section_data.count <= 0) continue;
						render_model_section_data const *sdata = TAG_BLOCK_GET_ELEMENT(&rsec->section_data, 0, render_model_section_data);
						if (!sdata) continue;
						bool hvl = false, hid = false;
						if (unpack_geometry_section_vertices(&sdata->section, &rsec->section_info, bcomp, &rxform, NULL, NONE, 0, NULL, 0, NULL, 0, NULL, NULL, hvl, hid, g_world_vert_scratch))
						{
							submit_geometry_section_parts(&sdata->section, &biped_rm->materials, rdp, false, true, 0, hvl, hid, 255);
							drew_real_biped = true;
						}
					}
				}

				if (!drew_real_biped)
				{
					g_world_vert_scratch.clear();
					g_world_idx_scratch.clear();
					append_box(g_world_vert_scratch, g_world_idx_scratch, rs.pos[0], rs.pos[1], rs.pos[2] + 0.36f, 0.14f, 0.14f, 0.26f, cy, sy, cr, cg, cb);
					append_box(g_world_vert_scratch, g_world_idx_scratch, rs.pos[0], rs.pos[1], rs.pos[2] + 0.62f, 0.11f, 0.11f, 0.11f, cy, sy, cr * 0.9f, cg * 0.9f, cb * 0.9f);
					append_box(g_world_vert_scratch, g_world_idx_scratch, rs.pos[0] + cy * 0.10f, rs.pos[1] + sy * 0.10f, rs.pos[2] + 0.62f, 0.04f, 0.08f, 0.04f, cy, sy, 0.95f, 0.72f, 0.15f);
					append_box(g_world_vert_scratch, g_world_idx_scratch, rs.pos[0], rs.pos[1], rs.pos[2] + 0.08f, 0.11f, 0.12f, 0.14f, cy, sy, cr * 0.75f, cg * 0.75f, cb * 0.75f);
					vk_world_draw_params dp = base;
					dp.pipeline_mode = VK_WORLD_OPAQUE;
					dp.flags = VK_WFLAG_USE_VERTEX_LIGHT;
					dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
					dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
					dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
					dp.emissive_color[3] = 1.25f;
					vk_renderer_submit_3d_mesh(&dp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
						g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
				}

				/* Queue distance-culled 2D gamertag nameplate (<= 45 WU) */
				if (dist_sq <= 2025.0f && rs.name[0])
				{
					float wx = rs.pos[0], wy = rs.pos[1], wz = rs.pos[2] + 0.88f;
					float const *m = base.view_proj;
					float cx = m[0] * wx + m[4] * wy + m[8] * wz + m[12];
					float cy2 = m[1] * wx + m[5] * wy + m[9] * wz + m[13];
					float cw = m[3] * wx + m[7] * wy + m[11] * wz + m[15];
					if (cw > 0.1f)
					{
						float nx = cx / cw, ny = cy2 / cw;
						if (nx >= -1.0f && nx <= 1.0f && ny >= -1.0f && ny <= 1.0f)
						{
							uint32_t ww = 1280, wh = 720;
							vk_renderer_get_window_size(&ww, &wh);
							s_remote_nameplate np = {};
							np.sx = (nx * 0.5f + 0.5f) * (float)ww;
							np.sy = (0.5f - ny * 0.5f) * (float)wh;
							np.r = cr; np.g = cg; np.b = cb;
							_snprintf_s(np.name, sizeof(np.name), _TRUNCATE, "%s", rs.name);
							s_remote_nameplates.push_back(np);
						}
					}
				}
			}
			if (!s_remote_nameplates.empty() && vk_renderer_is_initialized())
			{
				uint32_t ww = 1280, wh = 720;
				vk_renderer_get_window_size(&ww, &wh);
				for (size_t ni = 0; ni < s_remote_nameplates.size() && ni < 24; ni++)
				{
					s_remote_nameplate const &np = s_remote_nameplates[ni];
					float tw = (float)strlen(np.name) * 6.5f;
					oh2_overlay_draw_text((float)ww, (float)wh, np.sx - tw * 0.5f + 1.0f, np.sy + 1.0f, 1.25f, np.name, 0.0f, 0.0f, 0.0f, 0.85f);
					oh2_overlay_draw_text((float)ww, (float)wh, np.sx - tw * 0.5f, np.sy, 1.25f, np.name, np.r, np.g, np.b, 0.98f);
				}
			}
		}
	}

	/* 4.25) World decorators (foliage, grass, clutter) */
	if (render_decorators && !game_is_ui_shell() && global_structure_bsp != NULL)
	{
		submit_world_decorators(base);
	}

	/* 4.5) World decals (bullet holes, plasma burns, blood splatters, scorch marks) */
	if (decals_enabled && global_decal_data != NULL && !game_is_ui_shell())
	{
		for (long dl = 0; dl < k_decal_layer_count; dl++)
		{
			rasterizer_decals_begin(dl);
			render_visible_clusters_iterate(rasterizer_decals_draw, 0);
			rasterizer_decals_end();
		}
	}

	/* 4.6) Native planar/ocean water (bsp->water_definitions, DX6 EMBM matrices & tints) */
	if (!game_is_ui_shell() && global_structure_bsp != NULL && global_structure_bsp->water_definitions.count > 0 && c_water_renderer::m_render_water_enable)
	{
		s_water_definition const *water = TAG_BLOCK_GET_ELEMENT(&global_structure_bsp->water_definitions, 0, s_water_definition);
		if (water && water->field_of_view > 0.001f && water->far_z > 1.0f && water->shader.index != NONE)
		{
			int w_pm = VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
			uint32_t w_fl = 0u;
			s_cached_shader_mat const *wmat = resolve_shader_material(water->shader.index, _geometry_part_type_transparent, false, w_pm, w_fl);
			if (wmat)
			{
				float cam_x = render.camera.position.x;
				float cam_y = render.camera.position.y;
				float cam_z = render.camera.position.z;
				float water_z = water->height - water->dynamic_height_bias * fabsf(cam_z - water->height);
				float far_z = std::min<float>(std::max<float>(water->far_z, 32.0f), 1024.0f);
				bool has_bounds = (water->center_and_extents.k > 1.0f && water->center_and_extents.l > 1.0f);
				float min_x = cam_x - far_z;
				float max_x = cam_x + far_z;
				float min_y = cam_y - far_z;
				float max_y = cam_y + far_z;
				if (has_bounds)
				{
					min_x = std::min<float>(min_x, water->center_and_extents.i - water->center_and_extents.k);
					max_x = std::max<float>(max_x, water->center_and_extents.i + water->center_and_extents.k);
					min_y = std::min<float>(min_y, water->center_and_extents.j - water->center_and_extents.l);
					max_y = std::max<float>(max_y, water->center_and_extents.j + water->center_and_extents.l);
				}
				if (max_x > min_x + 0.5f && max_y > min_y + 0.5f)
				{
					int const kN = 24;
					g_world_vert_scratch.clear();
					g_world_idx_scratch.clear();
					g_world_vert_scratch.reserve((size_t)(kN + 1) * (size_t)(kN + 1));
					g_world_idx_scratch.reserve((size_t)kN * (size_t)kN * 6);
					float uv_sx = (fabsf(wmat->water_vc0[0]) > 0.01f) ? wmat->water_vc0[0] : 0.15f;
					float uv_sy = (fabsf(wmat->water_vc0[1]) > 0.01f) ? wmat->water_vc0[1] : 0.15f;
					for (int gy = 0; gy <= kN; gy++)
					{
						float ty = (float)gy / (float)kN;
						float py = has_bounds
							? (min_y + (max_y - min_y) * ty)
							: (cam_y + (ty * 2.0f - 1.0f) * (ty * 2.0f - 1.0f) * (ty * 2.0f - 1.0f) * far_z);
						for (int gx = 0; gx <= kN; gx++)
						{
							float tx = (float)gx / (float)kN;
							float px = has_bounds
								? (min_x + (max_x - min_x) * tx)
								: (cam_x + (tx * 2.0f - 1.0f) * (tx * 2.0f - 1.0f) * (tx * 2.0f - 1.0f) * far_z);
							vk_world_vertex v = {};
							v.px = px; v.py = py; v.pz = water_z;
							v.nx = 0.0f; v.ny = 0.0f; v.nz = 1.0f;
							v.tx = 1.0f; v.ty = 0.0f; v.tz = 0.0f;
							v.bx = 0.0f; v.by = 1.0f; v.bz = 0.0f;
							v.u0 = px * uv_sx;
							v.v0 = py * uv_sy;
							v.r = 1.0f; v.g = 1.0f; v.b = 1.0f; v.a = 1.0f;
							g_world_vert_scratch.push_back(v);
						}
					}
					for (int gy = 0; gy < kN; gy++)
					{
						for (int gx = 0; gx < kN; gx++)
						{
							uint32_t i0 = (uint32_t)(gy * (kN + 1) + gx);
							uint32_t i1 = i0 + 1;
							uint32_t i2 = i0 + (uint32_t)(kN + 1);
							uint32_t i3 = i2 + 1;
							g_world_idx_scratch.push_back(i0);
							g_world_idx_scratch.push_back(i1);
							g_world_idx_scratch.push_back(i3);
							g_world_idx_scratch.push_back(i0);
							g_world_idx_scratch.push_back(i3);
							g_world_idx_scratch.push_back(i2);
						}
					}
					float embm_m[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
					float sun_dir[3] = { 0.35f, 0.45f, 0.82f };
					oh2_water_compute_bump_matrix(render.camera.forward.i, render.camera.forward.j, water->rotate_offset, embm_m);
					oh2_water_compute_sun_dir(water->sun_direction_heading, water->sun_direction_pitch, sun_dir);
					vk_world_draw_params wdp = base;
					wdp.pipeline_mode = VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
					wdp.extra_flags = VK_WEXTRA_WATER_REFRACT | VK_WEXTRA_WATER_OCEAN;
					wdp.flags = ((wmat->bump_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_BUMP : 0u) |
						((wmat->envmap_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_CUBE_MAP : 0u);
					wdp.tex_bump = wmat->bump_vk;
					wdp.tex_envmap = wmat->envmap_vk;
					wdp.tex_detail0 = wmat->water_fresnel_vk;
					wdp.tex_diffuse = (wmat->water_2d_refl_vk >= VK_TEX_USER_FIRST) ? wmat->water_2d_refl_vk : wmat->water_2d_plane_vk;
					wdp.base_uv_scale[0] = 0.01f;
					wdp.base_uv_scale[1] = 0.01f;
					wdp.base_uv_scale[2] = -sun_dir[0];
					wdp.base_uv_scale[3] = -sun_dir[1];
					wdp.detail_scales[0] = embm_m[0];
					wdp.detail_scales[1] = embm_m[1];
					wdp.detail_scales[2] = water->reflection_bump_scale;
					wdp.detail_scales[3] = water->refraction_bump_scale;
					wdp.bump_illum_scales[0] = 1.0f;
					wdp.bump_illum_scales[1] = 1.0f;
					wdp.bump_illum_scales[2] = far_z;
					wdp.bump_illum_scales[3] = 0.0f;
					wdp.tint[0] = water->refraction_tint.red;
					wdp.tint[1] = water->refraction_tint.green;
					wdp.tint[2] = water->refraction_tint.blue;
					wdp.tint[3] = 0.90f;
					wdp.emissive_color[0] = water->reflection_tint.red;
					wdp.emissive_color[1] = water->reflection_tint.green;
					wdp.emissive_color[2] = water->reflection_tint.blue;
					wdp.emissive_color[3] = water->fresnel_scale;
					wdp.spec_color_str[0] = water->sun_spot_color.red;
					wdp.spec_color_str[1] = water->sun_spot_color.green;
					wdp.spec_color_str[2] = water->sun_spot_color.blue;
					wdp.spec_color_str[3] = water->sun_specular_power;
					uint32_t wbits = 0u;
					if (wmat->water_2d_refl_vk >= VK_TEX_USER_FIRST) wbits |= 1u;
					else if (wmat->water_2d_plane_vk >= VK_TEX_USER_FIRST) wbits |= 2u;
					if (wmat->water_fresnel_vk >= VK_TEX_USER_FIRST) wbits |= 4u;
					float hsum = water->horizon_color.red + water->horizon_color.green + water->horizon_color.blue;
					if (hsum > 0.01f)
					{
						uint32_t hr = (uint32_t)std::min<int>(255, std::max<int>(0, (int)(water->horizon_color.red * 255.0f + 0.5f)));
						uint32_t hg = (uint32_t)std::min<int>(255, std::max<int>(0, (int)(water->horizon_color.green * 255.0f + 0.5f)));
						uint32_t hb = (uint32_t)std::min<int>(255, std::max<int>(0, (int)(water->horizon_color.blue * 255.0f + 0.5f)));
						wdp.env_tint_para = (hr << 16) | (hg << 8) | hb;
						wbits |= 8u;
					}
					wdp.env_fresnel_packed = wbits;
					{
						uint32_t w_n = (uint32_t)VK_TEX_ADDR_WRAP | ((uint32_t)VK_TEX_ADDR_WRAP << 2);
						uint32_t c_n = (uint32_t)VK_TEX_ADDR_CLAMP | ((uint32_t)VK_TEX_ADDR_CLAMP << 2);
						wdp.sampler_addr_packed = 0x80000000u | (w_n << 0) | (c_n << 4) | (w_n << 8) | (c_n << 12) | (w_n << 16) | (c_n << 20);
					}
					wdp.render_time = (float)render_time_get();
					wdp.casts_shadow = false;
					vk_renderer_submit_3d_mesh(&wdp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
						g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
				}
			}
		}
	}

	/* 4.75) Native Weather (rain streaks, snow/ash/debris particles, wind background plates) */
	if (!game_is_ui_shell() && global_structure_bsp != NULL && render_weather_particle_systems_enabled)
	{
		c_weather_renderer::render_weather();
	}

	/* 5) Transparent geometry pass: object attachments (MGS2 light volumes, liquids, widgets), active effects, particle systems, beams, and contrails */
	{
		rasterizer_transparent_geometry_reset();
		rasterizer_transparent_geometry_begin();
		c_render_primitive_list::reset_primitive_list(_visibility_collection_type_camera);
		if (!game_is_ui_shell())
		{
			std::unordered_set<long> visited_objs;
			c_visibility_collection *cam_col = visibility_collection_get_global_camera_collection();
			if (cam_col && cam_col->get_objects())
			{
				long obj_count = cam_col->get_objects()->get_count();
				for (long oi = 0; oi < obj_count; oi++)
				{
					long obj_idx = cam_col->get_objects()->get_item((short)oi);
					unsigned long obj_flags = cam_col->get_objects()->get_flags((short)oi);
					visited_objs.insert(obj_idx);
					submit_visible_object_attachments_recurse(_visibility_collection_type_camera, obj_idx, obj_flags, 0);
				}
			}
			/* Model-less projectiles (e.g. plasma bolts) carry [MGS2] light volumes without a hlmt and can be culled from cam_col->get_objects(). */
			{
				c_object_iterator<object_datum> proj_it;
				proj_it.begin(_object_mask_projectile, 0);
				while (proj_it.next())
				{
					long pidx = proj_it.get_index();
					if (visited_objs.find(pidx) != visited_objs.end()) continue;
					long prev_attach = g_active_attachment_object_index;
					g_active_attachment_object_index = pidx;
					record_object_origin_for_interp(pidx);
					widgets_submit(_visibility_collection_type_camera, pidx, 0);
					render_submit_lens_flares_and_light_volumes(_visibility_collection_type_camera, pidx);
					g_active_attachment_object_index = prev_attach;
				}
			}
			liquid_render_submit_all();
			if (render_lens_flares_enabled)
			{
				/* Submits both lens flares and light-attached MGS2 light volumes. */
				lights_submit_lens_flares();
			}
			effects_render(render.player_window_index);
		}
		else
		{
			effects_ui_render(render.player_window_index);
		}
		if (render_particle_systems_enabled)
		{
			c_particle_system::submit_systems(false);
			c_particle_system::submit_systems(true);
		}
		if (render_contrails_enabled)
		{
			render_contrails_ground_mapped();
			render_contrails_media_mapped();
			render_contrails_normal();
		}
		rasterizer_transparent_geometry_draw();
		rasterizer_transparent_geometry_end();

		/* Drain opaque/overlay dynamic primitives (3D particle models & non-transparent beams) */
		c_render_primitive_list *fx_list = c_render_primitive_list::get_primitive_list_by_type(_render_primitive_list_type_visible);
		if (fx_list)
		{
			if (!fx_list->layer_is_empty(_render_layer_texaccum))
				fx_list->render_primitives(_render_primitive_list_type_visible, _render_layer_texaccum);
			if (!fx_list->layer_is_empty(_render_layer_overlay))
				fx_list->render_primitives(_render_primitive_list_type_visible, _render_layer_overlay);
			if (!fx_list->layer_is_empty(_render_layer_selfillumination))
				fx_list->render_primitives(_render_primitive_list_type_visible, _render_layer_selfillumination);
		}
	}

	/* 6) Lens flares & sun glow (using CPU raycast occlusion); light flares were submitted in Step 5 */
	if (render_lens_flares_enabled && !game_is_ui_shell())
	{
		render_sky_submit_lens_flares();
		rasterizer_lens_flares_submit_occlusion_tests();
		rasterizer_occlusion_update_visibility_test_results();
		rasterizer_lens_flares_draw();
	}

	/* 7) Directional / character orthographic shadow frustum (single-view) */
	if (render_globals.player_window_count <= 1)
	{
		real_vector3d sdir = (shadow_dir_weight > 0.05f)
			? shadow_dir_acc
			: real_vector3d{ base.light_dir[0], base.light_dir[1], base.light_dir[2] };
		normalize_vec3(sdir, 0.35f, 0.45f, 0.82f);
		if (sdir.k < 0.35f)
		{
			sdir.k = 0.35f;
			normalize_vec3(sdir, 0.35f, 0.45f, 0.82f);
		}
		real_vector3d fwd = render.camera.forward;
		normalize_vec3(fwd, 1.0f, 0.0f, 0.0f);
		real_point3d center = {
			render.camera.position.x + fwd.i * 4.5f,
			render.camera.position.y + fwd.j * 4.5f,
			render.camera.position.z + fwd.k * 4.5f
		};
		/* Light basis: light looks along -sdir */
		real_vector3d lz = { -sdir.i, -sdir.j, -sdir.k };
		real_vector3d up_ref = (fabsf(lz.k) > 0.9f) ? real_vector3d{ 0.0f, 1.0f, 0.0f } : real_vector3d{ 0.0f, 0.0f, 1.0f };
		real_vector3d lx = {
			up_ref.j * lz.k - up_ref.k * lz.j,
			up_ref.k * lz.i - up_ref.i * lz.k,
			up_ref.i * lz.j - up_ref.j * lz.i
		};
		normalize_vec3(lx, 1.0f, 0.0f, 0.0f);
		real_vector3d ly = {
			lz.j * lx.k - lz.k * lx.j,
			lz.k * lx.i - lz.i * lx.k,
			lz.i * lx.j - lz.j * lx.i
		};
		normalize_vec3(ly, 0.0f, 1.0f, 0.0f);

		float half_ext = g_shadowbuffer_state.has_cinematic_bounds
			? std::min<float>(24.0f, std::max<float>(4.0f, g_shadowbuffer_state.cinematic_half_ext))
			: 12.0f;
		float z_near = -30.0f, z_far = 30.0f;
		float tx = -(lx.i * center.x + lx.j * center.y + lx.k * center.z);
		float ty = -(ly.i * center.x + ly.j * center.y + ly.k * center.z);
		float tz = -(lz.i * center.x + lz.j * center.y + lz.k * center.z);
		float sx = 1.0f / half_ext;
		float sy = -1.0f / half_ext; /* Vulkan Y flip */
		float sz = 1.0f / (z_far - z_near);
		float light_vp[16] = {
			lx.i * sx, ly.i * sy, lz.i * sz, 0.0f,
			lx.j * sx, ly.j * sy, lz.j * sz, 0.0f,
			lx.k * sx, ly.k * sy, lz.k * sz, 0.0f,
			tx * sx,   ty * sy,   (tz - z_near) * sz, 1.0f
		};
		float shadow_darkening = g_shadowbuffer_state.blur_requested ? 0.16f : 0.20f;
		vk_renderer_set_world_shadow(light_vp, shadow_darkening, 0.0025f);
		g_shadowbuffer_state.blur_requested = false;
	}

	vk_renderer_end_world_view();
}

static void submit_ui_3d_view(void)
{
	if (!vk_renderer_is_initialized()) return;
	vk_world_draw_params base = {};
	base.obj_light_index = -1;
	base.render_time = (float)render_time_get();
	if (!build_view_proj_matrix(base.view_proj, base.camera_pos)) return;

	float vw = g_main_ui_vp_w > 1.0f ? g_main_ui_vp_w : 640.0f;
	float vh = g_main_ui_vp_h > 1.0f ? g_main_ui_vp_h : 480.0f;
	float vp_norm[4] = {
		(float)render.camera.viewport_bounds.x0 / vw,
		(float)render.camera.viewport_bounds.y0 / vh,
		(float)render.camera.viewport_bounds.x1 / vw,
		(float)render.camera.viewport_bounds.y1 / vh
	};

	base.fog_density = 0.0f;
	base.light_dir[0] = 0.35f;
	base.light_dir[1] = -0.75f;
	base.light_dir[2] = 0.55f;
	base.tint[0] = base.tint[1] = base.tint[2] = base.tint[3] = 1.0f;

	unsigned short vis_count = render_visible_geometry_get_section_count_private(_visibility_collection_type_camera);
	if (vis_count == 0) return;

	vk_renderer_begin_ui_3d_pass(&base, vp_norm);
	vk_obj_light ui_ol = {};
	ui_ol.ambient[0] = 0.24f; ui_ol.ambient[1] = 0.26f; ui_ol.ambient[2] = 0.30f; ui_ol.ambient[3] = 1.0f;
	ui_ol.key_dir[0] = 0.35f; ui_ol.key_dir[1] = -0.75f; ui_ol.key_dir[2] = 0.55f;
	ui_ol.key_col[0] = 0.95f; ui_ol.key_col[1] = 0.92f; ui_ol.key_col[2] = 0.86f;
	ui_ol.rim_dir[0] = -0.55f; ui_ol.rim_dir[1] = 0.65f; ui_ol.rim_dir[2] = 0.40f;
	ui_ol.rim_col[0] = 0.32f; ui_ol.rim_col[1] = 0.44f; ui_ol.rim_col[2] = 0.62f;
	base.obj_light_index = vk_renderer_add_world_obj_light(&ui_ol);
	/* Track dominant directional light for 1024x1024 shadow mapping */
	real_vector3d shadow_dir_acc = { 0.0f, 0.0f, 0.0f };
	float shadow_dir_weight = 0.0f;
	/* Deduplicate vk_obj_light entries per object so large scenes (e.g. High Charity council) never overflow 128 slots. */
	std::unordered_map<shader_extern_info const *, int32_t> frame_obj_light_map;

	for (short vi = 0; vi < (short)vis_count; vi++)
	{
		s_render_visible_section const *vs = render_visible_geometry_get_section(vi);
		if (!vs || vs->geometry_index == NONE) continue;

		geometry_section *gsec = render_visible_geometry_get_geometry_section(vi, false, true);
		if (!gsec) continue;
		geometry_section_info const *sinfo = render_visible_geometry_get_geometry_section_info(vi, false);
		render_model_definition const *rm = (render_model_definition const *)safe_tag_get(RENDER_MODEL_DEFINITION_TAG, vs->geometry_index);
		if (!rm) continue;

		geometry_compression_info const *comp = (rm->compression_info.count > 0)
			? TAG_BLOCK_GET_ELEMENT(&rm->compression_info, 0, geometry_compression_info) : NULL;
		s_model_skinning const *skinning = (vs->skinning_memory_index != NONE)
			? (s_model_skinning const *)rasterizer_memory_get(vs->skinning_memory_index) : NULL;
		long rigid_node_idx = (vs->section_index < (unsigned long)rm->sections.count)
			? TAG_BLOCK_GET_ELEMENT(&rm->sections, vs->section_index, render_model_section)->rigid_node_index : NONE;

		bool hvl = false, hid = false;
		if (unpack_geometry_section_vertices(gsec, sinfo, comp, vs->world_transform, skinning, rigid_node_idx, vs->region_index,
			NULL, 0, NULL, 0, NULL, NULL, hvl, hid, g_world_vert_scratch, 0, false, true))
		{
			long ui_effect_shader = render_visible_geometry_get_section_effect_private(vi);
			submit_geometry_section_parts(gsec, &rm->materials, base, false, true, 0, false, false, vs->alpha, true, vs->extern_info, false, ui_effect_shader);
		}
	}
	vk_renderer_end_ui_3d_pass();
}

/* ---------- Native particle billboard batching & contrails (replacing M1 stubs) */

struct s_particle_batch_state
{
	bool active;
	long billboard_type;
	int diffuse_vk;
	bool is_additive;
	bool is_add_one_one;
	bool is_premult_alpha;
	bool is_luma_only;
	bool is_distortion;
	bool has_crossfade;
	real_matrix4x3 local_to_world;
	bool has_xform;
	std::vector<vk_world_vertex> verts;
	std::vector<uint32_t> indices;
};

static s_particle_batch_state g_particle_batch;
static uint64_t g_particle_groups_submitted = 0;
static uint64_t g_particle_quads_submitted = 0;
static uint64_t g_particle_models_drawn = 0;
static uint64_t g_beams_drawn = 0;
static uint64_t g_contrails_submitted = 0;
static uint64_t g_decals_drawn = 0;
static uint64_t g_lens_flares_drawn = 0;
static uint64_t g_widgets_submitted = 0;
static uint64_t g_widget_sprites_drawn = 0;
static uint64_t g_lf_proj_calls = 0;
static uint64_t g_lf_proj_ok = 0;
static uint64_t g_lf_vis_tests = 0;
static uint64_t g_lf_vis_open = 0;
static uint64_t g_lf_tex_calls = 0;
static uint64_t g_lf_tex_ok = 0;

/* ---------- Native World Decals (replacing M1 stubs) */

enum { k_max_decal_vb_slots = 1024 };
struct s_decal_vb_slot
{
	bool in_use;
	long decal_index;
	std::vector<byte> bytes;
};
static s_decal_vb_slot g_decal_vb_slots[k_max_decal_vb_slots];
static long g_active_decal_layer = _decal_layer_lit_alpha_blend;

void rasterizer_decals_flush(void);

static bool evict_oldest_non_permanent_decal(void)
{
	if (!global_decal_data || !global_decal_data->valid) return false;
	long oldest_unlocked = NONE;
	long oldest_unlocked_time = 0x7FFFFFFF;
	long oldest_any = NONE;
	long oldest_any_time = 0x7FFFFFFF;

	c_data_iterator<decal_datum> it;
	it.begin(global_decal_data);
	while (it.next())
	{
		decal_datum const *d = it.get_datum();
		long idx = it.get_index();
		if (!d || d->master_decal_index != idx) continue;
		if (TEST_BIT(d->flags, _decal_permanent_bit)) continue;
		if (d->creation_time < oldest_any_time)
		{
			oldest_any_time = d->creation_time;
			oldest_any = idx;
		}
		if (!TEST_BIT(d->flags, _decal_locked_bit) && d->creation_time < oldest_unlocked_time)
		{
			oldest_unlocked_time = d->creation_time;
			oldest_unlocked = idx;
		}
	}

	long victim = (oldest_unlocked != NONE) ? oldest_unlocked : oldest_any;
	if (victim == NONE) return false;
	for (long i = 0; i < k_max_decal_vb_slots; i++)
	{
		if (g_decal_vb_slots[i].decal_index == victim)
		{
			g_decal_vb_slots[i].in_use = false;
			g_decal_vb_slots[i].decal_index = NONE;
			g_decal_vb_slots[i].bytes.clear();
		}
	}
	decal_delete(victim);
	return true;
}

void rasterizer_decals_update_function_pointers(long)
{
	/* After loading a saved game, decal datums survive in game_state while CPU VB slots do not.
	 * Drop non-permanent orphaned decals so global_decal_data never wedges at 1024/1024. */
	rasterizer_decals_flush();
	if (!global_decal_data || !global_decal_data->valid) return;
	std::vector<long> to_delete;
	c_data_iterator<decal_datum> it;
	it.begin(global_decal_data);
	while (it.next())
	{
		decal_datum const *d = it.get_datum();
		long idx = it.get_index();
		if (!d || d->master_decal_index != idx) continue;
		if (TEST_BIT(d->flags, _decal_permanent_bit)) continue;
		if (d->cache_index < 0 || d->cache_index >= k_max_decal_vb_slots || !g_decal_vb_slots[d->cache_index].in_use)
		{
			to_delete.push_back(idx);
		}
	}
	for (size_t i = 0; i < to_delete.size(); i++)
	{
		decal_delete(to_delete[i]);
	}
}
void rasterizer_decal_update_index(long decal_index)
{
	if (!global_decal_data || !global_decal_data->valid || decal_index == NONE) return;
	decal_datum const *d = (decal_datum const *)datum_try_and_get(global_decal_data, decal_index);
	if (d && d->master_decal_index == decal_index && d->cache_index >= 0 && d->cache_index < k_max_decal_vb_slots)
	{
		g_decal_vb_slots[d->cache_index].decal_index = decal_index;
	}
}
void rasterizer_decal_check_index(long) {}
void rasterizer_decal_vertices_begin_update(void) {}
void rasterizer_decal_vertices_end_update(void) {}
void rasterizer_decal_vertices_unlock(void) {}

void rasterizer_decal_clear_at_cache_index(long cache_index)
{
	if (cache_index >= 0 && cache_index < k_max_decal_vb_slots)
	{
		g_decal_vb_slots[cache_index].in_use = false;
		g_decal_vb_slots[cache_index].decal_index = NONE;
		g_decal_vb_slots[cache_index].bytes.clear();
	}
}

long rasterizer_decal_vertices_new(long cache_size)
{
	if (cache_size <= 0 || cache_size > 65536) return NONE;
	if (global_decal_data && global_decal_data->valid &&
		global_decal_data->actual_count >= global_decal_data->maximum_count - 1)
	{
		evict_oldest_non_permanent_decal();
	}
	for (long pass = 0; pass < 2; pass++)
	{
		for (long i = 0; i < k_max_decal_vb_slots; i++)
		{
			if (!g_decal_vb_slots[i].in_use)
			{
				g_decal_vb_slots[i].in_use = true;
				g_decal_vb_slots[i].decal_index = NONE;
				g_decal_vb_slots[i].bytes.assign((size_t)cache_size, 0);
				return i;
			}
		}
		if (pass == 0 && !evict_oldest_non_permanent_decal()) break;
	}
	return NONE;
}

void *rasterizer_decal_vertices_lock(long cache_index, long cache_size)
{
	if (cache_index < 0 || cache_index >= k_max_decal_vb_slots || !g_decal_vb_slots[cache_index].in_use)
		return NULL;
	if (cache_size > 0 && (size_t)cache_size > g_decal_vb_slots[cache_index].bytes.size())
		return NULL;
	return g_decal_vb_slots[cache_index].bytes.data();
}

void rasterizer_decal_vertices_delete(long cache_index)
{
	long di = (cache_index >= 0 && cache_index < k_max_decal_vb_slots) ? g_decal_vb_slots[cache_index].decal_index : NONE;
	rasterizer_decal_clear_at_cache_index(cache_index);
	if (di != NONE && global_decal_data && global_decal_data->valid &&
		datum_try_and_get(global_decal_data, di) != NULL)
	{
		decal_delete(di);
	}
}

void rasterizer_decals_flush(void)
{
	for (long i = 0; i < k_max_decal_vb_slots; i++)
	{
		g_decal_vb_slots[i].in_use = false;
		g_decal_vb_slots[i].decal_index = NONE;
		g_decal_vb_slots[i].bytes.clear();
	}
}

void rasterizer_decals_initialize(void) { rasterizer_decals_flush(); }
void rasterizer_decals_dispose(void) { rasterizer_decals_flush(); }
void rasterizer_decals_initialize_for_new_map(void)
{
	rasterizer_decals_flush();
	ensure_persistent_loading_textures_cached();
	vk_renderer_loading_update(port_get_config()->current_map, 0.88f, "INITIALIZING WORLD...");
}
void rasterizer_decals_dispose_from_old_map(void)
{
	ensure_persistent_loading_textures_cached();
	vk_renderer_loading_begin(port_get_config()->current_map, "PREPARING NEXT LEVEL...");
	rasterizer_clear_map_caches();
	rasterizer_decals_flush();
}

void rasterizer_decals_begin(long layer)
{
	g_active_decal_layer = layer;
}

void rasterizer_decals_draw(long cluster_index, short)
{
	if (!rasterizer_debug_options.decals) return;
	if (!vk_renderer_is_initialized() || !global_decal_data || cluster_index < 0) return;
	if (g_active_decal_layer < 0 || g_active_decal_layer >= k_decal_layer_count) return;
	if (g_active_decal_layer == _decal_layer_error) return;

	short cur_frame = (short)render_globals.view_index;
	for (long di = decal_get_first_decal_index((short)cluster_index, (short)g_active_decal_layer); di != NONE; )
	{
		decal_datum *d = decal_get(di);
		if (!d) break;
		long next_di = d->next_decal_index;
		decal_datum *master = (d->master_decal_index != NONE) ? decal_get(d->master_decal_index) : d;
		if (master && master->last_rendered_frame_index != cur_frame &&
			master->quad_count > 0 && master->cache_index >= 0 && master->cache_index < k_max_decal_vb_slots &&
			g_decal_vb_slots[master->cache_index].in_use && master->definition_index != NONE)
		{
			master->last_rendered_frame_index = cur_frame;
			decal_definition const *def = (decal_definition const *)safe_tag_get(DECAL_DEFINITION_TAG, master->definition_index);
			if (def && def->shader.map.index != NONE)
			{
				int tex_vk = resolve_bitmap_group_vk_texture(def->shader.map.index, master->bitmap_index >= 0 ? master->bitmap_index : 0, true, false);
				size_t needed = (size_t)master->quad_count * 4 * sizeof(decal_vertex);
				if (tex_vk >= VK_TEX_USER_FIRST && g_decal_vb_slots[master->cache_index].bytes.size() >= needed)
				{
					decal_vertex const *dvs = (decal_vertex const *)g_decal_vb_slots[master->cache_index].bytes.data();
					float r, g, b, a;
					unpack_pixel32(master->color, r, g, b, a);
					bool is_lit = (g_active_decal_layer == _decal_layer_lit_alpha_blend_prelight || g_active_decal_layer == _decal_layer_lit_alpha_blend);

					g_world_vert_scratch.clear();
					g_world_idx_scratch.clear();
					g_world_vert_scratch.reserve((size_t)master->quad_count * 4);
					g_world_idx_scratch.reserve((size_t)master->quad_count * 6);
					for (short q = 0; q < master->quad_count; q++)
					{
						uint32_t bv = (uint32_t)(q * 4);
						for (int k = 0; k < 4; k++)
						{
							decal_vertex const &dv = dvs[bv + k];
							float u = std::min<float>(1.0f, std::max<float>(0.0f, (float)(dv.texcoord & 0x7FFu) / 1023.5f));
							float v_tc = std::min<float>(1.0f, std::max<float>(0.0f, (float)((dv.texcoord >> 11) & 0x7FFu) / 1023.5f));
							float bright = std::min<float>(1.0f, std::max<float>(0.15f, (float)((dv.texcoord >> 22) & 0x3FFu) / 511.5f));
							real_vector3d to_cam = {
								render.camera.position.x - dv.position.x,
								render.camera.position.y - dv.position.y,
								render.camera.position.z - dv.position.z
							};
							normalize_vec3(to_cam, 0.0f, 0.0f, 1.0f);
							vk_world_vertex wv = {};
							wv.px = dv.position.x + to_cam.i * 0.004f;
							wv.py = dv.position.y + to_cam.j * 0.004f;
							wv.pz = dv.position.z + to_cam.k * 0.004f;
							wv.nx = to_cam.i; wv.ny = to_cam.j; wv.nz = to_cam.k;
							wv.tx = 1.0f; wv.by = 1.0f;
							wv.u0 = u; wv.v0 = v_tc;
							float bm = is_lit ? bright : 1.0f;
							wv.r = r * bm; wv.g = g * bm; wv.b = b * bm; wv.a = a;
							g_world_vert_scratch.push_back(wv);
						}
						g_world_idx_scratch.push_back(bv + 0); g_world_idx_scratch.push_back(bv + 1); g_world_idx_scratch.push_back(bv + 2);
						g_world_idx_scratch.push_back(bv + 0); g_world_idx_scratch.push_back(bv + 2); g_world_idx_scratch.push_back(bv + 3);
					}
					vk_world_draw_params dp = {};
					if (build_view_proj_matrix(dp.view_proj, dp.camera_pos))
					{
						dp.tex_diffuse = tex_vk;
						dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
						if (g_active_decal_layer == _decal_layer_add)
						{
							dp.pipeline_mode = VK_WORLD_DECAL_ADD;
							dp.flags |= VK_WFLAG_IS_ADDITIVE;
						}
						else if (g_active_decal_layer == _decal_layer_double_multiply)
						{
							dp.pipeline_mode = VK_WORLD_DECAL_DOUBLE_MUL;
							dp.flags |= VK_WFLAG_IS_DECAL_DOUBLE_MUL;
						}
						else if (g_active_decal_layer == _decal_layer_multiply)
						{
							dp.pipeline_mode = VK_WORLD_DECAL_MUL;
							dp.flags |= VK_WFLAG_IS_DECAL_MUL;
						}
						else if (g_active_decal_layer == _decal_layer_max)
						{
							dp.pipeline_mode = VK_WORLD_DECAL_MAX;
							dp.flags |= VK_WFLAG_IS_DECAL_MAX;
						}
						else
						{
							dp.pipeline_mode = VK_WORLD_DECAL_ALPHA;
						}
						dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
						dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
						dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
						dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
						/* Match Xbox rasterizer_xbox_decals.cpp:354-355 (D3DTADDRESS_CLAMP on U & V) */
						dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
						vk_renderer_submit_3d_mesh(&dp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
							g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
						g_decals_drawn++;
					}
				}
			}
		}
		di = next_di;
	}
}

void rasterizer_decals_end(void) {}

/* ---------- Milestone 3 (v0.22.0): Decorators, Fog, Shadow Buffer, Bloom Overrides, UI Progress & Scope Copy */

static double get_rasterizer_time_sec(void)
{
	LARGE_INTEGER now = {};
	LARGE_INTEGER freq = {};
	if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0 && QueryPerformanceCounter(&now))
	{
		return (double)now.QuadPart / (double)freq.QuadPart;
	}
	return (double)GetTickCount() * 0.001;
}

static bool decorator_validate_render_data(long user_data, s_decorator_group const **out_group, c_decorator_cache_block const **out_cache, c_decorator_set_definition const **out_set, s_visible_cell const **out_cell)
{
	if (!global_structure_bsp || global_structure_bsp->decorator_placement.count <= 0 || !global_structure_bsp->decorator_placement.address)
		return false;
	if (!global_scenario || !global_scenario->decorator_palette.address || global_scenario->decorator_palette.count <= 0)
		return false;

	s_decorator_render_data rd;
	rd.value = user_data;
	long vis_count = c_decorator_placement_definition::get_visible_cell_count();
	if ((long)rd.visible_cell_index >= vis_count) return false;

	c_decorator_placement_definition const &placement_def = c_decorator_placement_definition::get();
	s_visible_cell const &vis_cell = c_decorator_placement_definition::get_visible_cell((long)rd.visible_cell_index);
	s_decorator_group const &group = placement_def.get_decorator_group((long)rd.group_index);
	if (group.placement_count <= 0) return false;
	if (group.decorator_set_index < 0 || group.decorator_set_index >= global_scenario->decorator_palette.count) return false;

	tag_reference const *set_ref = TAG_BLOCK_GET_ELEMENT(&global_scenario->decorator_palette, group.decorator_set_index, tag_reference);
	if (!set_ref || set_ref->index == NONE) return false;

	c_decorator_cache_block const &cache_block = placement_def.get_decorator_cache_block(group.m_decorator_cache_block_index);
	if (!cache_block.loaded_in_cache()) return false;

	c_decorator_set_definition const *set_def = c_decorator_set_definition::get(set_ref->index);
	if (!set_def || group.class_index >= set_def->get_class_count()) return false;

	if (out_group) *out_group = &group;
	if (out_cache) *out_cache = &cache_block;
	if (out_set) *out_set = set_def;
	if (out_cell) *out_cell = &vis_cell;
	return true;
}

static int resolve_decorator_shader_diffuse_vk(long shader_index, long sprite_index, float out_uv_rect[4])
{
	if (out_uv_rect)
	{
		out_uv_rect[0] = 0.0f; out_uv_rect[1] = 0.0f; out_uv_rect[2] = 1.0f; out_uv_rect[3] = 1.0f;
	}
	if (shader_index == NONE) return 0;
	s_shader_definition const *sh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index);
	if (!sh || !sh->postprocess_definition.address || sh->postprocess_definition.count <= 0) return 0;
	s_shader_postprocess_definition_new const *pp =
		TAG_BLOCK_GET_ELEMENT(&sh->postprocess_definition, 0, s_shader_postprocess_definition_new);
	if (!pp) return 0;
	if (pp->bitmaps.address && pp->bitmaps.count > 0)
	{
		s_shader_postprocess_bitmap_new const *bm = TAG_BLOCK_GET_ELEMENT(&pp->bitmaps, 0, s_shader_postprocess_bitmap_new);
		if (bm && bm->bitmap_group_index != NONE)
		{
			long sub_idx = bm->bitmap_index >= 0 ? bm->bitmap_index : 0;
			if (out_uv_rect && sprite_index >= 0)
			{
				bitmap_group const *grp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bm->bitmap_group_index);
				if (grp && grp->sequences.count > 0 && grp->sequences.address)
				{
					bitmap_group_sequence const *seq = TAG_BLOCK_GET_ELEMENT(&grp->sequences, 0, bitmap_group_sequence);
					if (seq && seq->sprites.count > 0 && seq->sprites.address)
					{
						long sp_i = sprite_index;
						if (sp_i >= seq->sprites.count) sp_i = sp_i % seq->sprites.count;
						bitmap_group_sprite const *sp = TAG_BLOCK_GET_ELEMENT(&seq->sprites, sp_i, bitmap_group_sprite);
						if (sp && sp->bounds.x1 > sp->bounds.x0 && sp->bounds.y1 > sp->bounds.y0)
						{
							out_uv_rect[0] = sp->bounds.x0;
							out_uv_rect[1] = sp->bounds.y0;
							out_uv_rect[2] = sp->bounds.x1;
							out_uv_rect[3] = sp->bounds.y1;
							if (sp->bitmap_index >= 0 && sp->bitmap_index < grp->bitmaps.count) sub_idx = sp->bitmap_index;
						}
					}
				}
			}
			return resolve_bitmap_group_vk_texture(bm->bitmap_group_index, sub_idx, true, false);
		}
	}
	return 0;
}

static void append_decorator_quad(
	std::vector<vk_world_vertex> &verts,
	std::vector<uint32_t> &indices,
	real_point3d const &base_pos,
	real_vector3d const &right,
	real_vector3d const &up,
	float half_w,
	float height,
	float const uv_rect[4],
	float r, float g, float b, float a)
{
	uint32_t bv = (uint32_t)verts.size();
	/* Upward hemispherical normal so grass/foliage never turns dark when viewed backlit */
	real_vector3d nrm = up;
	normalize_vec3(nrm, 0.0f, 0.0f, 1.0f);

	float u0 = uv_rect ? uv_rect[0] : 0.0f;
	float v0 = uv_rect ? uv_rect[1] : 0.0f;
	float u1 = uv_rect ? uv_rect[2] : 1.0f;
	float v1 = uv_rect ? uv_rect[3] : 1.0f;

	vk_world_vertex v[4] = {};
	float sx[4] = { -half_w, half_w, half_w, -half_w };
	float sy[4] = { 0.0f, 0.0f, height, height };
	float us[4] = { u0, u1, u1, u0 };
	float vs[4] = { v1, v1, v0, v0 };
	for (int k = 0; k < 4; k++)
	{
		v[k].px = base_pos.x + right.i * sx[k] + up.i * sy[k];
		v[k].py = base_pos.y + right.j * sx[k] + up.j * sy[k];
		v[k].pz = base_pos.z + right.k * sx[k] + up.k * sy[k];
		v[k].nx = nrm.i; v[k].ny = nrm.j; v[k].nz = nrm.k;
		v[k].tx = right.i; v[k].ty = right.j; v[k].tz = right.k;
		v[k].bx = up.i; v[k].by = up.j; v[k].bz = up.k;
		v[k].u0 = us[k]; v[k].v0 = vs[k];
		v[k].r = r; v[k].g = g; v[k].b = b; v[k].a = a;
		verts.push_back(v[k]);
	}
	indices.push_back(bv + 0); indices.push_back(bv + 1); indices.push_back(bv + 2);
	indices.push_back(bv + 0); indices.push_back(bv + 2); indices.push_back(bv + 3);
}

static bool append_decorator_model_mesh(
	c_decorator_set_definition const *set_def,
	long model_index,
	real_matrix4x3 const &xform,
	float scale,
	real_vector3d const &up_v,
	float cr, float cg, float cb,
	std::vector<vk_world_vertex> &verts,
	std::vector<uint32_t> &indices)
{
	if (!set_def || !set_def->loaded_in_cache() || model_index < 0 || model_index >= set_def->get_model_count())
		return false;
	c_decorator_model_definition const &mdl = set_def->get_model(model_index);
	word const *dindices = set_def->get_indices();
	rasterizer_vertex_buffer const *dvb = set_def->get_vertex_buffer();
	if (!dindices || !dvb || !dvb->base_address || dvb->stride == 0 || dvb->count == 0)
		return false;
	long icnt = (long)mdl.get_index_count();
	long istart = (long)mdl.get_index_start();
	if (icnt < 3 || istart < 0) return false;

	int pos_off = 0, pos_fmt = _vertex_element_type_float3;
	int nrm_off = -1, nrm_fmt = -1;
	int uv_off = -1, uv_fmt = -1;
	if (dvb->type > _rasterizer_vertex_declaration_none && dvb->type < NUMBER_OF_RASTERIZER_VERTEX_DECLARATIONS)
	{
		rasterizer_vertex_declaration const *decl = rasterizer_vertex_get_declaration(dvb->type);
		if (decl)
		{
			int cursor = 0;
			for (int mi = 0; mi < MAXIMUM_REGISTER_MAPPINGS_PER_VERTEX_DECLARATION; mi++)
			{
				rasterizer_vertex_register_mapping const &m = decl->register_mappings[mi];
				if (m.attribute == _rasterizer_vertex_attribute_terminator) break;
				if (m.attribute == _rasterizer_vertex_attribute_skip_bytes) { cursor += (int)m.format; continue; }
				int esz = (int)rasterizer_vertex_get_stride_from_format(m.format);
				if (m.attribute == _rasterizer_vertex_attribute_position) { pos_off = cursor; pos_fmt = m.format; }
				else if (m.attribute == _rasterizer_vertex_attribute_normal) { nrm_off = cursor; nrm_fmt = m.format; }
				else if (m.attribute == _rasterizer_vertex_attribute_texcoord && uv_off < 0) { uv_off = cursor; uv_fmt = m.format; }
				cursor += esz;
			}
		}
	}

	uint8_t const *vbase = (uint8_t const *)dvb->base_address + dvb->default_vertex_offset_bytes;
	uint32_t bv = (uint32_t)verts.size();
	uint32_t max_v = 0;
	for (long ii = 0; ii < icnt; ii++)
	{
		word idx = dindices[istart + ii];
		if (idx >= dvb->count) return false;
		if (idx > max_v) max_v = idx;
	}
	uint16_t min_v = dindices[istart];
	for (long ii = 1; ii < icnt; ii++)
	{
		if (dindices[istart + ii] < min_v) min_v = dindices[istart + ii];
	}
	if (max_v < min_v || (max_v - min_v) > 1024) return false;

	for (uint32_t vi = min_v; vi <= max_v; vi++)
	{
		uint8_t const *vp = vbase + (size_t)vi * dvb->stride;
		real_point3d lp = { 0.0f, 0.0f, 0.0f };
		if (pos_fmt == _vertex_element_type_float3 && (uint32_t)(pos_off + 12) <= dvb->stride)
		{
			memcpy(&lp.x, vp + pos_off + 0, 4);
			memcpy(&lp.y, vp + pos_off + 4, 4);
			memcpy(&lp.z, vp + pos_off + 8, 4);
		}
		else if ((pos_fmt == _vertex_element_type_normalized_short3 || pos_fmt == _vertex_element_type_short3) && (uint32_t)(pos_off + 6) <= dvb->stride)
		{
			short sx, sy, sz;
			memcpy(&sx, vp + pos_off + 0, 2); memcpy(&sy, vp + pos_off + 2, 2); memcpy(&sz, vp + pos_off + 4, 2);
			lp.x = (float)sx / 32767.0f; lp.y = (float)sy / 32767.0f; lp.z = (float)sz / 32767.0f;
		}
		lp.x *= scale; lp.y *= scale; lp.z *= scale;
		real_point3d wp;
		matrix4x3_transform_point(&xform, &lp, &wp);

		real_vector3d nrm = up_v;
		if (nrm_off >= 0)
		{
			real_vector3d ln = { 0.0f, 0.0f, 1.0f };
			if (nrm_fmt == _vertex_element_type_float3 && (uint32_t)(nrm_off + 12) <= dvb->stride)
			{
				memcpy(&ln.i, vp + nrm_off + 0, 4); memcpy(&ln.j, vp + nrm_off + 4, 4); memcpy(&ln.k, vp + nrm_off + 8, 4);
			}
			else if (nrm_fmt == _vertex_element_type_normalized_packed3 && (uint32_t)(nrm_off + 4) <= dvb->stride)
			{
				unsigned long pk = 0; memcpy(&pk, vp + nrm_off, 4);
				uncompress_int32_to_real_vector3d(pk, &ln);
			}
			real_vector3d wn;
			matrix4x3_transform_vector(&xform, &ln, &wn);
			nrm.i = wn.i * 0.5f + up_v.i * 0.5f;
			nrm.j = wn.j * 0.5f + up_v.j * 0.5f;
			nrm.k = wn.k * 0.5f + up_v.k * 0.5f;
			normalize_vec3(nrm, 0.0f, 0.0f, 1.0f);
		}

		float u = 0.0f, v = 0.0f;
		if (uv_off >= 0)
		{
			if (uv_fmt == _vertex_element_type_float2 && (uint32_t)(uv_off + 8) <= dvb->stride)
			{
				memcpy(&u, vp + uv_off + 0, 4); memcpy(&v, vp + uv_off + 4, 4);
			}
			else if ((uv_fmt == _vertex_element_type_normalized_short2 || uv_fmt == _vertex_element_type_short2) && (uint32_t)(uv_off + 4) <= dvb->stride)
			{
				short su, sv;
				memcpy(&su, vp + uv_off + 0, 2); memcpy(&sv, vp + uv_off + 2, 2);
				u = (float)su / 32767.0f; v = (float)sv / 32767.0f;
			}
		}

		vk_world_vertex ov = {};
		ov.px = wp.x; ov.py = wp.y; ov.pz = wp.z;
		ov.nx = nrm.i; ov.ny = nrm.j; ov.nz = nrm.k;
		ov.tx = 1.0f; ov.by = 1.0f;
		ov.u0 = u; ov.v0 = v;
		ov.r = cr; ov.g = cg; ov.b = cb; ov.a = 1.0f;
		verts.push_back(ov);
	}
	for (long ii = 0; ii + 2 < icnt; ii += 3)
	{
		indices.push_back(bv + (uint32_t)(dindices[istart + ii + 0] - min_v));
		indices.push_back(bv + (uint32_t)(dindices[istart + ii + 1] - min_v));
		indices.push_back(bv + (uint32_t)(dindices[istart + ii + 2] - min_v));
	}
	return true;
}

static void submit_world_decorators(vk_world_draw_params const &base)
{
	if (!vk_renderer_is_initialized() || !global_structure_bsp || !global_scenario) return;
	if (global_structure_bsp->decorator_placement.count <= 0 || !global_structure_bsp->decorator_placement.address) return;
	if (global_scenario->decorator_palette.count <= 0 || !global_scenario->decorator_palette.address) return;

	c_decorator_placement_definition const &placement_def = c_decorator_placement_definition::get();
	placement_def.process_visibility(&render.camera);
	long vis_cells = c_decorator_placement_definition::get_visible_cell_count();
	if (vis_cells <= 0) return;

	real_vector3d cam_fwd = render.camera.forward;
	normalize_vec3(cam_fwd, 1.0f, 0.0f, 0.0f);
	real_vector3d cam_up = render.camera.up;
	normalize_vec3(cam_up, 0.0f, 0.0f, 1.0f);
	real_vector3d cam_right = {
		cam_fwd.j * cam_up.k - cam_fwd.k * cam_up.j,
		cam_fwd.k * cam_up.i - cam_fwd.i * cam_up.k,
		cam_fwd.i * cam_up.j - cam_fwd.j * cam_up.i
	};
	normalize_vec3(cam_right, 0.0f, 1.0f, 0.0f);

	const long k_max_decorator_quads_per_frame = 24576;
	long quads_this_frame = 0;

	/* Sort visible cells near-to-far so close/mid grass is never starved by distant octree order. */
	struct s_sorted_dec_cell { long vi; float dist_sq; };
	std::vector<s_sorted_dec_cell> sorted_cells;
	sorted_cells.reserve((size_t)vis_cells);
	for (long vi = 0; vi < vis_cells; vi++)
	{
		s_visible_cell const &vc = c_decorator_placement_definition::get_visible_cell(vi);
		float dx = vc.center.x - render.camera.position.x;
		float dy = vc.center.y - render.camera.position.y;
		float dz = vc.center.z - render.camera.position.z;
		sorted_cells.push_back({ vi, dx * dx + dy * dy + dz * dz });
	}
	std::sort(sorted_cells.begin(), sorted_cells.end(), [](s_sorted_dec_cell const &a, s_sorted_dec_cell const &b) {
		return a.dist_sq < b.dist_sq;
	});

	for (size_t sci = 0; sci < sorted_cells.size() && quads_this_frame < k_max_decorator_quads_per_frame; sci++)
	{
		long vi = sorted_cells[sci].vi;
		s_visible_cell const &vis_cell = c_decorator_placement_definition::get_visible_cell(vi);
		c_decorator_cell_collection const &cell = placement_def.get_decorator_collection(vis_cell.cell_index);
		if (cell.m_group_count <= 0) continue;

		for (long gi = 0; gi < cell.m_group_count && quads_this_frame < k_max_decorator_quads_per_frame; gi++)
		{
			s_decorator_group const &group = placement_def.get_decorator_group(cell.m_first_group_index + gi);
			if (group.placement_count <= 0) continue;
			if (group.decorator_set_index < 0 || group.decorator_set_index >= global_scenario->decorator_palette.count) continue;

			tag_reference const *set_ref = TAG_BLOCK_GET_ELEMENT(&global_scenario->decorator_palette, group.decorator_set_index, tag_reference);
			if (!set_ref || set_ref->index == NONE) continue;

			static_assert(sizeof(c_decorator_cache_block) == 44, "c_decorator_cache_block must be 44 bytes");
			static_assert(offsetof(structure_bsp, decorator_placement) == 0x234, "sbsp::decorator_placement offset must match mcc_content");
			tag_block const *cb_block = reinterpret_cast<tag_block const *>(reinterpret_cast<uint8_t const *>(&placement_def) + 0x10);
			if (group.m_decorator_cache_block_index < 0 || group.m_decorator_cache_block_index >= cb_block->count) continue;
			c_decorator_cache_block const &cache_block = placement_def.get_decorator_cache_block(group.m_decorator_cache_block_index);
			if (!cache_block.loaded_in_cache()) continue;
			tag_block const *cb_data = reinterpret_cast<tag_block const *>(reinterpret_cast<uint8_t const *>(&cache_block) + 0x24);
			if (cb_data->count <= 0 || cb_data->address == NULL) continue;

			c_decorator_set_definition const *set_def = c_decorator_set_definition::get(set_ref->index);
			if (!set_def || group.class_index >= set_def->get_class_count()) continue;

			c_decorator_class_definition const &cls = set_def->get_class(group.class_index);
			if (group.permutation_index >= cls.get_permutation_count()) continue;
			c_decorator_permutation_definition const &perm = cls.get_permutation(group.permutation_index);
			if (perm.get_shader_index() < 0 || perm.get_shader_index() >= set_def->get_shader_count()) continue;

			long shader_index = set_def->get_shader_tag_index(perm.get_shader_index());
			float uv_rect[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
			int tex_vk = resolve_decorator_shader_diffuse_vk(shader_index, perm.get_index(), uv_rect);
			if (tex_vk < VK_TEX_USER_FIRST) continue;

			float max_dist = perm.get_world_fade_end_distance();
			if (!is_finite_float(max_dist) || max_dist <= 1.0f) max_dist = 40.0f;
			float max_dist_sq = max_dist * max_dist;

			byte dtype = cls.get_type();
			long total_placements = cache_block.get_placement_count();
			if (group.first_placement_index < 0 || group.first_placement_index >= total_placements) continue;
			long p_end = std::min<long>(total_placements, (long)group.first_placement_index + (long)group.placement_count);

			g_world_vert_scratch.clear();
			g_world_idx_scratch.clear();

			for (long pi = group.first_placement_index; pi < p_end && quads_this_frame < k_max_decorator_quads_per_frame; pi++)
			{
				s_decorator_placement const &pl = cache_block.get_placement(pi);
				real_point3d wp = decompress_position(pl.x, pl.y, pl.z);
				wp.x += vis_cell.center.x - 0.5f * k_decorator_block_size;
				wp.y += vis_cell.center.y - 0.5f * k_decorator_block_size;
				wp.z += vis_cell.center.z - 0.5f * k_decorator_block_size;
				if (!is_finite_float(wp.x) || !is_finite_float(wp.y) || !is_finite_float(wp.z)) continue;

				float dx = wp.x - render.camera.position.x;
				float dy = wp.y - render.camera.position.y;
				float dz = wp.z - render.camera.position.z;
				float dsq = dx * dx + dy * dy + dz * dz;
				if (dsq > max_dist_sq) continue;

				float sc = perm.calculate_scale(decompress_scale(pl.compressed_scale));
				if (!is_finite_float(sc) || sc < 0.05f) sc = 0.35f;
				if (sc > 6.0f) sc = 6.0f;
				/* Smooth Xbox-style fade across [0.75 * max_dist, max_dist] instead of abrupt pop-out */
				float fade_start = max_dist * 0.75f;
				if (dsq > fade_start * fade_start)
				{
					float dist = sqrtf(dsq);
					float fade = std::min<float>(1.0f, std::max<float>(0.0f, (max_dist - dist) / (max_dist - fade_start)));
					sc *= (0.35f + 0.65f * fade);
				}

				/* Use Halo 2's real decorator tinting + lightmap parity boost so grass matches terrain brightness */
				real_rgb_color lm_col = { 0.5f, 0.5f, 0.5f };
				real_rgb_color tint_col = { 1.0f, 1.0f, 1.0f };
				perm.apply_tinting(pl, lm_col, tint_col);
				float cr = std::min<float>(1.25f, std::max<float>(0.08f, lm_col.red * tint_col.red * 1.08f));
				float cg = std::min<float>(1.25f, std::max<float>(0.08f, lm_col.green * tint_col.green * 1.08f));
				float cb = std::min<float>(1.25f, std::max<float>(0.08f, lm_col.blue * tint_col.blue * 1.08f));

				float ang = decompress_rotation(pl.compressed_rotation) * 6.2831853f;
				float ca = cosf(ang), sa = sinf(ang);
				real_vector3d up_v = decompress_up_vector(pl.compressed_up);
				normalize_vec3(up_v, 0.0f, 0.0f, 1.0f);

				if (dtype == _decorator_type_floating_decal || dtype == _decorator_type_projected_decal)
				{
					real_vector3d r1 = { ca, sa, 0.0f };
					real_vector3d u1 = { -sa, ca, 0.0f };
					real_point3d p0 = { wp.x - u1.i * sc * 0.5f, wp.y - u1.j * sc * 0.5f, wp.z + 0.01f };
					append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, p0, r1, u1, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
					quads_this_frame++;
				}
				else if (dtype == _decorator_type_model)
				{
					real_matrix4x3 dmat = *global_identity4x3;
					if (perm.align_to_normal())
					{
						real_vector3d tvec, bvec;
						perpendicular3d(&up_v, &tvec);
						cross_product3d(&up_v, &tvec, &bvec);
						dmat.up = up_v;
						dmat.forward.i = tvec.i * ca + bvec.i * sa;
						dmat.forward.j = tvec.j * ca + bvec.j * sa;
						dmat.forward.k = tvec.k * ca + bvec.k * sa;
						dmat.left.i = -tvec.i * sa + bvec.i * ca;
						dmat.left.j = -tvec.j * sa + bvec.j * ca;
						dmat.left.k = -tvec.k * sa + bvec.k * ca;
					}
					else
					{
						dmat.forward = { ca, sa, 0.0f };
						dmat.left = { -sa, ca, 0.0f };
						dmat.up = { 0.0f, 0.0f, 1.0f };
					}
					dmat.position = wp;
					if (append_decorator_model_mesh(set_def, perm.get_index(), dmat, sc, up_v, cr, cg, cb, g_world_vert_scratch, g_world_idx_scratch))
					{
						quads_this_frame += 2;
					}
					else
					{
						real_vector3d r1 = { ca, sa, 0.0f };
						real_vector3d r2 = { -sa, ca, 0.0f };
						append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, wp, r1, up_v, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
						append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, wp, r2, up_v, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
						quads_this_frame += 2;
					}
				}
				else if (dtype == _decorator_type_cross_quad)
				{
					real_vector3d r1 = { ca, sa, 0.0f };
					real_vector3d r2 = { -sa, ca, 0.0f };
					append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, wp, r1, up_v, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
					append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, wp, r2, up_v, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
					quads_this_frame += 2;
				}
				else if (dtype == _decorator_type_axis_rotating_quad)
				{
					real_vector3d r1 = { cam_right.i, cam_right.j, 0.0f };
					normalize_vec3(r1, ca, sa, 0.0f);
					append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, wp, r1, up_v, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
					quads_this_frame++;
				}
				else
				{
					append_decorator_quad(g_world_vert_scratch, g_world_idx_scratch, wp, cam_right, cam_up, sc * 0.5f, sc, uv_rect, cr, cg, cb, 1.0f);
					quads_this_frame++;
				}
			}

			if (!g_world_vert_scratch.empty() && !g_world_idx_scratch.empty())
			{
				vk_world_draw_params dp = base;
				dp.tex_diffuse = tex_vk;
				bool is_dec = (dtype == _decorator_type_floating_decal || dtype == _decorator_type_projected_decal);
				if (is_dec)
				{
					s_shader_definition const *dsh = (shader_index != NONE) ? (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index) : NULL;
					char const *dstem = (dsh && dsh->shader_template.index != NONE) ? tag_get_name(dsh->shader_template.index) : NULL;
					dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
					if (dstem && str_contains_ci(dstem, "multiply"))
					{
						bool is_dmul = str_contains_ci(dstem, "double");
						dp.pipeline_mode = is_dmul ? VK_WORLD_DECAL_DOUBLE_MUL : VK_WORLD_DECAL_MUL;
						dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE | (is_dmul ? VK_WFLAG_IS_DECAL_DOUBLE_MUL : VK_WFLAG_IS_DECAL_MUL);
					}
					else
					{
						dp.pipeline_mode = VK_WORLD_DECAL_ALPHA;
						dp.flags = VK_WFLAG_HAS_DIFFUSE | VK_WFLAG_ALPHA_TEST | VK_WFLAG_USE_VERTEX_LIGHT;
					}
				}
				else
				{
					dp.pipeline_mode = VK_WORLD_ALPHA_TEST;
					dp.flags = VK_WFLAG_HAS_DIFFUSE | VK_WFLAG_ALPHA_TEST | VK_WFLAG_USE_VERTEX_LIGHT;
				}
				dp.casts_shadow = false;
				dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
				dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
				dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
				dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
				dp.emissive_color[3] = 1.35f;
				vk_renderer_submit_3d_mesh(&dp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
					g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
				g_decorators_drawn++;
			}
		}
	}
}

bool rasterizer_decorator_model_build(long, short, long, long, long, long user_data, s_rendered_geometry *)
{
	return decorator_validate_render_data(user_data, NULL, NULL, NULL, NULL);
}

bool rasterizer_decorator_decal_build(long, short, long, long, long, long user_data, s_rendered_geometry *)
{
	return decorator_validate_render_data(user_data, NULL, NULL, NULL, NULL);
}

bool rasterizer_decorator_sprite_build(long, short, long, long, long, long user_data, s_rendered_geometry *)
{
	return decorator_validate_render_data(user_data, NULL, NULL, NULL, NULL);
}

void rasterizer_decorator_model_render(long, short, long, long, long, long, s_rendered_geometry const *) {}
void rasterizer_decorator_decal_render(long, short, long, long, long, long, s_rendered_geometry const *) {}
void rasterizer_decorator_screen_sprite_render(long, short, long, long, long, long, s_rendered_geometry const *) {}
void rasterizer_decorator_axis_sprite_render(long, short, long, long, long, long, s_rendered_geometry const *) {}
void rasterizer_decorator_cross_sprite_render(long, short, long, long, long, long, s_rendered_geometry const *) {}

void rasterizer_shadowbuffer_generation_begin(void) { g_shadowbuffer_state.generation_active = true; }
void rasterizer_shadowbuffer_generation_end(void) { g_shadowbuffer_state.generation_active = false; }
void rasterizer_shadowbuffer_application_begin(void) { g_shadowbuffer_state.application_active = true; }
void rasterizer_shadowbuffer_application_end(void) { g_shadowbuffer_state.application_active = false; }
void rasterizer_shadowbuffer_begin(long light_index, light_state const *, light_definition const *, light_geometry const *)
{
	g_shadowbuffer_state.last_light_index = light_index;
}
void rasterizer_shadow_blur(void) { g_shadowbuffer_state.blur_requested = true; }
void rasterizer_shadow_buffer_set_cinematic_shadow_projection(real_rectangle3d const *projected_bounds, real_rectangle2d const *)
{
	if (!projected_bounds)
	{
		g_shadowbuffer_state.has_cinematic_bounds = false;
		return;
	}
	float dx = fabsf(projected_bounds->x1 - projected_bounds->x0) * 0.5f;
	float dy = fabsf(projected_bounds->y1 - projected_bounds->y0) * 0.5f;
	float ext = (dx > dy) ? dx : dy;
	if (is_finite_float(ext) && ext > 1.0f)
	{
		g_shadowbuffer_state.has_cinematic_bounds = true;
		g_shadowbuffer_state.cinematic_half_ext = ext;
	}
}

void rasterizer_planar_fog_setup(bool enabled) { g_planar_fog_enabled = enabled; }
void rasterizer_fog_draw_fullscreen_atmospheric_fog(void) { g_atmo_fog_pass_active = true; }
void rasterizer_fog_draw_fullscreen_patchy_fog(bool composite, bool)
{
	g_patchy_fog_active = composite && (render.fog.patchy_fog_definition_index != NONE);
}

void rasterizer_bloom_override_enabled(bool enabled) { g_bloom_override.enabled = enabled; }
void rasterizer_bloom_override_reset(bool reset) { if (reset) oh2_bloom_override_reset_state(&g_bloom_override); }
void rasterizer_bloom_override_blur_amount(real v) { g_bloom_override.blur_amount = v; g_bloom_override.has_blur_amount = true; }
void rasterizer_bloom_override_threshold(real v) { g_bloom_override.threshold = v; g_bloom_override.has_threshold = true; }
void rasterizer_bloom_override_brightness(real v) { g_bloom_override.brightness = v; g_bloom_override.has_brightness = true; }
void rasterizer_bloom_override_box_factor(real v) { g_bloom_override.box_factor = v; g_bloom_override.has_box_factor = true; }
void rasterizer_bloom_override_max_factor(real v) { g_bloom_override.max_factor = v; g_bloom_override.has_max_factor = true; }
void rasterizer_bloom_override_silver_bullet(bool v) { g_bloom_override.silver_bullet = v; }
void rasterizer_bloom_override_only(bool v) { g_bloom_override.only = v; }
void rasterizer_bloom_override_high_res(bool v) { g_bloom_override.high_res = v; }
void rasterizer_bloom_override_brightness_alpha(real v) { g_bloom_override.brightness_alpha = v; g_bloom_override.has_brightness_alpha = true; }
void rasterizer_bloom_override_max_factor_alpha(real v) { g_bloom_override.max_factor_alpha = v; g_bloom_override.has_max_factor_alpha = true; }
void rasterizer_global_bloom_initialize_for_new_map(void)
{
	ensure_persistent_loading_textures_cached();
	vk_renderer_loading_update(port_get_config()->current_map, 0.88f, "INITIALIZING WORLD...");
	rasterizer_clear_map_caches();
	oh2_bloom_override_reset_state(&g_bloom_override);
	g_in_cinematic_bloom = false;
	g_shadowbuffer_state.has_cinematic_bounds = false;
	g_planar_fog_enabled = true;
	g_interp_last_tick = -1;
	g_interp_subframe = 0;
	g_interp_alpha = 1.0f;
}

void rasterizer_ui_progress_start(real duration)
{
	g_ui_prog_needs_reset = true;
	oh2_ui_progress_begin_timed(&g_ui_progress, duration, get_rasterizer_time_sec());
}

void rasterizer_ui_progress_start_track(real const *progress_fraction_addr)
{
	g_ui_prog_needs_reset = true;
	oh2_ui_progress_begin_tracked(&g_ui_progress, progress_fraction_addr, get_rasterizer_time_sec());
}

void rasterizer_ui_progress_stop(void)
{
	oh2_ui_progress_end_state(&g_ui_progress);
}

bool rasterizer_ui_progress_running(void)
{
	return oh2_ui_progress_is_active(&g_ui_progress, get_rasterizer_time_sec());
}

bool rasterizer_ui_progress_draw(void)
{
	double now = get_rasterizer_time_sec();
	if (!oh2_ui_progress_is_active(&g_ui_progress, now)) return false;

	if (vk_renderer_is_initialized())
	{
		ensure_persistent_loading_textures_cached();
		float frac = oh2_ui_progress_sample(&g_ui_progress, now);
		bool reset = g_ui_prog_needs_reset;
		g_ui_prog_needs_reset = false;
		vk_renderer_submit_ui_progress_loading(frac, (float)(now - g_ui_progress.start_time_sec), 1.0f, reset);
	}
	return true;
}

void rasterizer_first_person_scope_copy_to_aux1(real_vector2d const *size)
{
	if (size && is_finite_float(size->i) && is_finite_float(size->j))
	{
		g_scope_aux1_size[0] = size->i;
		g_scope_aux1_size[1] = size->j;
	}
	else
	{
		g_scope_aux1_size[0] = 0.0f;
		g_scope_aux1_size[1] = 0.0f;
	}
}

/* ---------- Milestone 5 (v0.24.0): Native Vulkan Bink texture bridge */

void const *rasterizer_bink_allocate_frame(
	long width,
	long height,
	long,
	void *texture_header_memory,
	long texture_header_memory_size,
	void *(*allocator)(unsigned long size_in_bytes, unsigned long alignment_in_bytes),
	unsigned long *out_frame_memory_size,
	void const **out_frame_memory_address)
{
	if (width <= 0 || height <= 0 || !texture_header_memory ||
		texture_header_memory_size < (long)sizeof(s_native_bink_frame))
	{
		return NULL;
	}
	/* port: preserve persistent loading screen textures across Bink playback */
	if (g_active_bink_vk_tex >= VK_TEX_USER_FIRST)
	{
		vk_texture_destroy(g_active_bink_vk_tex);
		g_active_bink_vk_tex = 0;
	}
	if (g_faberlive_emblem_vk_tex >= VK_TEX_USER_FIRST)
	{
		vk_texture_destroy(g_faberlive_emblem_vk_tex);
		g_faberlive_emblem_vk_tex = 0;
	}
	g_faberlive_emblem_tried = false;
	unsigned long byte_size = (unsigned long)width * (unsigned long)height * 4u;
	uint8_t *pixels = NULL;
	if (allocator)
	{
		pixels = (uint8_t *)allocator(byte_size, 64u);
	}
	if (!pixels)
	{
		pixels = (uint8_t *)_aligned_malloc(byte_size, 64u);
	}
	if (!pixels) return NULL;
	memset(pixels, 0, byte_size);

	s_native_bink_frame *hdr = reinterpret_cast<s_native_bink_frame *>(texture_header_memory);
	hdr->magic = k_native_bink_magic;
	hdr->width = (int)width;
	hdr->height = (int)height;
	hdr->vk_handle = 0;
	hdr->pixels = pixels;

	if (out_frame_memory_size) *out_frame_memory_size = byte_size;
	if (out_frame_memory_address) *out_frame_memory_address = pixels;
	return texture_header_memory;
}

void *rasterizer_bink_lock_frame(void const *frame_texture, long *out_pitch_bytes)
{
	if (!frame_texture) return NULL;
	s_native_bink_frame const *hdr = reinterpret_cast<s_native_bink_frame const *>(frame_texture);
	if (hdr->magic != k_native_bink_magic || !hdr->pixels) return NULL;
	if (out_pitch_bytes) *out_pitch_bytes = (long)hdr->width * 4;
	return hdr->pixels;
}

void rasterizer_bink_unlock_frame(void const *frame_texture)
{
	if (!frame_texture || !vk_renderer_is_initialized()) return;
	s_native_bink_frame *hdr = const_cast<s_native_bink_frame *>(reinterpret_cast<s_native_bink_frame const *>(frame_texture));
	if (hdr->magic != k_native_bink_magic || !hdr->pixels || hdr->width <= 0 || hdr->height <= 0) return;

	size_t count = (size_t)hdr->width * (size_t)hdr->height;
	g_bink_rgba_scratch.resize(count * 4u);
	uint8_t const *src = hdr->pixels;
	uint8_t *dst = g_bink_rgba_scratch.data();
	for (size_t i = 0; i < count; i++)
	{
		/* BINKSURFACE32 (BGRA/X8R8G8B8) -> opaque RGBA8 */
		dst[i * 4u + 0u] = src[i * 4u + 2u];
		dst[i * 4u + 1u] = src[i * 4u + 1u];
		dst[i * 4u + 2u] = src[i * 4u + 0u];
		dst[i * 4u + 3u] = 255u;
	}
	int new_handle = vk_texture_create_or_update_ex(hdr->vk_handle, hdr->width, hdr->height, dst, true, VK_TEX_ADDR_CLAMP, VK_TEX_ADDR_CLAMP, false);
	if (new_handle >= VK_TEX_USER_FIRST)
	{
		hdr->vk_handle = new_handle;
		g_active_bink_vk_tex = new_handle;
	}
}

/* ---------- Native Widgets, Lens Flares, Sun Glow & CPU Occlusion (replacing M1 stubs) */

static int g_widget_tex_vk = 0;
static bool g_widget_tex_is_luma = false;
static bool g_widget_tex_clamp = false;
static bool g_widget_z_enable = false;
static float g_widget_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static rasterizer_vertex_buffer const *g_submitted_vb = NULL;
static float g_pm_xform[3][4] = { {1.0f,0.0f,0.0f,0.0f}, {0.0f,1.0f,0.0f,0.0f}, {0.0f,0.0f,1.0f,0.0f} };
static float g_pm_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static bool g_pm_has_xform = false;
static long g_last_world_shader_index = NONE;

static void rasterizer_clear_map_caches(void)
{
	g_shader_mat_cache.clear();
	g_cached_scenario_index = NONE;
	for (auto &kv : g_paletted_bm_map)
	{
		if (kv.second >= VK_TEX_USER_FIRST) vk_texture_destroy(kv.second);
	}
	g_paletted_bm_map.clear();
	for (auto it = g_bitmap_map.begin(); it != g_bitmap_map.end(); )
	{
		s_native_bitmap_entry *e = it->second;
		if (e && !e->owns_pixels)
		{
			if (e->vk_handle >= VK_TEX_USER_FIRST) vk_texture_destroy(e->vk_handle);
			delete e;
			it = g_bitmap_map.erase(it);
		}
		else
		{
			++it;
		}
	}
	port_interp_clear_all();
	g_last_world_shader_index = NONE;
	g_pm_has_xform = false;
	g_submitted_vb = NULL;
}

void rasterizer_flush_palettes_for_new_bsp(void)
{
	for (auto &kv : g_paletted_bm_map)
	{
		if (kv.second >= VK_TEX_USER_FIRST) vk_texture_destroy(kv.second);
	}
	g_paletted_bm_map.clear();
	port_interp_clear_all();
	g_last_world_shader_index = NONE;
	g_pm_has_xform = false;
	g_submitted_vb = NULL;
	for (long w = 0; w < MAXIMUM_PLAYER_WINDOWS; w++)
	{
		render_globals.camera_cluster_indices[w] = NONE;
		render_globals.camera_leaf_indices[w] = NONE;
	}
	geometry_cache_block_for_one_frame(_geometry_block_type_bsp_geometry);
}
static uint32_t g_vis_test_results[0x4000];
static bool g_vis_test_active = false;
static bool g_last_occ_valid = false;
static real_point3d g_last_occ_world_pt = {};
static float g_last_occ_radius = 0.1f;
static uint32_t g_last_occ_total_px = 256u;
static float g_occ_min_x = 0.0f, g_occ_min_y = 0.0f, g_occ_max_x = 0.0f, g_occ_max_y = 0.0f;
static int g_occ_vert_count = 0;

struct s_native_widget_node_data
{
	long object_index;
	long widget_index;
	void (*render_proc)(long, long);
};

static void native_widget_node_draw(byte *data)
{
	s_native_widget_node_data const *d = (s_native_widget_node_data const *)data;
	if (d && d->render_proc)
	{
		d->render_proc(d->object_index, d->widget_index);
	}
}

void rasterizer_widget_begin(long, long, word flags)
{
	g_widget_z_enable = (flags & FLAG(_rasterizer_widget_zbuffer_bit)) != 0;
}
void rasterizer_widget_end(void) { g_widget_tex_vk = 0; g_widget_tex_is_luma = false; g_widget_tex_clamp = false; g_widget_z_enable = false; }
void rasterizer_widget_set_sample_alpha(long) {}
void rasterizer_widget_submit(long object_index, long widget_index, real_point3d const *centroid, void (*render_proc)(long, long), char const *name)
{
	if (!render_proc || !centroid) return;
	s_rasterizer_transparent_node *node = rasterizer_transparent_geometry_new_node();
	if (!node) return;
	static_assert(sizeof(s_native_widget_node_data) <= k_rasterizer_transparent_node_data_size, "widget node data exceeds transparent node capacity");
	s_native_widget_node_data *nd = (s_native_widget_node_data *)node->render_func_data;
	real_vector3d forward;
	vector_from_points3d(&global_window_parameters.camera.position, centroid, &forward);
	node->sort_layer = _transparent_sort_layer_default;
	node->sort_order = 0;
	node->z_sort = -dot_product3d(&global_window_parameters.camera.forward, &forward);
	node->render_func = native_widget_node_draw;
	node->centroid = *centroid;
	if (global_rasterizer_state.transparent_node_names_enabled && name)
	{
		csstrnzcpy(node->name, name, sizeof(node->name));
	}
	nd->object_index = object_index;
	nd->widget_index = widget_index;
	nd->render_proc = render_proc;
	g_widgets_submitted++;
}

void rasterizer_submit_renderstate(unsigned long state, unsigned long value)
{
	if (state == D3DRS_ZENABLE)
	{
		g_widget_z_enable = (value != D3DZB_FALSE);
	}
	if (state < 64) g_render_states[state] = value;
}

void rasterizer_submit_vertex_buffer(rasterizer_vertex_buffer const *vb)
{
	g_submitted_vb = vb;
}

void rasterizer_widget_set_color(real_argb_color const *color)
{
	if (color)
	{
		g_widget_color[0] = color->red;
		g_widget_color[1] = color->green;
		g_widget_color[2] = color->blue;
		g_widget_color[3] = color->alpha;
	}
}

bool rasterizer_widget_set_texture(short, long bitmap_group_index, short bitmap_index, long texture_flags)
{
	g_lf_tex_calls++;
	g_widget_tex_is_luma = false;
	g_widget_tex_clamp = (texture_flags & FLAG(_rasterizer_widget_texture_clamp_bit)) != 0;
	long effective_group = (bitmap_group_index != NONE)
		? bitmap_group_index
		: ((global_rasterizer_data != NULL) ? global_rasterizer_data->glow.index : NONE);
	if (effective_group != NONE)
	{
		bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, effective_group);
		if (bg && bg->bitmaps.count > 0)
		{
			long si = (bitmap_index >= 0 && bitmap_index < bg->bitmaps.count) ? bitmap_index : 0;
			bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, si, bitmap_data);
			if (bd && (bd->format == _bitmap_format_y8 || bd->format == _bitmap_format_a8))
			{
				g_widget_tex_is_luma = true;
			}
		}
	}
	g_widget_tex_vk = resolve_bitmap_group_vk_texture(effective_group, bitmap_index >= 0 ? bitmap_index : 0, true, false);
	if (g_widget_tex_vk >= VK_TEX_USER_FIRST) g_lf_tex_ok++;
	/* Returns true on FAILURE, false on SUCCESS (verified in rasterizer_lens_flares.cpp:648). */
	return g_widget_tex_vk < VK_TEX_USER_FIRST;
}

bool rasterizer_widget_project_billboard(real_point3d const *point, real radius, real_vector4d *projected_center, real_vector2d *projected_axes)
{
	g_lf_proj_calls++;
	if (!point || !projected_center || !projected_axes || radius <= 0.0f) return false;

	real_point3d adj_point = *point;
	if (g_active_attachment_object_index != NONE)
	{
		float d[3] = {};
		if (port_interp_get_object_delta(g_active_attachment_object_index, d))
		{
			adj_point.x += d[0];
			adj_point.y += d[1];
			adj_point.z += d[2];
		}
	}

	real_point3d p_view;
	matrix4x3_transform_point(&global_window_parameters.projection.world_to_view, &adj_point, &p_view);
	real const (*P)[4] = global_window_parameters.projection.projection_matrix;
	float x = P[0][0] * p_view.x + P[1][0] * p_view.y + P[2][0] * p_view.z + P[3][0];
	float y = P[0][1] * p_view.x + P[1][1] * p_view.y + P[2][1] * p_view.z + P[3][1];
	float z = P[0][2] * p_view.x + P[1][2] * p_view.y + P[2][2] * p_view.z + P[3][2];
	float w = P[0][3] * p_view.x + P[1][3] * p_view.y + P[2][3] * p_view.z + P[3][3];
	if (!is_finite_float(x) || !is_finite_float(y) || !is_finite_float(z) || !is_finite_float(w)) return false;
	/* Match Xbox rasterizer_xbox_widgets.cpp: allow sky suns at dist >= z_far (do NOT reject z/w > 1.0f). */
	if (z <= 0.0f || w <= 0.001f) return false;

	float one_over_w = 1.0f / w;
	float nx = x * one_over_w;
	float ny = y * one_over_w;
	float nz = std::min<float>(1.0f, z * one_over_w);
	if (nx < -1.35f || nx > 1.35f || ny < -1.35f || ny > 1.35f) return false;

	float vx0 = (float)global_window_parameters.camera.viewport_bounds.x0;
	float vy0 = (float)global_window_parameters.camera.viewport_bounds.y0;
	float vw = (float)(global_window_parameters.camera.viewport_bounds.x1 - global_window_parameters.camera.viewport_bounds.x0);
	float vh = (float)(global_window_parameters.camera.viewport_bounds.y1 - global_window_parameters.camera.viewport_bounds.y0);
	if (vw <= 1.0f) vw = 640.0f;
	if (vh <= 1.0f) vh = 480.0f;

	float z_far = global_window_parameters.camera.z_far > 1.0f ? global_window_parameters.camera.z_far : 1000.0f;
	projected_center->i = ((nx + 1.0f) * vw + vx0 * 2.0f - 1.0f) * 0.5f;
	projected_center->j = ((1.0f - ny) * vh + vy0 * 2.0f - 1.0f) * 0.5f;
	projected_center->k = 16777215.0f * nz;
	projected_center->l = 16777215.0f * w / z_far;

	projected_axes->i = std::min<float>(128.0f, std::max<float>(2.0f, fabsf(0.5f * P[0][0] * radius * one_over_w * vw)));
	projected_axes->j = std::min<float>(128.0f, std::max<float>(2.0f, fabsf(0.5f * P[1][1] * radius * one_over_w * vh)));

	g_last_occ_world_pt = adj_point;
	g_last_occ_radius = radius;
	g_last_occ_total_px = (uint32_t)(projected_axes->i * 2.0f * projected_axes->j * 2.0f);
	if (g_last_occ_total_px == 0) g_last_occ_total_px = 16u;
	g_last_occ_valid = true;
	g_lf_proj_ok++;
	return true;
}

void rasterizer_widget_draw_sprite3d_rotated(real_point3d const *point, real radius_x, real radius_y, real cos_theta, real sin_theta, unsigned long color)
{
	if (!point || !vk_renderer_is_initialized() || g_widget_tex_vk < VK_TEX_USER_FIRST) return;
	if (!is_finite_float(radius_x) || !is_finite_float(radius_y) || radius_x <= 0.0001f || radius_y <= 0.0001f) return;

	real_point3d adj_point = *point;
	if (g_active_attachment_object_index != NONE)
	{
		float d[3] = {};
		if (port_interp_get_object_delta(g_active_attachment_object_index, d))
		{
			adj_point.x += d[0];
			adj_point.y += d[1];
			adj_point.z += d[2];
		}
	}
	point = &adj_point;

	real_vector3d fwd = render.camera.forward;
	real_vector3d up = render.camera.up;
	normalize_vec3(fwd, 1.0f, 0.0f, 0.0f);
	normalize_vec3(up, 0.0f, 0.0f, 1.0f);
	real_vector3d right = {
		fwd.j * up.k - fwd.k * up.j,
		fwd.k * up.i - fwd.i * up.k,
		fwd.i * up.j - fwd.j * up.i
	};
	normalize_vec3(right, 0.0f, 1.0f, 0.0f);
	real_vector3d cam_up = {
		right.j * fwd.k - right.k * fwd.j,
		right.k * fwd.i - right.i * fwd.k,
		right.i * fwd.j - right.j * fwd.i
	};
	normalize_vec3(cam_up, 0.0f, 0.0f, 1.0f);

	real_vector3d rx = { right.i * cos_theta - cam_up.i * sin_theta, right.j * cos_theta - cam_up.j * sin_theta, right.k * cos_theta - cam_up.k * sin_theta };
	real_vector3d ry = { right.i * sin_theta + cam_up.i * cos_theta, right.j * sin_theta + cam_up.j * cos_theta, right.k * sin_theta + cam_up.k * cos_theta };

	float r, g, b, a;
	unpack_pixel32(color, r, g, b, a);
	float lx[4] = { -radius_x, radius_x, radius_x, -radius_x };
	float ly[4] = { -radius_y, -radius_y, radius_y, radius_y };
	float tu[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
	float tv[4] = { 1.0f, 1.0f, 0.0f, 0.0f };

	vk_world_vertex verts[4] = {};
	for (int k = 0; k < 4; k++)
	{
		verts[k].px = point->x + rx.i * lx[k] + ry.i * ly[k];
		verts[k].py = point->y + rx.j * lx[k] + ry.j * ly[k];
		verts[k].pz = point->z + rx.k * lx[k] + ry.k * ly[k];
		verts[k].nx = -fwd.i; verts[k].ny = -fwd.j; verts[k].nz = -fwd.k;
		verts[k].tx = rx.i; verts[k].ty = rx.j; verts[k].tz = rx.k;
		verts[k].bx = ry.i; verts[k].by = ry.j; verts[k].bz = ry.k;
		verts[k].u0 = tu[k]; verts[k].v0 = tv[k];
		verts[k].r = r; verts[k].g = g; verts[k].b = b; verts[k].a = a;
	}
	uint32_t idxs[6] = { 0, 1, 2, 0, 2, 3 };

	vk_world_draw_params dp = {};
	if (build_view_proj_matrix(dp.view_proj, dp.camera_pos))
	{
		dp.tex_diffuse = g_widget_tex_vk;
		if (g_widget_z_enable)
		{
			dp.pipeline_mode = VK_WORLD_TRANSPARENT_ADD_TWOSIDED;
			dp.flags = VK_WFLAG_IS_ADDITIVE | VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
			if (g_widget_tex_is_luma) dp.flags |= VK_WFLAG_LUMA_ALPHA;
			else dp.flags |= VK_WFLAG_ADD_ONE_ONE;
		}
		else
		{
			dp.pipeline_mode = VK_WORLD_FLARE_ADD;
			dp.flags = VK_WFLAG_IS_ADDITIVE | VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
			if (g_widget_tex_is_luma) dp.flags |= VK_WFLAG_LUMA_ALPHA;
		}
		dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
		dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
		dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
		dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
		dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
		vk_renderer_submit_3d_mesh(&dp, verts, 4, idxs, 6);
		g_lens_flares_drawn++;
		g_widget_sprites_drawn++;
	}
}

void rasterizer_widget_draw_sprite3d_rotated2(real_point3d const *point, real, real radius_x, real radius_y, real cos_theta, real sin_theta, unsigned long color)
{
	bool prev_z = g_widget_z_enable;
	g_widget_z_enable = true;
	rasterizer_widget_draw_sprite3d_rotated(point, radius_x, radius_y, cos_theta, sin_theta, color);
	g_widget_z_enable = prev_z;
}

void rasterizer_widget_draw_quad(real_point3d const *points, real_vector2d const *texcoords, real_vector2d const *, unsigned long const *colors)
{
	if (!points || !vk_renderer_is_initialized() || g_widget_tex_vk < VK_TEX_USER_FIRST) return;
	vk_world_vertex verts[4] = {};
	for (int k = 0; k < 4; k++)
	{
		verts[k].px = points[k].x;
		verts[k].py = points[k].y;
		verts[k].pz = points[k].z;
		verts[k].nz = 1.0f; verts[k].tx = 1.0f; verts[k].by = 1.0f;
		if (texcoords) { verts[k].u0 = texcoords[k].i; verts[k].v0 = texcoords[k].j; }
		if (colors) { unpack_pixel32(colors[k], verts[k].r, verts[k].g, verts[k].b, verts[k].a); }
		else { verts[k].r = g_widget_color[0]; verts[k].g = g_widget_color[1]; verts[k].b = g_widget_color[2]; verts[k].a = g_widget_color[3]; }
	}
	uint32_t idxs[6] = { 0, 1, 2, 0, 2, 3 };
	vk_world_draw_params dp = {};
	if (build_view_proj_matrix(dp.view_proj, dp.camera_pos))
	{
		dp.tex_diffuse = g_widget_tex_vk;
		dp.pipeline_mode = VK_WORLD_TRANSPARENT_ADD_TWOSIDED;
		dp.flags = VK_WFLAG_IS_ADDITIVE | VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
		if (g_widget_tex_is_luma) dp.flags |= VK_WFLAG_LUMA_ALPHA;
		dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
		dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
		dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
		dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
		if (g_widget_tex_clamp)
		{
			dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
		}
		vk_renderer_submit_3d_mesh(&dp, verts, 4, idxs, 6);
		g_widget_sprites_drawn++;
	}
}

void rasterizer_sun_glow_draw(long lens_flare_index, real_point3d const *point)
{
	if (lens_flare_index == NONE || !point) return;
	struct s_lf_min { byte pad[0x28]; tag_reference bitmap; };
	s_lf_min const *lf = (s_lf_min const *)safe_tag_get('lens', lens_flare_index);
	if (lf && lf->bitmap.index != NONE && !rasterizer_widget_set_texture(0, lf->bitmap.index, 0, 0))
	{
		rasterizer_widget_draw_sprite3d_rotated(point, 6.0f, 6.0f, 1.0f, 0.0f, 0x66FFF4D8u);
	}
}

struct s_legacy_shader_state
{
	bool valid;
	int tex_vk;
	bool is_additive;
	bool is_add_one_one;
	bool is_premult_alpha;
	bool is_luma_only;
};
static s_legacy_shader_state g_legacy_shader = {};

static void resolve_particle_material(long tag_index, int &out_diff_vk, bool &out_additive, bool &out_add_one_one, bool &out_luma_only, bool *out_is_distortion = NULL, bool *out_premult_alpha = NULL)
{
	out_diff_vk = 0;
	out_additive = false;
	out_add_one_one = false;
	out_luma_only = false;
	if (out_is_distortion) *out_is_distortion = false;
	if (out_premult_alpha) *out_premult_alpha = false;
	if (tag_index == NONE) return;

	unsigned long grp = tag_get_group_tag(tag_index);
	s_shader_postprocess_definition_new const *pp = NULL;
	s_shader_template const *stem = NULL;
	tag_block const *fallback_params = NULL;

	if (grp == PARTICLE_DEFINITION_TAG)
	{
		c_particle_definition const *pdef = (c_particle_definition const *)safe_tag_get(PARTICLE_DEFINITION_TAG, tag_index);
		if (pdef)
		{
			pp = pdef->get_postprocess_definition();
			fallback_params = pdef->get_shader_parameters();
		}
	}
	else if (grp == SHADER_DEFINITION_TAG)
	{
		s_shader_definition const *sh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, tag_index);
		if (sh && sh->postprocess_definition.count > 0 && sh->postprocess_definition.address)
			pp = TAG_BLOCK_GET_ELEMENT(&sh->postprocess_definition, 0, s_shader_postprocess_definition_new);
		if (sh && sh->shader_template.index != NONE)
			stem = (s_shader_template const *)safe_tag_get(SHADER_TEMPLATE_DEFINITION_TAG, sh->shader_template.index);
		if (sh) fallback_params = &sh->parameters;
	}

	if (!pp) return;
	if (!stem && pp->shader_template_index != NONE)
	{
		stem = (s_shader_template const *)safe_tag_get(SHADER_TEMPLATE_DEFINITION_TAG, pp->shader_template_index);
		char const *sname = tag_get_name(pp->shader_template_index);
		if (sname && (str_contains_ci(sname, "distortion") || str_contains_ci(sname, "refract")))
		{
			if (!out_is_distortion) return;
			*out_is_distortion = true;
		}
		else if (sname && str_contains_ci(sname, "alpha_multiply_add"))
		{
			/* Premultiplied-alpha fire+smoke combiner (ONE, ONE_MINUS_SRC_ALPHA): preserves dark soot AND glowing fire. */
			if (out_premult_alpha) *out_premult_alpha = true;
		}
		else if (sname && (str_contains_ci(sname, "additive") || str_contains_ci(sname, "_add")))
		{
			out_additive = true;
		}
	}
	else if (stem && pp->shader_template_index != NONE)
	{
		char const *sname = tag_get_name(pp->shader_template_index);
		if (sname && (str_contains_ci(sname, "distortion") || str_contains_ci(sname, "refract")))
		{
			if (!out_is_distortion) return;
			*out_is_distortion = true;
		}
		else if (sname && str_contains_ci(sname, "alpha_multiply_add"))
		{
			if (out_premult_alpha) *out_premult_alpha = true;
		}
		else if (sname && str_contains_ci(sname, "additive"))
		{
			out_additive = true;
		}
	}
	if (stem)
	{
		bool dummy_at = false, dummy_ab = false, stem_premult = false;
		std::vector<std::pair<byte, byte>> rm;
		get_stem_layer_pass_info(stem, _render_layer_transparent, dummy_at, dummy_ab, out_additive, out_add_one_one, rm, NULL, NULL, &stem_premult);
		if (out_premult_alpha && stem_premult && !out_additive)
		{
			*out_premult_alpha = true;
		}
	}

	long bm_idx = NONE;
	if (pp->bitmap_properties.count > _shader_bitmap_property_diffuse_map && pp->bitmap_properties.address)
	{
		s_shader_postprocess_bitmap_property const *bp = pp->get_bitmap_property(_shader_bitmap_property_diffuse_map);
		if (bp && bp->bitmap_index >= 0) bm_idx = bp->bitmap_index;
	}
	if (bm_idx == NONE && pp->bitmaps.count > 0 && pp->bitmaps.address) bm_idx = 0;

	long bm_grp_idx = NONE;
	long bm_sub_idx = 0;
	if (bm_idx >= 0 && bm_idx < pp->bitmaps.count && pp->bitmaps.address)
	{
		s_shader_postprocess_bitmap_new const *b = pp->get_bitmap(bm_idx);
		if (b && b->bitmap_group_index != NONE)
		{
			bm_grp_idx = b->bitmap_group_index;
			bm_sub_idx = b->bitmap_index >= 0 ? b->bitmap_index : 0;
		}
	}
	if (bm_grp_idx == NONE && fallback_params && fallback_params->count > 0 && fallback_params->address)
	{
		for (long pi = 0; pi < fallback_params->count; pi++)
		{
			s_shader_parameter const *p = TAG_BLOCK_GET_ELEMENT(fallback_params, pi, s_shader_parameter);
			if (p && p->type == _shader_parameter_type_bitmap && p->bitmap.index != NONE)
			{
				bm_grp_idx = p->bitmap.index;
				bm_sub_idx = 0;
				break;
			}
		}
	}
	if (bm_grp_idx != NONE)
	{
		bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bm_grp_idx);
		if (bg && bg->bitmaps.count > 0)
		{
			long si = (bm_sub_idx >= 0 && bm_sub_idx < bg->bitmaps.count) ? bm_sub_idx : 0;
			bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, si, bitmap_data);
			if (!(out_is_distortion && *out_is_distortion) && bitmap_group_is_normal_map(bg, bd))
			{
				return;
			}
			if (bd && (bd->format == _bitmap_format_y8 || bd->format == _bitmap_format_a8))
			{
				out_luma_only = true;
			}
		}
		out_diff_vk = resolve_bitmap_group_vk_texture(bm_grp_idx, bm_sub_idx, true, false);
	}
}

void rasterizer_submit_legacy_shader(shader const *sh, long bitmap_group_index, long bitmap_index, unsigned long, short)
{
	g_legacy_shader.valid = false;
	g_legacy_shader.tex_vk = 0;
	g_legacy_shader.is_additive = false;
	g_legacy_shader.is_add_one_one = false;
	g_legacy_shader.is_luma_only = false;
	if (bitmap_group_index == NONE || !vk_renderer_is_initialized()) return;

	bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bitmap_group_index);
	if (bg && bg->bitmaps.count > 0)
	{
		long si = (bitmap_index >= 0 && bitmap_index < bg->bitmaps.count) ? bitmap_index : 0;
		bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, si, bitmap_data);
		if (bd && (bd->format == _bitmap_format_y8 || bd->format == _bitmap_format_a8))
		{
			g_legacy_shader.is_luma_only = true;
		}
	}

	int tex_vk = resolve_bitmap_group_vk_texture(bitmap_group_index, bitmap_index >= 0 ? bitmap_index : 0, true, true);
	if (tex_vk < VK_TEX_USER_FIRST) return;

	g_legacy_shader.tex_vk = tex_vk;
	if (sh)
	{
		shader_effect const *se = (shader_effect const *)sh;
		short bf = se->effect.framebuffer_blend_function;
		if (bf == _shader_framebuffer_blend_function_add)
		{
			g_legacy_shader.is_additive = true;
			g_legacy_shader.is_add_one_one = true;
		}
		else if (bf == _shader_framebuffer_blend_function_alpha_multiply_add)
		{
			g_legacy_shader.is_additive = true;
			g_legacy_shader.is_add_one_one = false;
		}
	}
	g_legacy_shader.valid = true;
}

void rasterizer_transparent_dynamic_node_render_func(byte *render_func_data)
{
	if (!render_func_data || !vk_renderer_is_initialized()) return;
	s_rasterizer_transparent_dynamic_node_func_data *data = (s_rasterizer_transparent_dynamic_node_func_data *)render_func_data;
	if (!data->build_vertices_proc || data->vertex_count < 3 || data->vertex_size <= 0) return;

	g_legacy_shader.valid = false;
	if (data->begin_proc)
	{
		data->begin_proc(data->context_data);
	}

	if (g_legacy_shader.valid && g_legacy_shader.tex_vk >= VK_TEX_USER_FIRST &&
		data->vertex_declaration_index == _rasterizer_vertex_declaration_dynamic_unlit &&
		data->vertex_size >= 24 && data->vertex_count <= 4096)
	{
		size_t buf_sz = (size_t)data->vertex_count * (size_t)data->vertex_size;
		std::vector<uint8_t> raw(buf_sz, 0);
		if (data->build_vertices_proc(raw.data(), (unsigned long)buf_sz, data->context_data))
		{
			g_world_vert_scratch.clear();
			g_world_idx_scratch.clear();
			g_world_vert_scratch.reserve((size_t)data->vertex_count);
			for (long vi = 0; vi < data->vertex_count; vi++)
			{
				uint8_t const *src = raw.data() + (size_t)vi * (size_t)data->vertex_size;
				vk_world_vertex v = {};
				memcpy(&v.px, src + 0, 4);
				memcpy(&v.py, src + 4, 4);
				memcpy(&v.pz, src + 8, 4);
				memcpy(&v.u0, src + 12, 4);
				memcpy(&v.v0, src + 16, 4);
				unsigned long col = 0;
				memcpy(&col, src + 20, 4);
				unpack_pixel32(col, v.r, v.g, v.b, v.a);
				v.nz = 1.0f; v.tx = 1.0f; v.by = 1.0f;
				g_world_vert_scratch.push_back(v);
			}
			/* Handle both Halo 2 _rasterizer_dynamic_geometry_primitive_type_* (TRIANGLESTRIP=4, QUADLIST=3)
			 * and Xbox D3D8 D3DPT_* enum values (TRIANGLELIST=5, TRIANGLESTRIP=6, TRIANGLEFAN=7, QUADLIST=8, QUADSTRIP=9). */
			if (data->primitive_type == _rasterizer_dynamic_geometry_primitive_type_triangle_strip ||
				data->primitive_type == D3DPT_TRIANGLESTRIP)
			{
				for (long k = 0; k + 2 < data->vertex_count; k++)
				{
					uint32_t a = (uint32_t)k;
					uint32_t b = (uint32_t)((k & 1) ? (k + 2) : (k + 1));
					uint32_t c = (uint32_t)((k & 1) ? (k + 1) : (k + 2));
					g_world_idx_scratch.push_back(a);
					g_world_idx_scratch.push_back(b);
					g_world_idx_scratch.push_back(c);
				}
			}
			else if (data->primitive_type == D3DPT_TRIANGLEFAN)
			{
				for (long k = 1; k + 1 < data->vertex_count; k++)
				{
					g_world_idx_scratch.push_back(0u);
					g_world_idx_scratch.push_back((uint32_t)k);
					g_world_idx_scratch.push_back((uint32_t)(k + 1));
				}
			}
			else if (data->primitive_type == _rasterizer_dynamic_geometry_primitive_type_quad_list ||
				data->primitive_type == D3DPT_QUADLIST)
			{
				for (long k = 0; k + 3 < data->vertex_count; k += 4)
				{
					g_world_idx_scratch.push_back((uint32_t)k);
					g_world_idx_scratch.push_back((uint32_t)(k + 1));
					g_world_idx_scratch.push_back((uint32_t)(k + 2));
					g_world_idx_scratch.push_back((uint32_t)k);
					g_world_idx_scratch.push_back((uint32_t)(k + 2));
					g_world_idx_scratch.push_back((uint32_t)(k + 3));
				}
			}
			else if (data->primitive_type == D3DPT_QUADSTRIP)
			{
				for (long k = 0; k + 3 < data->vertex_count; k += 2)
				{
					g_world_idx_scratch.push_back((uint32_t)k);
					g_world_idx_scratch.push_back((uint32_t)(k + 1));
					g_world_idx_scratch.push_back((uint32_t)(k + 3));
					g_world_idx_scratch.push_back((uint32_t)k);
					g_world_idx_scratch.push_back((uint32_t)(k + 3));
					g_world_idx_scratch.push_back((uint32_t)(k + 2));
				}
			}
			else
			{
				for (long k = 0; k + 2 < data->vertex_count; k += 3)
				{
					g_world_idx_scratch.push_back((uint32_t)k);
					g_world_idx_scratch.push_back((uint32_t)(k + 1));
					g_world_idx_scratch.push_back((uint32_t)(k + 2));
				}
			}
			if (g_world_idx_scratch.size() >= 3)
			{
				vk_world_draw_params dp = {};
				if (build_view_proj_matrix(dp.view_proj, dp.camera_pos))
				{
					dp.tex_diffuse = g_legacy_shader.tex_vk;
					dp.pipeline_mode = g_legacy_shader.is_additive ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
					dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
					if (g_legacy_shader.is_additive) dp.flags |= VK_WFLAG_IS_ADDITIVE;
					if (g_legacy_shader.is_add_one_one) dp.flags |= VK_WFLAG_ADD_ONE_ONE;
					if (g_legacy_shader.is_luma_only) dp.flags |= VK_WFLAG_LUMA_ALPHA;
					dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
					dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
					dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
					dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
					vk_renderer_submit_3d_mesh(&dp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
						g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
					g_contrails_submitted++;
				}
			}
		}
	}

	if (data->end_proc)
	{
		data->end_proc(data->context_data);
	}
	g_legacy_shader.valid = false;
}

bool rasterizer_particle_group_begin(long billboard_type, long, long shader_index, long, long, real_matrix4x3 const *local_to_world_xform)
{
	g_particle_batch.active = false;
	g_particle_batch.verts.clear();
	g_particle_batch.indices.clear();
	if (!vk_renderer_is_initialized()) return false;

	int diff_vk = 0;
	bool is_add = false;
	bool is_one_one = false;
	bool is_premult = false;
	bool is_luma = false;
	bool is_distort = false;
	resolve_particle_material(shader_index, diff_vk, is_add, is_one_one, is_luma, &is_distort, &is_premult);
	if (diff_vk < VK_TEX_USER_FIRST) return false;

	g_particle_batch.active = true;
	g_particle_batch.billboard_type = billboard_type;
	g_particle_batch.diffuse_vk = diff_vk;
	g_particle_batch.is_additive = is_add;
	g_particle_batch.is_add_one_one = is_one_one;
	g_particle_batch.is_premult_alpha = is_premult;
	g_particle_batch.is_luma_only = is_luma;
	g_particle_batch.is_distortion = is_distort;
	g_particle_batch.has_crossfade = false;
	if (local_to_world_xform)
	{
		g_particle_batch.local_to_world = *local_to_world_xform;
		g_particle_batch.has_xform = true;
	}
	else
	{
		g_particle_batch.has_xform = false;
	}
	return true;
}

void rasterizer_particle_group_setup(void) {}

void rasterizer_particle_group_add_directed(
	real_point3d const *position,
	real_vector3d const *direction,
	real scale,
	real rotation,
	unsigned long color,
	real frame_fade,
	unsigned long,
	real_vector4d const *primary_texcoords,
	real_vector4d const *secondary_texcoords,
	real_vector4d const *corner_expand)
{
	if (!g_particle_batch.active)
	{
		/* Standalone beam emission from c_beam_definition::render_internal() */
		if (g_last_world_shader_index == NONE || !position || !direction || !vk_renderer_is_initialized()) return;
		int beam_vk = 0;
		bool b_add = false, b_one_one = false, b_luma = false;
		resolve_particle_material(g_last_world_shader_index, beam_vk, b_add, b_one_one, b_luma);
		if (beam_vk < VK_TEX_USER_FIRST) return;

		real_vector3d dir = *direction;
		normalize_vec3(dir, 1.0f, 0.0f, 0.0f);
		real_vector3d fwd = render.camera.forward;
		normalize_vec3(fwd, 1.0f, 0.0f, 0.0f);
		real_vector3d side = {
			dir.j * fwd.k - dir.k * fwd.j,
			dir.k * fwd.i - dir.i * fwd.k,
			dir.i * fwd.j - dir.j * fwd.i
		};
		normalize_vec3(side, 0.0f, 1.0f, 0.0f);

		float cx0 = corner_expand ? corner_expand->i : 0.0f;
		float cy0 = corner_expand ? corner_expand->j : -0.5f;
		float cdx = corner_expand ? corner_expand->k : 1.0f;
		float cdy = corner_expand ? corner_expand->l : 1.0f;
		float u0 = primary_texcoords ? primary_texcoords->i : 0.0f;
		float v0 = primary_texcoords ? primary_texcoords->j : 0.0f;
		float du = primary_texcoords ? primary_texcoords->k : 1.0f;
		float dv = primary_texcoords ? primary_texcoords->l : 1.0f;
		float r, g, b, a;
		unpack_pixel32(color, r, g, b, a);
		float lx[4] = { cx0 * scale, (cx0 + cdx) * scale, (cx0 + cdx) * scale, cx0 * scale };
		float ly[4] = { cy0 * scale, cy0 * scale, (cy0 + cdy) * scale, (cy0 + cdy) * scale };
		float tu[4] = { u0, u0 + du, u0 + du, u0 };
		float tv[4] = { v0, v0, v0 + dv, v0 + dv };
		vk_world_vertex bverts[4] = {};
		for (int k = 0; k < 4; k++)
		{
			bverts[k].px = position->x + dir.i * lx[k] + side.i * ly[k];
			bverts[k].py = position->y + dir.j * lx[k] + side.j * ly[k];
			bverts[k].pz = position->z + dir.k * lx[k] + side.k * ly[k];
			bverts[k].nx = -fwd.i; bverts[k].ny = -fwd.j; bverts[k].nz = -fwd.k;
			bverts[k].tx = dir.i; bverts[k].ty = dir.j; bverts[k].tz = dir.k;
			bverts[k].bx = side.i; bverts[k].by = side.j; bverts[k].bz = side.k;
			bverts[k].u0 = tu[k]; bverts[k].v0 = tv[k];
			bverts[k].r = r; bverts[k].g = g; bverts[k].b = b; bverts[k].a = a;
		}
		uint32_t bidxs[6] = { 0, 1, 2, 0, 2, 3 };
		vk_world_draw_params dp = {};
		if (build_view_proj_matrix(dp.view_proj, dp.camera_pos))
		{
			dp.tex_diffuse = beam_vk;
			dp.pipeline_mode = b_add ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
			dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
			if (b_add) dp.flags |= VK_WFLAG_IS_ADDITIVE;
			if (b_one_one) dp.flags |= VK_WFLAG_ADD_ONE_ONE;
			if (b_luma) dp.flags |= VK_WFLAG_LUMA_ALPHA;
			dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
			dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
			dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
			dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
			vk_renderer_submit_3d_mesh(&dp, bverts, 4, bidxs, 6);
			g_beams_drawn++;
		}
		return;
	}
	if (!position || !is_finite_float(scale) || scale <= 0.0001f) return;
	if (g_particle_batch.verts.size() > 16000) return;

	real_point3d wp = *position;
	real_vector3d dir = direction ? *direction : real_vector3d{ 0.0f, 0.0f, 0.0f };
	if (g_particle_batch.has_xform)
	{
		matrix4x3_transform_point(&g_particle_batch.local_to_world, position, &wp);
		if (direction) matrix4x3_transform_vector(&g_particle_batch.local_to_world, direction, &dir);
	}
	if (!is_finite_float(wp.x) || !is_finite_float(wp.y) || !is_finite_float(wp.z)) return;

	/* Camera basis */
	real_vector3d fwd = render.camera.forward;
	real_vector3d up = render.camera.up;
	normalize_vec3(fwd, 1.0f, 0.0f, 0.0f);
	normalize_vec3(up, 0.0f, 0.0f, 1.0f);
	real_vector3d right = {
		fwd.j * up.k - fwd.k * up.j,
		fwd.k * up.i - fwd.i * up.k,
		fwd.i * up.j - fwd.j * up.i
	};
	normalize_vec3(right, 0.0f, 1.0f, 0.0f);
	real_vector3d cam_up = {
		right.j * fwd.k - right.k * fwd.j,
		right.k * fwd.i - right.i * fwd.k,
		right.i * fwd.j - right.j * fwd.i
	};
	normalize_vec3(cam_up, 0.0f, 0.0f, 1.0f);

	real_vector3d ax = right;
	real_vector3d ay = cam_up;
	float dlen = sqrtf(dir.i * dir.i + dir.j * dir.j + dir.k * dir.k);
	if (g_particle_batch.billboard_type == 1 && dlen > 0.001f)
	{
		/* Parallel to velocity direction: horizontal sprites keep nose along local +X (dn),
		 * while vertical sprites get +pi/2 rotation in particle_definitions.cpp:521 so +Y maps to dn. */
		real_vector3d dn = { dir.i / dlen, dir.j / dlen, dir.k / dlen };
		real_vector3d side = {
			dn.j * fwd.k - dn.k * fwd.j,
			dn.k * fwd.i - dn.i * fwd.k,
			dn.i * fwd.j - dn.j * fwd.i
		};
		float slen = sqrtf(side.i * side.i + side.j * side.j + side.k * side.k);
		if (slen > 0.001f)
		{
			side.i /= slen; side.j /= slen; side.k /= slen;
			ax = dn;
			ay = side;
		}
	}
	else if (g_particle_batch.billboard_type == 2 && dlen > 0.001f)
	{
		/* perpendicular to direction (shockwave rings / impact discs) */
		real_vector3d dn = { dir.i / dlen, dir.j / dlen, dir.k / dlen };
		real_vector3d ref = (fabsf(dn.k) > 0.9f) ? real_vector3d{ 1.0f, 0.0f, 0.0f } : real_vector3d{ 0.0f, 0.0f, 1.0f };
		real_vector3d u_ax = {
			dn.j * ref.k - dn.k * ref.j,
			dn.k * ref.i - dn.i * ref.k,
			dn.i * ref.j - dn.j * ref.i
		};
		normalize_vec3(u_ax, 1.0f, 0.0f, 0.0f);
		real_vector3d v_ax = {
			dn.j * u_ax.k - dn.k * u_ax.j,
			dn.k * u_ax.i - dn.i * u_ax.k,
			dn.i * u_ax.j - dn.j * u_ax.i
		};
		normalize_vec3(v_ax, 0.0f, 1.0f, 0.0f);
		ax = u_ax;
		ay = v_ax;
	}
	else if (g_particle_batch.billboard_type == 3)
	{
		/* vertical billboard (aligned to world +Z; match dx8/xbox horizontal right axis) */
		real_vector3d h_right = { fwd.j, -fwd.i, 0.0f };
		float hlen = sqrtf(h_right.i * h_right.i + h_right.j * h_right.j);
		if (hlen > 0.001f)
		{
			h_right.i /= hlen;
			h_right.j /= hlen;
			ax = h_right;
		}
		else
		{
			ax = right;
		}
		ay = { 0.0f, 0.0f, 1.0f };
	}
	else if (g_particle_batch.billboard_type == 4)
	{
		/* horizontal billboard (flat in XY plane: water ripples / ground rings) */
		ax = { 1.0f, 0.0f, 0.0f };
		ay = { 0.0f, 1.0f, 0.0f };
	}

	float cr = cosf(rotation), sr = sinf(rotation);
	real_vector3d rx = { ax.i * cr - ay.i * sr, ax.j * cr - ay.j * sr, ax.k * cr - ay.k * sr };
	real_vector3d ry = { ax.i * sr + ay.i * cr, ax.j * sr + ay.j * cr, ax.k * sr + ay.k * cr };

	float cx0 = corner_expand ? corner_expand->i : -1.0f;
	float cy0 = corner_expand ? corner_expand->j : -1.0f;
	float cdx = corner_expand ? corner_expand->k : 2.0f;
	float cdy = corner_expand ? corner_expand->l : 2.0f;
	float u0 = primary_texcoords ? primary_texcoords->i : 0.0f;
	float v0 = primary_texcoords ? primary_texcoords->j : 0.0f;
	float du = primary_texcoords ? primary_texcoords->k : 1.0f;
	float dv = primary_texcoords ? primary_texcoords->l : 1.0f;
	float ff = (is_finite_float(frame_fade) && secondary_texcoords) ? std::min<float>(1.0f, std::max<float>(0.0f, frame_fade)) : 0.0f;
	float su0 = secondary_texcoords ? secondary_texcoords->i : u0;
	float sv0 = secondary_texcoords ? secondary_texcoords->j : v0;
	float sdu = secondary_texcoords ? secondary_texcoords->k : du;
	float sdv = secondary_texcoords ? secondary_texcoords->l : dv;
	if (ff > 0.001f) g_particle_batch.has_crossfade = true;

	float r, g, b, a;
	unpack_pixel32(color, r, g, b, a);

	float lx[4] = { cx0 * scale, (cx0 + cdx) * scale, (cx0 + cdx) * scale, cx0 * scale };
	/* Negate local Y so v0 (top of bitmap, cy0 < 0) maps to +ry (top in world space). */
	float ly[4] = { -cy0 * scale, -cy0 * scale, -(cy0 + cdy) * scale, -(cy0 + cdy) * scale };
	float tu[4] = { u0, u0 + du, u0 + du, u0 };
	float tv[4] = { v0, v0, v0 + dv, v0 + dv };
	float stu[4] = { su0, su0 + sdu, su0 + sdu, su0 };
	float stv[4] = { sv0, sv0, sv0 + sdv, sv0 + sdv };

	uint32_t base_v = (uint32_t)g_particle_batch.verts.size();
	if (g_particle_batch.verts.size() + 4u > 65536u) return;
	for (int k = 0; k < 4; k++)
	{
		vk_world_vertex v = {};
		v.px = wp.x + rx.i * lx[k] + ry.i * ly[k];
		v.py = wp.y + rx.j * lx[k] + ry.j * ly[k];
		v.pz = wp.z + rx.k * lx[k] + ry.k * ly[k];
		v.nx = -fwd.i; v.ny = -fwd.j; v.nz = -fwd.k;
		v.tx = rx.i; v.ty = rx.j; v.tz = rx.k;
		v.bx = ry.i; v.by = ry.j; v.bz = ry.k;
		v.u0 = tu[k]; v.v0 = tv[k];
		v.u1 = stu[k]; v.v1 = stv[k];
		v.lx = ff;
		v.r = r; v.g = g; v.b = b; v.a = a;
		g_particle_batch.verts.push_back(v);
	}
	g_particle_batch.indices.push_back(base_v + 0);
	g_particle_batch.indices.push_back(base_v + 1);
	g_particle_batch.indices.push_back(base_v + 2);
	g_particle_batch.indices.push_back(base_v + 0);
	g_particle_batch.indices.push_back(base_v + 2);
	g_particle_batch.indices.push_back(base_v + 3);
}

void rasterizer_particle_group_end(void)
{
	if (!g_particle_batch.active || g_particle_batch.indices.size() < 3)
	{
		g_particle_batch.active = false;
		g_particle_batch.verts.clear();
		g_particle_batch.indices.clear();
		return;
	}

	vk_world_draw_params dp = {};
	if (build_view_proj_matrix(dp.view_proj, dp.camera_pos))
	{
		dp.tex_diffuse = g_particle_batch.diffuse_vk;
		if (g_particle_batch.is_distortion)
		{
			dp.pipeline_mode = VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
			dp.extra_flags = VK_WEXTRA_PARTICLE_DISTORTION;
			dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
			if (g_particle_batch.has_crossfade) dp.flags |= VK_WFLAG_PARTICLE_CROSSFADE;
		}
		else if (g_particle_batch.is_premult_alpha)
		{
			/* alpha_multiply_add: ONE, ONE_MINUS_SRC_ALPHA WITHOUT VK_WFLAG_PREMULT_ALPHA so pure-fire RGB
			 * with alpha=0 stays bright additive while opaque dark soot with alpha=1 blocks the background. */
			dp.pipeline_mode = VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED;
			dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
			if (g_particle_batch.has_crossfade) dp.flags |= VK_WFLAG_PARTICLE_CROSSFADE;
		}
		else
		{
			dp.pipeline_mode = g_particle_batch.is_additive ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
			dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
			if (g_particle_batch.is_additive) dp.flags |= VK_WFLAG_IS_ADDITIVE;
			if (g_particle_batch.is_add_one_one) dp.flags |= VK_WFLAG_ADD_ONE_ONE;
			if (g_particle_batch.is_luma_only) dp.flags |= VK_WFLAG_LUMA_ALPHA;
			if (g_particle_batch.has_crossfade) dp.flags |= VK_WFLAG_PARTICLE_CROSSFADE;
		}
		dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
		dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
		dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
		dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
		dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
		vk_renderer_submit_3d_mesh(&dp, g_particle_batch.verts.data(), (uint32_t)g_particle_batch.verts.size(),
			g_particle_batch.indices.data(), (uint32_t)g_particle_batch.indices.size());
		g_particle_groups_submitted++;
		g_particle_quads_submitted += (uint64_t)(g_particle_batch.indices.size() / 6u);
	}

	g_particle_batch.active = false;
	g_particle_batch.verts.clear();
	g_particle_batch.indices.clear();
}

bool rasterizer_submit_indices(unsigned long primitive_type, unsigned short const *indices, long index_count, long shader_index)
{
	struct s_pm_xform_guard
	{
		~s_pm_xform_guard() { g_pm_has_xform = false; }
	} pm_guard;
	if (!vk_renderer_is_initialized() || !g_submitted_vb || !g_submitted_vb->base_address || !indices || !oh2_safe_rasterizer_index_count(index_count))
		return false;
	if ((primitive_type != D3DPT_TRIANGLELIST && primitive_type != D3DPT_TRIANGLESTRIP) || !g_pm_has_xform)
		return false;

	uint8_t const *vb_bytes = (uint8_t const *)g_submitted_vb->base_address;
	uint32_t stride = g_submitted_vb->stride;
	if (stride < 24 || stride > 256) return false;
	uint32_t vcount_limit = g_submitted_vb->count;
	if (!oh2_safe_vb_vertex_count((long)vcount_limit)) return false;
	bool compressed = (stride <= 36);

	try
	{
	long eff_shader = (shader_index != NONE) ? shader_index : g_last_world_shader_index;
	int pipe_mode = VK_WORLD_OPAQUE;
	uint32_t flags = 0;
	s_cached_shader_mat const *mat = resolve_shader_material(eff_shader, _geometry_part_type_transparent, false, pipe_mode, flags);

	g_world_vert_scratch.clear();
	g_world_idx_scratch.clear();
	size_t est_tris = (primitive_type == D3DPT_TRIANGLESTRIP) ? (size_t)(index_count >= 3 ? index_count - 2 : 0) : (size_t)(index_count / 3);
	g_world_vert_scratch.reserve(est_tris * 3u);
	g_world_idx_scratch.reserve(est_tris * 3u);

	auto emit_tri = [&](unsigned short i0, unsigned short i1, unsigned short i2)
	{
		if (i0 == i1 || i1 == i2 || i0 == i2) return;
		if (vcount_limit > 0 && (i0 >= vcount_limit || i1 >= vcount_limit || i2 >= vcount_limit)) return;
		unsigned short tri[3] = { i0, i1, i2 };
		uint32_t base_v = (uint32_t)g_world_vert_scratch.size();
		for (int k = 0; k < 3; k++)
		{
			uint8_t const *vp = vb_bytes + (size_t)tri[k] * (size_t)stride;
			float lx = 0.0f, ly = 0.0f, lz = 0.0f;
			memcpy(&lx, vp + 0, 4);
			memcpy(&ly, vp + 4, 4);
			memcpy(&lz, vp + 8, 4);
			real_vector3d ln = { 0.0f, 0.0f, 1.0f };
			float u = 0.0f, v_tc = 0.0f;
			if (compressed && stride >= 32)
			{
				unsigned long pn = 0;
				memcpy(&pn, vp + 12, 4);
				uncompress_int32_to_real_vector3d(pn, &ln);
				memcpy(&u, vp + 24, 4);
				memcpy(&v_tc, vp + 28, 4);
			}
			else if (stride >= 56)
			{
				memcpy(&ln.i, vp + 12, 4);
				memcpy(&ln.j, vp + 16, 4);
				memcpy(&ln.k, vp + 20, 4);
				memcpy(&u, vp + 48, 4);
				memcpy(&v_tc, vp + 52, 4);
			}
			vk_world_vertex wv = {};
			wv.px = g_pm_xform[0][0] * lx + g_pm_xform[0][1] * ly + g_pm_xform[0][2] * lz + g_pm_xform[0][3];
			wv.py = g_pm_xform[1][0] * lx + g_pm_xform[1][1] * ly + g_pm_xform[1][2] * lz + g_pm_xform[1][3];
			wv.pz = g_pm_xform[2][0] * lx + g_pm_xform[2][1] * ly + g_pm_xform[2][2] * lz + g_pm_xform[2][3];
			wv.nx = g_pm_xform[0][0] * ln.i + g_pm_xform[0][1] * ln.j + g_pm_xform[0][2] * ln.k;
			wv.ny = g_pm_xform[1][0] * ln.i + g_pm_xform[1][1] * ln.j + g_pm_xform[1][2] * ln.k;
			wv.nz = g_pm_xform[2][0] * ln.i + g_pm_xform[2][1] * ln.j + g_pm_xform[2][2] * ln.k;
			float nlen = sqrtf(wv.nx * wv.nx + wv.ny * wv.ny + wv.nz * wv.nz);
			if (nlen > 0.001f) { wv.nx /= nlen; wv.ny /= nlen; wv.nz /= nlen; } else { wv.nz = 1.0f; }
			wv.tx = 1.0f; wv.by = 1.0f;
			wv.u0 = u; wv.v0 = v_tc;
			wv.r = g_pm_color[0]; wv.g = g_pm_color[1]; wv.b = g_pm_color[2]; wv.a = g_pm_color[3];
			g_world_vert_scratch.push_back(wv);
		}
		g_world_idx_scratch.push_back(base_v + 0);
		g_world_idx_scratch.push_back(base_v + 1);
		g_world_idx_scratch.push_back(base_v + 2);
	};

	if (primitive_type == D3DPT_TRIANGLESTRIP)
	{
		for (long i = 0; i + 2 < index_count; i++)
		{
			if ((i & 1) == 0) emit_tri(indices[i], indices[i + 1], indices[i + 2]);
			else emit_tri(indices[i + 1], indices[i], indices[i + 2]);
		}
	}
	else
	{
		for (long i = 0; i + 2 < index_count; i += 3)
		{
			emit_tri(indices[i + 0], indices[i + 1], indices[i + 2]);
		}
	}
	if (g_world_idx_scratch.size() < 3) return false;

	vk_world_draw_params dp = {};
	if (!build_view_proj_matrix(dp.view_proj, dp.camera_pos)) return false;
	dp.tex_diffuse = (mat && mat->diffuse_vk >= VK_TEX_USER_FIRST) ? mat->diffuse_vk : 0;
	bool pm_add = (mat && mat->is_additive);
	bool pm_premult = (mat && mat->is_premult_alpha);
	dp.pipeline_mode = pm_add ? VK_WORLD_TRANSPARENT_ADD_TWOSIDED : (pm_premult ? VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED : VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED);
	dp.flags = VK_WFLAG_UNLIT | ((dp.tex_diffuse >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u);
	if (pm_add) dp.flags |= VK_WFLAG_IS_ADDITIVE;
	if (mat && mat->is_add_one_one) dp.flags |= VK_WFLAG_ADD_ONE_ONE;
	if (mat && mat->diffuse_is_luma_only) dp.flags |= VK_WFLAG_LUMA_ALPHA;
	if (pm_premult) dp.flags |= VK_WFLAG_PREMULT_ALPHA;
	dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
	dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
	dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
	dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
	vk_renderer_submit_3d_mesh(&dp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
		g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
	g_particle_models_drawn++;
	return true;
	}
	catch (std::exception const &ex)
	{
		port_log("rasterizer: submit_indices caught C++ exception: %s", ex.what());
		return false;
	}
}

/* ---------- D3DDevice static stubs */

void D3DDevice::Begin(D3DPRIMITIVETYPE pt)
{
	if (g_se_active && (pt == D3DPT_TRIANGLESTRIP || pt == D3DPT_TRIANGLEFAN))
	{
		g_se_in_prim = true;
		g_se_prim_type = pt;
		g_se_verts.clear();
	}
}
void D3DDevice::End(void)
{
	if (g_se_active && g_se_in_prim && g_se_verts.size() >= 3)
	{
		float vp_x0 = (float)render.camera.viewport_bounds.x0;
		float vp_y0 = (float)render.camera.viewport_bounds.y0;
		short vp_w = render.camera.viewport_bounds.x1 - render.camera.viewport_bounds.x0;
		short vp_h = render.camera.viewport_bounds.y1 - render.camera.viewport_bounds.y0;
		float vp_norm[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
		if (game_is_ui_shell() && !render.is_ui_view && render_globals.player_window_count <= 1)
		{
			vp_x0 = 0.0f;
			vp_y0 = 0.0f;
			vp_w = (short)(g_main_ui_vp_w > 1.0f ? g_main_ui_vp_w : 640.0f);
			vp_h = (short)(g_main_ui_vp_h > 1.0f ? g_main_ui_vp_h : 480.0f);
		}
		else
		{
			if (vp_w <= 0) vp_w = 640;
			if (vp_h <= 0) vp_h = 480;
			compute_active_vp_norm(vp_norm);
		}

		auto emit_quad = [&](s_se_vertex const &v0, s_se_vertex const &v1, s_se_vertex const &v2, s_se_vertex const &v3)
		{
			vk_ui_quad_cmd cmd;
			memset(&cmd, 0, sizeof(cmd));
			cmd.tex0_handle = g_se_tex_handle;
			cmd.tex1_handle = g_se_tex1_handle;
			cmd.viewport_w = (float)vp_w;
			cmd.viewport_h = (float)vp_h;
			memcpy(cmd.vp_norm, vp_norm, sizeof(cmd.vp_norm));
			cmd.blend_mode = g_se_blend_mode;
			cmd.flags = (g_se_tex_handle >= VK_TEX_USER_FIRST) ? 1u : 0u;
			if (g_se_tex1_handle >= VK_TEX_USER_FIRST)
			{
				cmd.flags |= 2u;
			}
			if (g_se_is_hud_meter)
			{
				cmd.flags |= 64u | ((g_se_hud_mode & 7u) << 8u);
				memcpy(cmd.hud_params, g_se_hud_params, sizeof(cmd.hud_params));
			}
			memcpy(cmd.tint0, g_se_tint, sizeof(cmd.tint0));
			memcpy(cmd.tint1, g_se_tint1, sizeof(cmd.tint1));
			s_se_vertex const *q[4] = { &v0, &v1, &v2, &v3 };
			float min_x = q[0]->x - vp_x0, max_x = min_x;
			float min_y = q[0]->y - vp_y0, max_y = min_y;
			for (int i = 1; i < 4; i++)
			{
				float vx = q[i]->x - vp_x0;
				float vy = q[i]->y - vp_y0;
				if (vx < min_x) min_x = vx;
				if (vx > max_x) max_x = vx;
				if (vy < min_y) min_y = vy;
				if (vy > max_y) max_y = vy;
			}
			float qw = max_x - min_x;
			float qh = max_y - min_y;
			float cx_emb = 0.5f * (min_x + max_x);
			float cy_emb = 0.5f * (min_y + max_y);
			float anchor_x = cx_emb;
			float anchor_y = cy_emb;
			float squash_x = 1.0f;
			float scale_y = 1.0f;
			float shift_y = 0.0f;
			if (g_se_is_emblem_quad && game_is_ui_shell())
			{
				uint32_t win_w = 0, win_h = 0;
				vk_renderer_get_window_size(&win_w, &win_h);
				bool non_auth = !(port_get_config() && port_get_config()->xbox_authentic);
				if (g_se_is_small_emblem_quad)
				{
					/* port: anchor small UI emblem (pregame lobby / PGCR) inside the row border */
					anchor_x = min_x + (non_auth ? (0.04f * qw) : 0.0f);
				}
				if (non_auth && win_w > 0 && win_h > 0 && vp_w > 0 && vp_h > 0)
				{
					float win_aspect = (float)win_w / (float)win_h;
					float vp_aspect = (float)vp_w / (float)vp_h;
					if (win_aspect > vp_aspect * 1.05f)
					{
						squash_x = vp_aspect / win_aspect;
					}
				}
				/* port: FaberLive 64x64 emblems are edge-to-edge while native Xbox sprites include
				 * transparent outer padding; inset UI emblems cleanly inside their frames/rows. */
				if (non_auth && qh > 1.0f)
				{
					if (g_se_is_small_emblem_quad)
					{
						scale_y = 0.72f;
						squash_x *= 0.72f;
						shift_y = -0.14f * qh;
					}
					else
					{
						scale_y = 0.82f;
						squash_x *= 0.82f;
						shift_y = 0.04f * qh;
					}
				}
			}
			for (int i = 0; i < 4; i++)
			{
				float px_v = q[i]->x - vp_x0;
				float py_v = q[i]->y - vp_y0;
				if (squash_x < 0.999f)
				{
					px_v = anchor_x + (px_v - anchor_x) * squash_x;
				}
				if (scale_y < 0.999f || shift_y != 0.0f)
				{
					py_v = anchor_y + (py_v - anchor_y) * scale_y + shift_y;
				}
				cmd.verts[i].x = px_v;
				cmd.verts[i].y = py_v;
				cmd.verts[i].u0 = q[i]->u * g_se_uv_scale_u;
				cmd.verts[i].v0 = q[i]->v * g_se_uv_scale_v;
				cmd.verts[i].u1 = q[i]->u * g_se_uv_scale_u;
				cmd.verts[i].v1 = q[i]->v * g_se_uv_scale_v;
				cmd.verts[i].r = q[i]->r;
				cmd.verts[i].g = q[i]->g;
				cmd.verts[i].b = q[i]->b;
				cmd.verts[i].a = q[i]->a;
			}
			vk_renderer_submit_2d_quad(&cmd);
		};

		if (g_se_prim_type == D3DPT_TRIANGLEFAN && g_se_verts.size() == 4)
		{
			emit_quad(g_se_verts[0], g_se_verts[1], g_se_verts[2], g_se_verts[3]);
		}
		else if (g_se_prim_type == D3DPT_TRIANGLEFAN)
		{
			for (size_t k = 1; k + 1 < g_se_verts.size(); k++)
			{
				emit_quad(g_se_verts[0], g_se_verts[k], g_se_verts[k + 1], g_se_verts[k + 1]);
			}
		}
		else
		{
			for (size_t k = 0; k + 2 < g_se_verts.size(); k++)
			{
				emit_quad(g_se_verts[k], g_se_verts[k + 1], g_se_verts[k + 2], g_se_verts[k + 2]);
			}
		}
	}
	g_se_in_prim = false;
	g_se_active = false;
	g_se_is_hud_meter = false;
	g_se_is_emblem_quad = false;
	g_se_is_small_emblem_quad = false;
	g_se_tex1_handle = 0;
	g_se_verts.clear();
}
HRESULT D3DDevice::BeginVisibilityTest(void)
{
	g_vis_test_active = true;
	g_occ_vert_count = 0;
	g_occ_min_x = 1e9f; g_occ_min_y = 1e9f;
	g_occ_max_x = -1e9f; g_occ_max_y = -1e9f;
	return D3D_OK;
}
HRESULT D3DDevice::EndVisibilityTest(DWORD test_index)
{
	uint32_t slot = test_index & 0x3FFFu;
	uint32_t total_px = g_last_occ_total_px;
	if (g_occ_vert_count >= 3 && g_occ_max_x > g_occ_min_x && g_occ_max_y > g_occ_min_y)
	{
		total_px = (uint32_t)((g_occ_max_x - g_occ_min_x) * (g_occ_max_y - g_occ_min_y));
		if (total_px == 0) total_px = 16u;
	}
	bool occluded = false;
	if (g_last_occ_valid && global_structure_bsp != NULL)
	{
		real_vector3d ray = {
			g_last_occ_world_pt.x - render.camera.position.x,
			g_last_occ_world_pt.y - render.camera.position.y,
			g_last_occ_world_pt.z - render.camera.position.z
		};
		float dist = sqrtf(ray.i * ray.i + ray.j * ray.j + ray.k * ray.k);
		if (dist > 0.25f)
		{
			float trace_len = (dist > 400.0f) ? 250.0f : std::max<float>(0.02f, dist - 0.02f);
			real_vector3d test_vec = {
				(ray.i / dist) * trace_len,
				(ray.j / dist) * trace_len,
				(ray.k / dist) * trace_len
			};
			/* Ignore the local player only when the camera is inside their head (first-person).
			 * In third-person (e.g. driving the Ghost), both the driver and vehicle occlude flares behind them. */
			long ignore_obj = NONE;
			long active_user = players_first_active_user();
			if (active_user != NONE)
			{
				long pi = player_index_from_user_index(active_user);
				if (pi != NONE)
				{
					long unit_idx = player_get(pi)->unit_index;
					if (unit_idx != NONE && object_try_and_get(unit_idx) != NULL)
					{
						real_point3d upos = {};
						object_get_origin(unit_idx, &upos);
						float dx = render.camera.position.x - upos.x;
						float dy = render.camera.position.y - upos.y;
						float dz_feet = render.camera.position.z - upos.z;
						float dz_head = render.camera.position.z - (upos.z + 0.6f);
						if ((dx * dx + dy * dy + dz_feet * dz_feet) < 0.16f ||
							(dx * dx + dy * dy + dz_head * dz_head) < 0.16f)
						{
							ignore_obj = unit_idx;
						}
					}
				}
			}
			collision_result col;
			memset(&col, 0, sizeof(col));
			unsigned long cflags =
				FLAG(_collision_test_structure_bit) |
				FLAG(_collision_test_instanced_geometry_bit) |
				FLAG(_collision_test_objects_bit) |
				FLAG(_collision_test_objects_vehicles_bit) |
				FLAG(_collision_test_objects_bipeds_bit) |
				FLAG(_collision_test_objects_scenery_bit) |
				FLAG(_collision_test_objects_machines_bit) |
				FLAG(_collision_test_objects_controls_bit) |
				FLAG(_collision_test_objects_crates_bit) |
				FLAG(_collision_test_front_facing_surfaces_bit) |
				FLAG(_collision_test_allow_early_out_bit);
			occluded = collision_test_vector(cflags, &render.camera.position, &test_vec, ignore_obj, NONE, &col);
		}
	}
	g_vis_test_results[slot] = occluded ? 0u : total_px;
	g_lf_vis_tests++;
	if (!occluded) g_lf_vis_open++;
	g_vis_test_active = false;
	g_last_occ_valid = false;
	return D3D_OK;
}
HRESULT D3DDevice::GetVisibilityTestResult(DWORD test_index, DWORD *pResult, ULONGLONG *pTime)
{
	if (pResult) *pResult = g_vis_test_results[test_index & 0x3FFFu];
	if (pTime) *pTime = 0;
	return D3D_OK;
}
HRESULT D3DDevice::GetVisibilityTestResult(DWORD test_index, UINT *pResult, ULONGLONG *pTime)
{
	if (pResult) *pResult = g_vis_test_results[test_index & 0x3FFFu];
	if (pTime) *pTime = 0;
	return D3D_OK;
}
void D3DDevice::GetRenderState(D3DRENDERSTATETYPE State, DWORD *pValue)
{
	if (pValue) *pValue = ((unsigned)State < 64) ? g_render_states[State] : 0;
}
void D3DDevice::SetRenderState(D3DRENDERSTATETYPE State, DWORD Value)
{
	if ((unsigned)State < 64) g_render_states[State] = Value;
}
void D3DDevice::SetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) {}
HRESULT D3DDevice::SetPixelShader(DWORD) { return D3D_OK; }
HRESULT D3DDevice::SetPixelShaderProgram(D3DPIXELSHADERDEF const *) { return D3D_OK; }
void D3DDevice::SetScissors(DWORD, BOOL, D3DRECT const *) {}
void D3DDevice::SetVertexShaderConstant(INT, void const *, DWORD) {}
void D3DDevice::SetVertexData2f(INT reg, float u, float v)
{
	if (!g_se_active || !g_se_in_prim) return;
	if (reg == 3 || reg == 1)
	{
		g_se_cur_u = u;
		g_se_cur_v = v;
	}
}
void D3DDevice::SetVertexData4f(INT reg, float x, float y, float z, float w)
{
	if (reg >= 12 && reg <= 14)
	{
		g_pm_xform[reg - 12][0] = x;
		g_pm_xform[reg - 12][1] = y;
		g_pm_xform[reg - 12][2] = z;
		g_pm_xform[reg - 12][3] = w;
		g_pm_has_xform = true;
		return;
	}
	if (g_pm_has_xform && reg >= 0 && reg < 12 && is_finite_float(x) && is_finite_float(y) && is_finite_float(z) && is_finite_float(w))
	{
		g_pm_color[0] = std::min<float>(1.0f, std::max<float>(0.0f, x));
		g_pm_color[1] = std::min<float>(1.0f, std::max<float>(0.0f, y));
		g_pm_color[2] = std::min<float>(1.0f, std::max<float>(0.0f, z));
		g_pm_color[3] = std::min<float>(1.0f, std::max<float>(0.0f, w));
	}
	if (g_vis_test_active && (reg == D3DVSDE_POSITION || reg == NONE))
	{
		if (x < g_occ_min_x) g_occ_min_x = x;
		if (x > g_occ_max_x) g_occ_max_x = x;
		if (y < g_occ_min_y) g_occ_min_y = y;
		if (y > g_occ_max_y) g_occ_max_y = y;
		g_occ_vert_count++;
		return;
	}
	if (!g_se_active || !g_se_in_prim)
	{
		if (reg == 3 || reg == 9 || reg == 10)
		{
			g_pm_color[0] = x; g_pm_color[1] = y; g_pm_color[2] = z; g_pm_color[3] = w;
		}
		return;
	}
	if (reg == 1)
	{
		g_se_cur_u = x;
		g_se_cur_v = y;
	}
	else if (reg == D3DVSDE_POSITION || reg == NONE)
	{
		s_se_vertex v = { x, y, g_se_cur_u, g_se_cur_v, g_se_cur_col[0], g_se_cur_col[1], g_se_cur_col[2], g_se_cur_col[3] };
		g_se_verts.push_back(v);
	}
}
void D3DDevice::SetVertexDataColor(INT reg, D3DCOLOR col)
{
	if (reg == 9 || reg == 3 || reg == D3DVSDE_DIFFUSE)
	{
		unpack_pixel32(col, g_se_cur_col[0], g_se_cur_col[1], g_se_cur_col[2], g_se_cur_col[3]);
	}
}

HRESULT IDirect3DDevice8_PersistDisplay(D3DDevice *) { return D3D_OK; }
void    IDirect3DBaseTexture8_Register(D3DBaseTexture *tex, void *base_address)
{
	if (tex) tex->Data = (DWORD)(uintptr_t)base_address;
}
BOOL    IDirect3DBaseTexture8_IsBusy(D3DBaseTexture *) { return FALSE; }
void    IDirect3DBaseTexture8_BlockUntilNotBusy(D3DBaseTexture *) {}
void    IDirect3DDevice8_KickPushBuffer(D3DDevice *) {}
BOOL    IDirect3DDevice8_IsBusy(D3DDevice *) { return FALSE; }
void    IDirect3DDevice8_Begin(D3DDevice *, D3DPRIMITIVETYPE) {}
void    IDirect3DDevice8_End(D3DDevice *) {}
void    IDirect3DDevice8_SetVertexData4f(D3DDevice *, INT, float, float, float, float) {}

/* ---------- Vertex buffer registration (replacing M1 stubs) */

void rasterizer_vertex_buffer_register(rasterizer_vertex_buffer *vertex_buffer, void *actual_vertex_data, bool is_dynamic)
{
	if (!vertex_buffer || !actual_vertex_data) return;
	/* port: MCC H2PC removed _rasterizer_vertex_declaration_rigid_compressed (enum 2),
	 * shifting every cached blkh vertex declaration index >= 2 down by 1 relative to Xbox.
	 * Normalize once on cache-block load (is_dynamic==false) so Halo 2 engine subsystems
	 * (object_lights, decoratorutils, render_prt) and our Vulkan unpacker see exact Xbox enums.
	 */
	if (!is_dynamic && mcc_content_is_map_open() &&
		vertex_buffer->local_d3d_vertex_buffer.Common != (D3DCOMMON_TYPE_VERTEXBUFFER | 1))
	{
		vertex_buffer->type = (byte)mcc_normalize_vertex_decl_type(true, (int)vertex_buffer->type);
	}
	vertex_buffer->base_address = actual_vertex_data;
	vertex_buffer->hardware_format = &vertex_buffer->local_d3d_vertex_buffer;
	vertex_buffer->local_d3d_vertex_buffer.Common = D3DCOMMON_TYPE_VERTEXBUFFER | 1;
	vertex_buffer->local_d3d_vertex_buffer.Data = (DWORD)(uintptr_t)vertex_buffer->base_address;
}

bool rasterizer_vertex_buffer_in_use(rasterizer_vertex_buffer *)
{
	return false;
}

void rasterizer_vertex_buffer_block_until_idle(rasterizer_vertex_buffer *)
{
}

/* ---------- Screen box & HUD motion sensor blips (replacing M1 stubs) */

void rasterizer_screen_box_begin(void) {}
void rasterizer_screen_box_end(void) {}

void rasterizer_screen_box_draw(rectangle2d const *bounds, real_argb_color const *color)
{
	if (!bounds || !color) return;
	submit_solid_screen_rect((float)bounds->x0, (float)bounds->y0, (float)bounds->x1, (float)bounds->y1,
		color->red, color->green, color->blue, color->alpha);
}

struct s_motion_sensor_blip_cmd
{
	float x, y;
	float fade;
	float radius;
	float r, g, b;
	bool custom;
};
static std::vector<s_motion_sensor_blip_cmd> g_motion_sensor_blips;

void rasterizer_hud_begin(void) {}
void rasterizer_hud_end(void) {}

void rasterizer_hud_motion_sensor_blip_begin(void)
{
	g_motion_sensor_blips.clear();
}

void rasterizer_hud_motion_sensor_blip_draw(real_point2d const *blip_position, real fade, real radius, real_rgb_color const *blip_color, bool custom)
{
	if (!blip_position || !blip_color || fade <= 0.001f || radius <= 0.0f) return;
	if (g_motion_sensor_blips.size() >= 256) return;
	s_motion_sensor_blip_cmd b;
	b.x = blip_position->x;
	b.y = blip_position->y;
	b.fade = fade > 1.0f ? 1.0f : fade;
	b.radius = radius;
	b.r = blip_color->red;
	b.g = blip_color->green;
	b.b = blip_color->blue;
	b.custom = custom;
	g_motion_sensor_blips.push_back(b);
}

void rasterizer_hud_motion_sensor_blip_end(real_point2d const *center_point, real theta)
{
	if (!center_point || !vk_renderer_is_initialized())
	{
		g_motion_sensor_blips.clear();
		return;
	}
	float vp_x0 = (float)render.camera.viewport_bounds.x0;
	float vp_y0 = (float)render.camera.viewport_bounds.y0;
	short vp_w = render.camera.viewport_bounds.x1 - render.camera.viewport_bounds.x0;
	short vp_h = render.camera.viewport_bounds.y1 - render.camera.viewport_bounds.y0;
	if (vp_w <= 0) vp_w = 640;
	if (vp_h <= 0) vp_h = 480;
	float vp_norm[4];
	compute_active_vp_norm(vp_norm);

	float rad = (render_globals.player_window_count > 1) ? 32.0f : 42.0f;
	float cx = center_point->x - vp_x0;
	float cy = center_point->y - vp_y0;
	float hud_fade = 1.0f;
	if (render.user_index >= 0 && render.user_index < k_number_of_users)
	{
		float raw_fade = get_global_hud_fade(render.user_index);
		if (is_finite_float(raw_fade)) hud_fade = raw_fade;
	}
	if (hud_fade <= 0.001f)
	{
		g_motion_sensor_blips.clear();
		return;
	}
	if (hud_fade > 1.0f) hud_fade = 1.0f;

	/* Circular radar backdrop + expanding sweep ring clipped by Xbox circular mask (hudMode == 7u). */
	long sweep_tag = interface_get_tag_index(_interface_bitmap_motion_sweep);
	long mask_tag = interface_get_tag_index(_interface_bitmap_motion_sweep_mask);
	int sweep_vk = (sweep_tag != NONE) ? resolve_bitmap_group_vk_texture(sweep_tag, 0, true, false) : 0;
	int mask_vk = (mask_tag != NONE) ? resolve_bitmap_group_vk_texture(mask_tag, 0, true, false) : 0;
	if (sweep_vk >= VK_TEX_USER_FIRST || mask_vk >= VK_TEX_USER_FIRST)
	{
		real_rgb_color const *hc = default_hud_color(render.user_index);
		float cr = hc ? hc->red : 0.46f;
		float cg = hc ? hc->green : 0.73f;
		float cb = hc ? hc->blue : 1.0f;
		vk_ui_quad_cmd cmd = {};
		cmd.tex0_handle = (sweep_vk >= VK_TEX_USER_FIRST) ? sweep_vk : 0;
		cmd.tex1_handle = (mask_vk >= VK_TEX_USER_FIRST) ? mask_vk : 0;
		cmd.viewport_w = (float)vp_w;
		cmd.viewport_h = (float)vp_h;
		memcpy(cmd.vp_norm, vp_norm, sizeof(cmd.vp_norm));
		cmd.blend_mode = VK_BLEND_ADDITIVE;
		cmd.flags = 1u | ((mask_vk >= VK_TEX_USER_FIRST) ? 2u : 0u) | 64u | (7u << 8u);
		cmd.tint0[0] = cr * hud_fade;
		cmd.tint0[1] = cg * hud_fade;
		cmd.tint0[2] = cb * hud_fade;
		cmd.tint0[3] = hud_fade;
		float xs[4] = { cx - rad, cx + rad, cx + rad, cx - rad };
		float ys[4] = { cy - rad, cy - rad, cy + rad, cy + rad };
		float u0 = -1.0f, u1 = -1.0f, v0 = -1.0f, v1 = -1.0f;
		if (sweep_vk >= VK_TEX_USER_FIRST && is_finite_float(theta) && theta > 0.01f)
		{
			u0 = theta * 0.5f + 0.5f;
			u1 = theta * -0.5f + 0.5f;
			v0 = theta * -0.5f + 0.5f;
			v1 = theta * 0.5f + 0.5f;
		}
		float us[4] = { u0, u1, u1, u0 };
		float vs[4] = { v0, v0, v1, v1 };
		float mu[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
		float mv[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
		for (int i = 0; i < 4; i++)
		{
			cmd.verts[i].x = xs[i]; cmd.verts[i].y = ys[i];
			cmd.verts[i].u0 = us[i]; cmd.verts[i].v0 = vs[i];
			cmd.verts[i].u1 = mu[i]; cmd.verts[i].v1 = mv[i];
			cmd.verts[i].r = cmd.verts[i].g = cmd.verts[i].b = cmd.verts[i].a = 1.0f;
		}
		vk_renderer_submit_2d_quad(&cmd);
	}

	/* Queued radar blips mapped from 64x64 local sensor space into the radar disc */
	long blip_tag = interface_get_tag_index(_interface_bitmap_motion_blip);
	long custom_tag = interface_get_tag_index(_interface_bitmap_iface_map1);
	int blip_vk = (blip_tag != NONE) ? resolve_bitmap_group_vk_texture(blip_tag, 0, true, false) : 0;
	int custom_vk = (custom_tag != NONE) ? resolve_bitmap_group_vk_texture(custom_tag, 0, true, false) : 0;
	float max_r2 = (rad - 3.5f) * (rad - 3.5f);

	for (size_t bi = 0; bi < g_motion_sensor_blips.size(); bi++)
	{
		s_motion_sensor_blip_cmd const &b = g_motion_sensor_blips[bi];
		float sx = (cx - rad) + (b.x / 64.0f) * (2.0f * rad);
		float sy = (cy - rad) + (b.y / 64.0f) * (2.0f * rad);
		float sr = std::min<float>(16.0f, std::max<float>(2.0f, (2.0f * b.radius / 64.0f) * (2.0f * rad)));
		float dx = sx - cx, dy = sy - cy;
		float max_r = rad + sr;
		if (dx * dx + dy * dy > max_r * max_r) continue;

		int tex_vk = b.custom ? (custom_vk >= VK_TEX_USER_FIRST ? custom_vk : blip_vk) : blip_vk;
		float br = b.r * b.fade * hud_fade;
		float bg = b.g * b.fade * hud_fade;
		float bb = b.b * b.fade * hud_fade;

		vk_ui_quad_cmd cmd = {};
		cmd.tex0_handle = (tex_vk >= VK_TEX_USER_FIRST) ? tex_vk : 0;
		cmd.tex1_handle = (mask_vk >= VK_TEX_USER_FIRST) ? mask_vk : 0;
		cmd.viewport_w = (float)vp_w;
		cmd.viewport_h = (float)vp_h;
		memcpy(cmd.vp_norm, vp_norm, sizeof(cmd.vp_norm));
		cmd.blend_mode = VK_BLEND_ADDITIVE;
		cmd.flags = ((tex_vk >= VK_TEX_USER_FIRST) ? 1u : 0u) | ((mask_vk >= VK_TEX_USER_FIRST) ? 2u : 0u) | 64u | (6u << 8u);
		cmd.hud_params[2] = 5u;
		cmd.tint0[0] = cmd.tint0[1] = cmd.tint0[2] = cmd.tint0[3] = 1.0f;
		float xs[4] = { sx - sr, sx + sr, sx + sr, sx - sr };
		float ys[4] = { sy - sr, sy - sr, sy + sr, sy + sr };
		float us[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
		float vs[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
		for (int i = 0; i < 4; i++)
		{
			cmd.verts[i].x = xs[i]; cmd.verts[i].y = ys[i];
			cmd.verts[i].u0 = us[i]; cmd.verts[i].v0 = vs[i];
			cmd.verts[i].u1 = 1.0f - (xs[i] - (cx - rad)) / (2.0f * rad);
			cmd.verts[i].v1 = (ys[i] - (cy - rad)) / (2.0f * rad);
			cmd.verts[i].r = br; cmd.verts[i].g = bg; cmd.verts[i].b = bb; cmd.verts[i].a = 1.0f;
		}
		vk_renderer_submit_2d_quad(&cmd);
	}
	g_motion_sensor_blips.clear();
}

/* ---------- Bitmap lifecycle (replacing stubs) */

unsigned long rasterizer_bitmap_format_to_hardware_format(short format, word, bool linear)
{
	if (format < 0 || format >= k_bitmap_format_count) return 0;
	return (unsigned long)(format + (linear ? 0x100 : 0x10));
}

bool rasterizer_bitmap_new(bitmap_data *bitmap)
{
	if (!bitmap || bitmap->width <= 0 || bitmap->height <= 0) return false;
	s_native_bitmap_entry *entry = get_or_create_bitmap_entry(bitmap);
	if (!entry) return false;

	if (!bitmap->base_address && !TEST_BIT(bitmap->flags, _bitmap_cached_bit))
	{
		size_t sz = estimate_bitmap_size(bitmap);
		if (sz == 0) sz = (size_t)bitmap->width * (size_t)bitmap->height * 4;
		bitmap->base_address = _aligned_malloc(sz, 16);
		if (bitmap->base_address)
		{
			memset(bitmap->base_address, 0, sz);
			entry->owns_pixels = true;
		}
	}

	bitmap->hardware_format = &entry->dummy_hw;
	entry->dirty = true;
	entry->mip0_upgrade_attempted = false;
	return true;
}

void rasterizer_bitmap_delete(bitmap_data *bitmap)
{
	if (!bitmap) return;
	auto it = g_bitmap_map.find(bitmap);
	if (it != g_bitmap_map.end())
	{
		s_native_bitmap_entry *e = it->second;
		if (e->vk_handle > 0) vk_texture_destroy(e->vk_handle);
		if (e->owns_pixels && bitmap->base_address)
		{
			_aligned_free(bitmap->base_address);
			bitmap->base_address = NULL;
		}
		delete e;
		g_bitmap_map.erase(it);
	}
	bitmap->hardware_format = NULL;
}

void *rasterizer_texture_lock(bitmap_data *bitmap, e_rasterizer_texture_lock, long *pitch)
{
	if (!bitmap) return NULL;
	if (!bitmap->base_address)
	{
		rasterizer_bitmap_new(bitmap);
	}
	if (pitch)
	{
		long p = bitmap_mipmap_get_row_pitch(bitmap, 0);
		if (p <= 0)
		{
			short bpp = bitmap_format_get_bits_per_pixel(bitmap->format);
			if (bpp <= 0) bpp = 32;
			p = (bitmap->width * bpp + 7) / 8;
		}
		*pitch = p;
	}
	return bitmap->base_address;
}

void rasterizer_texture_unlock(bitmap_data *bitmap)
{
	if (!bitmap) return;
	s_native_bitmap_entry *e = get_or_create_bitmap_entry(bitmap);
	if (e)
	{
		e->dirty = true;
		e->mip0_upgrade_attempted = false;
	}
}

void rasterizer_bitmap_2d_changed_rect(bitmap_data *bitmap, rectangle2d const *, bool)
{
	if (!bitmap) return;
	s_native_bitmap_entry *e = get_or_create_bitmap_entry(bitmap);
	if (e)
	{
		e->dirty = true;
		e->mip0_upgrade_attempted = false;
	}
}

void rasterizer_bitmap_changed(bitmap_data *bitmap)
{
	if (!bitmap) return;
	s_native_bitmap_entry *e = get_or_create_bitmap_entry(bitmap);
	if (e)
	{
		e->dirty = true;
		e->mip0_upgrade_attempted = false;
	}
}

/* ---------- 2D UI & Text rendering (replacing stubs) */

void rasterizer_psuedo_dynamic_screen_quad_draw(rasterizer_dynamic_screen_geometry_parameters const *parameters, dynamic_screen_vertex *vertices)
{
	submit_screen_quad(parameters, vertices, false);
}

void rasterizer_text_begin(rasterizer_dynamic_screen_geometry_parameters const *parameters)
{
	if (parameters)
	{
		g_active_text_params = *parameters;
		g_active_text_valid = true;
	}
	else
	{
		g_active_text_valid = false;
	}
}

void rasterizer_text_draw_character(dynamic_screen_vertex const *vertices)
{
	if (!g_active_text_valid || !vertices) return;
	submit_screen_quad(&g_active_text_params, vertices, true);
}

void rasterizer_text_end(void)
{
	g_active_text_valid = false;
}

/* ---------- rasterizer_xbox_main.h core lifecycle */

bool rasterizer_preinitialize(void) { return true; }

void rasterizer_initialize(void)
{
	if (g_rasterizer_initialized) return;
	memset(g_render_states, 0, sizeof(g_render_states));
	if (!port_get_config()->headless)
	{
		vk_renderer_init();
	}
	else
	{
		port_log("rasterizer: initialized in headless mode (Vulkan window skipped)");
	}
	rasterizer_globals_initialize();
	rasterizer_globals.vblank_rate = 60;
	rasterizer_globals.device_parameters.vblank_interval = 0;
	rasterizer_globals.vblank_index = 0;
	rasterizer_globals.last_swap_vblank_index = 0;
	rasterizer_globals.frame_index = 0;
	{
		uint32_t vw = 0, vh = 0;
		vk_renderer_get_window_size(&vw, &vh);
		rasterizer_globals.widescreen = oh2_is_widescreen_aspect(vw, vh);
	}
	oh2_bloom_override_reset_state(&g_bloom_override);
	g_in_cinematic_bloom = false;
	oh2_ui_progress_reset_state(&g_ui_progress);
	g_planar_fog_enabled = true;
	memset(&g_shadowbuffer_state, 0, sizeof(g_shadowbuffer_state));
	debug_frame_rate_based_on_system_time = false;
	QueryPerformanceFrequency(&g_qpc_freq);
	QueryPerformanceCounter(&g_qpc_start);
	g_qpc_last_present = g_qpc_start;
	g_qpc_inited = (g_qpc_freq.QuadPart > 0);
	rasterizer_globals_set_bounds(48, 36, 1.0f);
	rasterizer_memory_initialize();
	rasterizer_transparent_geometry_initialize();
	rasterizer_profile_initialize();
	rasterizer_dynamic_reflect_initialize();
	rasterizer_cinematics_initialize();
	geometry_cache_new();
	texture_cache_new();
	rasterizer_text_cache_initialize();
	rasterizer_decals_initialize();
	rasterizer_occlusion_initialize();
	rasterizer_globals.initialized = true;
	g_rasterizer_initialized = true;
}

void rasterizer_screen_flash(void)
{
	if (!vk_renderer_is_initialized() || !rasterizer_debug_options.screen_flashes) return;
	render_screen_flash const &sf = global_window_parameters.screen_flash;
	if (sf.type == _render_screen_flash_type_none || !is_finite_float(sf.intensity) || sf.intensity <= 0.001f)
		return;
	float a = std::min<float>(1.0f, std::max<float>(0.0f, sf.intensity));
	float sr = std::min<float>(1.0f, std::max<float>(0.0f, sf.color.red));
	float sg = std::min<float>(1.0f, std::max<float>(0.0f, sf.color.green));
	float sb = std::min<float>(1.0f, std::max<float>(0.0f, sf.color.blue));
	float sa = std::min<float>(1.0f, std::max<float>(0.0f, sf.color.alpha));

	short vp_w = global_window_parameters.camera.viewport_bounds.x1 - global_window_parameters.camera.viewport_bounds.x0;
	short vp_h = global_window_parameters.camera.viewport_bounds.y1 - global_window_parameters.camera.viewport_bounds.y0;
	if (vp_w <= 0) vp_w = 640;
	if (vp_h <= 0) vp_h = 480;

	vk_ui_quad_cmd cmd;
	memset(&cmd, 0, sizeof(cmd));
	cmd.viewport_w = (float)vp_w;
	cmd.viewport_h = (float)vp_h;
	compute_active_vp_norm(cmd.vp_norm);
	cmd.tint0[0] = cmd.tint0[1] = cmd.tint0[2] = cmd.tint0[3] = 1.0f;
	cmd.tint1[0] = cmd.tint1[1] = cmd.tint1[2] = cmd.tint1[3] = 1.0f;
	cmd.flags = 0;

	float r = sr, g = sg, b = sb, out_a = a;
	/* Match Xbox rasterizer_xbox_screen_effect.cpp:290-355 blend modes.
	 * fade_out/fade_in drive _render_screen_flash_type_lighten with premultiplied alpha
	 * (SRC=ONE, DST=INV_SRC_ALPHA) so (fade_out 0 0 0 0) draws solid black. */
	switch (sf.type)
	{
	case _render_screen_flash_type_lighten:
		cmd.blend_mode = VK_BLEND_PREMUL_ALPHA;
		r = a * sr;
		g = a * sg;
		b = a * sb;
		out_a = a * sa;
		break;
	case _render_screen_flash_type_darken:
		cmd.blend_mode = VK_BLEND_MULTIPLY;
		r = std::max<float>(0.0f, 1.0f - a * sr);
		g = std::max<float>(0.0f, 1.0f - a * sg);
		b = std::max<float>(0.0f, 1.0f - a * sb);
		out_a = 1.0f;
		break;
	case _render_screen_flash_type_max:
		cmd.blend_mode = VK_BLEND_ADDITIVE;
		r = sr;
		g = sg;
		b = sb;
		out_a = a;
		break;
	case _render_screen_flash_type_invert:
		cmd.blend_mode = VK_BLEND_ALPHA;
		r = 1.0f - sr;
		g = 1.0f - sg;
		b = 1.0f - sb;
		out_a = a * 0.5f;
		break;
	case _render_screen_flash_type_min:
	case _render_screen_flash_type_tint:
	default:
		cmd.blend_mode = VK_BLEND_ALPHA;
		r = sr;
		g = sg;
		b = sb;
		out_a = std::min<float>(1.0f, (sa > 0.001f) ? (a * sa) : a);
		break;
	}

	float xs[4] = { 0.0f, (float)vp_w, (float)vp_w, 0.0f };
	float ys[4] = { 0.0f, 0.0f, (float)vp_h, (float)vp_h };
	for (int i = 0; i < 4; i++)
	{
		cmd.verts[i].x = xs[i];
		cmd.verts[i].y = ys[i];
		cmd.verts[i].r = r;
		cmd.verts[i].g = g;
		cmd.verts[i].b = b;
		cmd.verts[i].a = out_a;
	}
	vk_renderer_submit_2d_quad(&cmd);
}

void rasterizer_dispose(void)
{
	if (!g_rasterizer_initialized) return;
	port_log("rasterizer: disposed (particle_groups=%llu, particle_quads=%llu, particle_models=%llu, beams=%llu, contrails=%llu, decals=%llu, decorators=%llu, lens_flares=%llu, widgets=%llu, widget_sprites=%llu, lf_proj=%llu/%llu, lf_vis=%llu/%llu, lf_tex=%llu/%llu)",
		(unsigned long long)g_particle_groups_submitted,
		(unsigned long long)g_particle_quads_submitted,
		(unsigned long long)g_particle_models_drawn,
		(unsigned long long)g_beams_drawn,
		(unsigned long long)g_contrails_submitted,
		(unsigned long long)g_decals_drawn,
		(unsigned long long)g_decorators_drawn,
		(unsigned long long)g_lens_flares_drawn,
		(unsigned long long)g_widgets_submitted,
		(unsigned long long)g_widget_sprites_drawn,
		(unsigned long long)g_lf_proj_ok, (unsigned long long)g_lf_proj_calls,
		(unsigned long long)g_lf_vis_open, (unsigned long long)g_lf_vis_tests,
		(unsigned long long)g_lf_tex_ok, (unsigned long long)g_lf_tex_calls);
	rasterizer_screen_effect_stop();
	rasterizer_transparent_geometry_dispose();
	rasterizer_text_cache_dispose();
	rasterizer_decals_dispose();
	rasterizer_profile_dispose();
	rasterizer_cinematics_dispose();
	texture_cache_delete();
	geometry_cache_delete();
	rasterizer_occlusion_dispose();

	for (auto &kv : g_bitmap_map)
	{
		s_native_bitmap_entry *e = kv.second;
		if (e->vk_handle > 0) vk_texture_destroy(e->vk_handle);
		delete e;
	}
	g_bitmap_map.clear();
	for (auto &kv : g_paletted_bm_map)
	{
		if (kv.second >= VK_TEX_USER_FIRST) vk_texture_destroy(kv.second);
	}
	g_paletted_bm_map.clear();
	for (int i = 0; i < 10; i++)
	{
		if (g_persist_load_tex[i] >= VK_TEX_USER_FIRST)
		{
			vk_texture_destroy(g_persist_load_tex[i]);
			g_persist_load_tex[i] = 0;
		}
	}
	vk_renderer_set_loading_textures(0, 0, 0, 0, 0, NULL);
	if (g_active_bink_vk_tex >= VK_TEX_USER_FIRST)
	{
		vk_texture_destroy(g_active_bink_vk_tex);
		g_active_bink_vk_tex = 0;
	}
	if (g_faberlive_emblem_vk_tex >= VK_TEX_USER_FIRST)
	{
		vk_texture_destroy(g_faberlive_emblem_vk_tex);
		g_faberlive_emblem_vk_tex = 0;
	}
	g_faberlive_emblem_tried = false;
	g_bink_rgba_scratch.clear();
	g_shader_mat_cache.clear();
	g_cached_scenario_index = NONE;

	vk_renderer_shutdown();
	rasterizer_globals.initialized = false;
	g_rasterizer_initialized = false;
}

bool rasterizer_is_initialized(void)
{
	return g_rasterizer_initialized;
}

void rasterizer_reset_state(void) {}

void rasterizer_present(bitmap_data *, bool)
{
	port_config *cfg = port_get_config();
	long next_frame = cfg->frames_presented + 1;
	char const *shot_path = NULL;
	if (!cfg->headless && !cfg->screenshot_taken && cfg->screenshot_path[0] &&
		cfg->screenshot_frame > 0 && next_frame == cfg->screenshot_frame)
	{
		shot_path = cfg->screenshot_path;
		cfg->screenshot_taken = true;
	}

	draw_faberlive_main_menu_card();
	vk_renderer_set_ui_pillarbox(cfg && cfg->xbox_authentic && game_is_available() && game_is_ui_shell());
	vk_renderer_present(cfg->current_map, next_frame, shot_path);
	rasterizer_globals.frame_index++;
	if (cfg->headless || !g_qpc_inited)
	{
		rasterizer_globals.vblank_index += 2;
	}
	else
	{
		double target_dt = oh2_frame_interp_target_dt(cfg->fps_cap);
		if (target_dt > 0.0)
		{
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			double dt = (double)(now.QuadPart - g_qpc_last_present.QuadPart) / (double)g_qpc_freq.QuadPart;
			/* Accurate QPC frame pacing: Sleep while >2.5ms remains, then short spin */
			while (target_dt - dt > 0.0025)
			{
				Sleep(1);
				QueryPerformanceCounter(&now);
				dt = (double)(now.QuadPart - g_qpc_last_present.QuadPart) / (double)g_qpc_freq.QuadPart;
			}
			while (dt < target_dt)
			{
				QueryPerformanceCounter(&now);
				dt = (double)(now.QuadPart - g_qpc_last_present.QuadPart) / (double)g_qpc_freq.QuadPart;
			}
			/* Clamp catch-up drift to <= 2 frame intervals to avoid burst-fast frames after hiccups */
			double expected_next = (double)g_qpc_last_present.QuadPart + target_dt * (double)g_qpc_freq.QuadPart;
			double max_behind = (double)now.QuadPart - 2.0 * target_dt * (double)g_qpc_freq.QuadPart;
			if (expected_next < max_behind) expected_next = (double)now.QuadPart;
			g_qpc_last_present.QuadPart = (LONGLONG)expected_next;
		}
		else
		{
			QueryPerformanceCounter(&g_qpc_last_present);
		}

		rasterizer_globals.vblank_index += (cfg->fps_cap == 30 && !cfg->frame_interpolation) ? 2 : 1;
	}
	rasterizer_globals.last_swap_vblank_index = rasterizer_globals.vblank_index;
	g_pm_has_xform = false;
	g_submitted_vb = NULL;
	port_on_frame_presented();
}

struct s_native_se_override
{
	float blur_amount;
	float blur_radius_px;
	float zoom_blur_amount;
	float zoom_falloff;
	float zoom_cutoff;
	float overlay_color[4];
};
static s_native_se_override g_native_se_override = {};

void openh2_vk_submit_weather_particles(
	long sprites_bitmap_index,
	short weather_type,
	s_weather_particle const *particles,
	s_weather_particle_state const *states,
	long first_particle,
	long count,
	float min_opacity,
	float max_opacity,
	float rain_streak_scale,
	float rain_line_width,
	float elapsed_time)
{
	if (!vk_renderer_is_initialized() || !particles || !states || count <= 0) return;

	bool is_rain = (weather_type == _weather_particle_type_rain);
	int tex_vk = 0;
	if (!is_rain && sprites_bitmap_index != NONE)
	{
		tex_vk = resolve_bitmap_group_vk_texture(sprites_bitmap_index, 0, true, false);
	}

	real_vector3d cam_fwd = render.camera.forward;
	real_vector3d cam_up = render.camera.up;
	normalize_vec3(cam_fwd, 1.0f, 0.0f, 0.0f);
	normalize_vec3(cam_up, 0.0f, 0.0f, 1.0f);
	real_vector3d cam_right = {
		cam_fwd.j * cam_up.k - cam_fwd.k * cam_up.j,
		cam_fwd.k * cam_up.i - cam_fwd.i * cam_up.k,
		cam_fwd.i * cam_up.j - cam_fwd.j * cam_up.i
	};
	normalize_vec3(cam_right, 0.0f, 1.0f, 0.0f);
	real_vector3d bill_up = {
		cam_right.j * cam_fwd.k - cam_right.k * cam_fwd.j,
		cam_right.k * cam_fwd.i - cam_right.i * cam_fwd.k,
		cam_right.i * cam_fwd.j - cam_right.j * cam_fwd.i
	};
	normalize_vec3(bill_up, 0.0f, 0.0f, 1.0f);

	g_world_vert_scratch.clear();
	g_world_idx_scratch.clear();
	long limit = std::min<long>(count, 2048);
	g_world_vert_scratch.reserve((size_t)limit * 4);
	g_world_idx_scratch.reserve((size_t)limit * 6);

	float min_a = std::max<float>(0.0f, std::min<float>(1.0f, min_opacity));
	float max_a = std::max<float>(min_a, std::min<float>(1.0f, max_opacity));
	float rain_w = std::max<float>(0.008f, std::min<float>(0.05f, rain_line_width * 0.006f));
	float dt = (elapsed_time > 0.001f) ? elapsed_time : (1.0f / 30.0f);
	float streak = (rain_streak_scale > 0.01f) ? rain_streak_scale : 1.0f;

	for (long i = 0; i < limit; i++)
	{
		s_weather_particle const &p = particles[first_particle + i];
		s_weather_particle_state const &st = states[first_particle + i];
		if (st.creation_time <= 0.0f) continue;
		if (!is_finite_float(p.position.x) || !is_finite_float(p.position.y) || !is_finite_float(p.position.z)) continue;

		float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
		unpack_pixel32(p.color, cr, cg, cb, ca);
		uint32_t base_v = (uint32_t)g_world_vert_scratch.size();
		vk_world_vertex v[4] = {};

		if (is_rain)
		{
			float tx = p.position.x - streak * st.velocity.i * dt;
			float ty = p.position.y - streak * st.velocity.j * dt;
			float tz = p.position.z - streak * st.velocity.k * dt;
			float dx = p.position.x - tx, dy = p.position.y - ty, dz = p.position.z - tz;
			if (dx * dx + dy * dy + dz * dz < 1e-6f) { dz = 0.25f; tz = p.position.z - 0.25f; }
			float side_x = cam_right.i * rain_w, side_y = cam_right.j * rain_w, side_z = cam_right.k * rain_w;
			float a_tail = min_a * ca;
			float a_head = max_a * ca;
			v[0] = { tx - side_x, ty - side_y, tz - side_z, 0,0,1, 1,0,0, 0,1,0, 0,0, 0,0, 0,0,0, cr,cg,cb,a_tail };
			v[1] = { tx + side_x, ty + side_y, tz + side_z, 0,0,1, 1,0,0, 0,1,0, 1,0, 0,0, 0,0,0, cr,cg,cb,a_tail };
			v[2] = { p.position.x + side_x, p.position.y + side_y, p.position.z + side_z, 0,0,1, 1,0,0, 0,1,0, 1,1, 0,0, 0,0,0, cr,cg,cb,a_head };
			v[3] = { p.position.x - side_x, p.position.y - side_y, p.position.z - side_z, 0,0,1, 1,0,0, 0,1,0, 0,1, 0,0, 0,0,0, cr,cg,cb,a_head };
		}
		else
		{
			float hs = std::max<float>(0.006f, std::min<float>(0.25f, p.size * 1.15f));
			float rx = cam_right.i * hs, ry = cam_right.j * hs, rz = cam_right.k * hs;
			float ux = bill_up.i * hs, uy = bill_up.j * hs, uz = bill_up.k * hs;
			float a = ca;
			v[0] = { p.position.x - rx - ux, p.position.y - ry - uy, p.position.z - rz - uz, 0,0,1, 1,0,0, 0,1,0, 0,1, 0,0, 0,0,0, cr,cg,cb,a };
			v[1] = { p.position.x + rx - ux, p.position.y + ry - uy, p.position.z + rz - uz, 0,0,1, 1,0,0, 0,1,0, 1,1, 0,0, 0,0,0, cr,cg,cb,a };
			v[2] = { p.position.x + rx + ux, p.position.y + ry + uy, p.position.z + rz + uz, 0,0,1, 1,0,0, 0,1,0, 1,0, 0,0, 0,0,0, cr,cg,cb,a };
			v[3] = { p.position.x - rx + ux, p.position.y - ry + uy, p.position.z - rz + uz, 0,0,1, 1,0,0, 0,1,0, 0,0, 0,0, 0,0,0, cr,cg,cb,a };
		}

		for (int k = 0; k < 4; k++) g_world_vert_scratch.push_back(v[k]);
		g_world_idx_scratch.push_back(base_v + 0);
		g_world_idx_scratch.push_back(base_v + 1);
		g_world_idx_scratch.push_back(base_v + 2);
		g_world_idx_scratch.push_back(base_v + 0);
		g_world_idx_scratch.push_back(base_v + 2);
		g_world_idx_scratch.push_back(base_v + 3);
	}

	if (g_world_idx_scratch.size() < 3) return;
	vk_world_draw_params dp = {};
	if (!build_view_proj_matrix(dp.view_proj, dp.camera_pos)) return;
	dp.tex_diffuse = tex_vk;
	dp.pipeline_mode = VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
	dp.flags = VK_WFLAG_UNLIT | ((tex_vk >= VK_TEX_USER_FIRST) ? VK_WFLAG_HAS_DIFFUSE : 0u);
	dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
	dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
	dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
	dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
	dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_CLAMP) | (((uint32_t)VK_TEX_ADDR_CLAMP) << 2);
	vk_renderer_submit_3d_mesh(&dp, g_world_vert_scratch.data(), (uint32_t)g_world_vert_scratch.size(),
		g_world_idx_scratch.data(), (uint32_t)g_world_idx_scratch.size());
}

void openh2_vk_submit_weather_plate(
	long const bitmap_group_indices[k_background_plate_count],
	float const scales[k_background_plate_count],
	float const offset_u[k_background_plate_count],
	float const offset_v[k_background_plate_count],
	float const opacities[k_background_plate_count],
	real_rgb_color const *tint,
	float z_near,
	float z_far)
{
	if (!vk_renderer_is_initialized() || !bitmap_group_indices || !scales || !offset_u || !offset_v || !opacities) return;

	real_vector3d cam_fwd = render.camera.forward;
	real_vector3d cam_up = render.camera.up;
	normalize_vec3(cam_fwd, 1.0f, 0.0f, 0.0f);
	normalize_vec3(cam_up, 0.0f, 0.0f, 1.0f);
	real_vector3d cam_right = {
		cam_fwd.j * cam_up.k - cam_fwd.k * cam_up.j,
		cam_fwd.k * cam_up.i - cam_fwd.i * cam_up.k,
		cam_fwd.i * cam_up.j - cam_fwd.j * cam_up.i
	};
	normalize_vec3(cam_right, 0.0f, 1.0f, 0.0f);
	real_vector3d bill_up = {
		cam_right.j * cam_fwd.k - cam_right.k * cam_fwd.j,
		cam_right.k * cam_fwd.i - cam_right.i * cam_fwd.k,
		cam_right.i * cam_fwd.j - cam_right.j * cam_fwd.i
	};
	normalize_vec3(bill_up, 0.0f, 0.0f, 1.0f);

	float tr = tint ? tint->red : 1.0f;
	float tg = tint ? tint->green : 1.0f;
	float tb = tint ? tint->blue : 1.0f;
	float fov = render.camera.vertical_field_of_view > 0.1f ? render.camera.vertical_field_of_view : 1.0472f;
	float tan_half = tanf(fov * 0.5f);
	uint32_t ww = 640, wh = 480;
	vk_renderer_get_window_size(&ww, &wh);
	float aspect = oh2_compute_viewport_aspect(
		render.camera.viewport_bounds.x0,
		render.camera.viewport_bounds.y0,
		render.camera.viewport_bounds.x1,
		render.camera.viewport_bounds.y1,
		ww, wh);

	for (long i = 0; i < k_background_plate_count; i++)
	{
		if (opacities[i] <= 0.005f || bitmap_group_indices[i] == NONE) continue;
		int tex_vk = resolve_bitmap_group_vk_texture(bitmap_group_indices[i], 0, true, true);
		if (tex_vk < VK_TEX_USER_FIRST) continue;

		float plate_d = z_near + (z_far - z_near) * (0.25f + 0.25f * (float)i);
		if (!is_finite_float(plate_d) || plate_d < 2.0f) plate_d = 4.0f + (float)i * 6.0f;
		if (plate_d > 80.0f) plate_d = 80.0f;
		float p00 = fabsf(global_window_parameters.projection.projection_matrix[0][0]);
		float p11 = fabsf(global_window_parameters.projection.projection_matrix[1][1]);
		float hh = (p11 > 0.05f) ? ((plate_d / p11) * 1.15f) : (plate_d * tan_half * 1.15f);
		float hw = (p00 > 0.05f) ? ((plate_d / p00) * 1.15f) : (hh * aspect);

		float cx = render.camera.position.x + cam_fwd.i * plate_d;
		float cy = render.camera.position.y + cam_fwd.j * plate_d;
		float cz = render.camera.position.z + cam_fwd.k * plate_d;
		float sc = (is_finite_float(scales[i]) && fabsf(scales[i]) > 0.0005f) ? fabsf(scales[i]) : 0.5f;
		float span_v = std::max<float>(0.25f, 2.0f * 1.15f * sc);
		float span_u = span_v * (hw / std::max<float>(hh, 0.001f));
		float ou = is_finite_float(offset_u[i]) ? offset_u[i] : 0.0f;
		float ov = is_finite_float(offset_v[i]) ? offset_v[i] : 0.0f;
		float a = std::max<float>(0.0f, std::min<float>(1.0f, opacities[i]));

		vk_world_vertex v[4] = {
			{ cx - cam_right.i * hw - bill_up.i * hh, cy - cam_right.j * hw - bill_up.j * hh, cz - cam_right.k * hw - bill_up.k * hh, 0,0,1, 1,0,0, 0,1,0, ou,          ov + span_v, 0,0, 0,0,0, tr,tg,tb,a },
			{ cx + cam_right.i * hw - bill_up.i * hh, cy + cam_right.j * hw - bill_up.j * hh, cz + cam_right.k * hw - bill_up.k * hh, 0,0,1, 1,0,0, 0,1,0, ou + span_u, ov + span_v, 0,0, 0,0,0, tr,tg,tb,a },
			{ cx + cam_right.i * hw + bill_up.i * hh, cy + cam_right.j * hw + bill_up.j * hh, cz + cam_right.k * hw + bill_up.k * hh, 0,0,1, 1,0,0, 0,1,0, ou + span_u, ov,          0,0, 0,0,0, tr,tg,tb,a },
			{ cx - cam_right.i * hw + bill_up.i * hh, cy - cam_right.j * hw + bill_up.j * hh, cz - cam_right.k * hw + bill_up.k * hh, 0,0,1, 1,0,0, 0,1,0, ou,          ov,          0,0, 0,0,0, tr,tg,tb,a }
		};
		uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
		vk_world_draw_params dp = {};
		if (!build_view_proj_matrix(dp.view_proj, dp.camera_pos)) return;
		dp.tex_diffuse = tex_vk;
		dp.pipeline_mode = VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED;
		dp.flags = VK_WFLAG_UNLIT | VK_WFLAG_HAS_DIFFUSE;
		dp.tint[0] = dp.tint[1] = dp.tint[2] = dp.tint[3] = 1.0f;
		dp.base_uv_scale[0] = dp.base_uv_scale[1] = 1.0f;
		dp.detail_scales[0] = dp.detail_scales[1] = dp.detail_scales[2] = dp.detail_scales[3] = 1.0f;
		dp.bump_illum_scales[0] = dp.bump_illum_scales[1] = dp.bump_illum_scales[2] = dp.bump_illum_scales[3] = 1.0f;
		dp.sampler_addr_packed = 0x80000000u | ((uint32_t)VK_TEX_ADDR_WRAP) | (((uint32_t)VK_TEX_ADDR_WRAP) << 2);
		vk_renderer_submit_3d_mesh(&dp, v, 4, idx, 6);
	}
}

long rasterizer_supablur(real blur_amount, real intensity, real, long source_target, long, long, long, bool, bool, real, real)
{
	float amt = is_finite_float(blur_amount) ? std::max<float>(0.0f, std::min<float>(1.0f, blur_amount)) : 0.0f;
	float rad = is_finite_float(intensity) ? std::max<float>(1.0f, std::min<float>(6.0f, intensity * 1.5f)) : 2.0f;
	if (amt > g_native_se_override.blur_amount) g_native_se_override.blur_amount = amt;
	if (rad > g_native_se_override.blur_radius_px) g_native_se_override.blur_radius_px = rad;
	return source_target;
}

long rasterizer_supazoom(long, real zoom, real constant0, real constant1, long source_target, long, long, long, bool, bool, real)
{
	float amt = is_finite_float(zoom) ? std::max<float>(0.0f, std::min<float>(1.0f, zoom)) : 0.0f;
	if (amt > g_native_se_override.zoom_blur_amount)
	{
		g_native_se_override.zoom_blur_amount = amt;
		g_native_se_override.zoom_falloff = is_finite_float(constant0) ? std::max<float>(0.05f, std::min<float>(1.0f, constant0)) : 0.55f;
		g_native_se_override.zoom_cutoff = is_finite_float(constant1) ? std::max<float>(0.0f, std::min<float>(0.95f, constant1)) : 0.05f;
	}
	return source_target;
}

void rasterizer_fullscreen_quad_copy_backbuffer_to_target(long, bool)
{
	/* Vulkan offscreen refraction copy runs automatically between opaque and transparent scene passes. */
}

void rasterizer_fullscreen_quad_copy_rendertarget(long, long)
{
	/* Render-target copies are handled natively by Vulkan scene/refract/blur passes. */
}

void rasterizer_fullscreen_quad_color_blend_with_render_target(long, unsigned long color, long, unsigned long)
{
	float a = (float)((color >> 24) & 0xFFu) / 255.0f;
	if (a <= 0.002f) return;
	g_native_se_override.overlay_color[0] = (float)((color >> 16) & 0xFFu) / 255.0f;
	g_native_se_override.overlay_color[1] = (float)((color >> 8) & 0xFFu) / 255.0f;
	g_native_se_override.overlay_color[2] = (float)(color & 0xFFu) / 255.0f;
	g_native_se_override.overlay_color[3] = std::max<float>(g_native_se_override.overlay_color[3], a);
}

void rasterizer_frame_begin(rasterizer_frame_begin_parameters const *parameters)
{
	g_mip0_upgrades_this_frame = 0;
	memset(&g_native_se_override, 0, sizeof(g_native_se_override));
	if (parameters)
	{
		global_frame_parameters = *parameters;
	}
	{
		port_config const *cfg = port_get_config();
		if (cfg && cfg->frame_interpolation && cfg->fps_cap != 30 && game_in_progress())
		{
			long cur_tick = game_time_get();
			if (cur_tick != g_interp_last_tick)
			{
				g_interp_last_tick = cur_tick;
				g_interp_subframe = 0;
			}
			else
			{
				g_interp_subframe++;
			}
			g_interp_alpha = oh2_frame_interp_compute_alpha(
				cfg->frame_interpolation,
				cfg->fps_cap,
				cur_tick,
				game_time_get_leftover_ticks(),
				game_time_get_paused());
		}
		else
		{
			g_interp_alpha = 1.0f;
		}
	}
	{
		uint32_t vw = 0, vh = 0;
		vk_renderer_get_window_size(&vw, &vh);
		rasterizer_globals.widescreen = oh2_is_widescreen_aspect(vw, vh);
	}
	ensure_persistent_loading_textures_cached();
	if (vk_renderer_is_loading_active() && main_game_loaded_map() && game_in_progress() && global_structure_bsp != NULL)
	{
		vk_renderer_loading_update(port_get_config()->current_map, 0.96f, "WARMING RENDERER...");
	}
	vk_renderer_begin_frame();
	rasterizer_profile_frame_begin();
	rasterizer_occlusion_frame_begin();
	geometry_cache_idle();
	texture_cache_idle();
	c_prt_manager::init_frame();
}

void rasterizer_frame_end(void) {}

static rasterizer_window_begin_parameters s_saved_ui_window_params;
static render_camera s_saved_ui_render_camera;
static bool s_saved_ui_window_valid = false;

bool rasterizer_window_begin(rasterizer_window_begin_parameters const *parameters)
{
	if (parameters)
	{
		if (render.is_ui_view)
		{
			s_saved_ui_window_params = global_window_parameters;
			s_saved_ui_render_camera = render.camera;
			s_saved_ui_window_valid = true;
		}
		global_window_parameters = *parameters;
		if (!render.is_ui_view)
		{
			if (rasterizer_globals.screen_bounds.x1 > rasterizer_globals.screen_bounds.x0 &&
				rasterizer_globals.screen_bounds.y1 > rasterizer_globals.screen_bounds.y0)
			{
				g_full_screen_w = (float)(rasterizer_globals.screen_bounds.x1 - rasterizer_globals.screen_bounds.x0);
				g_full_screen_h = (float)(rasterizer_globals.screen_bounds.y1 - rasterizer_globals.screen_bounds.y0);
			}
			if ((float)parameters->camera.viewport_bounds.x1 > g_full_screen_w)
				g_full_screen_w = (float)parameters->camera.viewport_bounds.x1;
			if ((float)parameters->camera.viewport_bounds.y1 > g_full_screen_h)
				g_full_screen_h = (float)parameters->camera.viewport_bounds.y1;

			short vw = parameters->camera.viewport_bounds.x1 - parameters->camera.viewport_bounds.x0;
			short vh = parameters->camera.viewport_bounds.y1 - parameters->camera.viewport_bounds.y0;
			if (vw > 0 && vh > 0)
			{
				g_main_ui_vp_w = (float)vw;
				g_main_ui_vp_h = (float)vh;
			}
		}
	}
	return true;
}

void rasterizer_window_end(void)
{
	if (render.is_ui_view && s_saved_ui_window_valid)
	{
		global_window_parameters = s_saved_ui_window_params;
		render.camera = s_saved_ui_render_camera;
		s_saved_ui_window_valid = false;
	}
}

bool rasterizer_scene_begin(rasterizer_scene_begin_parameters const *parameters)
{
	if (parameters)
	{
		g_current_scene_depth_range = parameters->depth_range;
	}
	else
	{
		g_current_scene_depth_range = _render_scene_depth_range_all;
	}
	rasterizer_transparent_geometry_reset();
	rasterizer_transparent_geometry_begin();
	if (render.is_ui_view)
	{
		submit_ui_3d_view();
	}
	return true;
}

bool rasterizer_scene_end(void)
{
	rasterizer_transparent_geometry_reset();
	return true;
}

void rasterizer_render_scene(bool is_texture_camera)
{
	if (!is_texture_camera && global_structure_bsp != NULL)
	{
		try
		{
			submit_3d_scene();
		}
		catch (std::exception const &ex)
		{
			port_log("rasterizer: caught C++ exception in submit_3d_scene: %s", ex.what());
		}
		rasterizer_postprocess_scene(_render_scene_type_normal, true, true);
	}
}
bool rasterizer_get_shader_level_of_detail(long shader_index, real, long, long *level_of_detail)
{
	if (level_of_detail) *level_of_detail = 0;
	return shader_index != NONE;
}

bool rasterizer_target_get_resolution(long rasterizer_target, long *resolution_x, long *resolution_y)
{
	long w = (long)(g_main_ui_vp_w > 1.0f ? g_main_ui_vp_w : 640.0f);
	long h = (long)(g_main_ui_vp_h > 1.0f ? g_main_ui_vp_h : 480.0f);
	if (rasterizer_target == _rasterizer_target_convolution0) { w /= 2; h /= 2; }
	else if (rasterizer_target == _rasterizer_target_convolution1) { w /= 4; h /= 4; }
	else if (rasterizer_target == _rasterizer_target_convolution2) { w /= 8; h /= 8; }
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	if (resolution_x) *resolution_x = w;
	if (resolution_y) *resolution_y = h;
	return true;
}

void rasterizer_postprocess_scene(long, bool, bool draw_bloom)
{
	if (!vk_renderer_is_initialized()) return;
	vk_postprocess_params pp = {};

	if (global_scenario != NULL && rasterizer_debug_options.screen_effects &&
		global_scenario->screen_effect_references.count > 0 && global_scenario->screen_effect_references.address)
	{
		for (long ri = 0; ri < global_scenario->screen_effect_references.count; ri++)
		{
			s_scenario_screen_effect_reference const *ref =
				TAG_BLOCK_GET_ELEMENT(&global_scenario->screen_effect_references, ri, s_scenario_screen_effect_reference);
			if (!ref || ref->screen_effect.index == NONE) continue;

			float v0 = (ref->runtime_primary_input_interpolator_index != NONE)
				? scenario_interpolator_get_current_value(ref->runtime_primary_input_interpolator_index) : 0.0f;
			float v1 = (ref->runtime_secondary_input_interpolator_index != NONE)
				? scenario_interpolator_get_current_value(ref->runtime_secondary_input_interpolator_index) : 0.0f;
			if (!is_finite_float(v0)) v0 = 0.0f;
			if (!is_finite_float(v1)) v1 = 0.0f;
			float strength = v0 > v1 ? v0 : v1;
			if (strength <= 0.001f) continue;
			if (strength > 1.0f) strength = 1.0f;

			uint8_t const *egor = (uint8_t const *)safe_tag_get('egor', ref->screen_effect.index);
			if (!egor) continue;

			tag_reference const *egor_shader = (tag_reference const *)(egor + 0x40);
			tag_block const *egor_passes = (tag_block const *)(egor + 0x88);
			bool has_conv = false;

			if (egor_passes->count > 0 && egor_passes->address)
			{
				for (long pi = 0; pi < egor_passes->count; pi++)
				{
					uint8_t const *pass = (uint8_t const *)egor_passes->address + (size_t)pi * 0xACu;
					tag_block const *convs = (tag_block const *)(pass + 0xA4);
					if (convs->count > 0 && convs->address)
					{
						uint8_t const *conv = (uint8_t const *)convs->address;
						word cflags = 0;
						float camt = 0.0f, fscale = 1.0f, zfall = 0.55f, zcut = 0.0f;
						memcpy(&cflags, conv + 0x00, 2);
						memcpy(&camt, conv + 0x44, 4);
						memcpy(&fscale, conv + 0x48, 4);
						memcpy(&zfall, conv + 0x50, 4);
						memcpy(&zcut, conv + 0x54, 4);
						if (!is_finite_float(camt) || camt < 0.0f) camt = 0.0f;
						if (!is_finite_float(fscale) || fscale <= 0.01f) fscale = 1.0f;
						if (!is_finite_float(zfall) || zfall <= 0.05f) zfall = 0.55f;
						if (!is_finite_float(zcut) || zcut < 0.0f) zcut = 0.0f;
						if (TEST_BIT(cflags, 2)) /* _screen_effect_convolution_zoom_bit */
						{
							float z_amt = std::min<float>(1.0f, camt * strength);
							if (z_amt > pp.zoom_blur_amount)
							{
								pp.zoom_blur_amount = z_amt;
								pp.zoom_center[0] = 0.5f;
								pp.zoom_center[1] = 0.5f;
								pp.zoom_falloff = std::min<float>(1.0f, zfall);
								pp.zoom_cutoff = std::min<float>(0.95f, zcut);
							}
						}
						else
						{
							float rad = camt * fscale * 0.35f;
							if (rad < 1.0f) rad = 1.0f;
							if (rad > 6.0f) rad = 6.0f;
							if (strength > pp.blur_amount) pp.blur_amount = strength;
							if (rad > pp.blur_radius_px) pp.blur_radius_px = rad;
						}
						has_conv = true;
					}
				}
			}

			if (!has_conv && egor_shader->index != NONE)
			{
				s_shader_definition const *sh = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, egor_shader->index);
				if (sh && sh->postprocess_definition.count > 0 && sh->postprocess_definition.address)
				{
					s_shader_postprocess_definition_new const *sh_pp =
						TAG_BLOCK_GET_ELEMENT(&sh->postprocess_definition, 0, s_shader_postprocess_definition_new);
					if (sh_pp && sh_pp->pixel_constants.count > 0 && sh_pp->pixel_constants.address)
					{
						unpack_pixel32_rgb(*sh_pp->get_pixel_constant(0), pp.desat_color);
						if (strength > pp.desat_amount) pp.desat_amount = strength;
					}
				}
			}
		}
	}

	if (game_is_ui_shell() && pp.desat_amount > 0.5f && pp.blur_amount < 0.01f)
	{
		pp.blur_amount = 0.42f;
		if (pp.blur_radius_px < 2.2f) pp.blur_radius_px = 2.2f;
	}

	if (draw_bloom)
	{
		float base_thr = g_in_cinematic_bloom ? 0.62f : 0.78f;
		float base_int = g_in_cinematic_bloom ? 0.40f : 0.18f;
		if (render.fog.bloom_override_amount > 0.001f)
		{
			float amt = std::min<float>(1.0f, std::max<float>(0.0f, render.fog.bloom_override_amount));
			float ov_thr = render.fog.bloom_override_threshold > 0.05f ? render.fog.bloom_override_threshold : base_thr;
			float ov_int = render.fog.bloom_override_brightness * amt;
			if (ov_int > 1.5f) ov_int = 1.5f;
			pp.bloom_threshold = base_thr + (ov_thr - base_thr) * amt;
			pp.bloom_intensity = base_int * (1.0f - amt) + ov_int;
		}
		else
		{
			pp.bloom_threshold = base_thr;
			pp.bloom_intensity = base_int;
		}
		oh2_bloom_override_apply(&g_bloom_override, &pp.bloom_threshold, &pp.bloom_intensity, &pp.blur_amount);
	}

	static long s_pp_log_scenario = NONE;
	static long s_pp_log_frames = 0;
	if (global_scenario_index != s_pp_log_scenario)
	{
		s_pp_log_scenario = global_scenario_index;
		s_pp_log_frames = 0;
	}
	s_pp_log_frames++;
	bool active_egor = (pp.blur_amount > 0.001f || pp.desat_amount > 0.001f);
	if ((active_egor && s_pp_log_frames <= 180 && (s_pp_log_frames == 1 || s_pp_log_frames == 60 || s_pp_log_frames == 115)) ||
		s_pp_log_frames == 60 || s_pp_log_frames == 115)
	{
		static long s_last_logged_scnr = NONE;
		if (active_egor || s_last_logged_scnr != global_scenario_index)
		{
			port_log("postprocess_diag: f=%ld blur=%.2f(rad=%.1f) desat=%.2f rgb=(%.2f,%.2f,%.2f) bloom=%.2f(thr=%.2f)",
				s_pp_log_frames, pp.blur_amount, pp.blur_radius_px, pp.desat_amount,
				pp.desat_color[0], pp.desat_color[1], pp.desat_color[2],
				pp.bloom_intensity, pp.bloom_threshold);
			if (s_pp_log_frames >= 60) s_last_logged_scnr = global_scenario_index;
		}
	}

	if (g_native_se_override.blur_amount > pp.blur_amount)
	{
		pp.blur_amount = g_native_se_override.blur_amount;
		if (g_native_se_override.blur_radius_px > pp.blur_radius_px) pp.blur_radius_px = g_native_se_override.blur_radius_px;
	}
	if (g_native_se_override.zoom_blur_amount > pp.zoom_blur_amount)
	{
		pp.zoom_blur_amount = g_native_se_override.zoom_blur_amount;
		pp.zoom_center[0] = 0.5f;
		pp.zoom_center[1] = 0.5f;
		pp.zoom_falloff = g_native_se_override.zoom_falloff;
		pp.zoom_cutoff = g_native_se_override.zoom_cutoff;
	}
	if (g_native_se_override.overlay_color[3] > pp.overlay_color[3])
	{
		memcpy(pp.overlay_color, g_native_se_override.overlay_color, sizeof(pp.overlay_color));
	}

	vk_renderer_set_postprocess(&pp);
}
void rasterizer_postprocess_frame(void) {}
void rasterizer_clear(long, unsigned long, real, byte) {}
void rasterizer_set_stencil_mode(short) {}
void rasterizer_set_stipple_mode(short) {}
void rasterizer_set_target(short, short, bool) {}
void rasterizer_set_target_as_texture(short, short, short) {}
void rasterizer_set_texture(short, e_bitmap_type, e_bitmap_usage, long, short, real) {}
bool rasterizer_set_texture_direct(short, long, short, real) { return false; }
bool rasterizer_set_texture_direct_non_blocking(short, long, short) { return false; }
void rasterizer_unset_hack_palette(long) {}
void rasterizer_set_pixel_shader(struct pixel_shader const *) {}
void rasterizer_set_rigid_node_matrix(s_model_skinning_matrix const *) {}
void rasterizer_set_model_skinning(long) {}
void rasterizer_solid_color_conspiracy(void) {}
unsigned long rasterizer_sample_hack_palette(long palette_index, long color_index)
{
	structure_lightmap *sltmp = global_structure_lightmap_get();
	if (sltmp && sltmp->groups.count > 0 && sltmp->groups.address)
	{
		structure_lightmap_group const *lm_group = TAG_BLOCK_GET_ELEMENT(&sltmp->groups, 0, structure_lightmap_group);
		if (lm_group && lm_group->section_palettes.address && palette_index >= 0 && palette_index < lm_group->section_palettes.count)
		{
			long ci = color_index & 0xFF;
			return ((unsigned long const *)lm_group->section_palettes.address)[palette_index * 256 + ci];
		}
	}
	return 0;
}
long rasterizer_xbox_get_default_shader_implementation_index(long, long, long, long, bool, bool) { return 0; }
void rasterizer_set_vblank_callback(rasterizer_vblank_proc) {}
void rasterizer_set_wait_callback(rasterizer_wait_proc) {}
bool rasterizer_wait_complete(void) { return true; }
long rasterizer_vblank_callback(void const *) { return 0; }
void rasterizer_crash_gpu(void) {}
void rasterizer_global_bloom_enter_cinematics(bool entering)
{
	g_in_cinematic_bloom = entering;
}
real rasterizer_distance_to_z_value(real, long) { return 0.0f; }
void rasterizer_setup_windows_vertex_shader_constants(bool, render_camera const &, render_projection const &, long) {}
void rasterizer_setup_viewproj_xform(bool, render_projection const *, real *) {}
static uint32_t pack_rgb24(real_rgb_color const &c)
{
	uint32_t r = (uint32_t)(std::min<float>(1.0f, std::max<float>(0.0f, is_finite_float(c.red) ? c.red : 0.0f)) * 255.0f + 0.5f);
	uint32_t g = (uint32_t)(std::min<float>(1.0f, std::max<float>(0.0f, is_finite_float(c.green) ? c.green : 0.0f)) * 255.0f + 0.5f);
	uint32_t b = (uint32_t)(std::min<float>(1.0f, std::max<float>(0.0f, is_finite_float(c.blue) ? c.blue : 0.0f)) * 255.0f + 0.5f);
	return (r << 16) | (g << 8) | b;
}

static void begin_hud_or_se_capture(long shader_index, bool reset_bitmap_ref)
{
	g_se_active = false;
	g_se_in_prim = false;
	g_se_is_hud_meter = false;
	g_se_hud_mode = 0;
	g_se_is_emblem_quad = false;
	g_se_is_small_emblem_quad = false;
	g_se_hud_params[0] = g_se_hud_params[1] = g_se_hud_params[2] = 0;
	g_se_tex1_handle = 0;
	g_se_tint1[0] = g_se_tint1[1] = g_se_tint1[2] = g_se_tint1[3] = 1.0f;
	g_se_verts.clear();
	g_se_uv_scale_u = 1.0f;
	g_se_uv_scale_v = 1.0f;
	g_se_cur_col[0] = g_se_cur_col[1] = g_se_cur_col[2] = g_se_cur_col[3] = 1.0f;
	if (!vk_renderer_is_initialized()) return;

	float const raw_alpha = new_hud_global_shader_data.alpha;
	float a = raw_alpha;
	if (!is_finite_float(a) || a <= 0.001f) a = 1.0f;
	if (a > 1.0f) a = 1.0f;

	/* Profile / Lobby / Scoreboard / Waypoint Emblem compositing (waypoint_emblem template) */
	if (shader_index != NONE)
	{
		s_shader_definition const *sh_emb = (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index);
		char const *sh_emb_name = tag_get_name(shader_index);
		char const *stem_emb = (sh_emb && sh_emb->shader_template.index != NONE) ? tag_get_name(sh_emb->shader_template.index) : NULL;
		bool is_small_ui_emb = (sh_emb_name && str_contains_ci(sh_emb_name, "ui_small_emblem"));
		bool is_ui_emb_shader = sh_emb_name &&
			!str_contains_ci(sh_emb_name, "mc_emblem") &&
			!str_contains_ci(sh_emb_name, "elite_emblem") &&
			(str_contains_ci(sh_emb_name, "ui_emblem") ||
			 is_small_ui_emb ||
			 str_contains_ci(sh_emb_name, "ui_med_emblem"));
		if ((stem_emb && str_contains_ci(stem_emb, "waypoint_emblem")) || is_ui_emb_shader)
		{
			if (!is_finite_float(raw_alpha) || raw_alpha <= 0.001f)
			{
				if (reset_bitmap_ref) new_hud_global_shader_data.bitmap_group_index = NONE;
				return;
			}
			s_shader_postprocess_definition_new const *pp_emb =
				(sh_emb && sh_emb->postprocess_definition.count > 0 && sh_emb->postprocess_definition.address)
				? TAG_BLOCK_GET_ELEMENT(&sh_emb->postprocess_definition, 0, s_shader_postprocess_definition_new) : NULL;
			if (pp_emb && pp_emb->bitmaps.count >= 1 && pp_emb->bitmaps.address)
			{
				s_player_appearance const *app = NULL;
				long p_idx = get_global_hud_emblem_player_index();
				bool is_local_p0 = false;
				if (p_idx != NONE)
				{
					player_datum const *pd = player_get(p_idx);
					if (pd)
					{
						app = &pd->configuration.appearance;
						is_local_p0 = (pd->controller_index == _controller0);
					}
				}
				if (!app)
				{
					app = get_global_hud_player_appearance();
					if (app && oh2_faberlive_get_cached_profile() != NULL)
					{
						s_player_profile loc_prof;
						long loc_idx = NONE;
						user_interface_controller_get_player_profile(_controller0, &loc_prof, &loc_idx);
						if (loc_idx != NONE &&
							app->emblem_info.foreground_emblem_index == loc_prof.appearance.emblem_info.foreground_emblem_index &&
							app->emblem_info.background_emblem_index == loc_prof.appearance.emblem_info.background_emblem_index &&
							app->change_color_index[2] == loc_prof.appearance.change_color_index[2] &&
							app->change_color_index[3] == loc_prof.appearance.change_color_index[3])
						{
							is_local_p0 = true;
						}
					}
				}

				if (is_local_p0)
				{
					int fl_tex = rasterizer_get_faberlive_emblem_vk_tex();
					if (fl_tex >= VK_TEX_USER_FIRST)
					{
						g_se_tint[0] = g_se_tint[1] = g_se_tint[2] = 1.0f;
						g_se_tint[3] = a;
						g_se_tex_handle = fl_tex;
						g_se_tex1_handle = 0;
						g_se_is_hud_meter = false;
						g_se_hud_mode = 0;
						g_se_is_emblem_quad = true;
						g_se_is_small_emblem_quad = is_small_ui_emb;
						g_se_blend_mode = VK_BLEND_ALPHA;
						g_se_uv_scale_u = 1.0f;
						g_se_uv_scale_v = 1.0f;
						if (new_hud_global_shader_data.bitmap_group_index != NONE)
						{
							bitmap_group const *dbg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, new_hud_global_shader_data.bitmap_group_index);
							if (dbg && dbg->bitmaps.count > 0)
							{
								long dbi = new_hud_global_shader_data.bitmap_index;
								if (dbi < 0 || dbi >= dbg->bitmaps.count) dbi = 0;
								bitmap_data const *dbd = TAG_BLOCK_GET_ELEMENT(&dbg->bitmaps, dbi, bitmap_data);
								if (dbd && TEST_BIT(dbd->flags, _bitmap_linear_bit) && dbd->width > 0 && dbd->height > 0)
								{
									g_se_uv_scale_u = 1.0f / (float)dbd->width;
									g_se_uv_scale_v = 1.0f / (float)dbd->height;
								}
							}
						}
						if (reset_bitmap_ref) new_hud_global_shader_data.bitmap_group_index = NONE;
						g_se_active = true;
						return;
					}
				}

				long bg_idx = app ? (long)app->emblem_info.background_emblem_index : 0;
				long fg_idx = app ? (long)app->emblem_info.foreground_emblem_index : 0;

				long bg_grp = pp_emb->get_bitmap(0)->bitmap_group_index;
				int bg_vk = 0;
				if (bg_grp != NONE)
				{
					bitmap_group const *bgg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, bg_grp);
					if (bgg && bgg->bitmaps.count > 0)
					{
						if (bg_idx < 0) bg_idx = 0;
						if (bg_idx >= bgg->bitmaps.count) bg_idx = bgg->bitmaps.count - 1;
						bg_vk = resolve_bitmap_group_vk_texture(bg_grp, bg_idx, true, false);
					}
				}
				int fg_vk = 0;
				if (pp_emb->bitmaps.count >= 2)
				{
					long fg_grp = pp_emb->get_bitmap(1)->bitmap_group_index;
					if (fg_grp != NONE)
					{
						bitmap_group const *fgg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, fg_grp);
						if (fgg && fgg->bitmaps.count > 0)
						{
							if (fg_idx < 0) fg_idx = 0;
							if (fg_idx >= fgg->bitmaps.count) fg_idx = fgg->bitmaps.count - 1;
							fg_vk = resolve_bitmap_group_vk_texture(fg_grp, fg_idx, true, false);
						}
					}
				}
				if (bg_vk >= VK_TEX_USER_FIRST)
				{
					shader_extern_info const *ext = new_hud_get_shader_extern_info();
					unsigned long cc[4] = { 0, 0, 0, 0 };
					bool have_cc = false;
					if (ext && ext->change_color_count >= 4)
					{
						for (int ci = 0; ci < 4; ci++) cc[ci] = ext->change_colors[ci];
						have_cc = ((cc[0] | cc[1] | cc[2] | cc[3]) & 0x00FFFFFFu) != 0;
					}
					if (!have_cc && app)
					{
						real_rgb_color cols[4];
						bool use_team = false;
						long team_idx = NONE;
						if (p_idx != NONE && game_engine_has_teams())
						{
							player_datum const *pd_cc = player_get(p_idx);
							if (pd_cc)
							{
								team_idx = pd_cc->configuration.team_index;
								use_team = true;
							}
						}
						network_get_player_colors(team_idx, use_team, app, cols);
						for (int ci = 0; ci < 4; ci++) cc[ci] = pack_rgb24(cols[ci]);
					}
					if (((cc[0] | cc[1] | cc[2] | cc[3]) & 0x00FFFFFFu) == 0)
					{
						cc[0] = 0x003B5D9Eu; cc[1] = 0x001D2F52u;
						cc[2] = 0x00FFFFFFu; cc[3] = 0x00E09A28u;
					}
					unpack_pixel32_rgb(cc[0], g_se_tint);
					g_se_tint[3] = a;
					unpack_pixel32_rgb(cc[1], g_se_tint1);
					g_se_tint1[3] = 1.0f;
					g_se_hud_params[0] = cc[2] & 0x00FFFFFFu;
					g_se_hud_params[1] = cc[3] & 0x00FFFFFFu;
					uint32_t emb_flags = 0;
					if (!app || !app->emblem_info.flags.test(_emblem_info_flag_alternate_foreground_channel_off))
						emb_flags |= 1u;
					if (app && app->emblem_info.flags.test(_emblem_info_flag_flip_background))
						emb_flags |= 2u;
					if (app && app->emblem_info.flags.test(_emblem_info_flag_flip_foreground))
						emb_flags |= 4u;
					g_se_hud_params[2] = emb_flags;

					g_se_tex_handle = bg_vk;
					g_se_tex1_handle = fg_vk;
					g_se_is_hud_meter = true;
					g_se_hud_mode = 5;
					g_se_is_emblem_quad = true;
					g_se_is_small_emblem_quad = is_small_ui_emb;
					g_se_blend_mode = VK_BLEND_ALPHA;
					g_se_uv_scale_u = 1.0f;
					g_se_uv_scale_v = 1.0f;
					if (new_hud_global_shader_data.bitmap_group_index != NONE)
					{
						bitmap_group const *dbg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, new_hud_global_shader_data.bitmap_group_index);
						if (dbg && dbg->bitmaps.count > 0)
						{
							long dbi = new_hud_global_shader_data.bitmap_index;
							if (dbi < 0 || dbi >= dbg->bitmaps.count) dbi = 0;
							bitmap_data const *dbd = TAG_BLOCK_GET_ELEMENT(&dbg->bitmaps, dbi, bitmap_data);
							if (dbd && TEST_BIT(dbd->flags, _bitmap_linear_bit) && dbd->width > 0 && dbd->height > 0)
							{
								g_se_uv_scale_u = 1.0f / (float)dbd->width;
								g_se_uv_scale_v = 1.0f / (float)dbd->height;
							}
						}
					}
					if (reset_bitmap_ref) new_hud_global_shader_data.bitmap_group_index = NONE;
					g_se_active = true;
					return;
				}
			}
		}
	}

	int tex_vk = 0;
	bool is_rank_icon = false;
	if (new_hud_global_shader_data.bitmap_group_index != NONE)
	{
		bitmap_group const *bg = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, new_hud_global_shader_data.bitmap_group_index);
		if (bg && bg->bitmaps.count > 0)
		{
			long bi = new_hud_global_shader_data.bitmap_index;
			short rank_idx = get_global_hud_player_rank_index();
			if (rank_idx != NONE && bg->bitmaps.count >= 50 && bi == 0)
			{
				bi = rank_idx;
				is_rank_icon = true;
			}
			if (bi < 0 || bi >= bg->bitmaps.count) bi = 0;
			bitmap_data const *bd = TAG_BLOCK_GET_ELEMENT(&bg->bitmaps, bi, bitmap_data);
			if (bd && TEST_BIT(bd->flags, _bitmap_linear_bit) && bd->width > 0 && bd->height > 0)
			{
				g_se_uv_scale_u = 1.0f / (float)bd->width;
				g_se_uv_scale_v = 1.0f / (float)bd->height;
			}
			tex_vk = resolve_bitmap_group_vk_texture(new_hud_global_shader_data.bitmap_group_index, bi, true, false);
		}
		if (reset_bitmap_ref)
		{
			new_hud_global_shader_data.bitmap_group_index = NONE;
		}
	}
	if (tex_vk < VK_TEX_USER_FIRST && shader_index != NONE)
	{
		int dummy_pipe = VK_WORLD_OPAQUE;
		uint32_t dummy_flags = 0;
		s_cached_shader_mat const *mat = resolve_shader_material(shader_index, _geometry_part_type_transparent, false, dummy_pipe, dummy_flags);
		if (mat && mat->diffuse_vk >= VK_TEX_USER_FIRST) tex_vk = mat->diffuse_vk;
	}
	if (tex_vk < VK_TEX_USER_FIRST) return;

	g_se_tex_handle = tex_vk;
	g_se_blend_mode = VK_BLEND_ALPHA;
	bool has_shader_diffuse = false;
	if (shader_index != NONE)
	{
		int pm = VK_WORLD_OPAQUE;
		uint32_t fl = 0;
		s_cached_shader_mat const *mat = resolve_shader_material(shader_index, _geometry_part_type_transparent, false, pm, fl);
		if (mat && mat->is_additive) g_se_blend_mode = VK_BLEND_ADDITIVE;
		if (mat && mat->diffuse_vk >= VK_TEX_USER_FIRST) has_shader_diffuse = true;
	}
	g_se_is_hud_meter = (reset_bitmap_ref && (!has_shader_diffuse || is_rank_icon));

	if (g_se_is_hud_meter)
	{
		bool elite_hud = (render.user_index >= 0 && render.user_index < k_number_of_users) ? new_hud_use_elite_hud(render.user_index) : false;

		s_shader_definition const *sh = (shader_index != NONE) ? (s_shader_definition const *)safe_tag_get(SHADER_DEFINITION_TAG, shader_index) : NULL;
		char const *sh_name = (shader_index != NONE) ? tag_get_name(shader_index) : NULL;
		char const *stem_name = (sh && sh->shader_template.index != NONE) ? tag_get_name(sh->shader_template.index) : NULL;
		s_shader_postprocess_definition_new const *pp = (sh && sh->postprocess_definition.count > 0 && sh->postprocess_definition.address)
			? TAG_BLOCK_GET_ELEMENT(&sh->postprocess_definition, 0, s_shader_postprocess_definition_new) : NULL;

		bool const is_waypoint_arrow_meter = stem_name && str_contains_ci(stem_name, "waypoint_arrow_meter");
		bool const is_waypoint_arrow = !is_waypoint_arrow_meter && stem_name && str_contains_ci(stem_name, "waypoint_arrow");
		bool const is_waypoint_icon_meter = stem_name && str_contains_ci(stem_name, "waypoint_icon_meter");
		bool const is_waypoint_shader = is_waypoint_arrow_meter || is_waypoint_arrow || is_waypoint_icon_meter;

		if (!is_waypoint_shader && render.user_index >= 0 && render.user_index < k_number_of_users)
		{
			/* new_hud_waypoints.cpp already multiplies new_hud_global_shader_data.alpha by user_alpha. */
			float ua = new_hud_global_shader_data.user_alpha[render.user_index];
			if (oh2_hud_should_suppress_for_user_alpha(is_waypoint_shader, is_rank_icon, game_in_progress() && !game_is_ui_shell(), ua))
			{
				return;
			}
			if (is_finite_float(ua) && ua > 0.001f && ua < 1.0f) a *= ua;
		}

		auto clamp01 = [](float v, float def) -> float {
			return is_finite_float(v) ? std::min<float>(1.0f, std::max<float>(0.0f, v)) : def;
		};
		auto unpack_nonzero_pc = [](unsigned long c, float dst[3]) -> bool {
			float tmp[3] = {};
			unpack_pixel32_rgb(c, tmp);
			if (tmp[0] + tmp[1] + tmp[2] > 0.01f)
			{
				dst[0] = tmp[0]; dst[1] = tmp[1]; dst[2] = tmp[2];
				return true;
			}
			return false;
		};

		if (is_waypoint_shader)
		{
			if (!is_finite_float(raw_alpha) || raw_alpha <= 0.001f) return;
			float wp_alpha = std::min<float>(1.0f, raw_alpha);
			real_rgb_color pc = new_hud_global_shader_data.primary_color;
			real_rgb_color sc = new_hud_global_shader_data.secondary_color;
			if (pc.red + pc.green + pc.blue <= 0.001f && sc.red + sc.green + sc.blue <= 0.001f)
			{
				if (render.user_index >= 0 && render.user_index < k_number_of_users)
				{
					pc = *default_hud_color(render.user_index);
					sc = pc;
				}
				else
				{
					pc = { 0.46f, 0.73f, 1.0f };
					sc = pc;
				}
			}

			g_se_hud_mode = 6;
			if (is_waypoint_arrow_meter)
			{
				g_se_hud_params[2] = 3u;
				g_se_tint[0] = pc.red; g_se_tint[1] = pc.green; g_se_tint[2] = pc.blue; g_se_tint[3] = wp_alpha;
				g_se_tint1[0] = sc.red; g_se_tint1[1] = sc.green; g_se_tint1[2] = sc.blue; g_se_tint1[3] = clamp01(new_hud_global_shader_data.arrow_t, 1.0f);
			}
			else if (is_waypoint_arrow)
			{
				float os_fade = 1.0f - clamp01(new_hud_global_shader_data.offscreen_amount, 0.0f);
				g_se_hud_params[2] = 2u;
				g_se_tint[0] = pc.red; g_se_tint[1] = pc.green; g_se_tint[2] = pc.blue; g_se_tint[3] = wp_alpha * os_fade;
				g_se_tint1[0] = sc.red; g_se_tint1[1] = sc.green; g_se_tint1[2] = sc.blue; g_se_tint1[3] = 1.0f;
			}
			else /* is_waypoint_icon_meter */
			{
				g_se_hud_params[2] = 4u;
				g_se_tint[0] = pc.red; g_se_tint[1] = pc.green; g_se_tint[2] = pc.blue; g_se_tint[3] = wp_alpha;
				g_se_tint1[0] = sc.red; g_se_tint1[1] = sc.green; g_se_tint1[2] = sc.blue; g_se_tint1[3] = clamp01(new_hud_global_shader_data.theta, 1.0f);
			}
		}
		else if (is_rank_icon || (stem_name && str_contains_ci(stem_name, "player_training")))
		{
			g_se_hud_mode = 6;
			g_se_hud_params[2] = 0u;
			g_se_tint[0] = g_se_tint[1] = g_se_tint[2] = 1.0f;
			g_se_tint[3] = a;
		}
		else if (stem_name && str_contains_ci(stem_name, "dashlight_generic"))
		{
			g_se_hud_mode = 6;
			g_se_hud_params[2] = 1u;
			float fill_rgb[3] = { 0.16f, 0.59f, 1.0f };
			float hi_rgb[3]   = { 0.67f, 0.84f, 1.0f };
			uint32_t core_c = 0x00FFFFFFu;
			if (pp && pp->pixel_constants.address)
			{
				if (pp->pixel_constants.count > 2) unpack_pixel32_rgb(*pp->get_pixel_constant(2), fill_rgb);
				if (pp->pixel_constants.count > 3) unpack_pixel32_rgb(*pp->get_pixel_constant(3), hi_rgb);
				if (pp->pixel_constants.count > 4) core_c = (*pp->get_pixel_constant(4)) & 0x00FFFFFFu;
			}
			g_se_tint[0] = hi_rgb[0]; g_se_tint[1] = hi_rgb[1]; g_se_tint[2] = hi_rgb[2]; g_se_tint[3] = a;
			g_se_tint1[0] = fill_rgb[0]; g_se_tint1[1] = fill_rgb[1]; g_se_tint1[2] = fill_rgb[2]; g_se_tint1[3] = 1.0f;
			g_se_hud_params[0] = core_c;
		}
		else if (stem_name && str_contains_ci(stem_name, "shield_test"))
		{
			g_se_hud_mode = 1;
			real_rgb_color c_bright = new_hud_global_shader_data.color2;
			real_rgb_color c_dark = new_hud_global_shader_data.color1;
			if (c_bright.red + c_bright.green + c_bright.blue <= 0.01f)
			{
				if (elite_hud) { c_bright = { 0.61f, 0.27f, 0.76f }; c_dark = { 0.27f, 0.02f, 0.60f }; }
				else { c_bright = { 0.00f, 0.47f, 0.94f }; c_dark = { 0.00f, 0.33f, 0.67f }; }
			}
			float fill = clamp01(new_hud_global_shader_data.input_values[1], 1.0f);
			float prev = clamp01(new_hud_global_shader_data.input_values[0], fill);
			g_se_tint[0] = c_bright.red; g_se_tint[1] = c_bright.green; g_se_tint[2] = c_bright.blue; g_se_tint[3] = a;
			g_se_tint1[0] = c_dark.red; g_se_tint1[1] = c_dark.green; g_se_tint1[2] = c_dark.blue; g_se_tint1[3] = fill;
			g_se_hud_params[0] = (uint32_t)(prev * 65535.0f + 0.5f);
			g_se_hud_params[1] = pack_rgb24(new_hud_global_shader_data.color0);
		}
		else if (stem_name && str_contains_ci(stem_name, "widget_simple_flash"))
		{
			g_se_hud_mode = 2;
			float base_rgb[3] = { elite_hud ? 0.81f : 0.46f, elite_hud ? 0.56f : 0.73f, elite_hud ? 0.87f : 1.0f };
			float flash_rgb[3] = { 1.0f, 0.0f, 0.0f };
			if (pp && pp->pixel_constants.address)
			{
				if (!elite_hud)
				{
					bool got_base = (pp->pixel_constants.count > 1) && unpack_nonzero_pc(*pp->get_pixel_constant(1), base_rgb);
					if (!got_base && pp->pixel_constants.count > 0)
					{
						unpack_nonzero_pc(*pp->get_pixel_constant(0), base_rgb);
					}
				}
				if (pp->pixel_constants.count > 2) unpack_nonzero_pc(*pp->get_pixel_constant(2), flash_rgb);
			}
			float f = clamp01(new_hud_global_shader_data.input_values[0], 0.0f);
			g_se_tint[0] = base_rgb[0] + (flash_rgb[0] - base_rgb[0]) * f;
			g_se_tint[1] = base_rgb[1] + (flash_rgb[1] - base_rgb[1]) * f;
			g_se_tint[2] = base_rgb[2] + (flash_rgb[2] - base_rgb[2]) * f;
			g_se_tint[3] = a;
		}
		else if (sh_name && str_contains_ci(sh_name, "scope"))
		{
			g_se_hud_mode = 3;
			float sc_rgb[3] = { elite_hud ? 0.72f : 0.69f, elite_hud ? 0.50f : 0.86f, elite_hud ? 0.88f : 1.0f };
			if (!elite_hud && pp && pp->pixel_constants.address && pp->pixel_constants.count > 3)
			{
				unpack_nonzero_pc(*pp->get_pixel_constant(3), sc_rgb);
			}
			g_se_tint[0] = sc_rgb[0]; g_se_tint[1] = sc_rgb[1]; g_se_tint[2] = sc_rgb[2]; g_se_tint[3] = a;
		}
		else if (stem_name && (str_contains_ci(stem_name, "widget_legacy_meter") || str_contains_ci(stem_name, "ammo_meter")))
		{
			g_se_hud_mode = 4;
			float br[3] = { elite_hud ? 0.71f : 0.29f, elite_hud ? 0.47f : 0.58f, elite_hud ? 0.88f : 0.87f };
			float hi[3] = { br[0], br[1], br[2] };
			float dk[3] = { elite_hud ? 0.27f : 0.12f, elite_hud ? 0.02f : 0.38f, elite_hud ? 0.60f : 0.65f };
			if (pp && pp->pixel_constants.address)
			{
				if (!elite_hud && pp->pixel_constants.count > 1)
				{
					unpack_pixel32_rgb(*pp->get_pixel_constant(1), br);
					hi[0] = br[0]; hi[1] = br[1]; hi[2] = br[2];
				}
				if (pp->pixel_constants.count > 2)
				{
					float pc2[3] = {};
					unpack_pixel32_rgb(*pp->get_pixel_constant(2), pc2);
					if (pc2[0] + pc2[1] + pc2[2] > 0.01f)
					{
						if (!elite_hud)
						{
							hi[0] = pc2[0]; hi[1] = pc2[1]; hi[2] = pc2[2];
						}
						else if (pp->pixel_constants.count > 1)
						{
							float pc1[3] = {};
							unpack_pixel32_rgb(*pp->get_pixel_constant(1), pc1);
							if (fabsf(pc2[0] - pc1[0]) + fabsf(pc2[1] - pc1[1]) + fabsf(pc2[2] - pc1[2]) > 0.05f)
							{
								hi[0] = pc2[0]; hi[1] = pc2[1]; hi[2] = pc2[2];
							}
						}
					}
				}
				if (!elite_hud && pp->pixel_constants.count > 3) unpack_pixel32_rgb(*pp->get_pixel_constant(3), dk);
			}
			float fill = clamp01(new_hud_global_shader_data.input_values[0], 0.0f);
			g_se_tint[0] = br[0]; g_se_tint[1] = br[1]; g_se_tint[2] = br[2]; g_se_tint[3] = a;
			g_se_tint1[0] = dk[0]; g_se_tint1[1] = dk[1]; g_se_tint1[2] = dk[2]; g_se_tint1[3] = fill;
			real_rgb_color hi_c = { hi[0], hi[1], hi[2] };
			g_se_hud_params[0] = pack_rgb24(hi_c);
		}
		else if (stem_name && str_contains_ci(stem_name, "widget_meter_custom"))
		{
			g_se_hud_mode = 4;
			real_rgb_color c0 = new_hud_global_shader_data.color0;
			real_rgb_color c1 = new_hud_global_shader_data.color1;
			float fill = clamp01(new_hud_global_shader_data.input_values[0], 0.0f);
			if (c0.red + c0.green + c0.blue > 0.01f)
			{
				g_se_tint[0] = c0.red; g_se_tint[1] = c0.green; g_se_tint[2] = c0.blue; g_se_tint[3] = a;
			}
			else
			{
				g_se_tint[0] = elite_hud ? 0.71f : 0.29f;
				g_se_tint[1] = elite_hud ? 0.47f : 0.58f;
				g_se_tint[2] = elite_hud ? 0.88f : 0.87f;
				g_se_tint[3] = a;
			}
			if (c1.red + c1.green + c1.blue > 0.01f)
			{
				g_se_tint1[0] = c1.red; g_se_tint1[1] = c1.green; g_se_tint1[2] = c1.blue; g_se_tint1[3] = fill;
			}
			else
			{
				g_se_tint1[0] = elite_hud ? 0.27f : 0.12f;
				g_se_tint1[1] = elite_hud ? 0.02f : 0.38f;
				g_se_tint1[2] = elite_hud ? 0.60f : 0.65f;
				g_se_tint1[3] = fill;
			}
			real_rgb_color hi_c = { g_se_tint[0], g_se_tint[1], g_se_tint[2] };
			g_se_hud_params[0] = pack_rgb24(hi_c);
		}
		else if (stem_name && str_contains_ci(stem_name, "widget_simple_custom"))
		{
			g_se_hud_mode = 0;
	g_se_is_emblem_quad = false;
	g_se_is_small_emblem_quad = false;
			real_rgb_color c0 = new_hud_global_shader_data.color0;
			real_rgb_color c1 = new_hud_global_shader_data.color1;
			if (c0.red + c0.green + c0.blue > 0.01f)
			{
				g_se_tint[0] = c0.red; g_se_tint[1] = c0.green; g_se_tint[2] = c0.blue; g_se_tint[3] = a;
			}
			else
			{
				g_se_tint[0] = elite_hud ? 0.88f : 0.53f;
				g_se_tint[1] = elite_hud ? 0.72f : 0.77f;
				g_se_tint[2] = 1.0f;
				g_se_tint[3] = a;
			}
			if (c1.red + c1.green + c1.blue > 0.01f)
			{
				g_se_tint1[0] = c1.red; g_se_tint1[1] = c1.green; g_se_tint1[2] = c1.blue; g_se_tint1[3] = 1.0f;
			}
			else
			{
				g_se_tint1[0] = elite_hud ? 0.28f : 0.00f;
				g_se_tint1[1] = elite_hud ? 0.06f : 0.33f;
				g_se_tint1[2] = elite_hud ? 0.56f : 0.67f;
				g_se_tint1[3] = 1.0f;
			}
			real_rgb_color body_c = { g_se_tint[0], g_se_tint[1], g_se_tint[2] };
			g_se_hud_params[0] = pack_rgb24(body_c);
		}
		else
		{
			/* widget_gradient_flash: weapon silhouettes, grenade icons, motion sensor frame */
			g_se_hud_mode = 0;
	g_se_is_emblem_quad = false;
	g_se_is_small_emblem_quad = false;
			float body_br[3] = { elite_hud ? 0.62f : 0.00f, elite_hud ? 0.30f : 0.47f, elite_hud ? 0.84f : 0.94f };
			float body_dk[3] = { elite_hud ? 0.28f : 0.00f, elite_hud ? 0.06f : 0.33f, elite_hud ? 0.56f : 0.67f };
			float hi[3]      = { elite_hud ? 0.88f : 0.53f, elite_hud ? 0.72f : 0.77f, 1.00f };
			float fl_br[3]   = { 1.00f, 0.00f, 0.00f };
			float fl_dk[3]   = { 0.57f, 0.00f, 0.00f };
			float fl_hi[3]   = { 1.00f, 0.67f, 0.67f };
			if (!elite_hud && pp && pp->pixel_constants.address)
			{
				if (pp->pixel_constants.count > 1) unpack_nonzero_pc(*pp->get_pixel_constant(1), body_br);
				if (pp->pixel_constants.count > 2) unpack_nonzero_pc(*pp->get_pixel_constant(2), body_dk);
				if (pp->pixel_constants.count > 3) unpack_nonzero_pc(*pp->get_pixel_constant(3), fl_br);
				if (pp->pixel_constants.count > 4) unpack_nonzero_pc(*pp->get_pixel_constant(4), fl_dk);
				if (pp->pixel_constants.count > 5) unpack_nonzero_pc(*pp->get_pixel_constant(5), hi);
				if (pp->pixel_constants.count > 6) unpack_nonzero_pc(*pp->get_pixel_constant(6), fl_hi);
			}
			float f = clamp01(new_hud_global_shader_data.input_values[0], 0.0f);
			float m_br[3] = { body_br[0] + (fl_br[0] - body_br[0]) * f, body_br[1] + (fl_br[1] - body_br[1]) * f, body_br[2] + (fl_br[2] - body_br[2]) * f };
			float m_dk[3] = { body_dk[0] + (fl_dk[0] - body_dk[0]) * f, body_dk[1] + (fl_dk[1] - body_dk[1]) * f, body_dk[2] + (fl_dk[2] - body_dk[2]) * f };
			float m_hi[3] = { hi[0] + (fl_hi[0] - hi[0]) * f, hi[1] + (fl_hi[1] - hi[1]) * f, hi[2] + (fl_hi[2] - hi[2]) * f };
			g_se_tint[0] = m_hi[0]; g_se_tint[1] = m_hi[1]; g_se_tint[2] = m_hi[2]; g_se_tint[3] = a;
			g_se_tint1[0] = m_dk[0]; g_se_tint1[1] = m_dk[1]; g_se_tint1[2] = m_dk[2]; g_se_tint1[3] = 1.0f;
			real_rgb_color pack_br = { m_br[0], m_br[1], m_br[2] };
			g_se_hud_params[0] = pack_rgb24(pack_br);
		}
	}
	else
	{
		float r = new_hud_global_shader_data.primary_color.red;
		float g = new_hud_global_shader_data.primary_color.green;
		float b = new_hud_global_shader_data.primary_color.blue;
		if (r <= 0.001f && g <= 0.001f && b <= 0.001f)
		{
			r = g = b = 1.0f;
		}
		g_se_tint[0] = r; g_se_tint[1] = g; g_se_tint[2] = b; g_se_tint[3] = a;
	}
	g_se_active = true;
}

void rasterizer_shader_submit(long shader_index, long, long, long, long, real)
{
	if (new_hud_global_shader_data.bitmap_group_index != NONE)
	{
		begin_hud_or_se_capture(shader_index, true);
	}
	else
	{
		g_last_world_shader_index = shader_index;
		g_pm_color[0] = g_pm_color[1] = g_pm_color[2] = g_pm_color[3] = 1.0f;
	}
}

bool rasterizer_shader_submit_and_render_to_target(long shader_index, long, long, long, long target, bool)
{
	if (target != _rasterizer_target_render_primary || !vk_renderer_is_initialized())
	{
		g_se_active = false;
		g_se_in_prim = false;
		g_se_verts.clear();
		return false;
	}
	begin_hud_or_se_capture(shader_index, false);
	return g_se_active;
}
bool rasterizer_dump_target_to_bmp_file_safe(short, char const *) { return false; }

/* port: expose retail mainmenu.map UI bitmaps & live Xbox/MCC map preview thumbnails to Server Browser */
static void oh2_normalize_map_key(char const *src, char *out, size_t out_cap)
{
	if (!out || out_cap == 0) return;
	out[0] = '\0';
	if (!src || !src[0]) return;
	char const *leaf = src;
	for (char const *p = src; *p; p++)
	{
		if (*p == '\\' || *p == '/') leaf = p + 1;
	}
	size_t n = 0;
	for (char const *p = leaf; *p && n + 1 < out_cap; p++)
	{
		if (*p == '.') break;
		char c = *p;
		if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
		if (c == ' ' || c == '-') c = '_';
		out[n++] = c;
	}
	out[n] = '\0';
}

static char const *oh2_map_alias_stem(char const *norm)
{
	static struct { char const *alias; char const *stem; } const k_aliases[] = {
		{ "beaver_creek", "beavercreek" },
		{ "beavercreek", "beavercreek" },
		{ "ivory_tower", "cyclotron" },
		{ "ivorytower", "cyclotron" },
		{ "midship", "midship" },
		{ "lockout", "lockout" },
		{ "ascension", "ascension" },
		{ "zanzibar", "zanzibar" },
		{ "coagulation", "coagulation" },
		{ "colossus", "colossus" },
		{ "foundation", "foundation" },
		{ "headlong", "headlong" },
		{ "waterworks", "waterworks" },
		{ "burial_mounds", "burial_mounds" },
		{ "containment", "containment" },
		{ "warlock", "warlock" },
		{ "sanctuary", "deltatap" },
		{ "turf", "turf" },
		{ "backwash", "backwash" },
		{ "elongation", "elongation" },
		{ "gemini", "gemini" },
		{ "relic", "dune" },
		{ "terminal", "triplicate" },
		{ "desolation", "derelict" },
		{ "tombstone", "highplains" },
		{ "district", "street_sweeper" },
		{ "uplift", "needle" },
		{ "cyclotron", "cyclotron" },
		{ "deltatap", "deltatap" },
		{ "dune", "dune" },
		{ "needle", "needle" },
		{ "triplicate", "triplicate" },
	};
	for (size_t i = 0; i < sizeof(k_aliases) / sizeof(k_aliases[0]); i++)
	{
		if (strcmp(norm, k_aliases[i].alias) == 0) return k_aliases[i].stem;
	}
	return norm;
}

int oh2_rasterizer_resolve_ui_bitmap(char const *tag_path, int sub_index, int *out_w, int *out_h)
{
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	if (!tag_path || !tag_path[0] || !vk_renderer_is_initialized()) return 0;
	if (!cache_file_globals_get_tags_header()) return 0;
	long tag_index = tag_loaded(BITMAP_GROUP_TAG, tag_path);
	if (tag_index == NONE) return 0;
	bitmap_group const *grp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, tag_index);
	if (!grp || grp->bitmaps.count <= 0) return 0;
	long si = sub_index;
	if (si < 0) si = 0;
	if (si >= grp->bitmaps.count) si = grp->bitmaps.count - 1;
	bitmap_data const *bm = TAG_BLOCK_GET_ELEMENT(&grp->bitmaps, si, bitmap_data);
	if (!bm) return 0;
	int vk = resolve_bitmap_group_vk_texture(tag_index, si, true, false);
	if (vk >= VK_TEX_USER_FIRST)
	{
		if (out_w) *out_w = bm->width;
		if (out_h) *out_h = bm->height;
		return vk;
	}
	return 0;
}

static bool oh2_map_name_matches_target(char const *candidate_raw, char const *norm_query, char const *stem_query)
{
	if (!candidate_raw || !candidate_raw[0]) return false;
	char cand[128];
	oh2_normalize_map_key(candidate_raw, cand, sizeof(cand));
	if (!cand[0]) return false;
	char const *cand_stem = oh2_map_alias_stem(cand);
	return strcmp(cand, norm_query) == 0 ||
		strcmp(cand, stem_query) == 0 ||
		strcmp(cand_stem, norm_query) == 0 ||
		strcmp(cand_stem, stem_query) == 0;
}

int oh2_rasterizer_resolve_map_preview(char const *map_name, char const *content_family, int *out_w, int *out_h)
{
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	if (!vk_renderer_is_initialized() || !cache_file_globals_get_tags_header()) return 0;

	if (map_name && map_name[0])
	{
		char norm[128];
		oh2_normalize_map_key(map_name, norm, sizeof(norm));
		char const *stem = oh2_map_alias_stem(norm);
		bool prefer_mcc = (content_family && _stricmp(content_family, "mcc") == 0);

		auto try_mcc = [&]() -> int
		{
			if (!mcc_content_is_active()) return 0;
			s_mcc_mp_map_info const *mcc_maps[64];
			int cnt = mcc_content_get_mp_maps(mcc_maps, 64);
			for (int i = 0; i < cnt; i++)
			{
				if (!mcc_maps[i]) continue;
				if (oh2_map_name_matches_target(mcc_maps[i]->file_stem, norm, stem) ||
					oh2_map_name_matches_target(mcc_maps[i]->display_name, norm, stem))
				{
					bitmap_data const *bm = mcc_content_get_mp_map_preview_bitmap(mcc_maps[i]->synthetic_map_id);
					if (bm)
					{
						int vk = resolve_bitmap_vk_texture(bm, true, false);
						if (vk >= VK_TEX_USER_FIRST)
						{
							if (out_w) *out_w = bm->width;
							if (out_h) *out_h = bm->height;
							return vk;
						}
					}
				}
			}
			return 0;
		};

		auto try_xbox = [&]() -> int
		{
			s_data_array *mp_maps = levels_get_multiplayer_map_handles();
			if (!mp_maps) return 0;
			for (long idx = data_next_index(mp_maps, NONE); idx != NONE; idx = data_next_index(mp_maps, idx))
			{
				s_level_handle_datum const *datum = (s_level_handle_datum const *)datum_try_and_get(mp_maps, idx);
				if (!datum) continue;
				s_multiplayer_ui_level_definition const *def = levels_get_multiplayer_ui_level(datum->map_id);
				if (!def) continue;
				char disp_ascii[64] = "";
				size_t dn = 0;
				for (size_t k = 0; k < k_level_name_length && def->name[0][k] && dn + 1 < sizeof(disp_ascii); k++)
				{
					wchar_t wc = def->name[0][k];
					disp_ascii[dn++] = (wc >= 0x20 && wc < 0x7F) ? (char)wc : ' ';
				}
				disp_ascii[dn] = '\0';
				if (oh2_map_name_matches_target(def->scenario_file, norm, stem) ||
					oh2_map_name_matches_target(disp_ascii, norm, stem))
				{
					if (def->bitmap.index != NONE)
					{
						bitmap_group const *grp = (bitmap_group const *)safe_tag_get(BITMAP_GROUP_TAG, def->bitmap.index);
						if (grp && grp->bitmaps.count > 0)
						{
							bitmap_data const *bm = TAG_BLOCK_GET_ELEMENT(&grp->bitmaps, 0, bitmap_data);
							int vk = resolve_bitmap_group_vk_texture(def->bitmap.index, 0, true, false);
							if (vk >= VK_TEX_USER_FIRST)
							{
								if (out_w && bm) *out_w = bm->width;
								if (out_h && bm) *out_h = bm->height;
								return vk;
							}
						}
					}
				}
			}
			return 0;
		};

		if (prefer_mcc)
		{
			if (int vk = try_mcc()) return vk;
			if (int vk = try_xbox()) return vk;
		}
		else
		{
			if (int vk = try_xbox()) return vk;
			if (int vk = try_mcc()) return vk;
		}
	}

	return oh2_rasterizer_resolve_ui_bitmap("ui\\screens\\game_shell\\pregame_lobby\\unknown_map", 0, out_w, out_h);
}
