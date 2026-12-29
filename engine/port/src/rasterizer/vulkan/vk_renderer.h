#ifndef __OPENH2_VK_RENDERER_H__
#define __OPENH2_VK_RENDERER_H__
#pragma once

#include <stdint.h>

enum vk_blend_mode
{
	VK_BLEND_ALPHA = 0,
	VK_BLEND_ADDITIVE,
	VK_BLEND_MULTIPLY,
	VK_BLEND_PREMUL_ALPHA,
	VK_BLEND_OPAQUE,
	VK_BLEND_COUNT
};

enum vk_world_pipeline_mode
{
	VK_WORLD_OPAQUE = 0,
	VK_WORLD_OPAQUE_TWOSIDED,
	VK_WORLD_ALPHA_TEST,
	VK_WORLD_SKY_OPAQUE,
	VK_WORLD_SKY,
	VK_WORLD_SKY_PREMULT,
	VK_WORLD_SKY_ADD,
	VK_WORLD_TRANSPARENT_ALPHA,
	VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED,
	VK_WORLD_TRANSPARENT_ADD,
	VK_WORLD_TRANSPARENT_ADD_TWOSIDED,
	VK_WORLD_TRANSPARENT_MUL,
	VK_WORLD_FLARE_ADD,
	VK_WORLD_DECAL_ALPHA,
	VK_WORLD_DECAL_ADD,
	VK_WORLD_DECAL_MUL,
	VK_WORLD_DECAL_DOUBLE_MUL,
	VK_WORLD_DECAL_MAX,
	VK_WORLD_Z_PREPASS,
	VK_WORLD_Z_PREPASS_TWOSIDED,
	VK_WORLD_TRANSPARENT_PREMULT,
	VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED,
	VK_WORLD_BLOOM_ALPHA,
	VK_WORLD_BLOOM_ALPHA_TWOSIDED,
	VK_WORLD_PIPELINE_COUNT
};

enum vk_builtin_tex
{
	VK_TEX_WHITE = 0,
	VK_TEX_FLAT_NORMAL = 1,
	VK_TEX_BLACK = 2,
	VK_TEX_CUBE_DEFAULT = 3,
	VK_TEX_USER_FIRST = 4
};

enum vk_world_flags
{
	VK_WFLAG_HAS_DIFFUSE        = 1u << 0,
	VK_WFLAG_HAS_LIGHTMAP_2D    = 1u << 1,
	VK_WFLAG_IS_SKY             = 1u << 2,
	VK_WFLAG_ALPHA_TEST         = 1u << 3,
	VK_WFLAG_IS_ADDITIVE        = 1u << 4,
	VK_WFLAG_USE_VERTEX_LIGHT   = 1u << 5,
	VK_WFLAG_HAS_BUMP           = 1u << 6,
	VK_WFLAG_HAS_DETAIL0        = 1u << 7,
	VK_WFLAG_HAS_DETAIL_BLEND   = 1u << 8,
	VK_WFLAG_HAS_ILLUM          = 1u << 9,
	VK_WFLAG_SPEC_MASK_IN_ALPHA = 1u << 10,
	VK_WFLAG_HAS_INCIDENT_DIR   = 1u << 11,
	VK_WFLAG_ADD_ONE_ONE        = 1u << 12,
	VK_WFLAG_HAS_ENV_MAP        = 1u << 13,
	VK_WFLAG_UNLIT              = 1u << 14,
	VK_WFLAG_LUMA_ALPHA         = 1u << 15,
	VK_WFLAG_MULTI_LAYER_TRANS  = 1u << 16,
	VK_WFLAG_HAS_CHANGE_COLOR   = 1u << 17,
	VK_WFLAG_IS_EMBLEM_OVERLAY  = 1u << 18,
	VK_WFLAG_HIGH_ENV_REFLECT   = 1u << 19,
	VK_WFLAG_HAS_CUBE_MAP       = 1u << 20,
	VK_WFLAG_IS_DECAL_MUL       = 1u << 21,
	VK_WFLAG_IS_DECAL_DOUBLE_MUL = 1u << 22,
	VK_WFLAG_IS_DECAL_MAX       = 1u << 23,
	VK_WFLAG_EMBLEM_ALT_OFF     = 1u << 24,
	VK_WFLAG_ACTIVE_CAMO        = 1u << 25,
	VK_WFLAG_PREMULT_ALPHA      = 1u << 26,
	VK_WFLAG_DETAIL0_LUMA_ALPHA = 1u << 27,
	VK_WFLAG_ALPHA_TEST_IN_BUMP = 1u << 28,
	VK_WFLAG_PLASMA_SHIELD      = 1u << 29,
	VK_WFLAG_PARTICLE_CROSSFADE = 1u << 30
};

