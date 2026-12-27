/* Clean-room native compatibility layer replacing the 49 Tier 1 rasterizer,
 * autoexposure, D3D8 state-submission, and debug-draw linker stubs.
 * Targets Halo 2 Xbox sep27 signatures while keeping Vulkan as the sole backend.
 */
#include "cseries/cseries.h"
#include "game/game_globals.h"
#include "math/color_math.h"
#include "math/integer_math.h"
#include "math/real_math.h"
#include "port/port_runtime.h"
#include "rasterizer/rasterizer_debug.h"
#include "rasterizer/rasterizer_globals.h"
#include "rasterizer/xbox/rasterizer_xbox_autoexposure.h"
#include "rasterizer/xbox/rasterizer_xbox_bitmaps.h"
#include "rasterizer/xbox/rasterizer_xbox_debug.h"
#include "rasterizer/xbox/rasterizer_xbox_dynamic_geometry.h"
#include "rasterizer/xbox/rasterizer_xbox_lights.h"
#include "rasterizer/xbox/rasterizer_xbox_main.h"
#include "rasterizer/xbox/rasterizer_xbox_particles.h"
#include "rasterizer/xbox/rasterizer_xbox_shader_submit.h"
#include "rasterizer/xbox/rasterizer_xbox_shader_submit_new.h"
#include "rasterizer/xbox/rasterizer_xbox_submit.h"
#include "rasterizer/xbox/rasterizer_xbox_targets.h"
#include "rasterizer/xbox/rasterizer_xbox_transparent_geometry_old.h"
#include "rasterizer/xbox/rasterizer_xbox_visible_section.h"

#include <float.h>
#include <math.h>

/* ---------- state tracked for native rasterizer compatibility */

static float g_oh2_stipple_alpha = 1.0f;
static bool g_oh2_z_clip_enabled = false;
static real g_oh2_z_clip_near = 0.0f;
static real g_oh2_z_clip_far = 1.0f;
static long g_oh2_light_signal_count = 0;

real_vector3d global_plasma_matrix[3] =
{
	{ 1.0f, 0.0f, 0.0f },
	{ 0.0f, 1.0f, 0.0f },
	{ 0.0f, 0.0f, 1.0f }
};

static bool oh2_is_finite(real v)
{
	return _finite(v) != 0;
}

static bool oh2_is_valid_unit_axis(real_vector3d const &v)
{
	if (!oh2_is_finite(v.i) || !oh2_is_finite(v.j) || !oh2_is_finite(v.k))
	{
		return false;
	}
	float len_sq = v.i * v.i + v.j * v.j + v.k * v.k;
	return len_sq > 1.0e-6f;
}

/* ---------- autoexposure settings (sep27 default values) */

c_rasterizer_autoexposure_settings::c_rasterizer_autoexposure_settings(void)
{
	m_controller = NULL;
	m_view_index = 0;
	m_frame_count = 0;
	reset_to_default_state();
}

void c_rasterizer_autoexposure_settings::reset_to_default_state(void)
{
	m_black_reference = 0.0f;
	m_white_reference = 1.0f;
	m_grey_reference = 0.5f;
	m_smoothed_black_reference = 0.0f;
	m_smoothed_white_reference = 1.0f;
	m_smoothed_grey_reference = 0.5f;
}

/* ---------- visually relevant hooks */

void rasterizer_plasma_lights_update(real dt)
{
	if (!oh2_is_finite(dt) || dt == 0.0f)
	{
		return;
	}

	real scale = rasterizer_debug_options.pad3_scale;
	if (!oh2_is_finite(scale))
	{
		return;
	}

	real_vector3d axis1 = global_window_parameters.camera.forward;
	real_vector3d axis2 = global_window_parameters.camera.up;
	if (!oh2_is_valid_unit_axis(axis1))
	{
		axis1.i = 1.0f; axis1.j = 0.0f; axis1.k = 0.0f;
	}
	else
	{
		float inv_len = 1.0f / sqrtf(axis1.i * axis1.i + axis1.j * axis1.j + axis1.k * axis1.k);
		axis1.i *= inv_len; axis1.j *= inv_len; axis1.k *= inv_len;
	}
	if (!oh2_is_valid_unit_axis(axis2))
	{
		axis2.i = 0.0f; axis2.j = 0.0f; axis2.k = 1.0f;
	}
	else
	{
		float inv_len = 1.0f / sqrtf(axis2.i * axis2.i + axis2.j * axis2.j + axis2.k * axis2.k);
		axis2.i *= inv_len; axis2.j *= inv_len; axis2.k *= inv_len;
	}

	real delta_roll = dt * (0.5f * scale);
	real delta_yaw = dt * (0.3f * scale);
	real_matrix4x3 matrix_1;
	real_matrix4x3 matrix_2;
	matrix4x3_rotation_from_axis_and_angle(&matrix_1, &axis1, sine(delta_roll), cosine(delta_roll));
	matrix4x3_rotation_from_axis_and_angle(&matrix_2, &axis2, sine(delta_yaw), cosine(delta_yaw));

	for (int i = 0; i < 3; i++)
	{
		matrix4x3_transform_normal(&matrix_1, &global_plasma_matrix[i], &global_plasma_matrix[i]);
		matrix4x3_transform_normal(&matrix_2, &global_plasma_matrix[i], &global_plasma_matrix[i]);
	}
}

void rasterizer_submit_stipple(real stipple_value)
{
	if (!oh2_is_finite(stipple_value))
	{
		g_oh2_stipple_alpha = 1.0f;
		return;
	}
	if (stipple_value < 0.0f) stipple_value = 0.0f;
	if (stipple_value > 1.0f) stipple_value = 1.0f;
	g_oh2_stipple_alpha = stipple_value;
}