enum vk_world_extra_flags
{
	VK_WEXTRA_HOLO_BASE_FRESNEL  = 1u << 0,
	VK_WEXTRA_PLASMA_ISO_CONTOUR = 1u << 1,
	VK_WEXTRA_BUMPED_ENV_ADD     = 1u << 2,
	VK_WEXTRA_Z_PREPASS          = 1u << 3,
	VK_WEXTRA_ALPHA_TEST_IN_ILLUM = 1u << 4,
	VK_WEXTRA_WATER_REFRACT      = 1u << 5,
	VK_WEXTRA_BLOOM_ALPHA        = 1u << 6,
	VK_WEXTRA_OPAQUE_BLOOM_ALPHA = 1u << 7,
	VK_WEXTRA_ILLUM_GREEN_MASK   = 1u << 8,
	VK_WEXTRA_ILLUM_3_CHANNEL    = 1u << 9,
	VK_WEXTRA_PLASMA_MASK_OFFSET = 1u << 10,
	VK_WEXTRA_PARTICLE_DISTORTION = 1u << 11,
	VK_WEXTRA_SUN_VOLUME          = 1u << 12,
	VK_WEXTRA_WATER_OCEAN         = 1u << 13,
	VK_WEXTRA_FP_SCOPE_LCD        = 1u << 14,
	VK_WEXTRA_HOLOGRAM_BASE       = 1u << 15,
	VK_WEXTRA_HOLOGRAM_OVERLAY    = 1u << 16,
	VK_WEXTRA_ONE_CHANGE_COLOR    = 1u << 17,
	VK_WEXTRA_TWO_CHANGE_COLOR    = 1u << 18
};

enum
{
	k_max_vk_dyn_lights = 16,
	k_max_vk_obj_lights = 128
};

struct vk_dyn_light
{
	float pos_inv_radius[4]; // xyz = world pos, w = 1.0f / radius
	float color_type[4];     // rgb = diffuse*brightness*fade, w = type (0=point, 1=spot)
	float dir_spot_cos[4];   // xyz = normalized forward dir, w = outer_cos (for spot)
};
static_assert(sizeof(vk_dyn_light) == 48, "vk_dyn_light must be 48 bytes");

struct vk_obj_light
{
	float ambient[4];        // rgb = ambient, w = 1.0 if valid
	float key_dir[4];        // xyz = normalized direction TO key light, w = 0
	float key_col[4];        // rgb = key light color, w = 0
	float rim_dir[4];        // xyz = normalized direction TO rim/fill light, w = 0
	float rim_col[4];        // rgb = rim/fill light color, w = 0
};
static_assert(sizeof(vk_obj_light) == 80, "vk_obj_light must be 80 bytes");

struct vk_world_vertex
{
	float px, py, pz;   // loc 0: world position
	float nx, ny, nz;   // loc 1: world normal
	float tx, ty, tz;   // loc 2: world tangent
	float bx, by, bz;   // loc 3: world binormal
	float u0, v0;       // loc 4: diffuse/detail UV
	float u1, v1;       // loc 5: lightmap UV
	float lx, ly, lz;   // loc 6: incident radiosity light dir (world space)
	float r, g, b, a;   // loc 7: vertex lightmap color / SH light probe color
};
static_assert(sizeof(vk_world_vertex) == 92, "vk_world_vertex must be 92 bytes");

struct vk_world_draw_params
{
	int tex_diffuse;
	int tex_lightmap;
	int tex_bump;
	int tex_detail0;
	int tex_detail1;
	int tex_illum;
	int tex_envmap;
	int pipeline_mode;
	bool is_first_person;
	bool casts_shadow;
	float tint[4];
	float base_uv_scale[4];      // scale.xy, offset.xy
	float detail_scales[4];      // detail0.xy, detail1.xy
	float bump_illum_scales[4];  // bump.xy, illum.xy
	float spec_color_str[4];     // rgb, strength
	float emissive_color[4];     // rgb, lightmap_scale
	float view_proj[16];
	float camera_pos[3];
	float fog_start;
	float fog_color[3];
	float fog_density;
	float light_dir[3];
	float fog_plane[4];
	float planar_fog_color[4];
	float planar_fog_params[4];
	float sky_fog_color[4];
	float camera_forward_planar_min[4]; // xyz = normalized camera forward, w = planar_min_distance
	float secondary_fog_params[4];      // x = sec_min_dist, y = sec_max_dist, z = sec_max_density, w = planar_eye_depth_f
	float secondary_fog_color[4];       // rgb = secondary atmospheric color, w = fog_mode
	uint32_t change_colors_packed[3];
	uint32_t flags;
	int32_t obj_light_index; // -1 = use lightmap/SH vertex light, >= 0 = index into FrameUBO.obj_lights
	uint32_t env_tint_para;      // packed 0x00RRGGBB parallel Fresnel env tint
	uint32_t env_fresnel_packed; // bits 0..7=perpA, 8..15=paraA, 16..23=envGain
	uint32_t extra_flags;        // enum vk_world_extra_flags
	uint32_t sampler_addr_packed; // bit31=valid; bits 4*i..4*i+3 = (addr_u | (addr_v<<2)) for slot i in 0..5
	float render_time;
};

struct vk_postprocess_params
{
	float blur_amount;
	float blur_radius_px;
	float desat_amount;
	float desat_color[3];
	float bloom_threshold;
	float bloom_intensity;
	float zoom_blur_amount;
	float zoom_center[2];
	float zoom_falloff;
	float zoom_cutoff;
	float overlay_color[4]; /* rgb = tint, a = blend alpha (0 = off) */
};

struct vk_ui_vertex
{
	float x, y;
	float u0, v0;
	float u1, v1;
	float r, g, b, a;
};

struct vk_ui_quad_cmd
{
	vk_ui_vertex verts[4];
	int tex0_handle;
	int tex1_handle;
	float tint0[4];
	float tint1[4];
	float viewport_w;
	float viewport_h;
	uint32_t flags; // bit0=hasTex0, bit1=hasTex1, bits2..4=secondaryBlend, bit6=isHud, bits8..10=hudMode
	uint32_t hud_params[3];
	float vp_norm[4]; // x0, y0, x1, y1 in [0..1]; all 0 => full swapchain
	int blend_mode;
	bool point_sampled;
	bool wrap0;
	bool wrap1;
	bool is_text;
	bool ignore_pillarbox;
};