void rasterizer_dynamic_geometry_submit_shaders(
	long shader_index,
	long implementation_index,
	long level_of_detail,
	long layer_index,
	long pass_index)
{
	long resolved_shader_index = shader_index;
	if (resolved_shader_index == NONE && global_rasterizer_data != NULL)
	{
		resolved_shader_index = global_rasterizer_data->default_shader.index;
	}
	if (resolved_shader_index != NONE)
	{
		rasterizer_shader_submit(resolved_shader_index, level_of_detail, layer_index, pass_index, implementation_index, 640.0f);
	}
}

void rasterizer_light_submit(void)
{
	rasterizer_shader_signal_new_light();
}

void rasterizer_upload_particle_system_constants(void)
{
	rasterizer_globals.particle_constants_dirty = false;
}

/* ---------- D3D8 hardware-state plumbing (no-op / safe defaults on Vulkan) */

bool rasterizer_build_fake_bitmap_from_texture(void const *, bitmap_data *)
{
	return false;
}

bool rasterizer_frame_is_software(void)
{
	return false;
}

bool rasterizer_recreate_device(void)
{
	/* rasterizer_main.cpp:83 asserts on false; the native Vulkan device stays active. */
	return true;
}

bool rasterizer_set_vertex_shader_and_streams(
	long,
	geometry_section_info const *,
	geometry_section const *,
	geometry_part const *,
	rasterizer_vertex_buffer const *,
	rasterizer_vertex_buffer const *,
	rasterizer_vertex_buffer const *)
{
	return false;
}

bool rasterizer_submit_pixel_shader(struct pixel_shader *)
{
	return false;
}

bool rasterizer_submit_texture(unsigned long, D3DBaseTexture *)
{
	return false;
}

bool rasterizer_target_is_usable(long)
{
	return false;
}

bool rasterizer_visible_section_part_build(long, short, long, long, long, long, s_rendered_geometry *)
{
	return false;
}

void rasterizer_visible_section_part_render(long, short, long, long, long, long, s_rendered_geometry const *)
{
}

unsigned long rasterizer_submit_geometry_vertex_shader(long, long, long)
{
	return 0;
}

unsigned long rasterizer_submit_global_vertex_shader(long)
{
	return 0;
}

unsigned long rasterizer_submit_global_vertex_shader(long, long, long)
{
	return 0;
}

unsigned long rasterizer_submit_vertex_shader(long, long)
{
	return 0;
}

void rasterizer_set_vertex_shader(short)
{
}

void rasterizer_set_z_clipping(bool enable, real z_near, real z_far)
{
	g_oh2_z_clip_enabled = enable;
	g_oh2_z_clip_near = z_near;
	g_oh2_z_clip_far = z_far;
}

void rasterizer_shader_signal_new_extern_info(shader_extern_info const *info)
{
	global_rasterizer_state.extern_info = info;
}

void rasterizer_shader_signal_new_light(void)
{
	g_oh2_light_signal_count++;
}

void rasterizer_shader_submit_initialize(void)
{
	g_oh2_stipple_alpha = 1.0f;
	g_oh2_z_clip_enabled = false;
	g_oh2_light_signal_count = 0;
}

void rasterizer_submit_geometry_decompression(unsigned long, geometry_compression_info const *)
{
	rasterizer_globals.geometry_decompression_dirty = false;
}

void rasterizer_submit_stream_and_declaration_flush(void)
{
}

void rasterizer_submit_texture_stage_state(unsigned long, unsigned long, unsigned long)
{
}

void rasterizer_submit_vertex_declaration(long)
{
}

void rasterizer_synchronize_textures(void)
{
}

void rasterizer_synchronize_textures_force_submit(void)
{
}

void rasterizer_target_deallocate_from_texture_cache(long)
{
}

void rasterizer_target_set_resolution(long, long, long)
{
}

void rasterizer_transparent_geometry_nodes_begin(void)
{
}

void rasterizer_transparent_geometry_nodes_end(void)
{
}

void rasterizer_xbox_setup_window_level_of_detail_constants(void)
{
}

/* ---------- debug draw and dirty media notifications */

void rasterizer_debug_begin(bool)
{
}

void rasterizer_debug_begin_screenspace(void)
{
}

void rasterizer_debug_cached_type_begin(long)
{
}

void rasterizer_debug_cached_type_end(long)
{
}

void rasterizer_debug_draw_meter(real_rectangle2d const *, real, real, real, char const *)
{
}

void rasterizer_debug_end(void)
{
}

void rasterizer_debug_end_screenspace(void)
{
}

void rasterizer_debug_line(real_point3d const *, real_point3d const *, real_argb_color const *, real_argb_color const *)
{
}

void rasterizer_debug_line_screenspace(point2d const *, point2d const *, real_argb_color const *, real_argb_color const *)
{
}

void rasterizer_debug_linestrip_screenspace(point2d const *, short, real_argb_color const *)
{
}

void rasterizer_debug_quad_screenspace(point2d const *, real_argb_color const *, long)
{
}

void rasterizer_debug_triangle(real_point3d const *, real_point3d const *, real_point3d const *, real_argb_color const *, real_argb_color const *, real_argb_color const *)
{
}

void rasterizer_set_dirty_message(rectangle2d const *, byte const *message, long)
{
	if (message != NULL && message[0] != 0)
	{
		port_log("rasterizer: dirty message received");
	}
}