bool vk_renderer_init(void);
bool vk_renderer_is_initialized(void);
void vk_renderer_begin_frame(void);
void vk_renderer_set_clear_color(float r, float g, float b);
void vk_renderer_set_postprocess(vk_postprocess_params const *params);
void vk_renderer_set_ui_pillarbox(bool enabled);
void vk_renderer_submit_2d_quad(vk_ui_quad_cmd const *cmd);
void vk_renderer_begin_world_view(vk_world_draw_params const *cam_params, float const vp_norm[4], float const clear_rgb[3], vk_dyn_light const *dyn_lights, uint32_t dyn_light_count);
void vk_renderer_set_world_shadow(float const light_view_proj[16], float darkening, float bias);
int32_t vk_renderer_add_world_obj_light(vk_obj_light const *ol);
void vk_renderer_end_world_view(void);
void vk_renderer_submit_3d_mesh(vk_world_draw_params const *params, vk_world_vertex const *verts, uint32_t vert_count, uint32_t const *indices, uint32_t index_count);
int32_t vk_renderer_upload_3d_vertices(vk_world_vertex const *verts, uint32_t vert_count);
void vk_renderer_submit_3d_indexed_part(vk_world_draw_params const *params, int32_t base_vertex, uint32_t vert_count, uint32_t const *indices, uint32_t index_count);
void vk_renderer_begin_ui_3d_pass(vk_world_draw_params const *cam_params, float const vp_norm[4]);
void vk_renderer_submit_ui_3d_mesh(vk_world_draw_params const *params, vk_world_vertex const *verts, uint32_t vert_count, uint32_t const *indices, uint32_t index_count);
void vk_renderer_submit_ui_3d_indexed_part(vk_world_draw_params const *params, int32_t base_vertex, uint32_t vert_count, uint32_t const *indices, uint32_t index_count);
void vk_renderer_end_ui_3d_pass(void);
void vk_renderer_present(char const *map_name, long frame_number, char const *screenshot_path);
void vk_renderer_shutdown(void);

void vk_renderer_get_stats(long *out_ui_quads, long *out_text_quads, long *out_textures_uploaded);
void vk_renderer_get_3d_stats(long *out_world_draws, long *out_world_tris, long *out_sky_draws);
void vk_renderer_get_window_size(uint32_t *out_w, uint32_t *out_h);
void vk_renderer_pump_messages(void);

enum vk_tex_format
{
	VK_TEX_FMT_RGBA8 = 0,
	VK_TEX_FMT_BC1 = 1,
	VK_TEX_FMT_BC2 = 2,
	VK_TEX_FMT_BC3 = 3
};

enum vk_tex_addr_mode
{
	VK_TEX_ADDR_WRAP = 0,
	VK_TEX_ADDR_MIRROR = 1,
	VK_TEX_ADDR_CLAMP = 2,
	VK_TEX_ADDR_BORDER = 3
};

struct vk_tex_mip_level
{
	uint32_t width;
	uint32_t height;
	uint8_t const *data;
	uint32_t data_size;
};

/* Texture cache management (RGBA8 and native BC1/BC2/BC3 uploads). Returns handle >= VK_TEX_USER_FIRST, or 0 on failure. */
int  vk_texture_create_or_update(int existing_handle, int width, int height, uint8_t const *rgba8_pixels, bool linear_filter, bool wrap);
int  vk_texture_create_or_update_ex(int existing_handle, int width, int height, uint8_t const *rgba8_pixels, bool linear_filter, int addr_u, int addr_v, bool allow_mips = true);
int  vk_texture_create_compressed_or_update(int existing_handle, vk_tex_format fmt, int base_w, int base_h, vk_tex_mip_level const *mips, int mip_count, bool linear_filter, int addr_u, int addr_v);
int  vk_cubemap_create_or_update(int existing_handle, int face_size, uint8_t const *const faces_rgba8[6]);
void vk_texture_destroy(int handle);
bool vk_renderer_supports_bc(void);
void vk_renderer_begin_upload_batch(void);
void vk_renderer_flush_uploads(void);
void vk_renderer_set_loading_textures(int bg, int sp_fwd, int sp_rev, int sweep, int logos, int const tickers[5] = NULL);
void vk_renderer_submit_ui_progress_loading(float progress, float elapsed_s, float alpha_scale, bool reset);
void vk_renderer_loading_begin(char const *map_name, char const *stage);
void vk_renderer_loading_update(char const *map_name, float progress, char const *stage);
void vk_renderer_loading_mark_world_ready(void);
void vk_renderer_loading_end(void);
bool vk_renderer_is_loading_active(void);
void vk_renderer_present_loading_screen(char const *map_name, float progress, char const *stage);

/* Clean CPU decoder: converts Halo 2 e_bitmap_format (+ optional Xbox 2D Morton swizzle / 256-color palette) to RGBA8. */
bool vk_decode_bitmap_to_rgba8_paletted(
	int halo_format,
	int width,
	int height,
	bool swizzled,
	uint8_t const *src,
	size_t src_size,
	uint32_t const *palette_256,
	uint8_t *dst_rgba8);

bool vk_decode_bitmap_to_rgba8(
	int halo_format,
	int width,
	int height,
	bool swizzled,
	uint8_t const *src,
	size_t src_size,
	uint8_t *dst_rgba8);

/* Computes atlas grid and padded dimensions (1-texel periodic wrap border per slice) for a 3D volume texture. */
void vk_bitmap_3d_atlas_dims(
	int width,
	int height,
	int depth,
	int *out_cols,
	int *out_rows,
	int *out_atlas_w,
	int *out_atlas_h);

/* Returns true if a swapchain should be recreated on VK_SUBOPTIMAL_KHR based on surface capabilities. */
static inline bool vk_should_recreate_for_suboptimal(
	uint32_t current_extent_w,
	uint32_t current_extent_h,
	uint32_t swapchain_w,
	uint32_t swapchain_h)
{
	if (current_extent_w == 0xFFFFFFFFu || current_extent_w == 0u || current_extent_h == 0u)
	{
		return false;
	}
	return (current_extent_w != swapchain_w || current_extent_h != swapchain_h);
}

/* Clamps and centers a windowed outer rect strictly inside the monitor work area (rcWork). */
static inline void vk_clamp_window_rect_to_work_area(
	int work_left, int work_top, int work_right, int work_bottom,
	int *io_w, int *io_h, int *out_x, int *out_y)
{
	int work_w = work_right - work_left;
	int work_h = work_bottom - work_top;
	if (work_w <= 0 || work_h <= 0 || !io_w || !io_h || !out_x || !out_y) return;
	if (*io_w > work_w) *io_w = work_w;
	if (*io_h > work_h) *io_h = work_h;
	*out_x = work_left + (work_w - *io_w) / 2;
	*out_y = work_top + (work_h - *io_h) / 2;
	if (*out_x < work_left) *out_x = work_left;
	if (*out_y < work_top) *out_y = work_top;
}

/* Computes normalized [x0, y0, x1, y1] 4:3 pillarbox rect inside a widescreen swapchain (or [0,0,1,1] if <= 4:3). */
static inline void vk_compute_4x3_pillarbox_norm(uint32_t sw, uint32_t sh, float out_norm[4])
{
	out_norm[0] = 0.0f; out_norm[1] = 0.0f; out_norm[2] = 1.0f; out_norm[3] = 1.0f;
	if (sw == 0 || sh == 0) return;
	float aspect = (float)sw / (float)sh;
	float const target = 4.0f / 3.0f;
	if (aspect > target * 1.01f)
	{
		float wn = target / aspect;
		float x0 = 0.5f * (1.0f - wn);
		out_norm[0] = x0;
		out_norm[2] = 1.0f - x0;
	}
}

/* Switches between borderless fullscreen and centered windowed mode live (Alt+Enter / F10). */
void vk_renderer_set_fullscreen(bool fullscreen);

/* Decodes a Halo 2 3D volume bitmap (optionally NV2A 3D Morton-swizzled) into a 2D atlas of padded slices. */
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
	uint8_t *dst_rgba8);

#endif // __OPENH2_VK_RENDERER_H__
