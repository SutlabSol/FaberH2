/* Native Vulkan 2D/UI Renderer for OpenH2 v0.2.0.
 * Dynamically loads vulkan-1.dll via vk_loader (no VULKAN_SDK required).
 * Does NOT include compat/xtl.h.
 */

#include "vk_loader.h"
#include "vk_renderer.h"
#include "shaders/ui_2d_vert.spv.h"
#include "shaders/ui_2d_frag.spv.h"
#include "shaders/world_3d_vert.spv.h"
#include "shaders/world_3d_frag.spv.h"
#include "shaders/postprocess_vert.spv.h"
#include "shaders/postprocess_frag.spv.h"
#include "shaders/shadow_depth_vert.spv.h"
#include "shaders/loading_compose_frag.spv.h"

#include "port/port_runtime.h"
#include "port_version.h"
#include "../../networking/master_browser.h"
#include "../../config/options_overlay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <vector>

enum
{
	k_max_frames_in_flight = 2,
	k_max_world_ubos = 32,
	k_max_vk_textures = 4096,
	k_max_world_mat_sets = 8192,
	k_max_ui_vertices = 65536 * 6,
	k_max_world_vertices = 524288,
	k_max_world_indices = 1572864,
	k_loading_accum_w = 960,
	k_loading_accum_h = 720,
	k_loading_accum_tex_0 = -100,
	k_loading_accum_tex_1 = -101,
	k_shadow_map_size = 2048,
	k_upload_staging_size = 32u * 1024u * 1024u,
	k_default_win_w = 1280,
	k_default_win_h = 720
};

struct vk_sampler_key
{
	uint8_t linear;
	uint8_t addr_u;
	uint8_t addr_v;
	uint8_t max_lod;
	uint8_t aniso;
	bool operator==(vk_sampler_key const &o) const
	{
		return linear == o.linear && addr_u == o.addr_u && addr_v == o.addr_v && max_lod == o.max_lod && aniso == o.aniso;
	}
};

struct vk_sampler_key_hash
{
	size_t operator()(vk_sampler_key const &k) const
	{
		uint32_t v = ((uint32_t)k.linear) | ((uint32_t)k.addr_u << 2) | ((uint32_t)k.addr_v << 5) |
			((uint32_t)k.max_lod << 8) | ((uint32_t)k.aniso << 16);
		v ^= v >> 16;
		v *= 0x7feb352du;
		v ^= v >> 15;
		return (size_t)v;
	}
};

struct vk_deferred_destroy_item
{
	uint64_t retire_serial;
	VkImage image;
	VkImageView view;
	VkDeviceMemory memory;
	VkBuffer buffer;
};

struct vk_push_constants
{
	float viewport_scale_offset[4];
	float tint0[4];
	float tint1[4];
	uint32_t flags;
	uint32_t change_color0;
	uint32_t change_color1;
	uint32_t change_color2;
};

struct vk_world_frame_ubo
{
	float view_proj[16];
	float camera_pos[3];
	float fog_start;
	float fog_color[3];
	float fog_density;
	float sun_dir[3];
	float pad0;
	float fog_plane[4];
	float planar_fog_color[4];
	float planar_fog_params[4];
	float sky_fog_color[4];
	float light_counts[4]; /* x=dyn_light_count, y=obj_light_count */
	vk_dyn_light dyn_lights[k_max_vk_dyn_lights];
	vk_obj_light obj_lights[k_max_vk_obj_lights];
	float light_view_proj[16];
	float shadow_params[4]; // x=enabled, y=texelSize, z=darkening, w=bias
	float camera_forward_planar_min[4]; // xyz=camera forward, w=planar_min_distance
	float secondary_fog_params[4];      // x=sec_min, y=sec_max, z=sec_max_density, w=planar_eye_depth_f
	float secondary_fog_color[4];       // rgb=sec_color, w=fog_mode
};
static_assert(sizeof(vk_world_frame_ubo) == 11328, "vk_world_frame_ubo must be 11328 bytes");
static_assert(sizeof(vk_world_frame_ubo) < 16384, "vk_world_frame_ubo must fit within Vulkan 16 KiB UBO guarantee");

struct vk_postprocess_push_constants
{
	float params0[4];       /* x=mode (0=horiz blur, 1=composite), y=blurAmount, z=blurRadiusPx, w=desatAmount */
	float desat_color[4];   /* rgb=desat tint, w=bloomIntensity */
	float texel_bloom[4];   /* xy=1/srcExtent, z=bloomThreshold, w=zoomBlurAmount */
	float zoom_params[4];   /* xy=zoomCenter, z=zoomFalloff, w=zoomCutoff */
	float overlay_color[4]; /* rgb=tint, w=overlayAlpha */
};
static_assert(sizeof(vk_postprocess_push_constants) == 80, "vk_postprocess_push_constants must be 80 bytes");

struct vk_world_push_constants
{
	float tint[4];
	float detail_scales[4];
	float bump_illum_scales[4];
	float base_uv_scale[4];
	float spec_color_str[4];
	float emissive_color[4];
	uint32_t flags;
	uint32_t change_color0;
	uint32_t change_color1;
	uint32_t change_color2;
	int32_t obj_light_index;
	uint32_t env_tint_para;
	uint32_t env_fresnel_packed;
	uint32_t extra_flags;
};
static_assert(sizeof(vk_world_push_constants) == 128, "vk_world_push_constants must be 128 bytes");

struct vk_world_mat_key
{
	int t[7];
	uint32_t addr_packed;
	bool operator==(vk_world_mat_key const &o) const
	{
		return addr_packed == o.addr_packed && memcmp(t, o.t, sizeof(t)) == 0;
	}
};

struct vk_world_mat_key_hash
{
	size_t operator()(vk_world_mat_key const &k) const
	{
		uint64_t h = 1469598103934665603ULL;
		for (int i = 0; i < 7; i++)
		{
			h ^= (uint64_t)(uint32_t)k.t[i];
			h *= 1099511628211ULL;
		}
		h ^= (uint64_t)k.addr_packed;
		h *= 1099511628211ULL;
		return (size_t)h;
	}
};

struct vk_world_draw_cmd
{
	vk_world_draw_params params;
	uint32_t first_index;
	uint32_t index_count;
	int32_t vertex_offset;
};

struct vk_ui_cmd
{
	bool is_3d_pass;
	uint32_t index;
};

struct vk_ui_3d_pass
{
	vk_world_frame_ubo ubo;
	float vp_norm[4]; /* x0, y0, x1, y1 in [0..1] */
	float clear_rgb[3];
	std::vector<vk_world_draw_cmd> draws;
};

struct vk_tex_slot
{
	bool in_use;
	bool is_cube;
	int width;
	int height;
	uint32_t mip_levels;
	VkFormat format;
	bool linear_filter;
	uint8_t addr_u;
	uint8_t addr_v;
	VkImage image;
	VkDeviceMemory memory;
	VkImageView view;
	VkSampler sampler; /* borrowed from g_vk_state.sampler_cache (do NOT destroy per-slot) */
	VkDescriptorSet desc_set;
};

struct vk_state
{
	bool initialized;
	bool window_minimized;
	bool framebuffer_resized;
	bool mouse_captured;
	bool manual_mouse_release;
	bool was_in_gameplay;
	char last_mouse_map[64];
	bool is_fullscreen;
	WINDOWPLACEMENT windowed_placement;
	bool supports_anisotropy;
	float max_anisotropy;
	bool bc_supported;
	bool blit_mips_supported;
	HWND hwnd;
	uint32_t win_w;
	uint32_t win_h;
	uint64_t frame_serial;
	uint32_t world_mat_alloc_count;
	DWORD last_loading_present_ms;
	DWORD loading_start_ms;
	DWORD loading_ready_ms;
	DWORD loading_last_tick_ms;
	float loading_last_progress;
	float loading_visual_progress;
	float loading_spinner_start_s;
	float loading_fade_alpha;
	bool loading_active;
	bool loading_ready_to_finish;
	bool loading_accum_reset;
	bool loading_compose_pending;
	int loading_accum_idx;
	int loading_compose_cur_idx;
	bool in_frame;
	int loading_tex[5];
	int loading_tickers[5];
	char loading_map[128];
	char loading_stage[128];
	float loading_compose_pc[24];
	VkImage loading_accum_img[2];
	VkDeviceMemory loading_accum_mem[2];
	VkImageView loading_accum_view[2];
	VkFramebuffer loading_accum_fb[2];
	VkDescriptorSet loading_accum_ui_desc[2];
	VkRenderPass loading_accum_rp;
	VkSampler loading_accum_sampler;
	VkDescriptorSetLayout loading_compose_dsl;
	VkDescriptorPool loading_compose_pool;
	VkDescriptorSet loading_compose_sets[k_max_frames_in_flight];
	VkPipelineLayout loading_compose_pl;
	VkPipeline loading_compose_pipe;

	VkInstance instance;
	VkSurfaceKHR surface;
	VkPhysicalDevice physical_device;
	VkPhysicalDeviceMemoryProperties mem_props;
	VkDevice device;
	uint32_t graphics_family;
	uint32_t present_family;
	VkQueue graphics_queue;
	VkQueue present_queue;

	VkSwapchainKHR swapchain;
	VkFormat swapchain_format;
	VkExtent2D swapchain_extent;
	bool swapchain_supports_transfer_src;
	std::vector<VkImage> swapchain_images;
	std::vector<VkImageView> swapchain_views;
	std::vector<VkFramebuffer> framebuffers;

	VkImage depth_image;
	VkDeviceMemory depth_memory;
	VkImageView depth_view;

	/* Offscreen 3D scene, opaque refraction copy & half-res blur targets for egor screen effects & bloom */
	VkImage scene_image;
	VkDeviceMemory scene_memory;
	VkImageView scene_view;
	VkImage scene_refract_image;
	VkDeviceMemory scene_refract_memory;
	VkImageView scene_refract_view;
	VkImage blur_image;
	VkDeviceMemory blur_memory;
	VkImageView blur_view;
	VkExtent2D blur_extent;
	VkRenderPass scene_render_pass;
	VkRenderPass scene_trans_render_pass;
	VkRenderPass blur_render_pass;
	VkFramebuffer scene_framebuffer;
	VkFramebuffer scene_trans_framebuffer;
	VkFramebuffer blur_framebuffer;
	VkSampler post_sampler;
	VkDescriptorSetLayout post_desc_layout;
	VkDescriptorPool post_desc_pool;
	VkDescriptorSet post_h_desc_set;
	VkDescriptorSet post_final_desc_set;
	VkPipelineLayout post_pipeline_layout;
	VkPipeline post_blur_h_pipeline;
	VkPipeline post_composite_pipeline;
	vk_postprocess_params cur_postprocess;

	/* 1024x1024 D32_SFLOAT directional / character shadow map */
	VkImage shadow_image;
	VkDeviceMemory shadow_memory;
	VkImageView shadow_view;
	VkSampler shadow_sampler;
	VkRenderPass shadow_render_pass;
	VkFramebuffer shadow_framebuffer;
	VkPipelineLayout shadow_pipeline_layout;
	VkPipeline shadow_pipeline;

	VkRenderPass render_pass;
	VkDescriptorSetLayout desc_set_layout;
	VkDescriptorPool desc_pool;
	VkPipelineLayout pipeline_layout;
	VkPipeline pipelines[VK_BLEND_COUNT];

	VkDescriptorSetLayout world_frame_desc_layout;
	VkDescriptorSetLayout world_mat_desc_layout;
	VkDescriptorPool world_frame_desc_pool;
	VkDescriptorPool world_mat_desc_pool;
	VkDeviceSize world_ubo_stride;
	VkDescriptorSet world_frame_desc_sets[k_max_frames_in_flight][k_max_world_ubos];
	VkBuffer world_ubo[k_max_frames_in_flight];
	VkDeviceMemory world_ubo_mem[k_max_frames_in_flight];
	uint8_t *world_ubo_mapped[k_max_frames_in_flight];
	std::unordered_map<vk_world_mat_key, VkDescriptorSet, vk_world_mat_key_hash> world_mat_cache;

	VkPipelineLayout world_pipeline_layout;
	VkPipeline world_pipelines[VK_WORLD_PIPELINE_COUNT];

	VkCommandPool cmd_pool;
	VkCommandBuffer cmd_bufs[k_max_frames_in_flight];
	VkSemaphore img_available[k_max_frames_in_flight];
	VkSemaphore render_finished[k_max_frames_in_flight];
	VkFence in_flight[k_max_frames_in_flight];
	uint32_t frame_idx;

	VkBuffer vb[k_max_frames_in_flight];
	VkDeviceMemory vb_mem[k_max_frames_in_flight];
	vk_ui_vertex *vb_mapped[k_max_frames_in_flight];

	VkBuffer world_vb[k_max_frames_in_flight];
	VkDeviceMemory world_vb_mem[k_max_frames_in_flight];
	vk_world_vertex *world_vb_mapped[k_max_frames_in_flight];

	VkBuffer world_ib[k_max_frames_in_flight];
	VkDeviceMemory world_ib_mem[k_max_frames_in_flight];
	uint32_t *world_ib_mapped[k_max_frames_in_flight];

	VkBuffer staging_buf;
	VkDeviceMemory staging_mem;
	VkDeviceSize staging_size;
	uint8_t *staging_mapped;
	VkDeviceSize staging_offset;

	VkCommandBuffer upload_cmd;
	VkFence upload_fence;
	bool upload_open;
	bool upload_pending_submit;
	int upload_batch_depth;
	std::vector<vk_deferred_destroy_item> deferred_destroy;
	std::vector<vk_deferred_destroy_item> upload_temp_buffers;
	std::unordered_map<vk_sampler_key, VkSampler, vk_sampler_key_hash> sampler_cache;

	vk_tex_slot textures[k_max_vk_textures];

	float clear_color[3];
	bool ui_pillarbox;
	std::vector<vk_ui_quad_cmd> queued_quads;
	std::vector<vk_ui_3d_pass> queued_ui_3d_passes;
	std::vector<vk_ui_cmd> queued_ui_cmds;
	int active_ui_3d_pass;
	std::vector<vk_world_vertex> queued_world_verts;
	std::vector<uint32_t> queued_world_indices;
	std::vector<vk_ui_3d_pass> queued_world_views;
	int active_world_view;

	long last_ui_quads;
	long last_text_quads;
	long total_textures_uploaded;
	long cur_world_draws;
	long cur_world_tris;
	long cur_sky_draws;
	long last_world_draws;
	long last_world_tris;
	long last_sky_draws;
	uint32_t peak_world_verts;
	uint32_t peak_world_indices;
	uint64_t dropped_world_draws;
	bool overflow_warned_this_frame;
};

static vk_state g_vk_state;

/* ---------- Win32 Window */

static void set_mouse_capture(HWND hwnd, bool capture)
{
	if (g_vk_state.mouse_captured == capture) return;
	g_vk_state.mouse_captured = capture;
	if (capture && hwnd)
	{
		RECT rc;
		if (GetClientRect(hwnd, &rc))
		{
			POINT tl = { rc.left, rc.top };
			POINT br = { rc.right, rc.bottom };
			ClientToScreen(hwnd, &tl);
			ClientToScreen(hwnd, &br);
			RECT clip = { tl.x, tl.y, br.x, br.y };
			ClipCursor(&clip);
		}
		while (ShowCursor(FALSE) >= 0) {}
	}
	else
	{
		ClipCursor(NULL);
		while (ShowCursor(TRUE) < 0) {}
	}
}

static void enable_process_dpi_awareness(void)
{
	typedef BOOL (WINAPI *PFN_SetProcessDpiAwarenessContext)(HANDLE);
	HMODULE user32 = GetModuleHandleA("user32.dll");
	if (user32)
	{
		PFN_SetProcessDpiAwarenessContext fn =
			(PFN_SetProcessDpiAwarenessContext)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
		if (fn && fn((HANDLE)(INT_PTR)-4)) /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
		{
			return;
		}
	}
	SetProcessDPIAware();
}

static void apply_window_fullscreen(HWND hwnd, bool fullscreen)
{
	if (!hwnd) return;
	if (fullscreen == g_vk_state.is_fullscreen) return;
	DWORD style = (DWORD)GetWindowLongA(hwnd, GWL_STYLE);
	if (fullscreen)
	{
		g_vk_state.windowed_placement.length = sizeof(WINDOWPLACEMENT);
		GetWindowPlacement(hwnd, &g_vk_state.windowed_placement);
		MONITORINFO mi = { sizeof(mi) };
		if (GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi))
		{
			SetWindowLongA(hwnd, GWL_STYLE, (LONG)(style & ~WS_OVERLAPPEDWINDOW) | (LONG)WS_POPUP);
			SetWindowPos(hwnd, HWND_TOP,
				mi.rcMonitor.left, mi.rcMonitor.top,
				mi.rcMonitor.right - mi.rcMonitor.left,
				mi.rcMonitor.bottom - mi.rcMonitor.top,
				SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
			g_vk_state.is_fullscreen = true;
			g_vk_state.framebuffer_resized = true;
			port_get_config()->fullscreen = true;
		}
	}
	else
	{
		SetWindowLongA(hwnd, GWL_STYLE, (LONG)((style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW));
		if (g_vk_state.windowed_placement.length == sizeof(WINDOWPLACEMENT))
		{
			SetWindowPlacement(hwnd, &g_vk_state.windowed_placement);
		}
		SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		g_vk_state.is_fullscreen = false;
		g_vk_state.framebuffer_resized = true;
		port_get_config()->fullscreen = false;
	}
}

void vk_renderer_set_fullscreen(bool fullscreen)
{
	apply_window_fullscreen(g_vk_state.hwnd, fullscreen);
}

static LRESULT CALLBACK openh2_vk_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_CLOSE:
		set_mouse_capture(hwnd, false);
		port_input_on_focus(false);
		port_request_exit();
		g_vk_state.window_minimized = true;
		ShowWindow(hwnd, SW_HIDE);
		return 0;
	case WM_DESTROY:
		set_mouse_capture(hwnd, false);
		g_vk_state.window_minimized = true;
		g_vk_state.hwnd = NULL;
		PostQuitMessage(0);
		return 0;
	case WM_SETFOCUS:
		port_input_on_focus(true);
		port_audio_on_focus(true);
		return 0;
	case WM_KILLFOCUS:
		set_mouse_capture(hwnd, false);
		port_input_on_focus(false);
		return 0;
	case WM_SIZE:
		g_vk_state.win_w = LOWORD(lParam);
		g_vk_state.win_h = HIWORD(lParam);
		g_vk_state.window_minimized = (wParam == SIZE_MINIMIZED || g_vk_state.win_w == 0 || g_vk_state.win_h == 0);
		g_vk_state.framebuffer_resized = true;
		return 0;
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
		if (msg == WM_SYSKEYDOWN && wParam == VK_RETURN)
		{
			apply_window_fullscreen(hwnd, !g_vk_state.is_fullscreen);
			return 0;
		}
		if (msg == WM_SYSKEYDOWN && (wParam == VK_MENU || wParam == VK_TAB || wParam == VK_F4 || wParam == VK_SPACE))
		{
			return DefWindowProcA(hwnd, msg, wParam, lParam);
		}
		if (wParam == VK_F3)
		{
			bool next_capture = !g_vk_state.mouse_captured;
			g_vk_state.manual_mouse_release = !next_capture;
			set_mouse_capture(hwnd, next_capture);
			return 0;
		}
		if (wParam == VK_F2 && !oh2_browser_is_visible())
		{
			set_mouse_capture(hwnd, false);
		}
		if (wParam == VK_F10 && !oh2_options_is_visible())
		{
			set_mouse_capture(hwnd, false);
		}
		if (oh2_browser_is_visible() && oh2_browser_on_key((int)wParam)) return 0;
		if (oh2_options_on_key((int)wParam)) return 0;
		if (oh2_browser_on_key((int)wParam)) return 0;
		if (wParam == VK_ESCAPE && g_vk_state.mouse_captured)
		{
			g_vk_state.manual_mouse_release = true;
			set_mouse_capture(hwnd, false);
		}
		port_input_on_key((int)wParam, true, 0);
		return 0;
	case WM_KEYUP:
	case WM_SYSKEYUP:
		port_input_on_key((int)wParam, false, 0);
		return 0;
	case WM_CHAR:
		if (oh2_browser_is_visible() && oh2_browser_on_char((unsigned int)wParam)) return 0;
		if (wParam >= 32 && wParam < 127)
		{
			port_input_on_key(0, true, (unsigned int)wParam);
		}
		return 0;
	case WM_INPUT:
		if (g_vk_state.mouse_captured)
		{
			RAWINPUT raw;
			UINT sz = sizeof(raw);
			if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, &raw, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1)
			{
				if (raw.header.dwType == RIM_TYPEMOUSE && (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0)
				{
					port_input_on_mouse_delta(raw.data.mouse.lLastX, raw.data.mouse.lLastY);
				}
			}
		}
		return 0;
	case WM_MOUSEMOVE:
		if (!g_vk_state.mouse_captured)
		{
			float mx = (float)(short)LOWORD(lParam);
			float my = (float)(short)HIWORD(lParam);
			if (oh2_browser_is_visible())
			{
				oh2_browser_on_mouse_move(mx, my);
				return 0;
			}
			port_input_on_mouse_move((short)LOWORD(lParam), (short)HIWORD(lParam));
		}
		return 0;
	case WM_LBUTTONDOWN:
		if (oh2_browser_is_visible())
		{
			static DWORD s_last_click_ms = 0;
			static int s_last_click_x = -999, s_last_click_y = -999;
			int cx = (short)LOWORD(lParam);
			int cy = (short)HIWORD(lParam);
			DWORD now = GetTickCount();
			bool dbl = (now - s_last_click_ms <= GetDoubleClickTime()) &&
				(abs(cx - s_last_click_x) <= 6) && (abs(cy - s_last_click_y) <= 6);
			s_last_click_ms = dbl ? 0 : now;
			s_last_click_x = cx;
			s_last_click_y = cy;
			oh2_browser_on_mouse_button(0, true, dbl, (float)cx, (float)cy);
			return 0;
		}
		if (!g_vk_state.mouse_captured && !oh2_browser_is_visible() && !oh2_options_is_visible() && !port_input_is_ui_active())
		{
			port_config const *pcfg = port_get_config();
			if (pcfg && pcfg->current_map[0] && _stricmp(pcfg->current_map, "mainmenu") != 0)
			{
				g_vk_state.manual_mouse_release = false;
				set_mouse_capture(hwnd, true);
			}
		}
		port_input_on_mouse_button(0, true);
		return 0;
	case WM_LBUTTONUP:
		if (oh2_browser_is_visible())
		{
			oh2_browser_on_mouse_button(0, false, false, (float)(short)LOWORD(lParam), (float)(short)HIWORD(lParam));
			return 0;
		}
		port_input_on_mouse_button(0, false);
		return 0;
	case WM_RBUTTONDOWN: port_input_on_mouse_button(1, true); return 0;
	case WM_RBUTTONUP:   port_input_on_mouse_button(1, false); return 0;
	case WM_MBUTTONDOWN: port_input_on_mouse_button(2, true); return 0;
	case WM_MBUTTONUP:   port_input_on_mouse_button(2, false); return 0;
	case WM_XBUTTONDOWN:
	{
		WORD xb = GET_XBUTTON_WPARAM(wParam);
		if (xb == XBUTTON1) port_input_on_mouse_button(3, true);
		else if (xb == XBUTTON2) port_input_on_mouse_button(4, true);
		return TRUE;
	}
	case WM_XBUTTONUP:
	{
		WORD xb = GET_XBUTTON_WPARAM(wParam);
		if (xb == XBUTTON1) port_input_on_mouse_button(3, false);
		else if (xb == XBUTTON2) port_input_on_mouse_button(4, false);
		return TRUE;
	}
	case WM_MOUSEWHEEL:
		if (oh2_browser_is_visible() && oh2_browser_on_mouse_wheel(GET_WHEEL_DELTA_WPARAM(wParam))) return 0;
		port_input_on_mouse_wheel(GET_WHEEL_DELTA_WPARAM(wParam));
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void vk_renderer_pump_messages(void)
{
	MSG msg;
	while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
	{
		if (msg.message == WM_QUIT)
		{
			port_request_exit();
			break;
		}
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}
	port_config const *pcfg = port_get_config();
	char const *cur_map = (pcfg && pcfg->current_map[0]) ? pcfg->current_map : "";
	bool in_map = cur_map[0] != '\0' && _stricmp(cur_map, "mainmenu") != 0;
	bool overlay_open = oh2_browser_is_visible() || oh2_options_is_visible() || port_input_is_ui_active();
	bool in_gameplay = in_map && !overlay_open;
	if (_stricmp(g_vk_state.last_mouse_map, cur_map) != 0)
	{
		strncpy(g_vk_state.last_mouse_map, cur_map, sizeof(g_vk_state.last_mouse_map) - 1);
		g_vk_state.last_mouse_map[sizeof(g_vk_state.last_mouse_map) - 1] = '\0';
		if (in_map)
		{
			g_vk_state.manual_mouse_release = false;
		}
	}
	if (in_gameplay && !g_vk_state.was_in_gameplay)
	{
		g_vk_state.manual_mouse_release = false;
	}
	g_vk_state.was_in_gameplay = in_gameplay;
	if (!in_gameplay && g_vk_state.mouse_captured)
	{
		set_mouse_capture(g_vk_state.hwnd, false);
	}
	else if (in_gameplay && !g_vk_state.mouse_captured && !g_vk_state.manual_mouse_release &&
		g_vk_state.hwnd && GetForegroundWindow() == g_vk_state.hwnd)
	{
		set_mouse_capture(g_vk_state.hwnd, true);
	}
}

/* ---------- Vulkan helpers */

static uint32_t find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props)
{
	for (uint32_t i = 0; i < g_vk_state.mem_props.memoryTypeCount; i++)
	{
		if ((type_filter & (1u << i)) &&
			(g_vk_state.mem_props.memoryTypes[i].propertyFlags & props) == props)
		{
			return i;
		}
	}
	return UINT32_MAX;
}

static bool create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags mem_props, VkBuffer *out_buf, VkDeviceMemory *out_mem)
{
	VkBufferCreateInfo bci = {};
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = size;
	bci.usage = usage;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (g_vk.vkCreateBuffer(g_vk_state.device, &bci, NULL, out_buf) != VK_SUCCESS)
	{
		return false;
	}

	VkMemoryRequirements mr = {};
	g_vk.vkGetBufferMemoryRequirements(g_vk_state.device, *out_buf, &mr);
	uint32_t mem_type = find_memory_type(mr.memoryTypeBits, mem_props);
	if (mem_type == UINT32_MAX)
	{
		g_vk.vkDestroyBuffer(g_vk_state.device, *out_buf, NULL);
		*out_buf = VK_NULL_HANDLE;
		return false;
	}

	VkMemoryAllocateInfo mai = {};
	mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mem_type;
	if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, out_mem) != VK_SUCCESS)
	{
		g_vk.vkDestroyBuffer(g_vk_state.device, *out_buf, NULL);
		*out_buf = VK_NULL_HANDLE;
		return false;
	}

	g_vk.vkBindBufferMemory(g_vk_state.device, *out_buf, *out_mem, 0);
	return true;
}

static VkCommandBuffer begin_one_shot(void)
{
	VkCommandBufferAllocateInfo ai = {};
	ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	ai.commandPool = g_vk_state.cmd_pool;
	ai.commandBufferCount = 1;

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	g_vk.vkAllocateCommandBuffers(g_vk_state.device, &ai, &cmd);

	VkCommandBufferBeginInfo bi = {};
	bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	g_vk.vkBeginCommandBuffer(cmd, &bi);
	return cmd;
}

static void end_one_shot(VkCommandBuffer cmd)
{
	g_vk.vkEndCommandBuffer(cmd);
	VkSubmitInfo si = {};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	g_vk.vkQueueSubmit(g_vk_state.graphics_queue, 1, &si, VK_NULL_HANDLE);
	g_vk.vkQueueWaitIdle(g_vk_state.graphics_queue);
	g_vk.vkFreeCommandBuffers(g_vk_state.device, g_vk_state.cmd_pool, 1, &cmd);
}

static void transition_image_layout_subresource(
	VkCommandBuffer cmd,
	VkImage image,
	VkImageLayout old_layout,
	VkImageLayout new_layout,
	uint32_t mip_levels,
	uint32_t layer_count,
	VkImageAspectFlags aspect_mask)
{
	VkImageMemoryBarrier barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.oldLayout = old_layout;
	barrier.newLayout = new_layout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = aspect_mask;
	barrier.subresourceRange.baseMipLevel = 0;
	barrier.subresourceRange.levelCount = mip_levels;
	barrier.subresourceRange.baseArrayLayer = 0;
	barrier.subresourceRange.layerCount = layer_count;

	VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
	VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;

	if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		barrier.srcAccessMask = 0;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		barrier.srcAccessMask = 0;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else if (old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		src_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (old_layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && new_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
		dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
	{
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
	}
	else if (old_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}

	g_vk.vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
}

static void transition_image_layout_mips(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout, uint32_t mip_levels)
{
	transition_image_layout_subresource(cmd, image, old_layout, new_layout, mip_levels, 1, VK_IMAGE_ASPECT_COLOR_BIT);
}

static void transition_image_layout(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout)
{
	transition_image_layout_mips(cmd, image, old_layout, new_layout, 1);
}

static VkShaderModule create_shader_module(uint32_t const *code, size_t size_bytes)
{
	VkShaderModuleCreateInfo smci = {};
	smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smci.codeSize = size_bytes;
	smci.pCode = code;
	VkShaderModule mod = VK_NULL_HANDLE;
	if (g_vk.vkCreateShaderModule(g_vk_state.device, &smci, NULL, &mod) != VK_SUCCESS)
	{
		return VK_NULL_HANDLE;
	}
	return mod;
}

static void update_postprocess_desc_sets(void)
{
	if (g_vk_state.post_h_desc_set == VK_NULL_HANDLE || g_vk_state.post_final_desc_set == VK_NULL_HANDLE ||
		g_vk_state.post_sampler == VK_NULL_HANDLE || g_vk_state.scene_view == VK_NULL_HANDLE || g_vk_state.blur_view == VK_NULL_HANDLE)
	{
		return;
	}

	VkDescriptorImageInfo scene_info = {};
	scene_info.sampler = g_vk_state.post_sampler;
	scene_info.imageView = g_vk_state.scene_view;
	scene_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkDescriptorImageInfo blur_info = {};
	blur_info.sampler = g_vk_state.post_sampler;
	blur_info.imageView = g_vk_state.blur_view;
	blur_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet writes[4] = {};
	writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[0].dstSet = g_vk_state.post_h_desc_set;
	writes[0].dstBinding = 0;
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[0].descriptorCount = 1;
	writes[0].pImageInfo = &scene_info;

	writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[1].dstSet = g_vk_state.post_h_desc_set;
	writes[1].dstBinding = 1;
	writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[1].descriptorCount = 1;
	writes[1].pImageInfo = &scene_info;

	writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[2].dstSet = g_vk_state.post_final_desc_set;
	writes[2].dstBinding = 0;
	writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[2].descriptorCount = 1;
	writes[2].pImageInfo = &scene_info;

	writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[3].dstSet = g_vk_state.post_final_desc_set;
	writes[3].dstBinding = 1;
	writes[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[3].descriptorCount = 1;
	writes[3].pImageInfo = &blur_info;

	g_vk.vkUpdateDescriptorSets(g_vk_state.device, 4, writes, 0, NULL);
}

static void update_world_frame_refract_descs(void)
{
	if (g_vk_state.world_frame_desc_sets[0][0] == VK_NULL_HANDLE ||
		g_vk_state.post_sampler == VK_NULL_HANDLE ||
		g_vk_state.scene_refract_view == VK_NULL_HANDLE)
	{
		return;
	}

	VkDescriptorImageInfo refract_info = {};
	refract_info.sampler = g_vk_state.post_sampler;
	refract_info.imageView = g_vk_state.scene_refract_view;
	refract_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet writes[k_max_frames_in_flight * k_max_world_ubos] = {};
	uint32_t wcount = 0;
	for (int i = 0; i < k_max_frames_in_flight; i++)
	{
		for (int s = 0; s < k_max_world_ubos; s++)
		{
			if (g_vk_state.world_frame_desc_sets[i][s] == VK_NULL_HANDLE) continue;
			writes[wcount].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[wcount].dstSet = g_vk_state.world_frame_desc_sets[i][s];
			writes[wcount].dstBinding = 2;
			writes[wcount].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[wcount].descriptorCount = 1;
			writes[wcount].pImageInfo = &refract_info;
			wcount++;
		}
	}
	if (wcount > 0)
	{
		g_vk.vkUpdateDescriptorSets(g_vk_state.device, wcount, writes, 0, NULL);
	}
}

static void destroy_swapchain(void)
{
	if (g_vk_state.blur_framebuffer != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyFramebuffer(g_vk_state.device, g_vk_state.blur_framebuffer, NULL);
		g_vk_state.blur_framebuffer = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_trans_framebuffer != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyFramebuffer(g_vk_state.device, g_vk_state.scene_trans_framebuffer, NULL);
		g_vk_state.scene_trans_framebuffer = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_framebuffer != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyFramebuffer(g_vk_state.device, g_vk_state.scene_framebuffer, NULL);
		g_vk_state.scene_framebuffer = VK_NULL_HANDLE;
	}
	if (g_vk_state.blur_view != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.blur_view, NULL);
		g_vk_state.blur_view = VK_NULL_HANDLE;
	}
	if (g_vk_state.blur_image != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.blur_image, NULL);
		g_vk_state.blur_image = VK_NULL_HANDLE;
	}
	if (g_vk_state.blur_memory != VK_NULL_HANDLE)
	{
		g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.blur_memory, NULL);
		g_vk_state.blur_memory = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_refract_view != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.scene_refract_view, NULL);
		g_vk_state.scene_refract_view = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_refract_image != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.scene_refract_image, NULL);
		g_vk_state.scene_refract_image = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_refract_memory != VK_NULL_HANDLE)
	{
		g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.scene_refract_memory, NULL);
		g_vk_state.scene_refract_memory = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_view != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.scene_view, NULL);
		g_vk_state.scene_view = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_image != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.scene_image, NULL);
		g_vk_state.scene_image = VK_NULL_HANDLE;
	}
	if (g_vk_state.scene_memory != VK_NULL_HANDLE)
	{
		g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.scene_memory, NULL);
		g_vk_state.scene_memory = VK_NULL_HANDLE;
	}
	for (auto fb : g_vk_state.framebuffers)
	{
		if (fb != VK_NULL_HANDLE) g_vk.vkDestroyFramebuffer(g_vk_state.device, fb, NULL);
	}
	g_vk_state.framebuffers.clear();
	if (g_vk_state.depth_view != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.depth_view, NULL);
		g_vk_state.depth_view = VK_NULL_HANDLE;
	}
	if (g_vk_state.depth_image != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.depth_image, NULL);
		g_vk_state.depth_image = VK_NULL_HANDLE;
	}
	if (g_vk_state.depth_memory != VK_NULL_HANDLE)
	{
		g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.depth_memory, NULL);
		g_vk_state.depth_memory = VK_NULL_HANDLE;
	}
	for (auto iv : g_vk_state.swapchain_views)
	{
		if (iv != VK_NULL_HANDLE) g_vk.vkDestroyImageView(g_vk_state.device, iv, NULL);
	}
	g_vk_state.swapchain_views.clear();
	g_vk_state.swapchain_images.clear();
	if (g_vk_state.swapchain != VK_NULL_HANDLE)
	{
		g_vk.vkDestroySwapchainKHR(g_vk_state.device, g_vk_state.swapchain, NULL);
		g_vk_state.swapchain = VK_NULL_HANDLE;
	}
}

static bool create_swapchain_and_framebuffers(void)
{
	if (!g_vk_state.hwnd || !IsWindow(g_vk_state.hwnd) || IsIconic(g_vk_state.hwnd))
	{
		return false;
	}

	VkSurfaceCapabilitiesKHR caps = {};
	if (g_vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_vk_state.physical_device, g_vk_state.surface, &caps) != VK_SUCCESS)
	{
		return false;
	}

	uint32_t fmt_count = 0;
	g_vk.vkGetPhysicalDeviceSurfaceFormatsKHR(g_vk_state.physical_device, g_vk_state.surface, &fmt_count, NULL);
	if (fmt_count == 0)
	{
		return false;
	}
	std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
	g_vk.vkGetPhysicalDeviceSurfaceFormatsKHR(g_vk_state.physical_device, g_vk_state.surface, &fmt_count, fmts.data());

	VkSurfaceFormatKHR chosen = fmts[0];
	for (auto const &f : fmts)
	{
		if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
		{
			chosen = f;
			break;
		}
		if (f.format == VK_FORMAT_R8G8B8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
		{
			chosen = f;
		}
	}
	g_vk_state.swapchain_format = chosen.format;

	VkExtent2D ext = caps.currentExtent;
	if (ext.width == UINT32_MAX)
	{
		ext.width = g_vk_state.win_w ? g_vk_state.win_w : k_default_win_w;
		ext.height = g_vk_state.win_h ? g_vk_state.win_h : k_default_win_h;
		if (ext.width < caps.minImageExtent.width) ext.width = caps.minImageExtent.width;
		if (ext.width > caps.maxImageExtent.width) ext.width = caps.maxImageExtent.width;
		if (ext.height < caps.minImageExtent.height) ext.height = caps.minImageExtent.height;
		if (ext.height > caps.maxImageExtent.height) ext.height = caps.maxImageExtent.height;
	}
	if (ext.width == 0 || ext.height == 0)
	{
		return false;
	}
	g_vk_state.swapchain_extent = ext;

	uint32_t img_count = caps.minImageCount + 1;
	if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) img_count = caps.maxImageCount;

	VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	g_vk_state.swapchain_supports_transfer_src = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
	if (g_vk_state.swapchain_supports_transfer_src)
	{
		usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	}

	VkSwapchainCreateInfoKHR sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	sci.surface = g_vk_state.surface;
	sci.minImageCount = img_count;
	sci.imageFormat = chosen.format;
	sci.imageColorSpace = chosen.colorSpace;
	sci.imageExtent = ext;
	sci.imageArrayLayers = 1;
	sci.imageUsage = usage;
	sci.preTransform = caps.currentTransform;
	sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	{
		port_config const *pcfg = port_get_config();
		bool want_vsync = (!pcfg || pcfg->vsync);
		VkPresentModeKHR chosen_mode = VK_PRESENT_MODE_FIFO_KHR;
		if (!want_vsync && g_vk.vkGetPhysicalDeviceSurfacePresentModesKHR)
		{
			uint32_t pm_count = 0;
			g_vk.vkGetPhysicalDeviceSurfacePresentModesKHR(g_vk_state.physical_device, g_vk_state.surface, &pm_count, NULL);
			if (pm_count > 0)
			{
				std::vector<VkPresentModeKHR> pms(pm_count);
				g_vk.vkGetPhysicalDeviceSurfacePresentModesKHR(g_vk_state.physical_device, g_vk_state.surface, &pm_count, pms.data());
				bool has_immediate = false, has_mailbox = false;
				for (VkPresentModeKHR pm : pms)
				{
					if (pm == VK_PRESENT_MODE_IMMEDIATE_KHR) has_immediate = true;
					else if (pm == VK_PRESENT_MODE_MAILBOX_KHR) has_mailbox = true;
				}
				if (has_mailbox) chosen_mode = VK_PRESENT_MODE_MAILBOX_KHR;
				else if (has_immediate) chosen_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
			}
		}
		sci.presentMode = chosen_mode;
	}
	sci.clipped = VK_TRUE;

	uint32_t families[2] = { g_vk_state.graphics_family, g_vk_state.present_family };
	if (g_vk_state.graphics_family != g_vk_state.present_family)
	{
		sci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
		sci.queueFamilyIndexCount = 2;
		sci.pQueueFamilyIndices = families;
	}
	else
	{
		sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	}

	if (g_vk.vkCreateSwapchainKHR(g_vk_state.device, &sci, NULL, &g_vk_state.swapchain) != VK_SUCCESS)
	{
		port_log("vulkan: vkCreateSwapchainKHR failed");
		return false;
	}

	uint32_t actual = 0;
	g_vk.vkGetSwapchainImagesKHR(g_vk_state.device, g_vk_state.swapchain, &actual, NULL);
	g_vk_state.swapchain_images.resize(actual);
	g_vk.vkGetSwapchainImagesKHR(g_vk_state.device, g_vk_state.swapchain, &actual, g_vk_state.swapchain_images.data());

	g_vk_state.swapchain_views.resize(actual, VK_NULL_HANDLE);
	for (uint32_t i = 0; i < actual; i++)
	{
		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = g_vk_state.swapchain_images[i];
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = g_vk_state.swapchain_format;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		if (g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, &g_vk_state.swapchain_views[i]) != VK_SUCCESS)
		{
			return false;
		}
	}

	/* Create D32_SFLOAT depth buffer matching swapchain extent */
	{
		VkImageCreateInfo dici = {};
		dici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		dici.imageType = VK_IMAGE_TYPE_2D;
		dici.extent = { ext.width, ext.height, 1 };
		dici.mipLevels = 1;
		dici.arrayLayers = 1;
		dici.format = VK_FORMAT_D32_SFLOAT;
		dici.tiling = VK_IMAGE_TILING_OPTIMAL;
		dici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		dici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		dici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		dici.samples = VK_SAMPLE_COUNT_1_BIT;
		if (g_vk.vkCreateImage(g_vk_state.device, &dici, NULL, &g_vk_state.depth_image) != VK_SUCCESS)
		{
			port_log("vulkan: failed to create depth image");
			return false;
		}
		VkMemoryRequirements mr = {};
		g_vk.vkGetImageMemoryRequirements(g_vk_state.device, g_vk_state.depth_image, &mr);
		uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mt == UINT32_MAX) return false;
		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, &g_vk_state.depth_memory) != VK_SUCCESS)
		{
			return false;
		}
		g_vk.vkBindImageMemory(g_vk_state.device, g_vk_state.depth_image, g_vk_state.depth_memory, 0);

		VkImageViewCreateInfo divci = {};
		divci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		divci.image = g_vk_state.depth_image;
		divci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		divci.format = VK_FORMAT_D32_SFLOAT;
		divci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		divci.subresourceRange.levelCount = 1;
		divci.subresourceRange.layerCount = 1;
		if (g_vk.vkCreateImageView(g_vk_state.device, &divci, NULL, &g_vk_state.depth_view) != VK_SUCCESS)
		{
			return false;
		}
	}

	if (g_vk_state.render_pass == VK_NULL_HANDLE)
	{
		VkAttachmentDescription atts_desc[2] = {};
		atts_desc[0].format = g_vk_state.swapchain_format;
		atts_desc[0].samples = VK_SAMPLE_COUNT_1_BIT;
		atts_desc[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts_desc[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts_desc[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts_desc[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts_desc[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

		atts_desc[1].format = VK_FORMAT_D32_SFLOAT;
		atts_desc[1].samples = VK_SAMPLE_COUNT_1_BIT;
		atts_desc[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts_desc[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts_desc[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts_desc[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference color_ref = {};
		color_ref.attachment = 0;
		color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		VkAttachmentReference depth_ref = {};
		depth_ref.attachment = 1;
		depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkSubpassDescription subpass = {};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &color_ref;
		subpass.pDepthStencilAttachment = &depth_ref;

		VkSubpassDependency dep = {};
		dep.srcSubpass = VK_SUBPASS_EXTERNAL;
		dep.dstSubpass = 0;
		dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts_desc;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &subpass;
		rpci.dependencyCount = 1;
		rpci.pDependencies = &dep;
		if (g_vk.vkCreateRenderPass(g_vk_state.device, &rpci, NULL, &g_vk_state.render_pass) != VK_SUCCESS)
		{
			return false;
		}
	}

	g_vk_state.framebuffers.resize(actual, VK_NULL_HANDLE);
	for (uint32_t i = 0; i < actual; i++)
	{
		VkImageView atts[2] = { g_vk_state.swapchain_views[i], g_vk_state.depth_view };
		VkFramebufferCreateInfo fbci = {};
		fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		fbci.renderPass = g_vk_state.render_pass;
		fbci.attachmentCount = 2;
		fbci.pAttachments = atts;
		fbci.width = ext.width;
		fbci.height = ext.height;
		fbci.layers = 1;
		if (g_vk.vkCreateFramebuffer(g_vk_state.device, &fbci, NULL, &g_vk_state.framebuffers[i]) != VK_SUCCESS)
		{
			return false;
		}
	}

	/* Offscreen 3D scene image (full-res), opaque refraction copy, & half-res horizontal blur image */
	auto create_color_target = [&](uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage *out_img, VkDeviceMemory *out_mem, VkImageView *out_view) -> bool
	{
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.extent = { w, h, 1 };
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.format = g_vk_state.swapchain_format;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ici.usage = usage;
		ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		if (g_vk.vkCreateImage(g_vk_state.device, &ici, NULL, out_img) != VK_SUCCESS) return false;

		VkMemoryRequirements mr = {};
		g_vk.vkGetImageMemoryRequirements(g_vk_state.device, *out_img, &mr);
		uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mt == UINT32_MAX) return false;
		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, out_mem) != VK_SUCCESS) return false;
		g_vk.vkBindImageMemory(g_vk_state.device, *out_img, *out_mem, 0);

		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = *out_img;
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = g_vk_state.swapchain_format;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		return g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, out_view) == VK_SUCCESS;
	};

	g_vk_state.blur_extent.width = (ext.width > 1) ? (ext.width / 2) : 1;
	g_vk_state.blur_extent.height = (ext.height > 1) ? (ext.height / 2) : 1;
	if (!create_color_target(ext.width, ext.height,
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			&g_vk_state.scene_image, &g_vk_state.scene_memory, &g_vk_state.scene_view) ||
		!create_color_target(ext.width, ext.height,
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			&g_vk_state.scene_refract_image, &g_vk_state.scene_refract_memory, &g_vk_state.scene_refract_view) ||
		!create_color_target(g_vk_state.blur_extent.width, g_vk_state.blur_extent.height,
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			&g_vk_state.blur_image, &g_vk_state.blur_memory, &g_vk_state.blur_view))
	{
		port_log("vulkan: failed creating offscreen post-process targets");
		return false;
	}

	if (g_vk_state.cmd_pool != VK_NULL_HANDLE)
	{
		VkCommandBuffer rcmd = begin_one_shot();
		transition_image_layout_subresource(rcmd, g_vk_state.scene_refract_image,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_COLOR_BIT);
		end_one_shot(rcmd);
	}

	if (g_vk_state.scene_render_pass == VK_NULL_HANDLE)
	{
		VkAttachmentDescription atts_desc[2] = {};
		atts_desc[0].format = g_vk_state.swapchain_format;
		atts_desc[0].samples = VK_SAMPLE_COUNT_1_BIT;
		atts_desc[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts_desc[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts_desc[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts_desc[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts_desc[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

		atts_desc[1].format = VK_FORMAT_D32_SFLOAT;
		atts_desc[1].samples = VK_SAMPLE_COUNT_1_BIT;
		atts_desc[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		atts_desc[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts_desc[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts_desc[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atts_desc[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference color_ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkAttachmentReference depth_ref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass = {};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &color_ref;
		subpass.pDepthStencilAttachment = &depth_ref;

		VkSubpassDependency deps[2] = {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts_desc;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &subpass;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if (g_vk.vkCreateRenderPass(g_vk_state.device, &rpci, NULL, &g_vk_state.scene_render_pass) != VK_SUCCESS)
		{
			return false;
		}
	}

	if (g_vk_state.scene_trans_render_pass == VK_NULL_HANDLE)
	{
		VkAttachmentDescription atts_desc[2] = {};
		atts_desc[0].format = g_vk_state.swapchain_format;
		atts_desc[0].samples = VK_SAMPLE_COUNT_1_BIT;
		atts_desc[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts_desc[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts_desc[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts_desc[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		atts_desc[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		atts_desc[1].format = VK_FORMAT_D32_SFLOAT;
		atts_desc[1].samples = VK_SAMPLE_COUNT_1_BIT;
		atts_desc[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts_desc[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts_desc[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts_desc[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		atts_desc[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference color_ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkAttachmentReference depth_ref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass = {};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &color_ref;
		subpass.pDepthStencilAttachment = &depth_ref;

		VkSubpassDependency deps[2] = {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts_desc;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &subpass;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if (g_vk.vkCreateRenderPass(g_vk_state.device, &rpci, NULL, &g_vk_state.scene_trans_render_pass) != VK_SUCCESS)
		{
			return false;
		}
	}

	if (g_vk_state.blur_render_pass == VK_NULL_HANDLE)
	{
		VkAttachmentDescription att = {};
		att.format = g_vk_state.swapchain_format;
		att.samples = VK_SAMPLE_COUNT_1_BIT;
		att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkAttachmentReference color_ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkSubpassDescription subpass = {};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &color_ref;

		VkSubpassDependency deps[2] = {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 1;
		rpci.pAttachments = &att;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &subpass;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if (g_vk.vkCreateRenderPass(g_vk_state.device, &rpci, NULL, &g_vk_state.blur_render_pass) != VK_SUCCESS)
		{
			return false;
		}
	}

	{
		VkImageView satts[2] = { g_vk_state.scene_view, g_vk_state.depth_view };
		VkFramebufferCreateInfo sfbci = {};
		sfbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		sfbci.renderPass = g_vk_state.scene_render_pass;
		sfbci.attachmentCount = 2;
		sfbci.pAttachments = satts;
		sfbci.width = ext.width;
		sfbci.height = ext.height;
		sfbci.layers = 1;
		if (g_vk.vkCreateFramebuffer(g_vk_state.device, &sfbci, NULL, &g_vk_state.scene_framebuffer) != VK_SUCCESS)
		{
			return false;
		}

		VkFramebufferCreateInfo stfbci = {};
		stfbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		stfbci.renderPass = g_vk_state.scene_trans_render_pass;
		stfbci.attachmentCount = 2;
		stfbci.pAttachments = satts;
		stfbci.width = ext.width;
		stfbci.height = ext.height;
		stfbci.layers = 1;
		if (g_vk.vkCreateFramebuffer(g_vk_state.device, &stfbci, NULL, &g_vk_state.scene_trans_framebuffer) != VK_SUCCESS)
		{
			return false;
		}

		VkFramebufferCreateInfo bfbci = {};
		bfbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		bfbci.renderPass = g_vk_state.blur_render_pass;
		bfbci.attachmentCount = 1;
		bfbci.pAttachments = &g_vk_state.blur_view;
		bfbci.width = g_vk_state.blur_extent.width;
		bfbci.height = g_vk_state.blur_extent.height;
		bfbci.layers = 1;
		if (g_vk.vkCreateFramebuffer(g_vk_state.device, &bfbci, NULL, &g_vk_state.blur_framebuffer) != VK_SUCCESS)
		{
			return false;
		}
	}

	update_postprocess_desc_sets();
	update_world_frame_refract_descs();
	return true;
}

static bool create_ui_pipelines(void)
{
	VkDescriptorSetLayoutBinding bind = {};
	bind.binding = 0;
	bind.descriptorCount = 1;
	bind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	bind.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

	VkDescriptorSetLayoutCreateInfo dslci = {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 1;
	dslci.pBindings = &bind;
	if (g_vk.vkCreateDescriptorSetLayout(g_vk_state.device, &dslci, NULL, &g_vk_state.desc_set_layout) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorPoolSize dps = {};
	dps.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	dps.descriptorCount = k_max_vk_textures;

	VkDescriptorPoolCreateInfo dpci = {};
	dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	dpci.poolSizeCount = 1;
	dpci.pPoolSizes = &dps;
	dpci.maxSets = k_max_vk_textures;
	dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	if (g_vk.vkCreateDescriptorPool(g_vk_state.device, &dpci, NULL, &g_vk_state.desc_pool) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorSetLayout set_layouts[2] = { g_vk_state.desc_set_layout, g_vk_state.desc_set_layout };
	VkPushConstantRange pcr = {};
	pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	pcr.offset = 0;
	pcr.size = sizeof(vk_push_constants);

	VkPipelineLayoutCreateInfo plci = {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 2;
	plci.pSetLayouts = set_layouts;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if (g_vk.vkCreatePipelineLayout(g_vk_state.device, &plci, NULL, &g_vk_state.pipeline_layout) != VK_SUCCESS)
	{
		return false;
	}

	VkShaderModule vs = create_shader_module(k_ui_2d_vert_spv, sizeof(k_ui_2d_vert_spv));
	VkShaderModule fs = create_shader_module(k_ui_2d_frag_spv, sizeof(k_ui_2d_frag_spv));
	if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE)
	{
		if (vs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
		if (fs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
		return false;
	}

	VkPipelineShaderStageCreateInfo stages[2] = {};
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vs;
	stages[0].pName = "main";
	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = fs;
	stages[1].pName = "main";

	VkVertexInputBindingDescription vbd = {};
	vbd.binding = 0;
	vbd.stride = sizeof(vk_ui_vertex);
	vbd.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[4] = {};
	attrs[0].location = 0; attrs[0].format = VK_FORMAT_R32G32_SFLOAT;       attrs[0].offset = offsetof(vk_ui_vertex, x);
	attrs[1].location = 1; attrs[1].format = VK_FORMAT_R32G32_SFLOAT;       attrs[1].offset = offsetof(vk_ui_vertex, u0);
	attrs[2].location = 2; attrs[2].format = VK_FORMAT_R32G32_SFLOAT;       attrs[2].offset = offsetof(vk_ui_vertex, u1);
	attrs[3].location = 3; attrs[3].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[3].offset = offsetof(vk_ui_vertex, r);

	VkPipelineVertexInputStateCreateInfo vi = {};
	vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &vbd;
	vi.vertexAttributeDescriptionCount = 4;
	vi.pVertexAttributeDescriptions = attrs;

	VkPipelineInputAssemblyStateCreateInfo ia = {};
	ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportStateCreateInfo vp = {};
	vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	vp.viewportCount = 1;
	vp.scissorCount = 1;

	VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dyn = {};
	dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dyn.dynamicStateCount = 2;
	dyn.pDynamicStates = dyn_states;

	VkPipelineRasterizationStateCreateInfo rs = {};
	rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
	rs.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo ms = {};
	ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	for (int m = 0; m < VK_BLEND_COUNT; m++)
	{
		VkPipelineColorBlendAttachmentState att = {};
		att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		att.blendEnable = VK_TRUE;
		att.colorBlendOp = VK_BLEND_OP_ADD;
		att.alphaBlendOp = VK_BLEND_OP_ADD;
		switch (m)
		{
		case VK_BLEND_ALPHA:
			att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			break;
		case VK_BLEND_ADDITIVE:
			att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_BLEND_MULTIPLY:
			att.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			break;
		case VK_BLEND_PREMUL_ALPHA:
			att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			break;
		case VK_BLEND_OPAQUE:
		default:
			att.blendEnable = VK_FALSE;
			break;
		}

		VkPipelineColorBlendStateCreateInfo cb = {};
		cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		cb.attachmentCount = 1;
		cb.pAttachments = &att;

		VkPipelineDepthStencilStateCreateInfo ds = {};
		ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		ds.depthTestEnable = VK_FALSE;
		ds.depthWriteEnable = VK_FALSE;

		VkGraphicsPipelineCreateInfo gpci = {};
		gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		gpci.stageCount = 2;
		gpci.pStages = stages;
		gpci.pVertexInputState = &vi;
		gpci.pInputAssemblyState = &ia;
		gpci.pViewportState = &vp;
		gpci.pRasterizationState = &rs;
		gpci.pMultisampleState = &ms;
		gpci.pDepthStencilState = &ds;
		gpci.pColorBlendState = &cb;
		gpci.pDynamicState = &dyn;
		gpci.layout = g_vk_state.pipeline_layout;
		gpci.renderPass = g_vk_state.render_pass;
		gpci.subpass = 0;

		if (g_vk.vkCreateGraphicsPipelines(g_vk_state.device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_vk_state.pipelines[m]) != VK_SUCCESS)
		{
			g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
			g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
			return false;
		}
	}

	g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
	g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
	return true;
}

static bool create_world_pipelines(void)
{
	/* set 0: binding 0 = per-frame UBO, binding 1 = directional shadow map, binding 2 = opaque scene refraction copy */
	VkDescriptorSetLayoutBinding frame_binds[3] = {};
	frame_binds[0].binding = 0;
	frame_binds[0].descriptorCount = 1;
	frame_binds[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	frame_binds[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	frame_binds[1].binding = 1;
	frame_binds[1].descriptorCount = 1;
	frame_binds[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	frame_binds[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	frame_binds[2].binding = 2;
	frame_binds[2].descriptorCount = 1;
	frame_binds[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	frame_binds[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

	VkDescriptorSetLayoutCreateInfo dsl0 = {};
	dsl0.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dsl0.bindingCount = 3;
	dsl0.pBindings = frame_binds;
	if (g_vk.vkCreateDescriptorSetLayout(g_vk_state.device, &dsl0, NULL, &g_vk_state.world_frame_desc_layout) != VK_SUCCESS)
	{
		return false;
	}

	/* set 1: 6 2D material textures (diffuse, lightmap, bump, detail0, detail1, illum) + 1 cubemap (envmap) */
	VkDescriptorSetLayoutBinding tex_binds[7] = {};
	for (uint32_t b = 0; b < 7; b++)
	{
		tex_binds[b].binding = b;
		tex_binds[b].descriptorCount = 1;
		tex_binds[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		tex_binds[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	VkDescriptorSetLayoutCreateInfo dsl1 = {};
	dsl1.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dsl1.bindingCount = 7;
	dsl1.pBindings = tex_binds;
	if (g_vk.vkCreateDescriptorSetLayout(g_vk_state.device, &dsl1, NULL, &g_vk_state.world_mat_desc_layout) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorPoolSize frame_ps[2] = {
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, k_max_frames_in_flight * k_max_world_ubos },
		{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, k_max_frames_in_flight * k_max_world_ubos * 2 }
	};
	VkDescriptorPoolCreateInfo frame_dpci = {};
	frame_dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	frame_dpci.poolSizeCount = 2;
	frame_dpci.pPoolSizes = frame_ps;
	frame_dpci.maxSets = k_max_frames_in_flight * k_max_world_ubos;
	if (g_vk.vkCreateDescriptorPool(g_vk_state.device, &frame_dpci, NULL, &g_vk_state.world_frame_desc_pool) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorPoolSize mat_ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, k_max_world_mat_sets * 7 };
	VkDescriptorPoolCreateInfo mat_dpci = {};
	mat_dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	mat_dpci.poolSizeCount = 1;
	mat_dpci.pPoolSizes = &mat_ps;
	mat_dpci.maxSets = k_max_world_mat_sets;
	if (g_vk.vkCreateDescriptorPool(g_vk_state.device, &mat_dpci, NULL, &g_vk_state.world_mat_desc_pool) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorSetLayout set_layouts[2] = { g_vk_state.world_frame_desc_layout, g_vk_state.world_mat_desc_layout };
	VkPushConstantRange pcr = {};
	pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	pcr.offset = 0;
	pcr.size = sizeof(vk_world_push_constants);

	VkPipelineLayoutCreateInfo plci = {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 2;
	plci.pSetLayouts = set_layouts;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if (g_vk.vkCreatePipelineLayout(g_vk_state.device, &plci, NULL, &g_vk_state.world_pipeline_layout) != VK_SUCCESS)
	{
		return false;
	}

	VkShaderModule vs = create_shader_module(k_world_3d_vert_spv, sizeof(k_world_3d_vert_spv));
	VkShaderModule fs = create_shader_module(k_world_3d_frag_spv, sizeof(k_world_3d_frag_spv));
	if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE)
	{
		if (vs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
		if (fs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
		return false;
	}

	VkPipelineShaderStageCreateInfo stages[2] = {};
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vs;
	stages[0].pName = "main";
	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = fs;
	stages[1].pName = "main";

	VkVertexInputBindingDescription vbd = {};
	vbd.binding = 0;
	vbd.stride = sizeof(vk_world_vertex);
	vbd.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[8] = {};
	attrs[0].location = 0; attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;    attrs[0].offset = offsetof(vk_world_vertex, px);
	attrs[1].location = 1; attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT;    attrs[1].offset = offsetof(vk_world_vertex, nx);
	attrs[2].location = 2; attrs[2].format = VK_FORMAT_R32G32B32_SFLOAT;    attrs[2].offset = offsetof(vk_world_vertex, tx);
	attrs[3].location = 3; attrs[3].format = VK_FORMAT_R32G32B32_SFLOAT;    attrs[3].offset = offsetof(vk_world_vertex, bx);
	attrs[4].location = 4; attrs[4].format = VK_FORMAT_R32G32_SFLOAT;       attrs[4].offset = offsetof(vk_world_vertex, u0);
	attrs[5].location = 5; attrs[5].format = VK_FORMAT_R32G32_SFLOAT;       attrs[5].offset = offsetof(vk_world_vertex, u1);
	attrs[6].location = 6; attrs[6].format = VK_FORMAT_R32G32B32_SFLOAT;    attrs[6].offset = offsetof(vk_world_vertex, lx);
	attrs[7].location = 7; attrs[7].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[7].offset = offsetof(vk_world_vertex, r);

	VkPipelineVertexInputStateCreateInfo vi = {};
	vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &vbd;
	vi.vertexAttributeDescriptionCount = 8;
	vi.pVertexAttributeDescriptions = attrs;

	VkPipelineInputAssemblyStateCreateInfo ia = {};
	ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportStateCreateInfo vp = {};
	vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	vp.viewportCount = 1;
	vp.scissorCount = 1;

	VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dyn = {};
	dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dyn.dynamicStateCount = 2;
	dyn.pDynamicStates = dyn_states;

	VkPipelineRasterizationStateCreateInfo rs = {};
	rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo ms = {};
	ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	for (int m = 0; m < VK_WORLD_PIPELINE_COUNT; m++)
	{
		VkPipelineDepthStencilStateCreateInfo ds = {};
		ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

		VkPipelineColorBlendAttachmentState att = {};
		att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		att.colorBlendOp = VK_BLEND_OP_ADD;
		att.alphaBlendOp = VK_BLEND_OP_ADD;

		switch (m)
		{
		case VK_WORLD_OPAQUE:
		case VK_WORLD_OPAQUE_TWOSIDED:
		case VK_WORLD_ALPHA_TEST:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_TRUE;
			att.blendEnable = VK_FALSE;
			break;
		case VK_WORLD_Z_PREPASS:
		case VK_WORLD_Z_PREPASS_TWOSIDED:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_TRUE;
			att.blendEnable = VK_FALSE;
			att.colorWriteMask = 0;
			break;
		case VK_WORLD_SKY_OPAQUE:
			ds.depthTestEnable = VK_FALSE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_FALSE;
			break;
		case VK_WORLD_SKY:
			ds.depthTestEnable = VK_FALSE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_SKY_PREMULT:
			/* Matches Xbox sky_default_transparent_one_sided: SRCBLEND=ONE, DESTBLEND=INVSRCALPHA. */
			ds.depthTestEnable = VK_FALSE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_SKY_ADD:
		case VK_WORLD_FLARE_ADD:
			ds.depthTestEnable = VK_FALSE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_TRANSPARENT_ALPHA:
		case VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED:
		case VK_WORLD_DECAL_ALPHA:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_TRANSPARENT_PREMULT:
		case VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_TRANSPARENT_ADD:
		case VK_WORLD_TRANSPARENT_ADD_TWOSIDED:
		case VK_WORLD_DECAL_ADD:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_BLOOM_ALPHA:
		case VK_WORLD_BLOOM_ALPHA_TWOSIDED:
			/* Matches retail Xbox spas[4508] transparent_bloom: COLORWRITE=A, SRC=ONE, DST=ONE, ZWRITE=FALSE. */
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_DECAL_DOUBLE_MUL:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
			att.colorBlendOp = VK_BLEND_OP_ADD;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		case VK_WORLD_DECAL_MAX:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
			att.colorBlendOp = VK_BLEND_OP_MAX;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			att.alphaBlendOp = VK_BLEND_OP_ADD;
			break;
		case VK_WORLD_TRANSPARENT_MUL:
		case VK_WORLD_DECAL_MUL:
		default:
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			att.blendEnable = VK_TRUE;
			att.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
			att.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			break;
		}

		VkPipelineRasterizationStateCreateInfo rs_mode = rs;
		if (m == VK_WORLD_OPAQUE || m == VK_WORLD_Z_PREPASS || m == VK_WORLD_TRANSPARENT_ALPHA ||
			m == VK_WORLD_TRANSPARENT_PREMULT || m == VK_WORLD_TRANSPARENT_ADD || m == VK_WORLD_TRANSPARENT_MUL ||
			m == VK_WORLD_BLOOM_ALPHA)
		{
			rs_mode.cullMode = VK_CULL_MODE_BACK_BIT;
		}
		if (m == VK_WORLD_DECAL_ALPHA || m == VK_WORLD_DECAL_ADD || m == VK_WORLD_DECAL_MUL ||
			m == VK_WORLD_DECAL_DOUBLE_MUL || m == VK_WORLD_DECAL_MAX)
		{
			rs_mode.depthBiasEnable = VK_TRUE;
			rs_mode.depthBiasConstantFactor = -2.0f;
			rs_mode.depthBiasSlopeFactor = -2.0f;
		}
		else if (m == VK_WORLD_TRANSPARENT_ADD || m == VK_WORLD_TRANSPARENT_ADD_TWOSIDED ||
			m == VK_WORLD_BLOOM_ALPHA || m == VK_WORLD_BLOOM_ALPHA_TWOSIDED)
		{
			rs_mode.depthBiasEnable = VK_TRUE;
			rs_mode.depthBiasConstantFactor = -1.0f;
			rs_mode.depthBiasSlopeFactor = -1.0f;
		}

		VkPipelineColorBlendStateCreateInfo cb = {};
		cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		cb.attachmentCount = 1;
		cb.pAttachments = &att;

		VkGraphicsPipelineCreateInfo gpci = {};
		gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		gpci.stageCount = 2;
		gpci.pStages = stages;
		gpci.pVertexInputState = &vi;
		gpci.pInputAssemblyState = &ia;
		gpci.pViewportState = &vp;
		gpci.pRasterizationState = &rs_mode;
		gpci.pMultisampleState = &ms;
		gpci.pDepthStencilState = &ds;
		gpci.pColorBlendState = &cb;
		gpci.pDynamicState = &dyn;
		gpci.layout = g_vk_state.world_pipeline_layout;
		gpci.renderPass = g_vk_state.render_pass;
		gpci.subpass = 0;

		if (g_vk.vkCreateGraphicsPipelines(g_vk_state.device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_vk_state.world_pipelines[m]) != VK_SUCCESS)
		{
			g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
			g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
			return false;
		}
	}

	g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
	g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
	return true;
}

static bool create_shadow_resources(void)
{
	VkImageCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.extent = { k_shadow_map_size, k_shadow_map_size, 1 };
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.format = VK_FORMAT_D32_SFLOAT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	if (g_vk.vkCreateImage(g_vk_state.device, &ici, NULL, &g_vk_state.shadow_image) != VK_SUCCESS) return false;

	VkMemoryRequirements mr = {};
	g_vk.vkGetImageMemoryRequirements(g_vk_state.device, g_vk_state.shadow_image, &mr);
	uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (mt == UINT32_MAX) return false;
	VkMemoryAllocateInfo mai = {};
	mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mt;
	if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, &g_vk_state.shadow_memory) != VK_SUCCESS) return false;
	g_vk.vkBindImageMemory(g_vk_state.device, g_vk_state.shadow_image, g_vk_state.shadow_memory, 0);

	VkImageViewCreateInfo ivci = {};
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = g_vk_state.shadow_image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = VK_FORMAT_D32_SFLOAT;
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if (g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, &g_vk_state.shadow_view) != VK_SUCCESS) return false;

	VkSamplerCreateInfo smci = {};
	smci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	smci.magFilter = VK_FILTER_LINEAR;
	smci.minFilter = VK_FILTER_LINEAR;
	smci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	smci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	smci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	smci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	smci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
	smci.compareEnable = VK_TRUE;
	smci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	if (g_vk.vkCreateSampler(g_vk_state.device, &smci, NULL, &g_vk_state.shadow_sampler) != VK_SUCCESS) return false;

	VkAttachmentDescription att = {};
	att.format = VK_FORMAT_D32_SFLOAT;
	att.samples = VK_SAMPLE_COUNT_1_BIT;
	att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkAttachmentReference dref = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
	VkSubpassDescription subpass = {};
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.pDepthStencilAttachment = &dref;

	VkSubpassDependency deps[2] = {};
	deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	deps[0].dstSubpass = 0;
	deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	deps[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
	deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

	deps[1].srcSubpass = 0;
	deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	deps[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	deps[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

	VkRenderPassCreateInfo rpci = {};
	rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	rpci.attachmentCount = 1;
	rpci.pAttachments = &att;
	rpci.subpassCount = 1;
	rpci.pSubpasses = &subpass;
	rpci.dependencyCount = 2;
	rpci.pDependencies = deps;
	if (g_vk.vkCreateRenderPass(g_vk_state.device, &rpci, NULL, &g_vk_state.shadow_render_pass) != VK_SUCCESS) return false;

	VkFramebufferCreateInfo fbci = {};
	fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	fbci.renderPass = g_vk_state.shadow_render_pass;
	fbci.attachmentCount = 1;
	fbci.pAttachments = &g_vk_state.shadow_view;
	fbci.width = k_shadow_map_size;
	fbci.height = k_shadow_map_size;
	fbci.layers = 1;
	if (g_vk.vkCreateFramebuffer(g_vk_state.device, &fbci, NULL, &g_vk_state.shadow_framebuffer) != VK_SUCCESS) return false;

	VkPipelineLayoutCreateInfo plci = {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &g_vk_state.world_frame_desc_layout;
	if (g_vk.vkCreatePipelineLayout(g_vk_state.device, &plci, NULL, &g_vk_state.shadow_pipeline_layout) != VK_SUCCESS) return false;

	VkShaderModule vs = create_shader_module(k_shadow_depth_vert_spv, sizeof(k_shadow_depth_vert_spv));
	if (vs == VK_NULL_HANDLE) return false;

	VkPipelineShaderStageCreateInfo stage = {};
	stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
	stage.module = vs;
	stage.pName = "main";

	VkVertexInputBindingDescription vbd = {};
	vbd.binding = 0;
	vbd.stride = sizeof(vk_world_vertex);
	vbd.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription pos_attr = {};
	pos_attr.location = 0;
	pos_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	pos_attr.offset = offsetof(vk_world_vertex, px);

	VkPipelineVertexInputStateCreateInfo vi = {};
	vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &vbd;
	vi.vertexAttributeDescriptionCount = 1;
	vi.pVertexAttributeDescriptions = &pos_attr;

	VkPipelineInputAssemblyStateCreateInfo ia = {};
	ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportStateCreateInfo vp = {};
	vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	vp.viewportCount = 1;
	vp.scissorCount = 1;

	VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dyn = {};
	dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dyn.dynamicStateCount = 2;
	dyn.pDynamicStates = dyn_states;

	VkPipelineRasterizationStateCreateInfo rs = {};
	rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.depthBiasEnable = VK_TRUE;
	rs.depthBiasConstantFactor = 2.5f;
	rs.depthBiasSlopeFactor = 3.25f;
	rs.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo ms = {};
	ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo ds = {};
	ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	ds.depthTestEnable = VK_TRUE;
	ds.depthWriteEnable = VK_TRUE;
	ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

	VkPipelineColorBlendStateCreateInfo cb = {};
	cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	cb.attachmentCount = 0;

	VkGraphicsPipelineCreateInfo gpci = {};
	gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	gpci.stageCount = 1;
	gpci.pStages = &stage;
	gpci.pVertexInputState = &vi;
	gpci.pInputAssemblyState = &ia;
	gpci.pViewportState = &vp;
	gpci.pRasterizationState = &rs;
	gpci.pMultisampleState = &ms;
	gpci.pDepthStencilState = &ds;
	gpci.pColorBlendState = &cb;
	gpci.pDynamicState = &dyn;
	gpci.layout = g_vk_state.shadow_pipeline_layout;
	gpci.renderPass = g_vk_state.shadow_render_pass;
	gpci.subpass = 0;

	VkResult res = g_vk.vkCreateGraphicsPipelines(g_vk_state.device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_vk_state.shadow_pipeline);
	g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
	return res == VK_SUCCESS;
}

static bool create_postprocess_pipelines(void)
{
	VkSamplerCreateInfo sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	sci.magFilter = VK_FILTER_LINEAR;
	sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	if (g_vk.vkCreateSampler(g_vk_state.device, &sci, NULL, &g_vk_state.post_sampler) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorSetLayoutBinding binds[2] = {};
	binds[0].binding = 0;
	binds[0].descriptorCount = 1;
	binds[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	binds[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	binds[1].binding = 1;
	binds[1].descriptorCount = 1;
	binds[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	binds[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

	VkDescriptorSetLayoutCreateInfo dslci = {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 2;
	dslci.pBindings = binds;
	if (g_vk.vkCreateDescriptorSetLayout(g_vk_state.device, &dslci, NULL, &g_vk_state.post_desc_layout) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 };
	VkDescriptorPoolCreateInfo dpci = {};
	dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	dpci.poolSizeCount = 1;
	dpci.pPoolSizes = &dps;
	dpci.maxSets = 2;
	if (g_vk.vkCreateDescriptorPool(g_vk_state.device, &dpci, NULL, &g_vk_state.post_desc_pool) != VK_SUCCESS)
	{
		return false;
	}

	VkDescriptorSetLayout layouts[2] = { g_vk_state.post_desc_layout, g_vk_state.post_desc_layout };
	VkDescriptorSet sets[2] = {};
	VkDescriptorSetAllocateInfo dsai = {};
	dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	dsai.descriptorPool = g_vk_state.post_desc_pool;
	dsai.descriptorSetCount = 2;
	dsai.pSetLayouts = layouts;
	if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &dsai, sets) != VK_SUCCESS)
	{
		return false;
	}
	g_vk_state.post_h_desc_set = sets[0];
	g_vk_state.post_final_desc_set = sets[1];
	update_postprocess_desc_sets();

	VkPushConstantRange pcr = {};
	pcr.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	pcr.offset = 0;
	pcr.size = sizeof(vk_postprocess_push_constants);

	VkPipelineLayoutCreateInfo plci = {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &g_vk_state.post_desc_layout;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if (g_vk.vkCreatePipelineLayout(g_vk_state.device, &plci, NULL, &g_vk_state.post_pipeline_layout) != VK_SUCCESS)
	{
		return false;
	}

	VkShaderModule vs = create_shader_module(k_postprocess_vert_spv, sizeof(k_postprocess_vert_spv));
	VkShaderModule fs = create_shader_module(k_postprocess_frag_spv, sizeof(k_postprocess_frag_spv));
	if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE)
	{
		if (vs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
		if (fs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
		return false;
	}

	VkPipelineShaderStageCreateInfo stages[2] = {};
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vs;
	stages[0].pName = "main";
	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = fs;
	stages[1].pName = "main";

	VkPipelineVertexInputStateCreateInfo vi = {};
	vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	VkPipelineInputAssemblyStateCreateInfo ia = {};
	ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vp = {};
	vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	vp.viewportCount = 1;
	vp.scissorCount = 1;
	VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dyn = {};
	dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dyn.dynamicStateCount = 2;
	dyn.pDynamicStates = dyn_states;
	VkPipelineRasterizationStateCreateInfo rs = {};
	rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = {};
	ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineColorBlendAttachmentState att = {};
	att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	att.blendEnable = VK_FALSE;
	VkPipelineColorBlendStateCreateInfo cb = {};
	cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	cb.attachmentCount = 1;
	cb.pAttachments = &att;
	VkPipelineDepthStencilStateCreateInfo ds = {};
	ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	ds.depthTestEnable = VK_FALSE;
	ds.depthWriteEnable = VK_FALSE;

	VkGraphicsPipelineCreateInfo gpci = {};
	gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	gpci.stageCount = 2;
	gpci.pStages = stages;
	gpci.pVertexInputState = &vi;
	gpci.pInputAssemblyState = &ia;
	gpci.pViewportState = &vp;
	gpci.pRasterizationState = &rs;
	gpci.pMultisampleState = &ms;
	gpci.pDepthStencilState = &ds;
	gpci.pColorBlendState = &cb;
	gpci.pDynamicState = &dyn;
	gpci.layout = g_vk_state.post_pipeline_layout;
	gpci.subpass = 0;

	gpci.renderPass = g_vk_state.blur_render_pass;
	if (g_vk.vkCreateGraphicsPipelines(g_vk_state.device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_vk_state.post_blur_h_pipeline) != VK_SUCCESS)
	{
		g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
		g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
		return false;
	}

	gpci.renderPass = g_vk_state.render_pass;
	if (g_vk.vkCreateGraphicsPipelines(g_vk_state.device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_vk_state.post_composite_pipeline) != VK_SUCCESS)
	{
		g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
		g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
		return false;
	}

	g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
	g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
	return true;
}

static bool write_bmp_file(char const *path, uint32_t w, uint32_t h, uint8_t const *pixels, bool is_bgra)
{
	FILE *fp = NULL;
	if (fopen_s(&fp, path, "wb") != 0 || !fp) return false;

	uint32_t row_bytes = w * 3;
	uint32_t pad = (4 - (row_bytes % 4)) % 4;
	uint32_t data_size = (row_bytes + pad) * h;

	BITMAPFILEHEADER bfh = {};
	bfh.bfType = 0x4D42;
	bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
	bfh.bfSize = bfh.bfOffBits + data_size;

	BITMAPINFOHEADER bih = {};
	bih.biSize = sizeof(BITMAPINFOHEADER);
	bih.biWidth = (LONG)w;
	bih.biHeight = -(LONG)h; /* top-down */
	bih.biPlanes = 1;
	bih.biBitCount = 24;
	bih.biCompression = BI_RGB;
	bih.biSizeImage = data_size;

	fwrite(&bfh, sizeof(bfh), 1, fp);
	fwrite(&bih, sizeof(bih), 1, fp);

	std::vector<uint8_t> row(row_bytes + pad, 0);
	for (uint32_t y = 0; y < h; y++)
	{
		uint8_t const *src = pixels + (size_t)y * w * 4;
		for (uint32_t x = 0; x < w; x++)
		{
			if (is_bgra)
			{
				row[x * 3 + 0] = src[x * 4 + 0];
				row[x * 3 + 1] = src[x * 4 + 1];
				row[x * 3 + 2] = src[x * 4 + 2];
			}
			else
			{
				row[x * 3 + 0] = src[x * 4 + 2];
				row[x * 3 + 1] = src[x * 4 + 1];
				row[x * 3 + 2] = src[x * 4 + 0];
			}
		}
		fwrite(row.data(), row.size(), 1, fp);
	}
	fclose(fp);
	return true;
}

static void capture_swapchain_bmp(uint32_t img_index, char const *path)
{
	if (!g_vk_state.swapchain_supports_transfer_src || !path || !path[0])
	{
		port_log("vulkan: screenshot skipped (transfer_src=%d, path='%s')", (int)g_vk_state.swapchain_supports_transfer_src, path ? path : "");
		return;
	}
	uint32_t w = g_vk_state.swapchain_extent.width;
	uint32_t h = g_vk_state.swapchain_extent.height;
	VkDeviceSize size = (VkDeviceSize)w * h * 4;

	VkBuffer staging = VK_NULL_HANDLE;
	VkDeviceMemory staging_mem = VK_NULL_HANDLE;
	if (!create_buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&staging, &staging_mem))
	{
		port_log("vulkan: screenshot failed (create_buffer %ux%u)", w, h);
		return;
	}

	g_vk.vkQueueWaitIdle(g_vk_state.graphics_queue);
	VkCommandBuffer cmd = begin_one_shot();
	transition_image_layout(cmd, g_vk_state.swapchain_images[img_index],
		VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkBufferImageCopy region = {};
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageExtent = { w, h, 1 };
	g_vk.vkCmdCopyImageToBuffer(cmd, g_vk_state.swapchain_images[img_index],
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);

	transition_image_layout(cmd, g_vk_state.swapchain_images[img_index],
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	end_one_shot(cmd);

	void *mapped = NULL;
	if (g_vk.vkMapMemory(g_vk_state.device, staging_mem, 0, size, 0, &mapped) == VK_SUCCESS && mapped)
	{
		bool is_bgra = (g_vk_state.swapchain_format == VK_FORMAT_B8G8R8A8_UNORM ||
			g_vk_state.swapchain_format == VK_FORMAT_B8G8R8A8_SRGB);
		if (write_bmp_file(path, w, h, (uint8_t const *)mapped, is_bgra))
		{
			port_log("vulkan: saved screenshot '%s' (%ux%u)", path, w, h);
		}
		else
		{
			port_log("vulkan: screenshot write_bmp_file FAILED '%s'", path);
		}
		g_vk.vkUnmapMemory(g_vk_state.device, staging_mem);
	}

	g_vk.vkDestroyBuffer(g_vk_state.device, staging, NULL);
	g_vk.vkFreeMemory(g_vk_state.device, staging_mem, NULL);
}

/* ---------- Texture cache */

static uint32_t compute_mip_levels(int w, int h, bool want_mips)
{
	if (!want_mips || w < 4 || h < 4) return 1;
	int m = w > h ? w : h;
	uint32_t lv = 1;
	while (m > 1 && lv < 10)
	{
		m >>= 1;
		lv++;
	}
	return lv;
}

static VkSamplerAddressMode vk_addr_mode_from_enum(int mode)
{
	switch (mode)
	{
	case VK_TEX_ADDR_WRAP:   return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	case VK_TEX_ADDR_MIRROR: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
	case VK_TEX_ADDR_CLAMP:  return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	case VK_TEX_ADDR_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	default:                 return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	}
}

static VkSampler get_or_create_sampler(bool linear_filter, int addr_u, int addr_v, uint32_t mip_levels)
{
	uint8_t clamped_lod = (mip_levels > 16) ? 16 : (uint8_t)(mip_levels ? mip_levels : 1);
	bool use_aniso = (clamped_lod > 1) && linear_filter && g_vk_state.supports_anisotropy;
	vk_sampler_key key = {
		(uint8_t)(linear_filter ? 1 : 0),
		(uint8_t)(addr_u & 3),
		(uint8_t)(addr_v & 3),
		clamped_lod,
		(uint8_t)(use_aniso ? 1 : 0)
	};
	auto it = g_vk_state.sampler_cache.find(key);
	if (it != g_vk_state.sampler_cache.end()) return it->second;

	VkSamplerCreateInfo smci = {};
	smci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	smci.magFilter = linear_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	smci.minFilter = linear_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	smci.mipmapMode = linear_filter ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
	smci.minLod = 0.0f;
	smci.maxLod = (float)clamped_lod;
	smci.addressModeU = vk_addr_mode_from_enum(key.addr_u);
	smci.addressModeV = vk_addr_mode_from_enum(key.addr_v);
	smci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	smci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
	if (use_aniso)
	{
		smci.anisotropyEnable = VK_TRUE;
		smci.maxAnisotropy = g_vk_state.max_anisotropy;
	}
	VkSampler s = VK_NULL_HANDLE;
	if (g_vk.vkCreateSampler(g_vk_state.device, &smci, NULL, &s) != VK_SUCCESS)
	{
		return VK_NULL_HANDLE;
	}
	g_vk_state.sampler_cache[key] = s;
	return s;
}

static void queue_deferred_destroy_slot_resources(vk_tex_slot &slot)
{
	if (slot.view == VK_NULL_HANDLE && slot.image == VK_NULL_HANDLE && slot.memory == VK_NULL_HANDLE)
	{
		slot.sampler = VK_NULL_HANDLE;
		return;
	}
	vk_deferred_destroy_item item = {};
	item.retire_serial = g_vk_state.frame_serial + k_max_frames_in_flight + 1;
	item.image = slot.image;
	item.view = slot.view;
	item.memory = slot.memory;
	item.buffer = VK_NULL_HANDLE;
	g_vk_state.deferred_destroy.push_back(item);
	slot.image = VK_NULL_HANDLE;
	slot.view = VK_NULL_HANDLE;
	slot.memory = VK_NULL_HANDLE;
	slot.sampler = VK_NULL_HANDLE;
}

static void flush_deferred_destroys(bool force_all)
{
	if (g_vk_state.deferred_destroy.empty()) return;
	size_t write = 0;
	for (size_t i = 0; i < g_vk_state.deferred_destroy.size(); i++)
	{
		vk_deferred_destroy_item &it = g_vk_state.deferred_destroy[i];
		if (force_all || g_vk_state.frame_serial >= it.retire_serial)
		{
			if (it.view != VK_NULL_HANDLE) g_vk.vkDestroyImageView(g_vk_state.device, it.view, NULL);
			if (it.image != VK_NULL_HANDLE) g_vk.vkDestroyImage(g_vk_state.device, it.image, NULL);
			if (it.buffer != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, it.buffer, NULL);
			if (it.memory != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, it.memory, NULL);
		}
		else
		{
			g_vk_state.deferred_destroy[write++] = it;
		}
	}
	g_vk_state.deferred_destroy.resize(write);
}

static void flush_upload_temp_buffers(void)
{
	for (auto &it : g_vk_state.upload_temp_buffers)
	{
		if (it.buffer != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, it.buffer, NULL);
		if (it.memory != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, it.memory, NULL);
	}
	g_vk_state.upload_temp_buffers.clear();
}

static void ensure_upload_staging_ring(void)
{
	if (g_vk_state.staging_buf != VK_NULL_HANDLE && g_vk_state.staging_mapped != NULL) return;
	if (!create_buffer(k_upload_staging_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		&g_vk_state.staging_buf, &g_vk_state.staging_mem))
	{
		return;
	}
	void *p = NULL;
	if (g_vk.vkMapMemory(g_vk_state.device, g_vk_state.staging_mem, 0, k_upload_staging_size, 0, &p) != VK_SUCCESS)
	{
		g_vk.vkDestroyBuffer(g_vk_state.device, g_vk_state.staging_buf, NULL);
		g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.staging_mem, NULL);
		g_vk_state.staging_buf = VK_NULL_HANDLE;
		g_vk_state.staging_mem = VK_NULL_HANDLE;
		return;
	}
	g_vk_state.staging_mapped = (uint8_t *)p;
	g_vk_state.staging_size = k_upload_staging_size;
	g_vk_state.staging_offset = 0;
}

static bool ensure_upload_cmd_open(void)
{
	if (!g_vk_state.initialized || g_vk_state.upload_cmd == VK_NULL_HANDLE || g_vk_state.upload_fence == VK_NULL_HANDLE)
		return false;
	if (g_vk_state.upload_open) return true;
	g_vk.vkWaitForFences(g_vk_state.device, 1, &g_vk_state.upload_fence, VK_TRUE, UINT64_MAX);
	flush_upload_temp_buffers();
	g_vk_state.staging_offset = 0;
	g_vk.vkResetCommandBuffer(g_vk_state.upload_cmd, 0);
	VkCommandBufferBeginInfo bi = {};
	bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if (g_vk.vkBeginCommandBuffer(g_vk_state.upload_cmd, &bi) != VK_SUCCESS)
		return false;
	g_vk_state.upload_open = true;
	return true;
}

void vk_renderer_flush_uploads(void)
{
	if (!g_vk_state.initialized || !g_vk_state.upload_open) return;
	g_vk.vkEndCommandBuffer(g_vk_state.upload_cmd);
	g_vk_state.upload_open = false;
	g_vk.vkResetFences(g_vk_state.device, 1, &g_vk_state.upload_fence);
	VkSubmitInfo si = {};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &g_vk_state.upload_cmd;
	g_vk.vkQueueSubmit(g_vk_state.graphics_queue, 1, &si, g_vk_state.upload_fence);
	g_vk_state.upload_pending_submit = true;
}

void vk_renderer_begin_upload_batch(void)
{
	g_vk_state.upload_batch_depth++;
}

static bool alloc_upload_staging(size_t bytes, size_t align, VkBuffer *out_buf, VkDeviceSize *out_offset, uint8_t **out_ptr)
{
	ensure_upload_staging_ring();
	if (align < 16) align = 16;
	VkDeviceSize aligned = (g_vk_state.staging_offset + (VkDeviceSize)align - 1) & ~((VkDeviceSize)align - 1);
	if (g_vk_state.staging_buf != VK_NULL_HANDLE && g_vk_state.staging_mapped &&
		(aligned + (VkDeviceSize)bytes <= g_vk_state.staging_size))
	{
		*out_buf = g_vk_state.staging_buf;
		*out_offset = aligned;
		*out_ptr = g_vk_state.staging_mapped + (size_t)aligned;
		g_vk_state.staging_offset = aligned + (VkDeviceSize)bytes;
		return true;
	}
	/* Ring full -> flush open uploads, wait fence, reset offset if it fits */
	if (g_vk_state.staging_buf != VK_NULL_HANDLE && g_vk_state.staging_mapped &&
		(VkDeviceSize)bytes <= g_vk_state.staging_size)
	{
		vk_renderer_flush_uploads();
		if (!ensure_upload_cmd_open()) return false;
		*out_buf = g_vk_state.staging_buf;
		*out_offset = 0;
		*out_ptr = g_vk_state.staging_mapped;
		g_vk_state.staging_offset = (VkDeviceSize)bytes;
		return true;
	}
	/* Oversized single upload -> temporary dedicated staging buffer */
	VkBuffer tmp_buf = VK_NULL_HANDLE;
	VkDeviceMemory tmp_mem = VK_NULL_HANDLE;
	if (!create_buffer((VkDeviceSize)bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &tmp_buf, &tmp_mem))
	{
		return false;
	}
	void *p = NULL;
	if (g_vk.vkMapMemory(g_vk_state.device, tmp_mem, 0, (VkDeviceSize)bytes, 0, &p) != VK_SUCCESS || !p)
	{
		g_vk.vkDestroyBuffer(g_vk_state.device, tmp_buf, NULL);
		g_vk.vkFreeMemory(g_vk_state.device, tmp_mem, NULL);
		return false;
	}
	vk_deferred_destroy_item di = {};
	di.buffer = tmp_buf;
	di.memory = tmp_mem;
	g_vk_state.upload_temp_buffers.push_back(di);
	*out_buf = tmp_buf;
	*out_offset = 0;
	*out_ptr = (uint8_t *)p;
	return true;
}

static void record_gpu_blit_mipchain(VkCommandBuffer cmd, VkImage image, int width, int height, uint32_t mip_levels)
{
	int32_t mw = width;
	int32_t mh = height;
	for (uint32_t lv = 1; lv < mip_levels; lv++)
	{
		VkImageMemoryBarrier to_src = {};
		to_src.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		to_src.image = image;
		to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		to_src.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		to_src.subresourceRange.baseMipLevel = lv - 1;
		to_src.subresourceRange.levelCount = 1;
		to_src.subresourceRange.baseArrayLayer = 0;
		to_src.subresourceRange.layerCount = 1;
		to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		g_vk.vkCmdPipelineBarrier(cmd,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, NULL, 0, NULL, 1, &to_src);

		int32_t nw = (mw > 1) ? (mw >> 1) : 1;
		int32_t nh = (mh > 1) ? (mh >> 1) : 1;
		VkImageBlit blit = {};
		blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		blit.srcSubresource.mipLevel = lv - 1;
		blit.srcSubresource.layerCount = 1;
		blit.srcOffsets[1] = { mw, mh, 1 };
		blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		blit.dstSubresource.mipLevel = lv;
		blit.dstSubresource.layerCount = 1;
		blit.dstOffsets[1] = { nw, nh, 1 };
		g_vk.vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

		to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		to_src.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		to_src.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		to_src.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		g_vk.vkCmdPipelineBarrier(cmd,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			0, 0, NULL, 0, NULL, 1, &to_src);

		mw = nw;
		mh = nh;
	}
	VkImageMemoryBarrier last_b = {};
	last_b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	last_b.image = image;
	last_b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	last_b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	last_b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	last_b.subresourceRange.baseMipLevel = mip_levels - 1;
	last_b.subresourceRange.levelCount = 1;
	last_b.subresourceRange.baseArrayLayer = 0;
	last_b.subresourceRange.layerCount = 1;
	last_b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	last_b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	last_b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	last_b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	g_vk.vkCmdPipelineBarrier(cmd,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		0, 0, NULL, 0, NULL, 1, &last_b);
}

static void invalidate_world_mat_cache_for_slot(int slot_idx)
{
	if (g_vk_state.world_mat_cache.empty()) return;
	for (auto it = g_vk_state.world_mat_cache.begin(); it != g_vk_state.world_mat_cache.end(); )
	{
		bool hit = false;
		for (int i = 0; i < 7; i++)
		{
			if (it->first.t[i] == slot_idx) { hit = true; break; }
		}
		if (hit) it = g_vk_state.world_mat_cache.erase(it);
		else ++it;
	}
}

static void invalidate_world_mat_cache(void)
{
	if (g_vk_state.world_mat_cache.empty() && g_vk_state.world_mat_alloc_count == 0) return;
	g_vk.vkDeviceWaitIdle(g_vk_state.device);
	g_vk_state.world_mat_cache.clear();
	g_vk_state.world_mat_alloc_count = 0;
	if (g_vk_state.world_mat_desc_pool != VK_NULL_HANDLE)
	{
		g_vk.vkResetDescriptorPool(g_vk_state.device, g_vk_state.world_mat_desc_pool, 0);
	}
}

static VkDescriptorSet get_or_create_world_mat_set(int const handles[7], uint32_t addr_packed)
{
	vk_world_mat_key key;
	for (int i = 0; i < 7; i++) key.t[i] = handles[i];
	key.addr_packed = addr_packed;
	auto it = g_vk_state.world_mat_cache.find(key);
	if (it != g_vk_state.world_mat_cache.end()) return it->second;

	if (g_vk_state.world_mat_alloc_count >= k_max_world_mat_sets - 1)
	{
		invalidate_world_mat_cache();
	}

	VkDescriptorSet ds = VK_NULL_HANDLE;
	VkDescriptorSetAllocateInfo dsai = {};
	dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	dsai.descriptorPool = g_vk_state.world_mat_desc_pool;
	dsai.descriptorSetCount = 1;
	dsai.pSetLayouts = &g_vk_state.world_mat_desc_layout;
	if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &dsai, &ds) != VK_SUCCESS)
	{
		return VK_NULL_HANDLE;
	}
	g_vk_state.world_mat_alloc_count++;

	VkDescriptorImageInfo diis[7] = {};
	VkWriteDescriptorSet writes[7] = {};
	bool has_addr_override = (addr_packed & 0x80000000u) != 0u;
	for (int i = 0; i < 7; i++)
	{
		int h = key.t[i];
		if (i == 6)
		{
			if (h < 0 || h >= k_max_vk_textures || !g_vk_state.textures[h].in_use || !g_vk_state.textures[h].is_cube)
			{
				h = VK_TEX_CUBE_DEFAULT;
			}
		}
		else if (h < 0 || h >= k_max_vk_textures || !g_vk_state.textures[h].in_use || g_vk_state.textures[h].is_cube)
		{
			h = (i == 2) ? VK_TEX_FLAT_NORMAL : ((i == 5) ? VK_TEX_BLACK : VK_TEX_WHITE);
		}
		VkSampler smp = g_vk_state.textures[h].sampler;
		if (has_addr_override && i < 6 && i != 1 && h >= VK_TEX_USER_FIRST)
		{
			uint32_t nibble = (addr_packed >> (i * 4)) & 0xFu;
			int au = (int)(nibble & 3u);
			int av = (int)((nibble >> 2) & 3u);
			VkSampler ov = get_or_create_sampler(g_vk_state.textures[h].linear_filter, au, av, g_vk_state.textures[h].mip_levels);
			if (ov != VK_NULL_HANDLE) smp = ov;
		}
		diis[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		diis[i].imageView = g_vk_state.textures[h].view;
		diis[i].sampler = smp;

		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = ds;
		writes[i].dstBinding = (uint32_t)i;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[i].descriptorCount = 1;
		writes[i].pImageInfo = &diis[i];
	}
	g_vk.vkUpdateDescriptorSets(g_vk_state.device, 7, writes, 0, NULL);
	g_vk_state.world_mat_cache[key] = ds;
	return ds;
}

static VkFormat vk_format_from_tex_fmt(vk_tex_format fmt)
{
	switch (fmt)
	{
	case VK_TEX_FMT_BC1: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
	case VK_TEX_FMT_BC2: return VK_FORMAT_BC2_UNORM_BLOCK;
	case VK_TEX_FMT_BC3: return VK_FORMAT_BC3_UNORM_BLOCK;
	default:             return VK_FORMAT_R8G8B8A8_UNORM;
	}
}

static size_t bc_block_bytes(vk_tex_format fmt)
{
	return (fmt == VK_TEX_FMT_BC1) ? 8u : 16u;
}

static int upload_texture_slot_ex(int slot_idx, int width, int height, uint8_t const *rgba8_pixels, bool linear_filter, int addr_u, int addr_v, bool allow_mips = true)
{
	if (!g_vk_state.initialized || slot_idx < 0 || slot_idx >= k_max_vk_textures) return 0;
	if (width <= 0 || height <= 0 || !rgba8_pixels) return 0;

	/* Enable mipmaps for linear-filtered textures >= 4x4 unless explicitly disabled (e.g. paletted lightmap atlases, Bink video). */
	bool want_mips = allow_mips && linear_filter && width >= 4 && height >= 4;
	uint32_t mip_levels = compute_mip_levels(width, height, want_mips);
	bool use_gpu_blit = want_mips && g_vk_state.blit_mips_supported;
	uint8_t au = (uint8_t)(addr_u & 3);
	uint8_t av = (uint8_t)(addr_v & 3);

	vk_tex_slot &slot = g_vk_state.textures[slot_idx];
	bool recreate = (!slot.in_use || slot.is_cube || slot.format != VK_FORMAT_R8G8B8A8_UNORM ||
		slot.width != width || slot.height != height || slot.mip_levels != mip_levels);
	bool sampler_changed = (slot.linear_filter != linear_filter || slot.addr_u != au || slot.addr_v != av);

	if (recreate)
	{
		if (slot.in_use)
		{
			invalidate_world_mat_cache_for_slot(slot_idx);
			queue_deferred_destroy_slot_resources(slot);
		}

		VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		if (use_gpu_blit) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.extent = { (uint32_t)width, (uint32_t)height, 1 };
		ici.mipLevels = mip_levels;
		ici.arrayLayers = 1;
		ici.format = VK_FORMAT_R8G8B8A8_UNORM;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ici.usage = usage;
		ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		if (g_vk.vkCreateImage(g_vk_state.device, &ici, NULL, &slot.image) != VK_SUCCESS)
		{
			return 0;
		}

		VkMemoryRequirements mr = {};
		g_vk.vkGetImageMemoryRequirements(g_vk_state.device, slot.image, &mr);
		uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mt == UINT32_MAX) return 0;

		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, &slot.memory) != VK_SUCCESS)
		{
			return 0;
		}
		g_vk.vkBindImageMemory(g_vk_state.device, slot.image, slot.memory, 0);

		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = slot.image;
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = mip_levels;
		ivci.subresourceRange.layerCount = 1;
		if (g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, &slot.view) != VK_SUCCESS)
		{
			return 0;
		}

		slot.width = width;
		slot.height = height;
		slot.mip_levels = mip_levels;
		slot.format = VK_FORMAT_R8G8B8A8_UNORM;
		sampler_changed = true;
	}

	if (sampler_changed || slot.sampler == VK_NULL_HANDLE)
	{
		slot.sampler = get_or_create_sampler(linear_filter, au, av, mip_levels);
		if (slot.sampler == VK_NULL_HANDLE) return 0;
		slot.linear_filter = linear_filter;
		slot.addr_u = au;
		slot.addr_v = av;
		if (!recreate && slot.in_use)
		{
			invalidate_world_mat_cache_for_slot(slot_idx);
		}
	}

	if (slot.desc_set == VK_NULL_HANDLE)
	{
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = g_vk_state.desc_pool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &g_vk_state.desc_set_layout;
		if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &dsai, &slot.desc_set) != VK_SUCCESS)
		{
			return 0;
		}
	}

	if (recreate || sampler_changed)
	{
		VkDescriptorImageInfo dii = {};
		dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		dii.imageView = slot.view;
		dii.sampler = slot.sampler;

		VkWriteDescriptorSet wds = {};
		wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		wds.dstSet = slot.desc_set;
		wds.dstBinding = 0;
		wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		wds.descriptorCount = 1;
		wds.pImageInfo = &dii;
		g_vk.vkUpdateDescriptorSets(g_vk_state.device, 1, &wds, 0, NULL);
	}

	if (!ensure_upload_cmd_open()) return 0;
	VkCommandBuffer cmd = g_vk_state.upload_cmd;

	size_t base_bytes = (size_t)width * (size_t)height * 4;
	if (use_gpu_blit || mip_levels == 1)
	{
		VkBuffer stg_buf = VK_NULL_HANDLE;
		VkDeviceSize stg_off = 0;
		uint8_t *stg_ptr = NULL;
		if (!alloc_upload_staging(base_bytes, 16, &stg_buf, &stg_off, &stg_ptr)) return 0;
		memcpy(stg_ptr, rgba8_pixels, base_bytes);

		transition_image_layout_mips(cmd, slot.image,
			recreate ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels);

		VkBufferImageCopy r = {};
		r.bufferOffset = stg_off;
		r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		r.imageSubresource.mipLevel = 0;
		r.imageSubresource.layerCount = 1;
		r.imageExtent = { (uint32_t)width, (uint32_t)height, 1 };
		g_vk.vkCmdCopyBufferToImage(cmd, stg_buf, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);

		if (use_gpu_blit && mip_levels > 1)
		{
			record_gpu_blit_mipchain(cmd, slot.image, width, height, mip_levels);
		}
		else
		{
			transition_image_layout_mips(cmd, slot.image,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mip_levels);
		}
	}
	else
	{
		/* CPU 2x2 box-filter fallback if device lacks linear blit */
		std::vector<VkBufferImageCopy> regions(mip_levels);
		size_t total_bytes = 0;
		int mw = width, mh = height;
		for (uint32_t lv = 0; lv < mip_levels; lv++)
		{
			VkBufferImageCopy &r = regions[lv];
			memset(&r, 0, sizeof(r));
			r.bufferOffset = (VkDeviceSize)total_bytes;
			r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			r.imageSubresource.mipLevel = lv;
			r.imageSubresource.layerCount = 1;
			r.imageExtent = { (uint32_t)mw, (uint32_t)mh, 1 };
			total_bytes += (size_t)mw * (size_t)mh * 4;
			if (mw > 1) mw >>= 1;
			if (mh > 1) mh >>= 1;
		}
		VkBuffer stg_buf = VK_NULL_HANDLE;
		VkDeviceSize stg_off = 0;
		uint8_t *dst_base = NULL;
		if (!alloc_upload_staging(total_bytes, 16, &stg_buf, &stg_off, &dst_base)) return 0;
		for (uint32_t lv = 0; lv < mip_levels; lv++) regions[lv].bufferOffset += stg_off;
		memcpy(dst_base, rgba8_pixels, base_bytes);
		int pw = width, ph = height;
		uint8_t const *prev = dst_base;
		for (uint32_t lv = 1; lv < mip_levels; lv++)
		{
			int cw = pw > 1 ? (pw >> 1) : 1;
			int ch = ph > 1 ? (ph >> 1) : 1;
			uint8_t *cur = dst_base + (size_t)(regions[lv].bufferOffset - stg_off);
			for (int y = 0; y < ch; y++)
			{
				int sy0 = y * 2;
				int sy1 = (sy0 + 1 < ph) ? (sy0 + 1) : sy0;
				for (int x = 0; x < cw; x++)
				{
					int sx0 = x * 2;
					int sx1 = (sx0 + 1 < pw) ? (sx0 + 1) : sx0;
					uint8_t const *p00 = prev + ((size_t)sy0 * pw + sx0) * 4;
					uint8_t const *p10 = prev + ((size_t)sy0 * pw + sx1) * 4;
					uint8_t const *p01 = prev + ((size_t)sy1 * pw + sx0) * 4;
					uint8_t const *p11 = prev + ((size_t)sy1 * pw + sx1) * 4;
					uint8_t *o = cur + ((size_t)y * cw + x) * 4;
					o[0] = (uint8_t)(((int)p00[0] + p10[0] + p01[0] + p11[0] + 2) >> 2);
					o[1] = (uint8_t)(((int)p00[1] + p10[1] + p01[1] + p11[1] + 2) >> 2);
					o[2] = (uint8_t)(((int)p00[2] + p10[2] + p01[2] + p11[2] + 2) >> 2);
					o[3] = (uint8_t)(((int)p00[3] + p10[3] + p01[3] + p11[3] + 2) >> 2);
				}
			}
			prev = cur;
			pw = cw;
			ph = ch;
		}
		transition_image_layout_mips(cmd, slot.image,
			recreate ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels);
		g_vk.vkCmdCopyBufferToImage(cmd, stg_buf, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels, regions.data());
		transition_image_layout_mips(cmd, slot.image,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mip_levels);
	}

	slot.is_cube = false;
	slot.in_use = true;
	g_vk_state.total_textures_uploaded++;
	if ((g_vk_state.total_textures_uploaded & 63) == 0 && g_vk_state.hwnd)
	{
		vk_renderer_pump_messages();
	}
	return slot_idx;
}

static int upload_texture_slot(int slot_idx, int width, int height, uint8_t const *rgba8_pixels, bool linear_filter, bool wrap)
{
	int addr = wrap ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
	return upload_texture_slot_ex(slot_idx, width, height, rgba8_pixels, linear_filter, addr, addr);
}

static int upload_compressed_slot(int slot_idx, vk_tex_format fmt, int base_w, int base_h, vk_tex_mip_level const *mips, int mip_count, bool linear_filter, int addr_u, int addr_v)
{
	if (!g_vk_state.initialized || !g_vk_state.bc_supported || slot_idx < 0 || slot_idx >= k_max_vk_textures) return 0;
	if (fmt != VK_TEX_FMT_BC1 && fmt != VK_TEX_FMT_BC2 && fmt != VK_TEX_FMT_BC3) return 0;
	if (base_w <= 0 || base_h <= 0 || !mips || mip_count <= 0) return 0;

	VkFormat vk_fmt = vk_format_from_tex_fmt(fmt);
	size_t bbytes = bc_block_bytes(fmt);
	uint32_t mip_levels = (uint32_t)mip_count;
	uint8_t au = (uint8_t)(addr_u & 3);
	uint8_t av = (uint8_t)(addr_v & 3);

	size_t total_bytes = 0;
	std::vector<VkBufferImageCopy> regions(mip_levels);
	for (uint32_t lv = 0; lv < mip_levels; lv++)
	{
		uint32_t mw = mips[lv].width ? mips[lv].width : 1u;
		uint32_t mh = mips[lv].height ? mips[lv].height : 1u;
		size_t expected = (size_t)((mw + 3u) / 4u) * (size_t)((mh + 3u) / 4u) * bbytes;
		if (!mips[lv].data || mips[lv].data_size < expected) return 0;
		size_t aligned_off = (total_bytes + 15u) & ~15u;
		VkBufferImageCopy &r = regions[lv];
		memset(&r, 0, sizeof(r));
		r.bufferOffset = (VkDeviceSize)aligned_off;
		r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		r.imageSubresource.mipLevel = lv;
		r.imageSubresource.layerCount = 1;
		r.imageExtent = { mw, mh, 1 };
		total_bytes = aligned_off + expected;
	}

	vk_tex_slot &slot = g_vk_state.textures[slot_idx];
	bool recreate = (!slot.in_use || slot.is_cube || slot.format != vk_fmt ||
		slot.width != base_w || slot.height != base_h || slot.mip_levels != mip_levels);
	bool sampler_changed = (slot.linear_filter != linear_filter || slot.addr_u != au || slot.addr_v != av);

	if (recreate)
	{
		if (slot.in_use)
		{
			invalidate_world_mat_cache_for_slot(slot_idx);
			queue_deferred_destroy_slot_resources(slot);
		}
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.extent = { (uint32_t)base_w, (uint32_t)base_h, 1 };
		ici.mipLevels = mip_levels;
		ici.arrayLayers = 1;
		ici.format = vk_fmt;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		if (g_vk.vkCreateImage(g_vk_state.device, &ici, NULL, &slot.image) != VK_SUCCESS)
			return 0;

		VkMemoryRequirements mr = {};
		g_vk.vkGetImageMemoryRequirements(g_vk_state.device, slot.image, &mr);
		uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mt == UINT32_MAX) return 0;
		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, &slot.memory) != VK_SUCCESS)
			return 0;
		g_vk.vkBindImageMemory(g_vk_state.device, slot.image, slot.memory, 0);

		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = slot.image;
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = vk_fmt;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = mip_levels;
		ivci.subresourceRange.layerCount = 1;
		if (g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, &slot.view) != VK_SUCCESS)
			return 0;

		slot.width = base_w;
		slot.height = base_h;
		slot.mip_levels = mip_levels;
		slot.format = vk_fmt;
		sampler_changed = true;
	}

	if (sampler_changed || slot.sampler == VK_NULL_HANDLE)
	{
		slot.sampler = get_or_create_sampler(linear_filter, au, av, mip_levels);
		if (slot.sampler == VK_NULL_HANDLE) return 0;
		slot.linear_filter = linear_filter;
		slot.addr_u = au;
		slot.addr_v = av;
		if (!recreate && slot.in_use)
		{
			invalidate_world_mat_cache_for_slot(slot_idx);
		}
	}

	if (slot.desc_set == VK_NULL_HANDLE)
	{
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = g_vk_state.desc_pool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &g_vk_state.desc_set_layout;
		if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &dsai, &slot.desc_set) != VK_SUCCESS)
			return 0;
	}

	if (recreate || sampler_changed)
	{
		VkDescriptorImageInfo dii = {};
		dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		dii.imageView = slot.view;
		dii.sampler = slot.sampler;
		VkWriteDescriptorSet wds = {};
		wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		wds.dstSet = slot.desc_set;
		wds.dstBinding = 0;
		wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		wds.descriptorCount = 1;
		wds.pImageInfo = &dii;
		g_vk.vkUpdateDescriptorSets(g_vk_state.device, 1, &wds, 0, NULL);
	}

	if (!ensure_upload_cmd_open()) return 0;
	VkBuffer stg_buf = VK_NULL_HANDLE;
	VkDeviceSize stg_off = 0;
	uint8_t *dst_base = NULL;
	if (!alloc_upload_staging(total_bytes, 16, &stg_buf, &stg_off, &dst_base)) return 0;
	for (uint32_t lv = 0; lv < mip_levels; lv++)
	{
		uint32_t mw = mips[lv].width ? mips[lv].width : 1u;
		uint32_t mh = mips[lv].height ? mips[lv].height : 1u;
		size_t copy_sz = (size_t)((mw + 3u) / 4u) * (size_t)((mh + 3u) / 4u) * bbytes;
		memcpy(dst_base + (size_t)regions[lv].bufferOffset, mips[lv].data, copy_sz);
		regions[lv].bufferOffset += stg_off;
	}

	VkCommandBuffer cmd = g_vk_state.upload_cmd;
	transition_image_layout_mips(cmd, slot.image,
		recreate ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels);
	g_vk.vkCmdCopyBufferToImage(cmd, stg_buf, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels, regions.data());
	transition_image_layout_mips(cmd, slot.image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mip_levels);

	slot.is_cube = false;
	slot.in_use = true;
	g_vk_state.total_textures_uploaded++;
	if ((g_vk_state.total_textures_uploaded & 63) == 0 && g_vk_state.hwnd)
	{
		vk_renderer_pump_messages();
	}
	return slot_idx;
}

static int upload_cubemap_slot(int slot_idx, int face_size, uint8_t const *const faces_rgba8[6])
{
	if (!g_vk_state.initialized || slot_idx < 0 || slot_idx >= k_max_vk_textures) return 0;
	if (face_size <= 0 || !faces_rgba8) return 0;
	for (int f = 0; f < 6; f++)
	{
		if (!faces_rgba8[f]) return 0;
	}

	uint32_t mip_levels = compute_mip_levels(face_size, face_size, face_size >= 4);
	vk_tex_slot &slot = g_vk_state.textures[slot_idx];
	bool recreate = (!slot.in_use || !slot.is_cube || slot.width != face_size || slot.height != face_size || slot.mip_levels != mip_levels);
	if (recreate)
	{
		if (slot.in_use)
		{
			invalidate_world_mat_cache_for_slot(slot_idx);
			queue_deferred_destroy_slot_resources(slot);
		}

		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.extent = { (uint32_t)face_size, (uint32_t)face_size, 1 };
		ici.mipLevels = mip_levels;
		ici.arrayLayers = 6;
		ici.format = VK_FORMAT_R8G8B8A8_UNORM;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		if (g_vk.vkCreateImage(g_vk_state.device, &ici, NULL, &slot.image) != VK_SUCCESS)
		{
			return 0;
		}

		VkMemoryRequirements mr = {};
		g_vk.vkGetImageMemoryRequirements(g_vk_state.device, slot.image, &mr);
		uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mt == UINT32_MAX) return 0;

		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, &slot.memory) != VK_SUCCESS)
		{
			return 0;
		}
		g_vk.vkBindImageMemory(g_vk_state.device, slot.image, slot.memory, 0);

		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = slot.image;
		ivci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
		ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = mip_levels;
		ivci.subresourceRange.layerCount = 6;
		if (g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, &slot.view) != VK_SUCCESS)
		{
			return 0;
		}

		slot.sampler = get_or_create_sampler(true, VK_TEX_ADDR_CLAMP, VK_TEX_ADDR_CLAMP, mip_levels);
		if (slot.sampler == VK_NULL_HANDLE) return 0;

		slot.width = face_size;
		slot.height = face_size;
		slot.mip_levels = mip_levels;
		slot.format = VK_FORMAT_R8G8B8A8_UNORM;
		slot.linear_filter = true;
		slot.addr_u = VK_TEX_ADDR_CLAMP;
		slot.addr_v = VK_TEX_ADDR_CLAMP;
		slot.is_cube = true;
	}

	std::vector<VkBufferImageCopy> regions;
	regions.reserve((size_t)6 * mip_levels);
	size_t total_bytes = 0;
	for (uint32_t f = 0; f < 6; f++)
	{
		int mw = face_size;
		for (uint32_t lv = 0; lv < mip_levels; lv++)
		{
			VkBufferImageCopy r = {};
			r.bufferOffset = (VkDeviceSize)total_bytes;
			r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			r.imageSubresource.mipLevel = lv;
			r.imageSubresource.baseArrayLayer = f;
			r.imageSubresource.layerCount = 1;
			r.imageExtent = { (uint32_t)mw, (uint32_t)mw, 1 };
			regions.push_back(r);
			total_bytes += (size_t)mw * (size_t)mw * 4;
			if (mw > 1) mw >>= 1;
		}
	}

	if (!ensure_upload_cmd_open()) return 0;
	VkBuffer stg_buf = VK_NULL_HANDLE;
	VkDeviceSize stg_off = 0;
	uint8_t *dst_base = NULL;
	if (!alloc_upload_staging(total_bytes, 16, &stg_buf, &stg_off, &dst_base)) return 0;
	for (uint32_t f = 0; f < 6; f++)
	{
		size_t base_idx = (size_t)f * mip_levels;
		uint8_t *prev = dst_base + (size_t)regions[base_idx].bufferOffset;
		memcpy(prev, faces_rgba8[f], (size_t)face_size * (size_t)face_size * 4);
		int pw = face_size;
		for (uint32_t lv = 1; lv < mip_levels; lv++)
		{
			int cw = pw > 1 ? (pw >> 1) : 1;
			uint8_t *cur = dst_base + (size_t)regions[base_idx + lv].bufferOffset;
			for (int y = 0; y < cw; y++)
			{
				int sy0 = y * 2;
				int sy1 = (sy0 + 1 < pw) ? (sy0 + 1) : sy0;
				for (int x = 0; x < cw; x++)
				{
					int sx0 = x * 2;
					int sx1 = (sx0 + 1 < pw) ? (sx0 + 1) : sx0;
					uint8_t const *p00 = prev + ((size_t)sy0 * pw + sx0) * 4;
					uint8_t const *p10 = prev + ((size_t)sy0 * pw + sx1) * 4;
					uint8_t const *p01 = prev + ((size_t)sy1 * pw + sx0) * 4;
					uint8_t const *p11 = prev + ((size_t)sy1 * pw + sx1) * 4;
					uint8_t *o = cur + ((size_t)y * cw + x) * 4;
					o[0] = (uint8_t)(((int)p00[0] + p10[0] + p01[0] + p11[0] + 2) >> 2);
					o[1] = (uint8_t)(((int)p00[1] + p10[1] + p01[1] + p11[1] + 2) >> 2);
					o[2] = (uint8_t)(((int)p00[2] + p10[2] + p01[2] + p11[2] + 2) >> 2);
					o[3] = (uint8_t)(((int)p00[3] + p10[3] + p01[3] + p11[3] + 2) >> 2);
				}
			}
			prev = cur;
			pw = cw;
		}
	}
	for (auto &r : regions) r.bufferOffset += stg_off;

	VkCommandBuffer cmd = g_vk_state.upload_cmd;
	transition_image_layout_subresource(cmd, slot.image,
		recreate ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels, 6, VK_IMAGE_ASPECT_COLOR_BIT);
	g_vk.vkCmdCopyBufferToImage(cmd, stg_buf, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		(uint32_t)regions.size(), regions.data());
	transition_image_layout_subresource(cmd, slot.image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mip_levels, 6, VK_IMAGE_ASPECT_COLOR_BIT);

	slot.is_cube = true;
	slot.in_use = true;
	g_vk_state.total_textures_uploaded++;
	return slot_idx;
}

static int find_free_tex_slot(int existing_handle)
{
	if (existing_handle >= VK_TEX_USER_FIRST && existing_handle < k_max_vk_textures)
	{
		return existing_handle;
	}
	for (int i = VK_TEX_USER_FIRST; i < k_max_vk_textures; i++)
	{
		if (!g_vk_state.textures[i].in_use)
		{
			return i;
		}
	}
	return 0;
}

int vk_cubemap_create_or_update(int existing_handle, int face_size, uint8_t const *const faces_rgba8[6])
{
	if (!g_vk_state.initialized) return 0;
	int slot = find_free_tex_slot(existing_handle);
	return slot ? upload_cubemap_slot(slot, face_size, faces_rgba8) : 0;
}

int vk_texture_create_or_update_ex(int existing_handle, int width, int height, uint8_t const *rgba8_pixels, bool linear_filter, int addr_u, int addr_v, bool allow_mips)
{
	if (!g_vk_state.initialized) return 0;
	int slot = find_free_tex_slot(existing_handle);
	return slot ? upload_texture_slot_ex(slot, width, height, rgba8_pixels, linear_filter, addr_u, addr_v, allow_mips) : 0;
}

int vk_texture_create_compressed_or_update(int existing_handle, vk_tex_format fmt, int base_w, int base_h, vk_tex_mip_level const *mips, int mip_count, bool linear_filter, int addr_u, int addr_v)
{
	if (!g_vk_state.initialized || !g_vk_state.bc_supported) return 0;
	int slot = find_free_tex_slot(existing_handle);
	return slot ? upload_compressed_slot(slot, fmt, base_w, base_h, mips, mip_count, linear_filter, addr_u, addr_v) : 0;
}

int vk_texture_create_or_update(int existing_handle, int width, int height, uint8_t const *rgba8_pixels, bool linear_filter, bool wrap)
{
	int addr = wrap ? VK_TEX_ADDR_WRAP : VK_TEX_ADDR_CLAMP;
	return vk_texture_create_or_update_ex(existing_handle, width, height, rgba8_pixels, linear_filter, addr, addr);
}

bool vk_renderer_supports_bc(void)
{
	return g_vk_state.initialized && g_vk_state.bc_supported;
}

void vk_texture_destroy(int handle)
{
	if (!g_vk_state.initialized || handle < VK_TEX_USER_FIRST || handle >= k_max_vk_textures) return;
	vk_tex_slot &slot = g_vk_state.textures[handle];
	if (!slot.in_use) return;
	invalidate_world_mat_cache_for_slot(handle);
	queue_deferred_destroy_slot_resources(slot);
	VkDescriptorSet keep_set = slot.desc_set;
	memset(&slot, 0, sizeof(slot));
	slot.desc_set = keep_set;
}

/* ---------- Lifecycle */

bool vk_renderer_init(void)
{
	if (g_vk_state.initialized) return true;
	memset(&g_vk_state.textures, 0, sizeof(g_vk_state.textures));
	port_config const *pcfg = port_get_config();
	uint32_t req_w = (pcfg && pcfg->window_width >= 320 && pcfg->window_width <= 7680) ? (uint32_t)pcfg->window_width : k_default_win_w;
	uint32_t req_h = (pcfg && pcfg->window_height >= 240 && pcfg->window_height <= 4320) ? (uint32_t)pcfg->window_height : k_default_win_h;
	bool req_fs = (pcfg && pcfg->fullscreen);
	g_vk_state.win_w = req_w;
	g_vk_state.win_h = req_h;
	g_vk_state.is_fullscreen = false;
	memset(&g_vk_state.windowed_placement, 0, sizeof(g_vk_state.windowed_placement));

	if (!vk_loader_init_global()) return false;
	enable_process_dpi_awareness();

	HINSTANCE hinst = GetModuleHandleA(NULL);
	WNDCLASSEXA wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = openh2_vk_wndproc;
	wc.hInstance = hinst;
	wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
	wc.lpszClassName = "OpenH2VulkanWindow";
	RegisterClassExA(&wc);

	DWORD win_style = req_fs ? WS_POPUP : WS_OVERLAPPEDWINDOW;
	int win_x = CW_USEDEFAULT, win_y = CW_USEDEFAULT;
	int win_outer_w = (int)req_w, win_outer_h = (int)req_h;
	if (req_fs)
	{
		MONITORINFO mi = { sizeof(mi) };
		HMONITOR hm = MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
		if (GetMonitorInfoA(hm, &mi))
		{
			win_x = mi.rcMonitor.left;
			win_y = mi.rcMonitor.top;
			win_outer_w = mi.rcMonitor.right - mi.rcMonitor.left;
			win_outer_h = mi.rcMonitor.bottom - mi.rcMonitor.top;
			g_vk_state.win_w = (uint32_t)win_outer_w;
			g_vk_state.win_h = (uint32_t)win_outer_h;
			g_vk_state.is_fullscreen = true;
			/* Seed restore placement so Alt+Enter from a borderless launch restores a centered window. */
			RECT wrc = { 0, 0, (LONG)req_w, (LONG)req_h };
			AdjustWindowRect(&wrc, WS_OVERLAPPEDWINDOW, FALSE);
			int rw = wrc.right - wrc.left, rh = wrc.bottom - wrc.top, rx = mi.rcWork.left, ry = mi.rcWork.top;
			vk_clamp_window_rect_to_work_area(
				mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom,
				&rw, &rh, &rx, &ry);
			g_vk_state.windowed_placement.length = sizeof(WINDOWPLACEMENT);
			g_vk_state.windowed_placement.showCmd = SW_SHOWNORMAL;
			g_vk_state.windowed_placement.rcNormalPosition = { rx, ry, rx + rw, ry + rh };
		}
	}
	else
	{
		RECT rc = { 0, 0, (LONG)req_w, (LONG)req_h };
		AdjustWindowRect(&rc, win_style, FALSE);
		win_outer_w = rc.right - rc.left;
		win_outer_h = rc.bottom - rc.top;
		MONITORINFO mi = { sizeof(mi) };
		HMONITOR hm = MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
		if (GetMonitorInfoA(hm, &mi))
		{
			vk_clamp_window_rect_to_work_area(
				mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom,
				&win_outer_w, &win_outer_h, &win_x, &win_y);
		}
	}

	char title[256];
	_snprintf_s(title, sizeof(title), _TRUNCATE, "FaberH2 v%s (Vulkan) | Initializing", OPENH2_VERSION_STRING);

	g_vk_state.hwnd = CreateWindowExA(0, wc.lpszClassName, title, win_style,
		win_x, win_y, win_outer_w, win_outer_h,
		NULL, NULL, hinst, NULL);
	if (!g_vk_state.hwnd)
	{
		port_log("vulkan: CreateWindowExA failed (err=%lu)", GetLastError());
		vk_loader_shutdown();
		return false;
	}

	RAWINPUTDEVICE rid = {};
	rid.usUsagePage = 0x01; /* HID generic desktop */
	rid.usUsage = 0x02;     /* mouse */
	rid.dwFlags = 0;
	rid.hwndTarget = g_vk_state.hwnd;
	RegisterRawInputDevices(&rid, 1, sizeof(rid));

	VkApplicationInfo app = {};
	app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	app.pApplicationName = "FaberH2";
	app.applicationVersion = VK_MAKE_VERSION(OPENH2_VERSION_MAJOR, OPENH2_VERSION_MINOR, OPENH2_VERSION_PATCH);
	app.pEngineName = "FaberH2-Blam";
	app.engineVersion = app.applicationVersion;
	app.apiVersion = VK_API_VERSION_1_1;

	char const *inst_exts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
	VkInstanceCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	ici.pApplicationInfo = &app;
	ici.enabledExtensionCount = 2;
	ici.ppEnabledExtensionNames = inst_exts;
	ici.enabledLayerCount = 0;

	if (g_vk.vkCreateInstance(&ici, NULL, &g_vk_state.instance) != VK_SUCCESS)
	{
		port_log("vulkan: vkCreateInstance failed");
		vk_renderer_shutdown();
		return false;
	}
	if (!vk_loader_load_instance(g_vk_state.instance))
	{
		vk_renderer_shutdown();
		return false;
	}

	VkWin32SurfaceCreateInfoKHR wsci = {};
	wsci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
	wsci.hinstance = hinst;
	wsci.hwnd = g_vk_state.hwnd;
	if (g_vk.vkCreateWin32SurfaceKHR(g_vk_state.instance, &wsci, NULL, &g_vk_state.surface) != VK_SUCCESS)
	{
		port_log("vulkan: vkCreateWin32SurfaceKHR failed");
		vk_renderer_shutdown();
		return false;
	}

	uint32_t gpu_count = 0;
	g_vk.vkEnumeratePhysicalDevices(g_vk_state.instance, &gpu_count, NULL);
	if (gpu_count == 0)
	{
		port_log("vulkan: no Vulkan-capable GPUs found");
		vk_renderer_shutdown();
		return false;
	}
	std::vector<VkPhysicalDevice> gpus(gpu_count);
	g_vk.vkEnumeratePhysicalDevices(g_vk_state.instance, &gpu_count, gpus.data());

	VkPhysicalDeviceProperties chosen_props = {};
	g_vk_state.graphics_family = UINT32_MAX;
	g_vk_state.present_family = UINT32_MAX;

	for (auto gpu : gpus)
	{
		VkPhysicalDeviceProperties props = {};
		g_vk.vkGetPhysicalDeviceProperties(gpu, &props);

		uint32_t qf_count = 0;
		g_vk.vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qf_count, NULL);
		std::vector<VkQueueFamilyProperties> qfs(qf_count);
		g_vk.vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qf_count, qfs.data());

		uint32_t gfx = UINT32_MAX, pres = UINT32_MAX;
		for (uint32_t i = 0; i < qf_count; i++)
		{
			if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) gfx = i;
			VkBool32 sup = VK_FALSE;
			g_vk.vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, g_vk_state.surface, &sup);
			if (sup) pres = i;
		}
		if (gfx != UINT32_MAX && pres != UINT32_MAX)
		{
			if (g_vk_state.physical_device == VK_NULL_HANDLE || props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
			{
				g_vk_state.physical_device = gpu;
				g_vk_state.graphics_family = gfx;
				g_vk_state.present_family = pres;
				chosen_props = props;
				if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) break;
			}
		}
	}

	if (g_vk_state.physical_device == VK_NULL_HANDLE)
	{
		port_log("vulkan: no suitable GPU with graphics+present queues");
		vk_renderer_shutdown();
		return false;
	}
	g_vk.vkGetPhysicalDeviceMemoryProperties(g_vk_state.physical_device, &g_vk_state.mem_props);
	VkDeviceSize ubo_align = chosen_props.limits.minUniformBufferOffsetAlignment;
	if (ubo_align < 16) ubo_align = 16;
	g_vk_state.world_ubo_stride = ((sizeof(vk_world_frame_ubo) + ubo_align - 1) / ubo_align) * ubo_align;
	if (g_vk_state.world_ubo_stride < 256) g_vk_state.world_ubo_stride = 256;
	g_vk_state.active_ui_3d_pass = -1;
	g_vk_state.active_world_view = -1;
	VkPhysicalDeviceFeatures avail_feats = {};
	g_vk.vkGetPhysicalDeviceFeatures(g_vk_state.physical_device, &avail_feats);
	VkPhysicalDeviceFeatures enable_feats = {};
	if (avail_feats.samplerAnisotropy)
	{
		enable_feats.samplerAnisotropy = VK_TRUE;
		g_vk_state.supports_anisotropy = true;
		g_vk_state.max_anisotropy = chosen_props.limits.maxSamplerAnisotropy;
		if (g_vk_state.max_anisotropy > 8.0f) g_vk_state.max_anisotropy = 8.0f;
	}
	bool want_bc = false;
	if (avail_feats.textureCompressionBC)
	{
		VkFormatProperties fp1 = {}, fp2 = {}, fp3 = {};
		g_vk.vkGetPhysicalDeviceFormatProperties(g_vk_state.physical_device, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, &fp1);
		g_vk.vkGetPhysicalDeviceFormatProperties(g_vk_state.physical_device, VK_FORMAT_BC2_UNORM_BLOCK, &fp2);
		g_vk.vkGetPhysicalDeviceFormatProperties(g_vk_state.physical_device, VK_FORMAT_BC3_UNORM_BLOCK, &fp3);
		VkFormatFeatureFlags req = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
		if ((fp1.optimalTilingFeatures & req) == req &&
			(fp2.optimalTilingFeatures & req) == req &&
			(fp3.optimalTilingFeatures & req) == req)
		{
			enable_feats.textureCompressionBC = VK_TRUE;
			want_bc = true;
		}
	}
	{
		VkFormatProperties fp_rgba = {};
		g_vk.vkGetPhysicalDeviceFormatProperties(g_vk_state.physical_device, VK_FORMAT_R8G8B8A8_UNORM, &fp_rgba);
		VkFormatFeatureFlags req_blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
		g_vk_state.blit_mips_supported = ((fp_rgba.optimalTilingFeatures & req_blit) == req_blit);
	}
	g_vk_state.bc_supported = want_bc;

	float prio = 1.0f;
	std::vector<VkDeviceQueueCreateInfo> qcis;
	VkDeviceQueueCreateInfo qci = {};
	qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	qci.queueFamilyIndex = g_vk_state.graphics_family;
	qci.queueCount = 1;
	qci.pQueuePriorities = &prio;
	qcis.push_back(qci);
	if (g_vk_state.present_family != g_vk_state.graphics_family)
	{
		qci.queueFamilyIndex = g_vk_state.present_family;
		qcis.push_back(qci);
	}

	char const *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	VkDeviceCreateInfo dci = {};
	dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dci.queueCreateInfoCount = (uint32_t)qcis.size();
	dci.pQueueCreateInfos = qcis.data();
	dci.enabledExtensionCount = 1;
	dci.ppEnabledExtensionNames = dev_exts;
	dci.pEnabledFeatures = &enable_feats;

	if (g_vk.vkCreateDevice(g_vk_state.physical_device, &dci, NULL, &g_vk_state.device) != VK_SUCCESS)
	{
		port_log("vulkan: vkCreateDevice failed");
		vk_renderer_shutdown();
		return false;
	}
	if (!vk_loader_load_device(g_vk_state.device))
	{
		vk_renderer_shutdown();
		return false;
	}

	g_vk.vkGetDeviceQueue(g_vk_state.device, g_vk_state.graphics_family, 0, &g_vk_state.graphics_queue);
	g_vk.vkGetDeviceQueue(g_vk_state.device, g_vk_state.present_family, 0, &g_vk_state.present_queue);

	if (!create_swapchain_and_framebuffers() || !create_ui_pipelines() || !create_world_pipelines() || !create_shadow_resources() || !create_postprocess_pipelines())
	{
		port_log("vulkan: failed creating swapchain or UI/World/Shadow/PostProcess pipelines");
		vk_renderer_shutdown();
		return false;
	}

	VkCommandPoolCreateInfo cpci = {};
	cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cpci.queueFamilyIndex = g_vk_state.graphics_family;
	if (g_vk.vkCreateCommandPool(g_vk_state.device, &cpci, NULL, &g_vk_state.cmd_pool) != VK_SUCCESS)
	{
		vk_renderer_shutdown();
		return false;
	}

	VkCommandBufferAllocateInfo cbai = {};
	cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cbai.commandPool = g_vk_state.cmd_pool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = k_max_frames_in_flight;
	g_vk.vkAllocateCommandBuffers(g_vk_state.device, &cbai, g_vk_state.cmd_bufs);

	VkCommandBufferAllocateInfo ucbai = {};
	ucbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	ucbai.commandPool = g_vk_state.cmd_pool;
	ucbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	ucbai.commandBufferCount = 1;
	g_vk.vkAllocateCommandBuffers(g_vk_state.device, &ucbai, &g_vk_state.upload_cmd);

	VkSemaphoreCreateInfo sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	VkFenceCreateInfo fci = {};
	fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	g_vk.vkCreateFence(g_vk_state.device, &fci, NULL, &g_vk_state.upload_fence);

	for (int i = 0; i < k_max_frames_in_flight; i++)
	{
		g_vk.vkCreateSemaphore(g_vk_state.device, &sci, NULL, &g_vk_state.img_available[i]);
		g_vk.vkCreateSemaphore(g_vk_state.device, &sci, NULL, &g_vk_state.render_finished[i]);
		g_vk.vkCreateFence(g_vk_state.device, &fci, NULL, &g_vk_state.in_flight[i]);

		VkDeviceSize vb_size = (VkDeviceSize)k_max_ui_vertices * sizeof(vk_ui_vertex);
		if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			&g_vk_state.vb[i], &g_vk_state.vb_mem[i]))
		{
			vk_renderer_shutdown();
			return false;
		}
		void *p = NULL;
		g_vk.vkMapMemory(g_vk_state.device, g_vk_state.vb_mem[i], 0, vb_size, 0, &p);
		g_vk_state.vb_mapped[i] = (vk_ui_vertex *)p;

		VkDeviceSize wvb_size = (VkDeviceSize)k_max_world_vertices * sizeof(vk_world_vertex);
		if (!create_buffer(wvb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			&g_vk_state.world_vb[i], &g_vk_state.world_vb_mem[i]))
		{
			vk_renderer_shutdown();
			return false;
		}
		p = NULL;
		g_vk.vkMapMemory(g_vk_state.device, g_vk_state.world_vb_mem[i], 0, wvb_size, 0, &p);
		g_vk_state.world_vb_mapped[i] = (vk_world_vertex *)p;

		VkDeviceSize wib_size = (VkDeviceSize)k_max_world_indices * sizeof(uint32_t);
		if (!create_buffer(wib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			&g_vk_state.world_ib[i], &g_vk_state.world_ib_mem[i]))
		{
			vk_renderer_shutdown();
			return false;
		}
		p = NULL;
		g_vk.vkMapMemory(g_vk_state.device, g_vk_state.world_ib_mem[i], 0, wib_size, 0, &p);
		g_vk_state.world_ib_mapped[i] = (uint32_t *)p;

		VkDeviceSize ubo_total = g_vk_state.world_ubo_stride * k_max_world_ubos;
		if (!create_buffer(ubo_total, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			&g_vk_state.world_ubo[i], &g_vk_state.world_ubo_mem[i]))
		{
			vk_renderer_shutdown();
			return false;
		}
		p = NULL;
		g_vk.vkMapMemory(g_vk_state.device, g_vk_state.world_ubo_mem[i], 0, ubo_total, 0, &p);
		g_vk_state.world_ubo_mapped[i] = (uint8_t *)p;

		VkDescriptorSetLayout layouts[k_max_world_ubos];
		for (int s = 0; s < k_max_world_ubos; s++) layouts[s] = g_vk_state.world_frame_desc_layout;
		VkDescriptorSetAllocateInfo udsai = {};
		udsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		udsai.descriptorPool = g_vk_state.world_frame_desc_pool;
		udsai.descriptorSetCount = k_max_world_ubos;
		udsai.pSetLayouts = layouts;
		if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &udsai, g_vk_state.world_frame_desc_sets[i]) != VK_SUCCESS)
		{
			vk_renderer_shutdown();
			return false;
		}
		VkDescriptorBufferInfo dbis[k_max_world_ubos] = {};
		VkDescriptorImageInfo shadow_dii = {};
		shadow_dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		shadow_dii.imageView = g_vk_state.shadow_view;
		shadow_dii.sampler = g_vk_state.shadow_sampler;
		VkWriteDescriptorSet uwds[k_max_world_ubos * 2] = {};
		for (int s = 0; s < k_max_world_ubos; s++)
		{
			dbis[s].buffer = g_vk_state.world_ubo[i];
			dbis[s].offset = (VkDeviceSize)s * g_vk_state.world_ubo_stride;
			dbis[s].range = sizeof(vk_world_frame_ubo);
			uwds[s * 2 + 0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			uwds[s * 2 + 0].dstSet = g_vk_state.world_frame_desc_sets[i][s];
			uwds[s * 2 + 0].dstBinding = 0;
			uwds[s * 2 + 0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			uwds[s * 2 + 0].descriptorCount = 1;
			uwds[s * 2 + 0].pBufferInfo = &dbis[s];

			uwds[s * 2 + 1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			uwds[s * 2 + 1].dstSet = g_vk_state.world_frame_desc_sets[i][s];
			uwds[s * 2 + 1].dstBinding = 1;
			uwds[s * 2 + 1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			uwds[s * 2 + 1].descriptorCount = 1;
			uwds[s * 2 + 1].pImageInfo = &shadow_dii;
		}
		g_vk.vkUpdateDescriptorSets(g_vk_state.device, k_max_world_ubos * 2, uwds, 0, NULL);
	}
	update_world_frame_refract_descs();

	/* Transition shadow map and scene refraction copy from UNDEFINED -> SHADER_READ_ONLY_OPTIMAL before first sample */
	{
		VkCommandBuffer scmd = begin_one_shot();
		transition_image_layout_subresource(scmd, g_vk_state.shadow_image,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_DEPTH_BIT);
		transition_image_layout_subresource(scmd, g_vk_state.scene_refract_image,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_COLOR_BIT);
		end_one_shot(scmd);
	}

	g_vk_state.clear_color[0] = 0.02f;
	g_vk_state.clear_color[1] = 0.03f;
	g_vk_state.clear_color[2] = 0.06f;

	g_vk_state.initialized = true;

	/* Built-in fallback textures: 0=white, 1=flat normal, 2=black, 3=default 1x1 cubemap */
	uint8_t const white[4] = { 255, 255, 255, 255 };
	uint8_t const flat_nrm[4] = { 128, 128, 255, 255 };
	uint8_t const black[4] = { 0, 0, 0, 255 };
	uint8_t const cube_px[4] = { 110, 120, 135, 255 };
	uint8_t const cube_nx[4] = { 90, 96, 110, 255 };
	uint8_t const cube_py[4] = { 100, 108, 122, 255 };
	uint8_t const cube_ny[4] = { 80, 86, 98, 255 };
	uint8_t const cube_pz[4] = { 165, 180, 200, 255 };
	uint8_t const cube_nz[4] = { 52, 54, 60, 255 };
	uint8_t const *const cube_faces[6] = { cube_px, cube_nx, cube_py, cube_ny, cube_pz, cube_nz };
	upload_texture_slot(VK_TEX_WHITE, 1, 1, white, true, false);
	upload_texture_slot(VK_TEX_FLAT_NORMAL, 1, 1, flat_nrm, true, false);
	upload_texture_slot(VK_TEX_BLACK, 1, 1, black, true, false);
	upload_cubemap_slot(VK_TEX_CUBE_DEFAULT, 1, cube_faces);
	vk_renderer_flush_uploads();
	g_vk_state.total_textures_uploaded = 0;

	port_config const *init_cfg = port_get_config();
	bool const no_activate = (init_cfg && init_cfg->screenshot_path && init_cfg->screenshot_path[0]);
	ShowWindow(g_vk_state.hwnd, no_activate ? SW_SHOWNOACTIVATE : SW_SHOW);
	UpdateWindow(g_vk_state.hwnd);
	port_input_on_focus(GetForegroundWindow() == g_vk_state.hwnd);

	port_log("vulkan: initialized %ux%u on '%s' (API %u.%u.%u, transfer_src=%d, bc=%d, blit_mips=%d)",
		g_vk_state.swapchain_extent.width,
		g_vk_state.swapchain_extent.height,
		chosen_props.deviceName,
		VK_VERSION_MAJOR(chosen_props.apiVersion),
		VK_VERSION_MINOR(chosen_props.apiVersion),
		VK_VERSION_PATCH(chosen_props.apiVersion),
		(int)g_vk_state.swapchain_supports_transfer_src,
		(int)g_vk_state.bc_supported,
		(int)g_vk_state.blit_mips_supported);
	return true;
}

bool vk_renderer_is_initialized(void)
{
	return g_vk_state.initialized;
}

void vk_renderer_begin_frame(void)
{
	g_vk_state.in_frame = true;
	g_vk_state.queued_quads.clear();
	g_vk_state.queued_ui_3d_passes.clear();
	g_vk_state.queued_ui_cmds.clear();
	g_vk_state.active_ui_3d_pass = -1;
	g_vk_state.queued_world_verts.clear();
	g_vk_state.queued_world_indices.clear();
	g_vk_state.queued_world_views.clear();
	g_vk_state.active_world_view = -1;
	g_vk_state.cur_world_draws = 0;
	g_vk_state.cur_world_tris = 0;
	g_vk_state.cur_sky_draws = 0;
	g_vk_state.overflow_warned_this_frame = false;
	g_vk_state.ui_pillarbox = false;
	memset(&g_vk_state.cur_postprocess, 0, sizeof(g_vk_state.cur_postprocess));
}

void vk_renderer_set_clear_color(float r, float g, float b)
{
	g_vk_state.clear_color[0] = r;
	g_vk_state.clear_color[1] = g;
	g_vk_state.clear_color[2] = b;
}

void vk_renderer_set_postprocess(vk_postprocess_params const *params)
{
	if (params)
	{
		g_vk_state.cur_postprocess = *params;
	}
	else
	{
		memset(&g_vk_state.cur_postprocess, 0, sizeof(g_vk_state.cur_postprocess));
	}
}

void vk_renderer_set_ui_pillarbox(bool enabled)
{
	g_vk_state.ui_pillarbox = enabled;
}

void vk_renderer_submit_2d_quad(vk_ui_quad_cmd const *cmd)
{
	if (!cmd) return;
	uint32_t idx = (uint32_t)g_vk_state.queued_quads.size();
	g_vk_state.queued_quads.push_back(*cmd);
	g_vk_state.queued_ui_cmds.push_back({ false, idx });
}

void vk_renderer_begin_world_view(
	vk_world_draw_params const *cam_params,
	float const vp_norm[4],
	float const clear_rgb[3],
	vk_dyn_light const *dyn_lights,
	uint32_t dyn_light_count)
{
	g_vk_state.active_world_view = -1;
	if (!g_vk_state.initialized || !cam_params) return;
	if (g_vk_state.queued_world_views.size() >= 4) return;

	vk_ui_3d_pass pass = {};
	memcpy(pass.ubo.view_proj, cam_params->view_proj, sizeof(pass.ubo.view_proj));
	memcpy(pass.ubo.camera_pos, cam_params->camera_pos, sizeof(pass.ubo.camera_pos));
	pass.ubo.fog_start = cam_params->fog_start;
	memcpy(pass.ubo.fog_color, cam_params->fog_color, sizeof(pass.ubo.fog_color));
	pass.ubo.fog_density = cam_params->fog_density;
	memcpy(pass.ubo.sun_dir, cam_params->light_dir, sizeof(pass.ubo.sun_dir));
	pass.ubo.pad0 = cam_params->render_time;
	memcpy(pass.ubo.fog_plane, cam_params->fog_plane, sizeof(pass.ubo.fog_plane));
	memcpy(pass.ubo.planar_fog_color, cam_params->planar_fog_color, sizeof(pass.ubo.planar_fog_color));
	memcpy(pass.ubo.planar_fog_params, cam_params->planar_fog_params, sizeof(pass.ubo.planar_fog_params));
	memcpy(pass.ubo.sky_fog_color, cam_params->sky_fog_color, sizeof(pass.ubo.sky_fog_color));
	memcpy(pass.ubo.camera_forward_planar_min, cam_params->camera_forward_planar_min, sizeof(pass.ubo.camera_forward_planar_min));
	memcpy(pass.ubo.secondary_fog_params, cam_params->secondary_fog_params, sizeof(pass.ubo.secondary_fog_params));
	memcpy(pass.ubo.secondary_fog_color, cam_params->secondary_fog_color, sizeof(pass.ubo.secondary_fog_color));

	if (dyn_lights && dyn_light_count > 0)
	{
		uint32_t n = dyn_light_count < k_max_vk_dyn_lights ? dyn_light_count : k_max_vk_dyn_lights;
		memcpy(pass.ubo.dyn_lights, dyn_lights, (size_t)n * sizeof(vk_dyn_light));
		pass.ubo.light_counts[0] = (float)n;
	}

	if (vp_norm && (vp_norm[2] > vp_norm[0]) && (vp_norm[3] > vp_norm[1]))
	{
		memcpy(pass.vp_norm, vp_norm, sizeof(pass.vp_norm));
	}
	else
	{
		pass.vp_norm[0] = 0.0f; pass.vp_norm[1] = 0.0f;
		pass.vp_norm[2] = 1.0f; pass.vp_norm[3] = 1.0f;
	}
	if (clear_rgb)
	{
		pass.clear_rgb[0] = clear_rgb[0];
		pass.clear_rgb[1] = clear_rgb[1];
		pass.clear_rgb[2] = clear_rgb[2];
	}
	else
	{
		memcpy(pass.clear_rgb, g_vk_state.clear_color, sizeof(pass.clear_rgb));
	}

	uint32_t idx = (uint32_t)g_vk_state.queued_world_views.size();
	g_vk_state.queued_world_views.push_back(pass);
	g_vk_state.active_world_view = (int)idx;
}

int32_t vk_renderer_add_world_obj_light(vk_obj_light const *ol)
{
	if (!ol || !g_vk_state.initialized) return -1;
	vk_ui_3d_pass *pass = NULL;
	if (g_vk_state.active_ui_3d_pass >= 0 && g_vk_state.active_ui_3d_pass < (int)g_vk_state.queued_ui_3d_passes.size())
	{
		pass = &g_vk_state.queued_ui_3d_passes[g_vk_state.active_ui_3d_pass];
	}
	else if (g_vk_state.active_world_view >= 0 && g_vk_state.active_world_view < (int)g_vk_state.queued_world_views.size())
	{
		pass = &g_vk_state.queued_world_views[g_vk_state.active_world_view];
	}
	if (!pass) return -1;

	uint32_t count = (uint32_t)(pass->ubo.light_counts[1] + 0.5f);
	for (uint32_t i = 0; i < count; i++)
	{
		if (memcmp(&pass->ubo.obj_lights[i], ol, sizeof(vk_obj_light)) == 0)
		{
			return (int32_t)i;
		}
	}
	if (count >= k_max_vk_obj_lights) return -1;
	pass->ubo.obj_lights[count] = *ol;
	pass->ubo.light_counts[1] = (float)(count + 1);
	return (int32_t)count;
}

void vk_renderer_set_world_shadow(float const light_view_proj[16], float darkening, float bias)
{
	if (!g_vk_state.initialized || !light_view_proj) return;
	if (g_vk_state.active_world_view < 0 || g_vk_state.active_world_view >= (int)g_vk_state.queued_world_views.size()) return;
	vk_ui_3d_pass &pass = g_vk_state.queued_world_views[g_vk_state.active_world_view];
	memcpy(pass.ubo.light_view_proj, light_view_proj, sizeof(pass.ubo.light_view_proj));
	pass.ubo.shadow_params[0] = (darkening > 0.001f) ? 1.0f : 0.0f;
	pass.ubo.shadow_params[1] = 1.0f / (float)k_shadow_map_size;
	pass.ubo.shadow_params[2] = darkening;
	pass.ubo.shadow_params[3] = bias;
}

void vk_renderer_end_world_view(void)
{
	g_vk_state.active_world_view = -1;
}

int32_t vk_renderer_upload_3d_vertices(vk_world_vertex const *verts, uint32_t vert_count)
{
	if (!g_vk_state.initialized || !verts || vert_count == 0) return -1;
	size_t base_v = g_vk_state.queued_world_verts.size();
	if (base_v + vert_count > k_max_world_vertices)
	{
		g_vk_state.dropped_world_draws++;
		if (!g_vk_state.overflow_warned_this_frame)
		{
			g_vk_state.overflow_warned_this_frame = true;
			port_log("vulkan: WARNING world vertex budget hit (%u + %u > %u)", (unsigned)base_v, vert_count, (unsigned)k_max_world_vertices);
		}
		return -1;
	}
	g_vk_state.queued_world_verts.insert(g_vk_state.queued_world_verts.end(), verts, verts + vert_count);
	uint32_t nv = (uint32_t)(base_v + vert_count);
	if (nv > g_vk_state.peak_world_verts) g_vk_state.peak_world_verts = nv;
	return (int32_t)base_v;
}

void vk_renderer_submit_3d_indexed_part(vk_world_draw_params const *params, int32_t base_vertex, uint32_t vert_count, uint32_t const *indices, uint32_t index_count)
{
	if (!params || base_vertex < 0 || !indices || vert_count == 0 || index_count < 3) return;
	if (!g_vk_state.initialized) return;

	if (g_vk_state.active_world_view < 0 || g_vk_state.active_world_view >= (int)g_vk_state.queued_world_views.size())
	{
		vk_renderer_begin_world_view(params, NULL, g_vk_state.clear_color, NULL, 0);
		if (g_vk_state.active_world_view < 0) return;
	}

	size_t base_i = g_vk_state.queued_world_indices.size();
	if (base_i + index_count > k_max_world_indices)
	{
		g_vk_state.dropped_world_draws++;
		if (!g_vk_state.overflow_warned_this_frame)
		{
			g_vk_state.overflow_warned_this_frame = true;
			port_log("vulkan: WARNING world index budget hit (%u + %u > %u)", (unsigned)base_i, index_count, (unsigned)k_max_world_indices);
		}
		return;
	}

	g_vk_state.queued_world_indices.insert(g_vk_state.queued_world_indices.end(), indices, indices + index_count);
	uint32_t ni = (uint32_t)(base_i + index_count);
	if (ni > g_vk_state.peak_world_indices) g_vk_state.peak_world_indices = ni;

	g_vk_state.cur_world_draws++;
	g_vk_state.cur_world_tris += (long)(index_count / 3);
	if (params->pipeline_mode == VK_WORLD_SKY || params->pipeline_mode == VK_WORLD_SKY_PREMULT ||
		params->pipeline_mode == VK_WORLD_SKY_OPAQUE || params->pipeline_mode == VK_WORLD_SKY_ADD)
		g_vk_state.cur_sky_draws++;

	vk_world_draw_cmd dc;
	dc.params = *params;
	dc.first_index = (uint32_t)base_i;
	dc.index_count = index_count;
	dc.vertex_offset = base_vertex;
	g_vk_state.queued_world_views[g_vk_state.active_world_view].draws.push_back(dc);
}

void vk_renderer_submit_3d_mesh(vk_world_draw_params const *params, vk_world_vertex const *verts, uint32_t vert_count, uint32_t const *indices, uint32_t index_count)
{
	if (!params || !verts || !indices || vert_count == 0 || index_count < 3) return;
	if (!g_vk_state.initialized) return;
	int32_t base_v = vk_renderer_upload_3d_vertices(verts, vert_count);
	if (base_v < 0) return;
	vk_renderer_submit_3d_indexed_part(params, base_v, vert_count, indices, index_count);
}

void vk_renderer_begin_ui_3d_pass(vk_world_draw_params const *cam_params, float const vp_norm[4])
{
	g_vk_state.active_ui_3d_pass = -1;
	if (!g_vk_state.initialized || !cam_params || !vp_norm) return;
	if (g_vk_state.queued_ui_3d_passes.size() >= (size_t)(k_max_world_ubos - 4)) return;

	vk_ui_3d_pass pass = {};
	memcpy(pass.ubo.view_proj, cam_params->view_proj, sizeof(pass.ubo.view_proj));
	memcpy(pass.ubo.camera_pos, cam_params->camera_pos, sizeof(pass.ubo.camera_pos));
	pass.ubo.fog_start = cam_params->fog_start;
	memcpy(pass.ubo.fog_color, cam_params->fog_color, sizeof(pass.ubo.fog_color));
	pass.ubo.fog_density = 0.0f;
	memcpy(pass.ubo.sun_dir, cam_params->light_dir, sizeof(pass.ubo.sun_dir));
	pass.ubo.pad0 = cam_params->render_time;
	memcpy(pass.vp_norm, vp_norm, sizeof(pass.vp_norm));

	uint32_t idx = (uint32_t)g_vk_state.queued_ui_3d_passes.size();
	g_vk_state.queued_ui_3d_passes.push_back(pass);
	g_vk_state.active_ui_3d_pass = (int)idx;
}

void vk_renderer_submit_ui_3d_indexed_part(vk_world_draw_params const *params, int32_t base_vertex, uint32_t vert_count, uint32_t const *indices, uint32_t index_count)
{
	if (g_vk_state.active_ui_3d_pass < 0 || !g_vk_state.initialized) return;
	if (!params || base_vertex < 0 || !indices || vert_count == 0 || index_count < 3) return;

	size_t base_i = g_vk_state.queued_world_indices.size();
	if (base_i + index_count > k_max_world_indices)
	{
		g_vk_state.dropped_world_draws++;
		return;
	}

	g_vk_state.queued_world_indices.insert(g_vk_state.queued_world_indices.end(), indices, indices + index_count);
	uint32_t ni = (uint32_t)(base_i + index_count);
	if (ni > g_vk_state.peak_world_indices) g_vk_state.peak_world_indices = ni;

	vk_world_draw_cmd dc;
	dc.params = *params;
	dc.first_index = (uint32_t)base_i;
	dc.index_count = index_count;
	dc.vertex_offset = base_vertex;
	g_vk_state.queued_ui_3d_passes[g_vk_state.active_ui_3d_pass].draws.push_back(dc);
}

void vk_renderer_submit_ui_3d_mesh(vk_world_draw_params const *params, vk_world_vertex const *verts, uint32_t vert_count, uint32_t const *indices, uint32_t index_count)
{
	if (g_vk_state.active_ui_3d_pass < 0 || !g_vk_state.initialized) return;
	int32_t base_v = vk_renderer_upload_3d_vertices(verts, vert_count);
	if (base_v < 0) return;
	vk_renderer_submit_ui_3d_indexed_part(params, base_v, vert_count, indices, index_count);
}

void vk_renderer_end_ui_3d_pass(void)
{
	if (g_vk_state.active_ui_3d_pass < 0) return;
	int idx = g_vk_state.active_ui_3d_pass;
	g_vk_state.active_ui_3d_pass = -1;
	if (!g_vk_state.queued_ui_3d_passes[idx].draws.empty())
	{
		g_vk_state.queued_ui_cmds.push_back({ true, (uint32_t)idx });
	}
}

void vk_renderer_get_stats(long *out_ui_quads, long *out_text_quads, long *out_textures_uploaded)
{
	if (out_ui_quads) *out_ui_quads = g_vk_state.last_ui_quads;
	if (out_text_quads) *out_text_quads = g_vk_state.last_text_quads;
	if (out_textures_uploaded) *out_textures_uploaded = g_vk_state.total_textures_uploaded;
}

void vk_renderer_get_3d_stats(long *out_world_draws, long *out_world_tris, long *out_sky_draws)
{
	if (out_world_draws) *out_world_draws = g_vk_state.last_world_draws;
	if (out_world_tris) *out_world_tris = g_vk_state.last_world_tris;
	if (out_sky_draws) *out_sky_draws = g_vk_state.last_sky_draws;
}

static void emit_loading_screen_overlay_quads(float fw, float fh, float progress, float elapsed_s, float alpha_scale, char const *map_name, char const *stage, bool force_reset = false);
static bool ensure_loading_accum_resources(void);
static void record_loading_compose_pass(VkCommandBuffer cmd, uint32_t fi, int cur_idx, int bg, int sp0, int sp1, int sweep, float const pc_data[24]);

void vk_renderer_get_window_size(uint32_t *out_w, uint32_t *out_h)
{
	uint32_t w = g_vk_state.swapchain_extent.width ? g_vk_state.swapchain_extent.width : (g_vk_state.win_w ? g_vk_state.win_w : k_default_win_w);
	uint32_t h = g_vk_state.swapchain_extent.height ? g_vk_state.swapchain_extent.height : (g_vk_state.win_h ? g_vk_state.win_h : k_default_win_h);
	if (out_w) *out_w = w;
	if (out_h) *out_h = h;
}

static void record_world_draw_pass(VkCommandBuffer cmd, uint32_t frame_idx, uint32_t ubo_slot, std::vector<vk_world_draw_cmd> const &draws, int pass_kind, bool first_person, int &cur_pipe)
{
	VkDescriptorSet frame_ds = g_vk_state.world_frame_desc_sets[frame_idx][ubo_slot];
	for (size_t i = 0; i < draws.size(); i++)
	{
		vk_world_draw_cmd const &dc = draws[i];
		if (dc.params.is_first_person != first_person) continue;
		int pm = dc.params.pipeline_mode;
		bool is_holo_base = (dc.params.extra_flags & VK_WEXTRA_HOLOGRAM_BASE) != 0u;
		bool is_holo_ov   = (dc.params.extra_flags & VK_WEXTRA_HOLOGRAM_OVERLAY) != 0u;
		bool is_holo_any  = is_holo_base || is_holo_ov;
		bool match = false;
		if (pass_kind == 0) match = (pm == VK_WORLD_SKY_OPAQUE);
		else if (pass_kind == 3) match = (pm == VK_WORLD_SKY || pm == VK_WORLD_SKY_PREMULT);
		else if (pass_kind == 4) match = (pm == VK_WORLD_SKY_ADD);
		else if (pass_kind == 1) match = !is_holo_any && (pm == VK_WORLD_OPAQUE || pm == VK_WORLD_OPAQUE_TWOSIDED || pm == VK_WORLD_ALPHA_TEST);
		else if (pass_kind == 6) match = !is_holo_any && (pm == VK_WORLD_Z_PREPASS || pm == VK_WORLD_Z_PREPASS_TWOSIDED);
		else if (pass_kind == 2) match = !is_holo_any && (pm == VK_WORLD_TRANSPARENT_ALPHA || pm == VK_WORLD_TRANSPARENT_ALPHA_TWOSIDED ||
			pm == VK_WORLD_TRANSPARENT_PREMULT || pm == VK_WORLD_TRANSPARENT_PREMULT_TWOSIDED ||
			pm == VK_WORLD_TRANSPARENT_ADD || pm == VK_WORLD_TRANSPARENT_ADD_TWOSIDED || pm == VK_WORLD_TRANSPARENT_MUL ||
			pm == VK_WORLD_DECAL_ALPHA || pm == VK_WORLD_DECAL_ADD || pm == VK_WORLD_DECAL_MUL ||
			pm == VK_WORLD_DECAL_DOUBLE_MUL || pm == VK_WORLD_DECAL_MAX);
		else if (pass_kind == 7) match = !is_holo_any && (pm == VK_WORLD_BLOOM_ALPHA || pm == VK_WORLD_BLOOM_ALPHA_TWOSIDED);
		else if (pass_kind == 5) match = (pm == VK_WORLD_FLARE_ADD);
		else if (pass_kind == 8) match = is_holo_base && (pm == VK_WORLD_OPAQUE || pm == VK_WORLD_OPAQUE_TWOSIDED || pm == VK_WORLD_ALPHA_TEST);
		else if (pass_kind == 9) match = is_holo_base && !(pm == VK_WORLD_OPAQUE || pm == VK_WORLD_OPAQUE_TWOSIDED || pm == VK_WORLD_ALPHA_TEST);
		else if (pass_kind == 10) match = is_holo_ov;
		if (!match) continue;

		if (pm < 0 || pm >= VK_WORLD_PIPELINE_COUNT) pm = VK_WORLD_OPAQUE;
		if (pm != cur_pipe)
		{
			g_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.world_pipelines[pm]);
			cur_pipe = pm;
		}

		auto valid_tex = [](int h, int fallback) -> int
		{
			return (h >= VK_TEX_USER_FIRST && h < k_max_vk_textures && g_vk_state.textures[h].in_use && !g_vk_state.textures[h].is_cube) ? h : fallback;
		};
		auto valid_cube_tex = [](int h, int fallback) -> int
		{
			return (h >= VK_TEX_USER_FIRST && h < k_max_vk_textures && g_vk_state.textures[h].in_use && g_vk_state.textures[h].is_cube) ? h : fallback;
		};
		int handles[7] = {
			valid_tex(dc.params.tex_diffuse, VK_TEX_WHITE),
			valid_tex(dc.params.tex_lightmap, VK_TEX_WHITE),
			valid_tex(dc.params.tex_bump, VK_TEX_FLAT_NORMAL),
			valid_tex(dc.params.tex_detail0, VK_TEX_WHITE),
			valid_tex(dc.params.tex_detail1, VK_TEX_WHITE),
			valid_tex(dc.params.tex_illum, VK_TEX_BLACK),
			valid_cube_tex(dc.params.tex_envmap, VK_TEX_CUBE_DEFAULT)
		};
		VkDescriptorSet mat_ds = get_or_create_world_mat_set(handles, dc.params.sampler_addr_packed);
		if (mat_ds == VK_NULL_HANDLE) continue;
		VkDescriptorSet sets[2] = { frame_ds, mat_ds };
		g_vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.world_pipeline_layout, 0, 2, sets, 0, NULL);

		vk_world_push_constants pc = {};
		memcpy(pc.tint, dc.params.tint, sizeof(pc.tint));
		memcpy(pc.detail_scales, dc.params.detail_scales, sizeof(pc.detail_scales));
		memcpy(pc.bump_illum_scales, dc.params.bump_illum_scales, sizeof(pc.bump_illum_scales));
		memcpy(pc.base_uv_scale, dc.params.base_uv_scale, sizeof(pc.base_uv_scale));
		memcpy(pc.spec_color_str, dc.params.spec_color_str, sizeof(pc.spec_color_str));
		memcpy(pc.emissive_color, dc.params.emissive_color, sizeof(pc.emissive_color));
		pc.flags = dc.params.flags;
		pc.change_color0 = dc.params.change_colors_packed[0];
		pc.change_color1 = dc.params.change_colors_packed[1];
		pc.change_color2 = dc.params.change_colors_packed[2];
		pc.obj_light_index = dc.params.obj_light_index;
		pc.env_tint_para = dc.params.env_tint_para;
		pc.env_fresnel_packed = dc.params.env_fresnel_packed;
		pc.extra_flags = dc.params.extra_flags;
		if (handles[0] >= VK_TEX_USER_FIRST) pc.flags |= VK_WFLAG_HAS_DIFFUSE; else pc.flags &= ~VK_WFLAG_HAS_DIFFUSE;
		if (handles[1] >= VK_TEX_USER_FIRST) pc.flags |= VK_WFLAG_HAS_LIGHTMAP_2D; else pc.flags &= ~VK_WFLAG_HAS_LIGHTMAP_2D;
		if (handles[2] >= VK_TEX_USER_FIRST) pc.flags |= VK_WFLAG_HAS_BUMP; else pc.flags &= ~VK_WFLAG_HAS_BUMP;
		if (handles[3] >= VK_TEX_USER_FIRST) pc.flags |= VK_WFLAG_HAS_DETAIL0; else pc.flags &= ~VK_WFLAG_HAS_DETAIL0;
		if (handles[4] < VK_TEX_USER_FIRST) pc.flags &= ~(VK_WFLAG_HAS_DETAIL_BLEND | VK_WFLAG_HAS_CHANGE_COLOR);
		if (handles[5] >= VK_TEX_USER_FIRST) pc.flags |= VK_WFLAG_HAS_ILLUM; else pc.flags &= ~VK_WFLAG_HAS_ILLUM;
		if (handles[6] >= VK_TEX_USER_FIRST) pc.flags |= VK_WFLAG_HAS_CUBE_MAP; else pc.flags &= ~VK_WFLAG_HAS_CUBE_MAP;

		g_vk.vkCmdPushConstants(cmd, g_vk_state.world_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
		g_vk.vkCmdDrawIndexed(cmd, dc.index_count, 1, dc.first_index, dc.vertex_offset, 0);
	}
}

void vk_renderer_present(char const *map_name, long frame_number, char const *screenshot_path)
{
	if (g_vk_state.initialized)
	{
		oh2_mp_and_map_render_overlays((float)g_vk_state.swapchain_extent.width, (float)g_vk_state.swapchain_extent.height);
		oh2_browser_render_overlay((float)g_vk_state.swapchain_extent.width, (float)g_vk_state.swapchain_extent.height);
		oh2_options_render_overlay((float)g_vk_state.swapchain_extent.width, (float)g_vk_state.swapchain_extent.height);
	}

	long ui_q = 0, txt_q = 0;
	for (auto const &q : g_vk_state.queued_quads)
	{
		if (q.is_text) txt_q++;
		else ui_q++;
	}
	g_vk_state.last_ui_quads = ui_q;
	g_vk_state.last_text_quads = txt_q;
	g_vk_state.last_world_draws = g_vk_state.cur_world_draws;
	g_vk_state.last_world_tris = g_vk_state.cur_world_tris;
	g_vk_state.last_sky_draws = g_vk_state.cur_sky_draws;

	auto clear_queues = [&]()
	{
		g_vk_state.queued_quads.clear();
		g_vk_state.queued_ui_3d_passes.clear();
		g_vk_state.queued_ui_cmds.clear();
		g_vk_state.active_ui_3d_pass = -1;
		g_vk_state.queued_world_verts.clear();
		g_vk_state.queued_world_indices.clear();
		g_vk_state.queued_world_views.clear();
		g_vk_state.active_world_view = -1;
	};

	if (!g_vk_state.initialized || !g_vk_state.hwnd || !IsWindow(g_vk_state.hwnd) ||
		g_vk_state.window_minimized || IsIconic(g_vk_state.hwnd) || port_is_exit_requested())
	{
		if (screenshot_path && screenshot_path[0])
		{
			port_log("vulkan: screenshot aborted at guard (init=%d hwnd=%d min=%d iconic=%d exit=%d)",
				(int)g_vk_state.initialized, (int)(g_vk_state.hwnd && IsWindow(g_vk_state.hwnd)),
				(int)g_vk_state.window_minimized, (int)(g_vk_state.hwnd && IsIconic(g_vk_state.hwnd)),
				(int)port_is_exit_requested());
		}
		clear_queues();
		g_vk_state.in_frame = false;
		return;
	}

	/* During map transitions, replace empty pregame frames with Halo 2's animated loading screen. */
	if (frame_number > 0 && g_vk_state.loading_active &&
		g_vk_state.queued_world_views.empty() &&
		g_vk_state.queued_quads.empty() &&
		g_vk_state.queued_ui_3d_passes.empty() &&
		(!screenshot_path || !screenshot_path[0]))
	{
		g_vk_state.in_frame = false;
		vk_renderer_present_loading_screen(map_name, 0.94f, "STARTING LEVEL...");
		return;
	}

	if (g_vk_state.framebuffer_resized || g_vk_state.swapchain == VK_NULL_HANDLE)
	{
		g_vk_state.framebuffer_resized = false;
		g_vk.vkDeviceWaitIdle(g_vk_state.device);
		destroy_swapchain();
		if (!create_swapchain_and_framebuffers())
		{
			g_vk_state.framebuffer_resized = true;
			clear_queues();
			g_vk_state.in_frame = false;
			return;
		}
	}

	uint32_t fi = g_vk_state.frame_idx;
	g_vk.vkWaitForFences(g_vk_state.device, 1, &g_vk_state.in_flight[fi], VK_TRUE, UINT64_MAX);
	g_vk_state.frame_serial++;
	flush_deferred_destroys(false);

	/* Flush any batched texture uploads before recording/submitting graphics work */
	vk_renderer_flush_uploads();

	/* Keep the animated Halo 2 loading screen visible across first-frame upload warm-up,
	 * smoothly completing the Xbox sweep before crossfading into the live scene. */
	char const *loading_shot_env = getenv("OH2_CAPTURE_LOADING_SHOT");
	static bool s_captured_loading_shot = false;
	bool do_loading_shot = (loading_shot_env && loading_shot_env[0] && !s_captured_loading_shot &&
		frame_number == 12 && g_vk_state.loading_tex[0] >= VK_TEX_USER_FIRST);
	if (do_loading_shot)
	{
		s_captured_loading_shot = true;
		clear_queues();
		g_vk_state.clear_color[0] = 0.0f;
		g_vk_state.clear_color[1] = 0.0f;
		g_vk_state.clear_color[2] = 0.0f;
	}

	if (!do_loading_shot && frame_number > 0 && g_vk_state.loading_active)
	{
		port_config const *pcfg_ld = port_get_config();
		bool auto_run = (pcfg_ld && (pcfg_ld->headless || pcfg_ld->max_frames > 0 || (pcfg_ld->screenshot_path && pcfg_ld->screenshot_path[0])));
		if (auto_run)
		{
			if (!g_vk_state.queued_world_views.empty() || g_vk_state.loading_ready_to_finish)
			{
				g_vk_state.loading_active = false;
				g_vk_state.loading_ready_to_finish = false;
				g_vk_state.loading_fade_alpha = 0.0f;
			}
		}
		else
		{
			DWORD now_ld = GetTickCount();
			if (g_vk_state.loading_start_ms == 0) g_vk_state.loading_start_ms = now_ld;
			DWORD elapsed_ms = now_ld - g_vk_state.loading_start_ms;
			DWORD dt_ms = (g_vk_state.loading_last_tick_ms != 0 && now_ld >= g_vk_state.loading_last_tick_ms)
				? (now_ld - g_vk_state.loading_last_tick_ms) : 16;
			float dt_s = (float)dt_ms * 0.001f;
			if (dt_s < 0.004f) dt_s = 0.004f;
			if (dt_s > 0.10f) dt_s = 0.10f;

			float target_p = g_vk_state.loading_ready_to_finish ? 1.0f : g_vk_state.loading_last_progress;
			if (g_vk_state.loading_ready_to_finish)
			{
				DWORD ready_elapsed = now_ld - g_vk_state.loading_ready_ms;
				DWORD finish_dur = (elapsed_ms >= 1300) ? 650 : (1300 - elapsed_ms);
				if (finish_dur < 650) finish_dur = 650;
				float ramp = (float)ready_elapsed / (float)finish_dur;
				if (ramp > 1.0f) ramp = 1.0f;
				float max_step = dt_s * 1.15f;
				float desired = g_vk_state.loading_visual_progress + max_step;
				if (ramp >= 1.0f) desired = 1.0f;
				if (desired > 1.0f) desired = 1.0f;
				g_vk_state.loading_visual_progress = desired;
			}
			else
			{
				float max_step = dt_s * 0.85f;
				if (target_p > g_vk_state.loading_visual_progress)
				{
					float next_p = g_vk_state.loading_visual_progress + max_step;
					g_vk_state.loading_visual_progress = (next_p < target_p) ? next_p : target_p;
				}
				if (!g_vk_state.queued_world_views.empty())
				{
					g_vk_state.loading_ready_to_finish = true;
					g_vk_state.loading_ready_ms = now_ld;
					g_vk_state.loading_last_progress = 1.0f;
				}
			}

			float alpha = 1.0f;
			if (g_vk_state.loading_ready_to_finish && g_vk_state.loading_visual_progress >= 0.98f)
			{
				static DWORD s_fade_start_ms = 0;
				if (s_fade_start_ms == 0 || s_fade_start_ms < g_vk_state.loading_ready_ms)
					s_fade_start_ms = now_ld;
				DWORD fade_t = now_ld - s_fade_start_ms;
				DWORD const k_fade_ms = 300;
				if (fade_t >= k_fade_ms)
				{
					alpha = 0.0f;
					g_vk_state.loading_active = false;
					g_vk_state.loading_ready_to_finish = false;
					s_fade_start_ms = 0;
				}
				else
				{
					alpha = 1.0f - (float)fade_t / (float)k_fade_ms;
				}
			}
			g_vk_state.loading_fade_alpha = alpha;
			if (alpha > 0.002f)
			{
				float fw = (float)(g_vk_state.swapchain_extent.width ? g_vk_state.swapchain_extent.width : k_default_win_w);
				float fh = (float)(g_vk_state.swapchain_extent.height ? g_vk_state.swapchain_extent.height : k_default_win_h);
				emit_loading_screen_overlay_quads(fw, fh, g_vk_state.loading_visual_progress, (float)elapsed_ms * 0.001f, alpha,
					(map_name && map_name[0]) ? map_name : g_vk_state.loading_map, g_vk_state.loading_stage);
			}
		}
	}

	if (do_loading_shot)
	{
		float fw = (float)(g_vk_state.swapchain_extent.width ? g_vk_state.swapchain_extent.width : k_default_win_w);
		float fh = (float)(g_vk_state.swapchain_extent.height ? g_vk_state.swapchain_extent.height : k_default_win_h);
		g_vk_state.loading_spinner_start_s = 0.30f;
		g_vk_state.loading_accum_reset = true;
		g_vk_state.loading_last_tick_ms = GetTickCount() - 33;
		emit_loading_screen_overlay_quads(fw, fh, 0.50f, 1.80f, 1.0f, map_name, "", false);
	}

	if (g_vk_state.swapchain == VK_NULL_HANDLE)
	{
		g_vk_state.framebuffer_resized = true;
		clear_queues();
		g_vk_state.in_frame = false;
		return;
	}

	uint32_t img_index = 0;
	VkResult acq = g_vk.vkAcquireNextImageKHR(g_vk_state.device, g_vk_state.swapchain, UINT64_MAX,
		g_vk_state.img_available[fi], VK_NULL_HANDLE, &img_index);
	if (acq == VK_SUBOPTIMAL_KHR)
	{
		VkSurfaceCapabilitiesKHR scaps = {};
		if (g_vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_vk_state.physical_device, g_vk_state.surface, &scaps) == VK_SUCCESS &&
			vk_should_recreate_for_suboptimal(scaps.currentExtent.width, scaps.currentExtent.height,
				g_vk_state.swapchain_extent.width, g_vk_state.swapchain_extent.height))
		{
			g_vk_state.framebuffer_resized = true;
		}
		else
		{
			static bool s_logged_acq_subopt = false;
			if (!s_logged_acq_subopt)
			{
				s_logged_acq_subopt = true;
				port_log("vulkan: ignoring VK_SUBOPTIMAL_KHR on acquire (extent %ux%u unchanged)",
					g_vk_state.swapchain_extent.width, g_vk_state.swapchain_extent.height);
			}
		}
	}
	else if (acq != VK_SUCCESS)
	{
		if (screenshot_path && screenshot_path[0])
		{
			port_log("vulkan: screenshot aborted at acquire (acq=%d)", (int)acq);
		}
		if (acq == VK_ERROR_OUT_OF_DATE_KHR) g_vk_state.framebuffer_resized = true;
		clear_queues();
		g_vk_state.in_frame = false;
		return;
	}
	g_vk.vkResetFences(g_vk_state.device, 1, &g_vk_state.in_flight[fi]);

	/* Upload 3D world vertices & indices */
	if (!g_vk_state.queued_world_verts.empty())
	{
		size_t vbytes = g_vk_state.queued_world_verts.size() * sizeof(vk_world_vertex);
		memcpy(g_vk_state.world_vb_mapped[fi], g_vk_state.queued_world_verts.data(), vbytes);
	}
	if (!g_vk_state.queued_world_indices.empty())
	{
		size_t ibytes = g_vk_state.queued_world_indices.size() * sizeof(uint32_t);
		memcpy(g_vk_state.world_ib_mapped[fi], g_vk_state.queued_world_indices.data(), ibytes);
	}

	/* Upload quad vertices */
	size_t quad_count = g_vk_state.queued_quads.size();
	if (quad_count * 6 > k_max_ui_vertices) quad_count = k_max_ui_vertices / 6;
	vk_ui_vertex *vptr = g_vk_state.vb_mapped[fi];
	for (size_t i = 0; i < quad_count; i++)
	{
		vk_ui_quad_cmd const &q = g_vk_state.queued_quads[i];
		vptr[i * 6 + 0] = q.verts[0];
		vptr[i * 6 + 1] = q.verts[1];
		vptr[i * 6 + 2] = q.verts[2];
		vptr[i * 6 + 3] = q.verts[0];
		vptr[i * 6 + 4] = q.verts[2];
		vptr[i * 6 + 5] = q.verts[3];
	}

	VkCommandBuffer cmd = g_vk_state.cmd_bufs[fi];
	g_vk.vkResetCommandBuffer(cmd, 0);

	VkCommandBufferBeginInfo bi = {};
	bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	g_vk.vkBeginCommandBuffer(cmd, &bi);

	float pb_norm[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	bool pb_active = false;
	if (g_vk_state.ui_pillarbox)
	{
		vk_compute_4x3_pillarbox_norm(g_vk_state.swapchain_extent.width, g_vk_state.swapchain_extent.height, pb_norm);
		pb_active = (pb_norm[0] > 0.001f);
	}

	VkClearValue clears[2] = {};
	clears[0].color.float32[0] = pb_active ? 0.0f : g_vk_state.clear_color[0];
	clears[0].color.float32[1] = pb_active ? 0.0f : g_vk_state.clear_color[1];
	clears[0].color.float32[2] = pb_active ? 0.0f : g_vk_state.clear_color[2];
	clears[0].color.float32[3] = 1.00f;
	clears[1].depthStencil.depth = 1.0f;
	clears[1].depthStencil.stencil = 0;

	VkViewport vp = {};
	vp.width = (float)g_vk_state.swapchain_extent.width;
	vp.height = (float)g_vk_state.swapchain_extent.height;
	vp.minDepth = 0.0f;
	vp.maxDepth = 1.0f;

	VkRect2D scissor = {};
	scissor.extent = g_vk_state.swapchain_extent;

	VkViewport pb_vp = vp;
	VkRect2D pb_scissor = scissor;
	if (pb_active)
	{
		float pbsw = (float)g_vk_state.swapchain_extent.width;
		float pbsh = (float)g_vk_state.swapchain_extent.height;
		pb_vp.x = pb_norm[0] * pbsw;
		pb_vp.y = 0.0f;
		pb_vp.width = (pb_norm[2] - pb_norm[0]) * pbsw;
		pb_vp.height = pbsh;
		pb_vp.minDepth = 0.0f;
		pb_vp.maxDepth = 1.0f;
		pb_scissor.offset.x = (int32_t)pb_vp.x;
		pb_scissor.offset.y = 0;
		pb_scissor.extent.width = (uint32_t)pb_vp.width;
		pb_scissor.extent.height = g_vk_state.swapchain_extent.height;
		if (pb_scissor.offset.x < 0) pb_scissor.offset.x = 0;
		if ((uint32_t)pb_scissor.offset.x + pb_scissor.extent.width > g_vk_state.swapchain_extent.width)
			pb_scissor.extent.width = g_vk_state.swapchain_extent.width - (uint32_t)pb_scissor.offset.x;
	}

	bool has_world_pass = !g_vk_state.queued_world_views.empty() &&
		g_vk_state.scene_render_pass != VK_NULL_HANDLE &&
		g_vk_state.scene_trans_render_pass != VK_NULL_HANDLE &&
		g_vk_state.blur_render_pass != VK_NULL_HANDLE &&
		g_vk_state.post_blur_h_pipeline != VK_NULL_HANDLE &&
		g_vk_state.post_composite_pipeline != VK_NULL_HANDLE;

	/* 3D World Passes (1..4 split-screen player viewports) -> optional shadow pass + split opaque/refract/transparent scene_image */
	if (has_world_pass)
	{
		size_t view_count = g_vk_state.queued_world_views.size();
		if (view_count > 4) view_count = 4;
		float inv_sw = g_vk_state.swapchain_extent.width > 0 ? (1.0f / (float)g_vk_state.swapchain_extent.width) : 0.0f;
		float inv_sh = g_vk_state.swapchain_extent.height > 0 ? (1.0f / (float)g_vk_state.swapchain_extent.height) : 0.0f;
		for (size_t vi = 0; vi < view_count; vi++)
		{
			vk_ui_3d_pass &wvp_pass = g_vk_state.queued_world_views[vi];
			if (view_count > 1) wvp_pass.ubo.shadow_params[0] = 0.0f;
			wvp_pass.ubo.light_counts[2] = inv_sw;
			wvp_pass.ubo.light_counts[3] = inv_sh;
			memcpy(g_vk_state.world_ubo_mapped[fi] + vi * g_vk_state.world_ubo_stride, &wvp_pass.ubo, sizeof(wvp_pass.ubo));
		}

		/* Directional / character shadow depth pass (single-view) */
		if (view_count == 1 && g_vk_state.queued_world_views[0].ubo.shadow_params[0] > 0.5f && g_vk_state.shadow_pipeline != VK_NULL_HANDLE)
		{
			VkClearValue sh_clear = {};
			sh_clear.depthStencil.depth = 1.0f;
			VkRenderPassBeginInfo shrp = {};
			shrp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			shrp.renderPass = g_vk_state.shadow_render_pass;
			shrp.framebuffer = g_vk_state.shadow_framebuffer;
			shrp.renderArea.extent = { k_shadow_map_size, k_shadow_map_size };
			shrp.clearValueCount = 1;
			shrp.pClearValues = &sh_clear;
			g_vk.vkCmdBeginRenderPass(cmd, &shrp, VK_SUBPASS_CONTENTS_INLINE);

			VkViewport shvp = { 0.0f, 0.0f, (float)k_shadow_map_size, (float)k_shadow_map_size, 0.0f, 1.0f };
			VkRect2D shsc = { { 0, 0 }, { k_shadow_map_size, k_shadow_map_size } };
			g_vk.vkCmdSetViewport(cmd, 0, 1, &shvp);
			g_vk.vkCmdSetScissor(cmd, 0, 1, &shsc);
			g_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.shadow_pipeline);
			VkDeviceSize soff = 0;
			g_vk.vkCmdBindVertexBuffers(cmd, 0, 1, &g_vk_state.world_vb[fi], &soff);
			g_vk.vkCmdBindIndexBuffer(cmd, g_vk_state.world_ib[fi], 0, VK_INDEX_TYPE_UINT32);
			g_vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.shadow_pipeline_layout, 0, 1, &g_vk_state.world_frame_desc_sets[fi][0], 0, NULL);

			std::vector<vk_world_draw_cmd> const &sdraws = g_vk_state.queued_world_views[0].draws;
			for (size_t di = 0; di < sdraws.size(); di++)
			{
				vk_world_draw_cmd const &dc = sdraws[di];
				if (!dc.params.casts_shadow || dc.params.is_first_person) continue;
				if ((dc.params.extra_flags & (VK_WEXTRA_HOLOGRAM_BASE | VK_WEXTRA_HOLOGRAM_OVERLAY)) != 0u) continue;
				if (dc.params.pipeline_mode != VK_WORLD_OPAQUE &&
					dc.params.pipeline_mode != VK_WORLD_OPAQUE_TWOSIDED &&
					dc.params.pipeline_mode != VK_WORLD_ALPHA_TEST) continue;
				g_vk.vkCmdDrawIndexed(cmd, dc.index_count, 1, dc.first_index, dc.vertex_offset, 0);
			}
			g_vk.vkCmdEndRenderPass(cmd);
		}

		/* Pass 1: Sky + Opaque + AlphaTest (clears scene_image.a = 0.0 for per-material bloom mask) */
		VkClearValue scene_clears[2] = {};
		scene_clears[0].color.float32[0] = g_vk_state.clear_color[0];
		scene_clears[0].color.float32[1] = g_vk_state.clear_color[1];
		scene_clears[0].color.float32[2] = g_vk_state.clear_color[2];
		scene_clears[0].color.float32[3] = 0.0f;
		scene_clears[1].depthStencil.depth = 1.0f;
		scene_clears[1].depthStencil.stencil = 0;

		VkRenderPassBeginInfo srpbi = {};
		srpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		srpbi.renderPass = g_vk_state.scene_render_pass;
		srpbi.framebuffer = g_vk_state.scene_framebuffer;
		srpbi.renderArea.extent = g_vk_state.swapchain_extent;
		srpbi.clearValueCount = 2;
		srpbi.pClearValues = scene_clears;
		g_vk.vkCmdBeginRenderPass(cmd, &srpbi, VK_SUBPASS_CONTENTS_INLINE);

		VkDeviceSize offset = 0;
		g_vk.vkCmdBindVertexBuffers(cmd, 0, 1, &g_vk_state.world_vb[fi], &offset);
		g_vk.vkCmdBindIndexBuffer(cmd, g_vk_state.world_ib[fi], 0, VK_INDEX_TYPE_UINT32);

		float sw = (float)g_vk_state.swapchain_extent.width;
		float sh = (float)g_vk_state.swapchain_extent.height;

		auto compute_view_vp = [&](vk_ui_3d_pass const &wvp_pass, VkViewport &out_vvp, VkRect2D &out_vsc) -> bool
		{
			float nx0 = wvp_pass.vp_norm[0] < 0.0f ? 0.0f : (wvp_pass.vp_norm[0] > 1.0f ? 1.0f : wvp_pass.vp_norm[0]);
			float ny0 = wvp_pass.vp_norm[1] < 0.0f ? 0.0f : (wvp_pass.vp_norm[1] > 1.0f ? 1.0f : wvp_pass.vp_norm[1]);
			float nx1 = wvp_pass.vp_norm[2] < 0.0f ? 0.0f : (wvp_pass.vp_norm[2] > 1.0f ? 1.0f : wvp_pass.vp_norm[2]);
			float ny1 = wvp_pass.vp_norm[3] < 0.0f ? 0.0f : (wvp_pass.vp_norm[3] > 1.0f ? 1.0f : wvp_pass.vp_norm[3]);
			if (nx1 <= nx0 || ny1 <= ny0) { nx0 = 0.0f; ny0 = 0.0f; nx1 = 1.0f; ny1 = 1.0f; }

			out_vvp = {};
			out_vvp.x = nx0 * sw;
			out_vvp.y = ny0 * sh;
			out_vvp.width = (nx1 - nx0) * sw;
			out_vvp.height = (ny1 - ny0) * sh;
			out_vvp.minDepth = 0.0f;
			out_vvp.maxDepth = 1.0f;

			out_vsc = {};
			out_vsc.offset.x = (int32_t)out_vvp.x;
			out_vsc.offset.y = (int32_t)out_vvp.y;
			out_vsc.extent.width = (uint32_t)out_vvp.width;
			out_vsc.extent.height = (uint32_t)out_vvp.height;
			if (out_vsc.offset.x < 0) out_vsc.offset.x = 0;
			if (out_vsc.offset.y < 0) out_vsc.offset.y = 0;
			if ((uint32_t)out_vsc.offset.x + out_vsc.extent.width > g_vk_state.swapchain_extent.width)
				out_vsc.extent.width = g_vk_state.swapchain_extent.width - (uint32_t)out_vsc.offset.x;
			if ((uint32_t)out_vsc.offset.y + out_vsc.extent.height > g_vk_state.swapchain_extent.height)
				out_vsc.extent.height = g_vk_state.swapchain_extent.height - (uint32_t)out_vsc.offset.y;
			return out_vsc.extent.width > 0 && out_vsc.extent.height > 0;
		};

		for (size_t vi = 0; vi < view_count; vi++)
		{
			vk_ui_3d_pass const &wvp_pass = g_vk_state.queued_world_views[vi];
			if (wvp_pass.draws.empty()) continue;

			VkViewport vvp; VkRect2D vsc;
			if (!compute_view_vp(wvp_pass, vvp, vsc)) continue;

			g_vk.vkCmdSetViewport(cmd, 0, 1, &vvp);
			g_vk.vkCmdSetScissor(cmd, 0, 1, &vsc);

			if (vi > 0)
			{
				VkClearAttachment ca[2] = {};
				ca[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				ca[0].colorAttachment = 0;
				ca[0].clearValue.color.float32[0] = wvp_pass.clear_rgb[0];
				ca[0].clearValue.color.float32[1] = wvp_pass.clear_rgb[1];
				ca[0].clearValue.color.float32[2] = wvp_pass.clear_rgb[2];
				ca[0].clearValue.color.float32[3] = 0.0f;
				ca[1].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
				ca[1].clearValue.depthStencil.depth = 1.0f;
				VkClearRect cr = {};
				cr.rect = vsc;
				cr.layerCount = 1;
				g_vk.vkCmdClearAttachments(cmd, 2, ca, 1, &cr);
			}

			int cur_pipe = -1;
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 0, false, cur_pipe); /* Sky Opaque */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 3, false, cur_pipe); /* Sky Alpha */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 4, false, cur_pipe); /* Sky Additive */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 1, false, cur_pipe); /* Opaque + AlphaTest */
		}
		g_vk.vkCmdEndRenderPass(cmd);

		/* Copy opaque scene color into scene_refract_image for water & active camo refraction */
		{
			VkImageMemoryBarrier pre_b = {};
			pre_b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			pre_b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			pre_b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			pre_b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre_b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			pre_b.image = g_vk_state.scene_refract_image;
			pre_b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			pre_b.srcAccessMask = 0;
			pre_b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			g_vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, NULL, 0, NULL, 1, &pre_b);

			VkImageCopy copy_region = {};
			copy_region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			copy_region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			copy_region.extent = { g_vk_state.swapchain_extent.width, g_vk_state.swapchain_extent.height, 1 };
			g_vk.vkCmdCopyImage(cmd,
				g_vk_state.scene_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				g_vk_state.scene_refract_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				1, &copy_region);

			VkImageMemoryBarrier post_b[2] = {};
			post_b[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			post_b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			post_b[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			post_b[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			post_b[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			post_b[0].image = g_vk_state.scene_refract_image;
			post_b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			post_b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			post_b[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			post_b[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			post_b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			post_b[1].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			post_b[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			post_b[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			post_b[1].image = g_vk_state.scene_image;
			post_b[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			post_b[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			post_b[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

			g_vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				0, 0, NULL, 0, NULL, 2, post_b);
		}

		/* Pass 2: Z-Prepass + Transparent + Refraction (Water/Camo) + Bloom-Alpha + Flares + First-Person */
		VkRenderPassBeginInfo strpbi = {};
		strpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		strpbi.renderPass = g_vk_state.scene_trans_render_pass;
		strpbi.framebuffer = g_vk_state.scene_trans_framebuffer;
		strpbi.renderArea.extent = g_vk_state.swapchain_extent;
		strpbi.clearValueCount = 0;
		g_vk.vkCmdBeginRenderPass(cmd, &strpbi, VK_SUBPASS_CONTENTS_INLINE);

		g_vk.vkCmdBindVertexBuffers(cmd, 0, 1, &g_vk_state.world_vb[fi], &offset);
		g_vk.vkCmdBindIndexBuffer(cmd, g_vk_state.world_ib[fi], 0, VK_INDEX_TYPE_UINT32);

		for (size_t vi = 0; vi < view_count; vi++)
		{
			vk_ui_3d_pass const &wvp_pass = g_vk_state.queued_world_views[vi];
			if (wvp_pass.draws.empty()) continue;

			VkViewport vvp; VkRect2D vsc;
			if (!compute_view_vp(wvp_pass, vvp, vsc)) continue;

			g_vk.vkCmdSetViewport(cmd, 0, 1, &vvp);
			g_vk.vkCmdSetScissor(cmd, 0, 1, &vsc);

			int cur_pipe = -1;
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 8, false, cur_pipe);  /* Hologram Group Base Opaque */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 9, false, cur_pipe);  /* Hologram Group Base Transparent */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 10, false, cur_pipe); /* Hologram Group NV2A Overlay */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 6, false, cur_pipe);  /* Transparent Z-Prepass */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 2, false, cur_pipe);  /* Transparent / Water / Camo / Decals */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 7, false, cur_pipe);  /* Bloom Alpha */
			record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 5, false, cur_pipe);  /* Lens Flares */

			bool has_fp = false;
			for (auto const &dc : wvp_pass.draws)
			{
				if (dc.params.is_first_person) { has_fp = true; break; }
			}
			if (has_fp)
			{
				VkClearAttachment ca = {};
				ca.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
				ca.clearValue.depthStencil.depth = 1.0f;
				VkClearRect cr = {};
				cr.rect = vsc;
				cr.layerCount = 1;
				g_vk.vkCmdClearAttachments(cmd, 1, &ca, 1, &cr);

				record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 1, true, cur_pipe); /* FP Opaque + AlphaTest */
				record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 6, true, cur_pipe); /* FP Transparent Z-Prepass */
				record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 2, true, cur_pipe); /* FP Transparent */
				record_world_draw_pass(cmd, fi, (uint32_t)vi, wvp_pass.draws, 7, true, cur_pipe); /* FP Bloom Alpha */
			}
		}
		g_vk.vkCmdEndRenderPass(cmd);

		/* Half-res Horizontal Blur pass */
		float blur_rad = g_vk_state.cur_postprocess.blur_radius_px > 1.0f ? g_vk_state.cur_postprocess.blur_radius_px : 2.0f;
		VkRenderPassBeginInfo brpbi = {};
		brpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		brpbi.renderPass = g_vk_state.blur_render_pass;
		brpbi.framebuffer = g_vk_state.blur_framebuffer;
		brpbi.renderArea.extent = g_vk_state.blur_extent;
		g_vk.vkCmdBeginRenderPass(cmd, &brpbi, VK_SUBPASS_CONTENTS_INLINE);

		VkViewport bvp = {};
		bvp.width = (float)g_vk_state.blur_extent.width;
		bvp.height = (float)g_vk_state.blur_extent.height;
		bvp.minDepth = 0.0f;
		bvp.maxDepth = 1.0f;
		VkRect2D bsc = {};
		bsc.extent = g_vk_state.blur_extent;
		g_vk.vkCmdSetViewport(cmd, 0, 1, &bvp);
		g_vk.vkCmdSetScissor(cmd, 0, 1, &bsc);

		vk_postprocess_push_constants ppc = {};
		ppc.params0[0] = 0.0f; /* horizontal blur */
		ppc.params0[1] = g_vk_state.cur_postprocess.blur_amount;
		ppc.params0[2] = blur_rad;
		ppc.params0[3] = g_vk_state.cur_postprocess.desat_amount;
		ppc.desat_color[0] = g_vk_state.cur_postprocess.desat_color[0];
		ppc.desat_color[1] = g_vk_state.cur_postprocess.desat_color[1];
		ppc.desat_color[2] = g_vk_state.cur_postprocess.desat_color[2];
		ppc.desat_color[3] = g_vk_state.cur_postprocess.bloom_intensity;
		ppc.texel_bloom[0] = 1.0f / (float)g_vk_state.swapchain_extent.width;
		ppc.texel_bloom[1] = 1.0f / (float)g_vk_state.swapchain_extent.height;
		ppc.texel_bloom[2] = g_vk_state.cur_postprocess.bloom_threshold > 0.01f ? g_vk_state.cur_postprocess.bloom_threshold : 0.78f;
		ppc.texel_bloom[3] = g_vk_state.cur_postprocess.zoom_blur_amount;
		ppc.zoom_params[0] = g_vk_state.cur_postprocess.zoom_center[0] > 0.001f ? g_vk_state.cur_postprocess.zoom_center[0] : 0.5f;
		ppc.zoom_params[1] = g_vk_state.cur_postprocess.zoom_center[1] > 0.001f ? g_vk_state.cur_postprocess.zoom_center[1] : 0.5f;
		ppc.zoom_params[2] = g_vk_state.cur_postprocess.zoom_falloff > 0.01f ? g_vk_state.cur_postprocess.zoom_falloff : 0.55f;
		ppc.zoom_params[3] = g_vk_state.cur_postprocess.zoom_cutoff;
		memcpy(ppc.overlay_color, g_vk_state.cur_postprocess.overlay_color, sizeof(ppc.overlay_color));

		g_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.post_blur_h_pipeline);
		g_vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.post_pipeline_layout, 0, 1, &g_vk_state.post_h_desc_set, 0, NULL);
		g_vk.vkCmdPushConstants(cmd, g_vk_state.post_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ppc), &ppc);
		g_vk.vkCmdDraw(cmd, 3, 1, 0, 0);
		g_vk.vkCmdEndRenderPass(cmd);
	}

	/* Authentic Halo 2 Xbox loading screen compose pass (with 4-tap radial zoom-blur accumulation) */
	if (g_vk_state.loading_compose_pending)
	{
		if (do_loading_shot)
		{
			/* Warm up 12 frames from p=0.20 -> p=0.50 so the radial zoom-blur trail is authentic */
			float fw_s = (float)(g_vk_state.swapchain_extent.width ? g_vk_state.swapchain_extent.width : k_default_win_w);
			float fh_s = (float)(g_vk_state.swapchain_extent.height ? g_vk_state.swapchain_extent.height : k_default_win_h);
			int bg_h = g_vk_state.loading_tex[0];
			int sp0_h = g_vk_state.loading_tex[1];
			int sp1_h = g_vk_state.loading_tex[2];
			int sw_h = g_vk_state.loading_tex[3];
			int cur = g_vk_state.loading_accum_idx;
			for (int step = 0; step < 12; step++)
			{
				float t = (float)step / 11.0f;
				float p = 0.20f + 0.30f * t;
				float el = 0.90f + 0.90f * t;
				float fade = 1.0f - p * p;
				float tp = 2.0f * p - 1.0f;
				float tf = 1.0f - tp * tp;
				float blue_boost = tf * tf * 0.66f;
				float final_scale = 1.0f - (p * p * p - 0.25f);
				if (final_scale < 0.0f) final_scale = 0.0f;
				if (final_scale > 1.0f) final_scale = 1.0f;
				float bg_w = (float)(g_vk_state.textures[bg_h].width > 0 ? g_vk_state.textures[bg_h].width : 1024);
				float bg_hpx = (float)(g_vk_state.textures[bg_h].height > 0 ? g_vk_state.textures[bg_h].height : 512);
				float sw_w = (sw_h >= VK_TEX_USER_FIRST && g_vk_state.textures[sw_h].width > 0) ? (float)g_vk_state.textures[sw_h].width : 2048.0f;
				float sp_w = (sp0_h >= VK_TEX_USER_FIRST && g_vk_state.textures[sp0_h].width > 0) ? (float)g_vk_state.textures[sp0_h].width : 512.0f;
				float sp_hpx = (sp0_h >= VK_TEX_USER_FIRST && g_vk_state.textures[sp0_h].height > 0) ? (float)g_vk_state.textures[sp0_h].height : 512.0f;
				float pc_step[24] = {};
				pc_step[0] = p; pc_step[1] = fade; pc_step[2] = blue_boost; pc_step[3] = final_scale;
				pc_step[4] = (640.0f / bg_w) < 1.0f ? (640.0f / bg_w) : 1.0f;
				pc_step[5] = (480.0f / bg_hpx) < 1.0f ? (480.0f / bg_hpx) : 1.0f;
				pc_step[6] = (1.0f - p) * (640.0f / sw_w);
				pc_step[7] = 640.0f / sw_w;
				float sp_start = 0.30f;
				for (int si = 0; si < 3; si++)
				{
					float sp_ph = (el > sp_start) ? (el - sp_start) : 0.0f;
					float ramp = (float)si * 0.5f + sp_start * 1.1f;
					if (ramp > 0.0f)
					{
						if (ramp >= sp_ph) sp_ph = powf(sp_ph / ramp, 2.0f);
						else sp_ph = (sp_ph - ramp) / ramp * 2.0f + 1.0f;
					}
					else sp_ph *= 2.0f;
					pc_step[8 + si] = sp_ph * (6.2831853f / 15.0f) * ((float)si + 1.0f) * 1.1f;
					pc_step[12 + si] = -sp_ph * (6.2831853f / 10.0f) * ((float)si + 1.0f) * 1.1f;
					float denom = (1.0f - p * 0.7f);
					if (denom < 0.3f) denom = 0.3f;
					pc_step[16 + si] = (0.8f * 0.9f) / denom / (2.0f * p * (float)si + 1.0f);
				}
				float decay = (step == 0) ? 0.0f : 0.70f;
				pc_step[11] = decay;
				pc_step[15] = sp_w / 640.0f;
				pc_step[19] = sp_hpx / 480.0f;
				float asp = g_vk_state.ui_pillarbox ? 1.0f : ((fw_s / fh_s) / (4.0f / 3.0f));
				if (asp < 1.0f) asp = 1.0f;
				pc_step[20] = 0.05f;
				pc_step[21] = asp;
				pc_step[22] = (decay > 0.001f) ? ((1.0f - decay) / 0.30f) : 1.0f;
				pc_step[23] = 1.0f;
				record_loading_compose_pass(cmd, fi, cur, bg_h, sp0_h, sp1_h, sw_h, pc_step);
				/* Barrier so next warm-up step reads cur cleanly */
				if (step < 11)
				{
					VkMemoryBarrier mb = {};
					mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
					mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
					mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
					g_vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
						VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
				}
				cur ^= 1;
			}
			/* Point final queued quad at the last written accum buffer */
			int last_written = cur ^ 1;
			for (size_t qi = 0; qi < g_vk_state.queued_quads.size(); qi++)
			{
				if (g_vk_state.queued_quads[qi].tex0_handle == k_loading_accum_tex_0 ||
					g_vk_state.queued_quads[qi].tex0_handle == k_loading_accum_tex_1)
				{
					g_vk_state.queued_quads[qi].tex0_handle = (last_written == 0) ? k_loading_accum_tex_0 : k_loading_accum_tex_1;
				}
			}
			g_vk_state.loading_accum_idx = cur;
		}
		else
		{
			int cur = g_vk_state.loading_compose_cur_idx & 1;
			record_loading_compose_pass(cmd, fi, cur,
				g_vk_state.loading_tex[0], g_vk_state.loading_tex[1],
				g_vk_state.loading_tex[2], g_vk_state.loading_tex[3],
				g_vk_state.loading_compose_pc);
			g_vk_state.loading_accum_idx = cur ^ 1;
		}
		g_vk_state.loading_compose_pending = false;
		g_vk_state.loading_accum_reset = false;
	}

	/* Swapchain Render Pass: Post-Process Composite + Interleaved 2D UI & 3D UI Model Passes */
	VkRenderPassBeginInfo rpbi = {};
	rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	rpbi.renderPass = g_vk_state.render_pass;
	rpbi.framebuffer = g_vk_state.framebuffers[img_index];
	rpbi.renderArea.extent = g_vk_state.swapchain_extent;
	rpbi.clearValueCount = 2;
	rpbi.pClearValues = clears;
	g_vk.vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
	g_vk.vkCmdSetViewport(cmd, 0, 1, &vp);
	g_vk.vkCmdSetScissor(cmd, 0, 1, &scissor);

	if (has_world_pass)
	{
		float blur_rad = g_vk_state.cur_postprocess.blur_radius_px > 1.0f ? g_vk_state.cur_postprocess.blur_radius_px : 2.0f;
		vk_postprocess_push_constants ppc = {};
		ppc.params0[0] = 1.0f; /* vertical blur + bloom + desaturate composite */
		ppc.params0[1] = g_vk_state.cur_postprocess.blur_amount;
		ppc.params0[2] = blur_rad;
		ppc.params0[3] = g_vk_state.cur_postprocess.desat_amount;
		ppc.desat_color[0] = g_vk_state.cur_postprocess.desat_color[0];
		ppc.desat_color[1] = g_vk_state.cur_postprocess.desat_color[1];
		ppc.desat_color[2] = g_vk_state.cur_postprocess.desat_color[2];
		ppc.desat_color[3] = g_vk_state.cur_postprocess.bloom_intensity;
		ppc.texel_bloom[0] = 1.0f / (float)g_vk_state.blur_extent.width;
		ppc.texel_bloom[1] = 1.0f / (float)g_vk_state.blur_extent.height;
		ppc.texel_bloom[2] = g_vk_state.cur_postprocess.bloom_threshold > 0.01f ? g_vk_state.cur_postprocess.bloom_threshold : 0.78f;
		ppc.texel_bloom[3] = g_vk_state.cur_postprocess.zoom_blur_amount;
		ppc.zoom_params[0] = g_vk_state.cur_postprocess.zoom_center[0] > 0.001f ? g_vk_state.cur_postprocess.zoom_center[0] : 0.5f;
		ppc.zoom_params[1] = g_vk_state.cur_postprocess.zoom_center[1] > 0.001f ? g_vk_state.cur_postprocess.zoom_center[1] : 0.5f;
		ppc.zoom_params[2] = g_vk_state.cur_postprocess.zoom_falloff > 0.01f ? g_vk_state.cur_postprocess.zoom_falloff : 0.55f;
		ppc.zoom_params[3] = g_vk_state.cur_postprocess.zoom_cutoff;
		memcpy(ppc.overlay_color, g_vk_state.cur_postprocess.overlay_color, sizeof(ppc.overlay_color));

		g_vk.vkCmdSetViewport(cmd, 0, 1, pb_active ? &pb_vp : &vp);
		g_vk.vkCmdSetScissor(cmd, 0, 1, pb_active ? &pb_scissor : &scissor);
		g_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.post_composite_pipeline);
		g_vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.post_pipeline_layout, 0, 1, &g_vk_state.post_final_desc_set, 0, NULL);
		g_vk.vkCmdPushConstants(cmd, g_vk_state.post_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ppc), &ppc);
		g_vk.vkCmdDraw(cmd, 3, 1, 0, 0);
	}

	/* Interleaved 2D UI & 3D UI Model Widget Passes */
	if (!g_vk_state.queued_ui_cmds.empty())
	{
		bool ui_bound = false;
		int cur_blend = -1;
		float sw = (float)g_vk_state.swapchain_extent.width;
		float sh = (float)g_vk_state.swapchain_extent.height;

		for (size_t ci = 0; ci < g_vk_state.queued_ui_cmds.size(); ci++)
		{
			vk_ui_cmd const &uc = g_vk_state.queued_ui_cmds[ci];
			if (!uc.is_3d_pass)
			{
				size_t i = uc.index;
				if (i >= quad_count) continue;
				if (!ui_bound)
				{
					g_vk.vkCmdSetViewport(cmd, 0, 1, &vp);
					g_vk.vkCmdSetScissor(cmd, 0, 1, &scissor);
					VkDeviceSize offset = 0;
					g_vk.vkCmdBindVertexBuffers(cmd, 0, 1, &g_vk_state.vb[fi], &offset);
					cur_blend = -1;
					ui_bound = true;
				}
				vk_ui_quad_cmd const &q = g_vk_state.queued_quads[i];
				bool use_pb = pb_active && !q.ignore_pillarbox;
				VkViewport qvp = use_pb ? pb_vp : vp;
				VkRect2D qsc = use_pb ? pb_scissor : scissor;
				if (q.vp_norm[2] > q.vp_norm[0] && q.vp_norm[3] > q.vp_norm[1])
				{
					float qnx0 = q.vp_norm[0] < 0.0f ? 0.0f : (q.vp_norm[0] > 1.0f ? 1.0f : q.vp_norm[0]);
					float qny0 = q.vp_norm[1] < 0.0f ? 0.0f : (q.vp_norm[1] > 1.0f ? 1.0f : q.vp_norm[1]);
					float qnx1 = q.vp_norm[2] < 0.0f ? 0.0f : (q.vp_norm[2] > 1.0f ? 1.0f : q.vp_norm[2]);
					float qny1 = q.vp_norm[3] < 0.0f ? 0.0f : (q.vp_norm[3] > 1.0f ? 1.0f : q.vp_norm[3]);
					if (use_pb)
					{
						float pbw = pb_norm[2] - pb_norm[0];
						qnx0 = pb_norm[0] + qnx0 * pbw;
						qnx1 = pb_norm[0] + qnx1 * pbw;
					}
					qvp.x = qnx0 * sw;
					qvp.y = qny0 * sh;
					qvp.width = (qnx1 - qnx0) * sw;
					qvp.height = (qny1 - qny0) * sh;
					qsc.offset.x = (int32_t)qvp.x;
					qsc.offset.y = (int32_t)qvp.y;
					qsc.extent.width = (uint32_t)qvp.width;
					qsc.extent.height = (uint32_t)qvp.height;
					if (qsc.offset.x < 0) qsc.offset.x = 0;
					if (qsc.offset.y < 0) qsc.offset.y = 0;
					if ((uint32_t)qsc.offset.x + qsc.extent.width > g_vk_state.swapchain_extent.width)
						qsc.extent.width = g_vk_state.swapchain_extent.width - (uint32_t)qsc.offset.x;
					if ((uint32_t)qsc.offset.y + qsc.extent.height > g_vk_state.swapchain_extent.height)
						qsc.extent.height = g_vk_state.swapchain_extent.height - (uint32_t)qsc.offset.y;
				}
				g_vk.vkCmdSetViewport(cmd, 0, 1, &qvp);
				g_vk.vkCmdSetScissor(cmd, 0, 1, &qsc);

				int bm = (q.blend_mode >= 0 && q.blend_mode < VK_BLEND_COUNT) ? q.blend_mode : VK_BLEND_ALPHA;
				if (bm != cur_blend)
				{
					g_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.pipelines[bm]);
					cur_blend = bm;
				}

				int t0 = (q.tex0_handle >= 0 && q.tex0_handle < k_max_vk_textures && g_vk_state.textures[q.tex0_handle].in_use) ? q.tex0_handle : 0;
				int t1 = (q.tex1_handle >= 0 && q.tex1_handle < k_max_vk_textures && g_vk_state.textures[q.tex1_handle].in_use) ? q.tex1_handle : 0;
				VkDescriptorSet ds0 = g_vk_state.textures[t0].desc_set;
				if (q.tex0_handle == k_loading_accum_tex_0 && g_vk_state.loading_accum_ui_desc[0] != VK_NULL_HANDLE)
					ds0 = g_vk_state.loading_accum_ui_desc[0];
				else if (q.tex0_handle == k_loading_accum_tex_1 && g_vk_state.loading_accum_ui_desc[1] != VK_NULL_HANDLE)
					ds0 = g_vk_state.loading_accum_ui_desc[1];
				VkDescriptorSet sets[2] = { ds0, g_vk_state.textures[t1].desc_set };
				g_vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.pipeline_layout, 0, 2, sets, 0, NULL);

				float vw = q.viewport_w > 1.0f ? q.viewport_w : 640.0f;
				float vh = q.viewport_h > 1.0f ? q.viewport_h : 480.0f;
				vk_push_constants pc = {};
				pc.viewport_scale_offset[0] = 2.0f / vw;
				pc.viewport_scale_offset[1] = 2.0f / vh;
				pc.viewport_scale_offset[2] = -1.0f;
				pc.viewport_scale_offset[3] = -1.0f;
				memcpy(pc.tint0, q.tint0, sizeof(pc.tint0));
				memcpy(pc.tint1, q.tint1, sizeof(pc.tint1));
				pc.flags = q.flags;
				pc.change_color0 = q.hud_params[0];
				pc.change_color1 = q.hud_params[1];
				pc.change_color2 = q.hud_params[2];
				g_vk.vkCmdPushConstants(cmd, g_vk_state.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
				g_vk.vkCmdDraw(cmd, 6, 1, (uint32_t)(i * 6), 0);
			}
			else
			{
				uint32_t pi_idx = uc.index;
				if (pi_idx >= g_vk_state.queued_ui_3d_passes.size()) continue;
				uint32_t ubo_slot = 4u + pi_idx;
				if (ubo_slot >= k_max_world_ubos) continue;

				vk_ui_3d_pass const &p = g_vk_state.queued_ui_3d_passes[pi_idx];
				if (p.draws.empty()) continue;

				float nx0 = p.vp_norm[0] < 0.0f ? 0.0f : (p.vp_norm[0] > 1.0f ? 1.0f : p.vp_norm[0]);
				float ny0 = p.vp_norm[1] < 0.0f ? 0.0f : (p.vp_norm[1] > 1.0f ? 1.0f : p.vp_norm[1]);
				float nx1 = p.vp_norm[2] < 0.0f ? 0.0f : (p.vp_norm[2] > 1.0f ? 1.0f : p.vp_norm[2]);
				float ny1 = p.vp_norm[3] < 0.0f ? 0.0f : (p.vp_norm[3] > 1.0f ? 1.0f : p.vp_norm[3]);
				if (nx1 < nx0) { float t = nx0; nx0 = nx1; nx1 = t; }
				if (ny1 < ny0) { float t = ny0; ny0 = ny1; ny1 = t; }
				if (pb_active)
				{
					float pbw = pb_norm[2] - pb_norm[0];
					nx0 = pb_norm[0] + nx0 * pbw;
					nx1 = pb_norm[0] + nx1 * pbw;
				}

				float vx = nx0 * sw;
				float vy = ny0 * sh;
				float vw = (nx1 - nx0) * sw;
				float vh = (ny1 - ny0) * sh;
				if (vw < 1.0f || vh < 1.0f) continue;

				memcpy(g_vk_state.world_ubo_mapped[fi] + (size_t)ubo_slot * g_vk_state.world_ubo_stride, &p.ubo, sizeof(p.ubo));

				VkViewport uvp = {};
				uvp.x = vx; uvp.y = vy; uvp.width = vw; uvp.height = vh;
				uvp.minDepth = 0.0f; uvp.maxDepth = 1.0f;
				VkRect2D usc = {};
				usc.offset.x = (int32_t)vx;
				usc.offset.y = (int32_t)vy;
				usc.extent.width = (uint32_t)vw;
				usc.extent.height = (uint32_t)vh;
				if (usc.offset.x < 0) usc.offset.x = 0;
				if (usc.offset.y < 0) usc.offset.y = 0;
				if ((uint32_t)usc.offset.x + usc.extent.width > g_vk_state.swapchain_extent.width)
					usc.extent.width = g_vk_state.swapchain_extent.width - (uint32_t)usc.offset.x;
				if ((uint32_t)usc.offset.y + usc.extent.height > g_vk_state.swapchain_extent.height)
					usc.extent.height = g_vk_state.swapchain_extent.height - (uint32_t)usc.offset.y;
				if (usc.extent.width == 0 || usc.extent.height == 0) continue;

				g_vk.vkCmdSetViewport(cmd, 0, 1, &uvp);
				g_vk.vkCmdSetScissor(cmd, 0, 1, &usc);

				VkClearAttachment ca = {};
				ca.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
				ca.clearValue.depthStencil.depth = 1.0f;
				VkClearRect cr = {};
				cr.rect = usc;
				cr.layerCount = 1;
				g_vk.vkCmdClearAttachments(cmd, 1, &ca, 1, &cr);

				VkDeviceSize offset = 0;
				g_vk.vkCmdBindVertexBuffers(cmd, 0, 1, &g_vk_state.world_vb[fi], &offset);
				g_vk.vkCmdBindIndexBuffer(cmd, g_vk_state.world_ib[fi], 0, VK_INDEX_TYPE_UINT32);

				int cur_wpipe = -1;
				record_world_draw_pass(cmd, fi, ubo_slot, p.draws, 1, false, cur_wpipe); /* Opaque + AlphaTest */
				record_world_draw_pass(cmd, fi, ubo_slot, p.draws, 6, false, cur_wpipe); /* Transparent Z-Prepass */
				record_world_draw_pass(cmd, fi, ubo_slot, p.draws, 2, false, cur_wpipe); /* Transparent */

				ui_bound = false;
			}
		}
	}

	g_vk.vkCmdEndRenderPass(cmd);
	g_vk.vkEndCommandBuffer(cmd);

	VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkSubmitInfo si = {};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.waitSemaphoreCount = 1;
	si.pWaitSemaphores = &g_vk_state.img_available[fi];
	si.pWaitDstStageMask = &wait_stage;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	si.signalSemaphoreCount = 1;
	si.pSignalSemaphores = &g_vk_state.render_finished[fi];
	if (g_vk_state.upload_pending_submit)
	{
		g_vk.vkWaitForFences(g_vk_state.device, 1, &g_vk_state.upload_fence, VK_TRUE, UINT64_MAX);
		flush_upload_temp_buffers();
		g_vk_state.upload_pending_submit = false;
	}
	g_vk.vkQueueSubmit(g_vk_state.graphics_queue, 1, &si, g_vk_state.in_flight[fi]);

	if (screenshot_path && screenshot_path[0])
	{
		capture_swapchain_bmp(img_index, screenshot_path);
	}
	else if (do_loading_shot && loading_shot_env && loading_shot_env[0])
	{
		capture_swapchain_bmp(img_index, loading_shot_env);
	}

	VkPresentInfoKHR pi = {};
	pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &g_vk_state.render_finished[fi];
	pi.swapchainCount = 1;
	pi.pSwapchains = &g_vk_state.swapchain;
	pi.pImageIndices = &img_index;
	VkResult pres = g_vk.vkQueuePresentKHR(g_vk_state.present_queue, &pi);
	if (pres == VK_ERROR_OUT_OF_DATE_KHR)
	{
		g_vk_state.framebuffer_resized = true;
	}
	else if (pres == VK_SUBOPTIMAL_KHR)
	{
		VkSurfaceCapabilitiesKHR scaps = {};
		if (g_vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_vk_state.physical_device, g_vk_state.surface, &scaps) == VK_SUCCESS &&
			vk_should_recreate_for_suboptimal(scaps.currentExtent.width, scaps.currentExtent.height,
				g_vk_state.swapchain_extent.width, g_vk_state.swapchain_extent.height))
		{
			g_vk_state.framebuffer_resized = true;
		}
		else
		{
			static bool s_logged_pres_subopt = false;
			if (!s_logged_pres_subopt)
			{
				s_logged_pres_subopt = true;
				port_log("vulkan: ignoring VK_SUBOPTIMAL_KHR on present (extent %ux%u unchanged)",
					g_vk_state.swapchain_extent.width, g_vk_state.swapchain_extent.height);
			}
		}
	}

	g_vk_state.frame_idx = (fi + 1) % k_max_frames_in_flight;
	clear_queues();
	g_vk_state.in_frame = false;

	if (g_vk_state.hwnd)
	{
		static ULONGLONG s_last_title_ms = 0;
		static char s_last_title_map[128] = "";
		ULONGLONG now_ms = GetTickCount64();
		char const *cur_map = (map_name && map_name[0]) ? map_name : "<none>";
		if ((now_ms - s_last_title_ms) >= 250ULL || strcmp(s_last_title_map, cur_map) != 0)
		{
			s_last_title_ms = now_ms;
			_snprintf_s(s_last_title_map, sizeof(s_last_title_map), _TRUNCATE, "%s", cur_map);
			char title[256];
			_snprintf_s(title, sizeof(title), _TRUNCATE, "FaberH2 v%s (Vulkan) | %s | Frame %ld | 3D:%ldd/%ldT | UI:%ld TXT:%ld",
				OPENH2_VERSION_STRING, cur_map,
				frame_number, g_vk_state.last_world_draws, g_vk_state.last_world_tris, ui_q, txt_q);
			SetWindowTextA(g_vk_state.hwnd, title);
		}
	}
}

void vk_renderer_set_loading_textures(int bg, int sp_fwd, int sp_rev, int sweep, int logos, int const tickers[5])
{
	g_vk_state.loading_tex[0] = bg;
	g_vk_state.loading_tex[1] = sp_fwd;
	g_vk_state.loading_tex[2] = sp_rev;
	g_vk_state.loading_tex[3] = sweep;
	g_vk_state.loading_tex[4] = logos;
	for (int i = 0; i < 5; i++)
	{
		g_vk_state.loading_tickers[i] = tickers ? tickers[i] : 0;
	}
}

static bool ensure_loading_accum_resources(void)
{
	if (g_vk_state.loading_compose_pipe != VK_NULL_HANDLE &&
		g_vk_state.loading_accum_fb[0] != VK_NULL_HANDLE &&
		g_vk_state.loading_accum_fb[1] != VK_NULL_HANDLE)
	{
		return true;
	}
	if (g_vk_state.device == VK_NULL_HANDLE || g_vk_state.cmd_pool == VK_NULL_HANDLE) return false;

	if (g_vk_state.loading_accum_sampler == VK_NULL_HANDLE)
	{
		VkSamplerCreateInfo sci = {};
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.magFilter = VK_FILTER_LINEAR;
		sci.minFilter = VK_FILTER_LINEAR;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.maxLod = 0.0f;
		if (g_vk.vkCreateSampler(g_vk_state.device, &sci, NULL, &g_vk_state.loading_accum_sampler) != VK_SUCCESS)
			return false;
	}

	if (g_vk_state.loading_accum_rp == VK_NULL_HANDLE)
	{
		VkAttachmentDescription att = {};
		att.format = VK_FORMAT_R8G8B8A8_UNORM;
		att.samples = VK_SAMPLE_COUNT_1_BIT;
		att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkSubpassDescription sp = {};
		sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sp.colorAttachmentCount = 1;
		sp.pColorAttachments = &cref;

		VkSubpassDependency deps[2] = {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		deps[1].srcSubpass = 0;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 1;
		rpci.pAttachments = &att;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &sp;
		rpci.dependencyCount = 2;
		rpci.pDependencies = deps;
		if (g_vk.vkCreateRenderPass(g_vk_state.device, &rpci, NULL, &g_vk_state.loading_accum_rp) != VK_SUCCESS)
			return false;
	}

	for (int i = 0; i < 2; i++)
	{
		if (g_vk_state.loading_accum_img[i] != VK_NULL_HANDLE) continue;
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.extent = { (uint32_t)k_loading_accum_w, (uint32_t)k_loading_accum_h, 1 };
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.format = VK_FORMAT_R8G8B8A8_UNORM;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		if (g_vk.vkCreateImage(g_vk_state.device, &ici, NULL, &g_vk_state.loading_accum_img[i]) != VK_SUCCESS)
			return false;

		VkMemoryRequirements mr = {};
		g_vk.vkGetImageMemoryRequirements(g_vk_state.device, g_vk_state.loading_accum_img[i], &mr);
		uint32_t mt = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mt == UINT32_MAX) return false;
		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = mr.size;
		mai.memoryTypeIndex = mt;
		if (g_vk.vkAllocateMemory(g_vk_state.device, &mai, NULL, &g_vk_state.loading_accum_mem[i]) != VK_SUCCESS)
			return false;
		g_vk.vkBindImageMemory(g_vk_state.device, g_vk_state.loading_accum_img[i], g_vk_state.loading_accum_mem[i], 0);

		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = g_vk_state.loading_accum_img[i];
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		if (g_vk.vkCreateImageView(g_vk_state.device, &ivci, NULL, &g_vk_state.loading_accum_view[i]) != VK_SUCCESS)
			return false;

		VkFramebufferCreateInfo fbci = {};
		fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		fbci.renderPass = g_vk_state.loading_accum_rp;
		fbci.attachmentCount = 1;
		fbci.pAttachments = &g_vk_state.loading_accum_view[i];
		fbci.width = (uint32_t)k_loading_accum_w;
		fbci.height = (uint32_t)k_loading_accum_h;
		fbci.layers = 1;
		if (g_vk.vkCreateFramebuffer(g_vk_state.device, &fbci, NULL, &g_vk_state.loading_accum_fb[i]) != VK_SUCCESS)
			return false;
	}

	/* Transition both ping-pong accum images to SHADER_READ_ONLY_OPTIMAL and clear to black */
	{
		VkCommandBuffer rcmd = begin_one_shot();
		VkClearColorValue zc = {};
		VkImageSubresourceRange rng = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		for (int i = 0; i < 2; i++)
		{
			transition_image_layout_subresource(rcmd, g_vk_state.loading_accum_img[i],
				VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_COLOR_BIT);
			g_vk.vkCmdClearColorImage(rcmd, g_vk_state.loading_accum_img[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zc, 1, &rng);
			transition_image_layout_subresource(rcmd, g_vk_state.loading_accum_img[i],
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_COLOR_BIT);
		}
		end_one_shot(rcmd);
	}

	if (g_vk_state.loading_compose_dsl == VK_NULL_HANDLE)
	{
		VkDescriptorSetLayoutBinding binds[5] = {};
		for (uint32_t b = 0; b < 5; b++)
		{
			binds[b].binding = b;
			binds[b].descriptorCount = 1;
			binds[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			binds[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		}
		VkDescriptorSetLayoutCreateInfo dslci = {};
		dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		dslci.bindingCount = 5;
		dslci.pBindings = binds;
		if (g_vk.vkCreateDescriptorSetLayout(g_vk_state.device, &dslci, NULL, &g_vk_state.loading_compose_dsl) != VK_SUCCESS)
			return false;
	}

	if (g_vk_state.loading_compose_pool == VK_NULL_HANDLE)
	{
		VkDescriptorPoolSize dps = {};
		dps.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		dps.descriptorCount = 5 * k_max_frames_in_flight + 2;
		VkDescriptorPoolCreateInfo dpci = {};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.poolSizeCount = 1;
		dpci.pPoolSizes = &dps;
		dpci.maxSets = k_max_frames_in_flight + 2;
		if (g_vk.vkCreateDescriptorPool(g_vk_state.device, &dpci, NULL, &g_vk_state.loading_compose_pool) != VK_SUCCESS)
			return false;

		VkDescriptorSetLayout ls[k_max_frames_in_flight] = {};
		for (int i = 0; i < k_max_frames_in_flight; i++) ls[i] = g_vk_state.loading_compose_dsl;
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = g_vk_state.loading_compose_pool;
		dsai.descriptorSetCount = k_max_frames_in_flight;
		dsai.pSetLayouts = ls;
		if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &dsai, g_vk_state.loading_compose_sets) != VK_SUCCESS)
			return false;

		VkDescriptorSetLayout ui_ls[2] = { g_vk_state.desc_set_layout, g_vk_state.desc_set_layout };
		VkDescriptorSetAllocateInfo ui_dsai = {};
		ui_dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		ui_dsai.descriptorPool = g_vk_state.loading_compose_pool;
		ui_dsai.descriptorSetCount = 2;
		ui_dsai.pSetLayouts = ui_ls;
		if (g_vk.vkAllocateDescriptorSets(g_vk_state.device, &ui_dsai, g_vk_state.loading_accum_ui_desc) != VK_SUCCESS)
			return false;

		for (int i = 0; i < 2; i++)
		{
			VkDescriptorImageInfo dii = {};
			dii.sampler = g_vk_state.loading_accum_sampler;
			dii.imageView = g_vk_state.loading_accum_view[i];
			dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			VkWriteDescriptorSet wds = {};
			wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			wds.dstSet = g_vk_state.loading_accum_ui_desc[i];
			wds.dstBinding = 0;
			wds.descriptorCount = 1;
			wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			wds.pImageInfo = &dii;
			g_vk.vkUpdateDescriptorSets(g_vk_state.device, 1, &wds, 0, NULL);
		}
	}

	if (g_vk_state.loading_compose_pl == VK_NULL_HANDLE)
	{
		VkPushConstantRange pcr = {};
		pcr.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		pcr.offset = 0;
		pcr.size = 96;
		VkPipelineLayoutCreateInfo plci = {};
		plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		plci.setLayoutCount = 1;
		plci.pSetLayouts = &g_vk_state.loading_compose_dsl;
		plci.pushConstantRangeCount = 1;
		plci.pPushConstantRanges = &pcr;
		if (g_vk.vkCreatePipelineLayout(g_vk_state.device, &plci, NULL, &g_vk_state.loading_compose_pl) != VK_SUCCESS)
			return false;
	}

	if (g_vk_state.loading_compose_pipe == VK_NULL_HANDLE)
	{
		VkShaderModule vs = create_shader_module(k_postprocess_vert_spv, sizeof(k_postprocess_vert_spv));
		VkShaderModule fs = create_shader_module(k_loading_compose_frag_spv, sizeof(k_loading_compose_frag_spv));
		if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE)
		{
			if (vs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
			if (fs != VK_NULL_HANDLE) g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
			return false;
		}
		VkPipelineShaderStageCreateInfo stages[2] = {};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vs;
		stages[0].pName = "main";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = fs;
		stages[1].pName = "main";

		VkPipelineVertexInputStateCreateInfo vi = {};
		vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		VkPipelineInputAssemblyStateCreateInfo ia = {};
		ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo vp = {};
		vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		vp.viewportCount = 1;
		vp.scissorCount = 1;
		VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dyn = {};
		dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dyn.dynamicStateCount = 2;
		dyn.pDynamicStates = dyn_states;
		VkPipelineRasterizationStateCreateInfo rs = {};
		rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		rs.polygonMode = VK_POLYGON_MODE_FILL;
		rs.cullMode = VK_CULL_MODE_NONE;
		rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
		rs.lineWidth = 1.0f;
		VkPipelineMultisampleStateCreateInfo ms = {};
		ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineColorBlendAttachmentState att = {};
		att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		att.blendEnable = VK_FALSE;
		VkPipelineColorBlendStateCreateInfo cb = {};
		cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		cb.attachmentCount = 1;
		cb.pAttachments = &att;
		VkPipelineDepthStencilStateCreateInfo ds = {};
		ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

		VkGraphicsPipelineCreateInfo gpci = {};
		gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		gpci.stageCount = 2;
		gpci.pStages = stages;
		gpci.pVertexInputState = &vi;
		gpci.pInputAssemblyState = &ia;
		gpci.pViewportState = &vp;
		gpci.pDynamicState = &dyn;
		gpci.pRasterizationState = &rs;
		gpci.pMultisampleState = &ms;
		gpci.pColorBlendState = &cb;
		gpci.pDepthStencilState = &ds;
		gpci.layout = g_vk_state.loading_compose_pl;
		gpci.renderPass = g_vk_state.loading_accum_rp;
		VkResult res = g_vk.vkCreateGraphicsPipelines(g_vk_state.device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_vk_state.loading_compose_pipe);
		g_vk.vkDestroyShaderModule(g_vk_state.device, vs, NULL);
		g_vk.vkDestroyShaderModule(g_vk_state.device, fs, NULL);
		if (res != VK_SUCCESS) return false;
	}
	return true;
}

static void record_loading_compose_pass(VkCommandBuffer cmd, uint32_t fi, int cur_idx, int bg, int sp0, int sp1, int sweep, float const pc_data[24])
{
	int prev_idx = cur_idx ^ 1;
	auto safe_tex = [](int h) -> int {
		return (h >= VK_TEX_USER_FIRST && h < k_max_vk_textures && g_vk_state.textures[h].in_use) ? h : VK_TEX_BLACK;
	};
	int tex_ids[4] = { safe_tex(bg), safe_tex(sp0), safe_tex(sp1), safe_tex(sweep) };
	VkDescriptorImageInfo diis[5] = {};
	VkWriteDescriptorSet wds[5] = {};
	for (int b = 0; b < 4; b++)
	{
		diis[b].sampler = g_vk_state.textures[tex_ids[b]].sampler;
		diis[b].imageView = g_vk_state.textures[tex_ids[b]].view;
		diis[b].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	diis[4].sampler = g_vk_state.loading_accum_sampler;
	diis[4].imageView = g_vk_state.loading_accum_view[prev_idx];
	diis[4].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	for (uint32_t b = 0; b < 5; b++)
	{
		wds[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		wds[b].dstSet = g_vk_state.loading_compose_sets[fi];
		wds[b].dstBinding = b;
		wds[b].descriptorCount = 1;
		wds[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		wds[b].pImageInfo = &diis[b];
	}
	g_vk.vkUpdateDescriptorSets(g_vk_state.device, 5, wds, 0, NULL);

	VkRenderPassBeginInfo lrp = {};
	lrp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	lrp.renderPass = g_vk_state.loading_accum_rp;
	lrp.framebuffer = g_vk_state.loading_accum_fb[cur_idx];
	lrp.renderArea.extent = { (uint32_t)k_loading_accum_w, (uint32_t)k_loading_accum_h };
	g_vk.vkCmdBeginRenderPass(cmd, &lrp, VK_SUBPASS_CONTENTS_INLINE);

	VkViewport lvp = {};
	lvp.width = (float)k_loading_accum_w;
	lvp.height = (float)k_loading_accum_h;
	lvp.minDepth = 0.0f;
	lvp.maxDepth = 1.0f;
	VkRect2D lsc = {};
	lsc.extent = { (uint32_t)k_loading_accum_w, (uint32_t)k_loading_accum_h };
	g_vk.vkCmdSetViewport(cmd, 0, 1, &lvp);
	g_vk.vkCmdSetScissor(cmd, 0, 1, &lsc);
	g_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.loading_compose_pipe);
	g_vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk_state.loading_compose_pl, 0, 1, &g_vk_state.loading_compose_sets[fi], 0, NULL);
	g_vk.vkCmdPushConstants(cmd, g_vk_state.loading_compose_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 96, pc_data);
	g_vk.vkCmdDraw(cmd, 3, 1, 0, 0);
	g_vk.vkCmdEndRenderPass(cmd);
}

void vk_renderer_submit_ui_progress_loading(float progress, float elapsed_s, float alpha_scale, bool reset)
{
	if (!g_vk_state.initialized) return;
	float fw = (float)(g_vk_state.swapchain_extent.width ? g_vk_state.swapchain_extent.width : k_default_win_w);
	float fh = (float)(g_vk_state.swapchain_extent.height ? g_vk_state.swapchain_extent.height : k_default_win_h);
	if (reset)
	{
		g_vk_state.loading_spinner_start_s = -1.0f;
		g_vk_state.loading_accum_reset = true;
		g_vk_state.loading_last_tick_ms = GetTickCount();
	}
	emit_loading_screen_overlay_quads(fw, fh, progress, elapsed_s, alpha_scale, NULL, NULL, reset);
}

bool vk_renderer_is_loading_active(void)
{
	return g_vk_state.loading_active;
}

static void emit_loading_screen_overlay_quads(
	float fw,
	float fh,
	float progress,
	float elapsed_s,
	float alpha_scale,
	char const *map_name,
	char const *stage,
	bool force_reset)
{
	(void)map_name;
	(void)stage;
	if (alpha_scale <= 0.002f) return;
	if (progress < 0.0f) progress = 0.0f;
	if (progress > 1.0f) progress = 1.0f;
	if (alpha_scale > 1.0f) alpha_scale = 1.0f;

	auto is_tex_live = [](int h) -> bool {
		return h >= VK_TEX_USER_FIRST && h < k_max_vk_textures && g_vk_state.textures[h].in_use;
	};
	auto emit_tex_quad_uv = [&](int tex_vk, float qx0, float qy0, float qx1, float qy1,
		float u0, float v0, float u1, float v1, int blend, float a, float tint_a)
	{
		vk_ui_quad_cmd cmd = {};
		cmd.viewport_w = fw;
		cmd.viewport_h = fh;
		cmd.tex0_handle = tex_vk;
		cmd.flags = 1u;
		cmd.blend_mode = blend;
		cmd.tint0[0] = 1.0f; cmd.tint0[1] = 1.0f; cmd.tint0[2] = 1.0f; cmd.tint0[3] = tint_a;
		cmd.verts[0] = { qx0, qy0, u0, v0, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, a };
		cmd.verts[1] = { qx1, qy0, u1, v0, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, a };
		cmd.verts[2] = { qx1, qy1, u1, v1, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, a };
		cmd.verts[3] = { qx0, qy1, u0, v1, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, a };
		vk_renderer_submit_2d_quad(&cmd);
	};

	if (is_tex_live(g_vk_state.loading_tex[0]) && ensure_loading_accum_resources())
	{
		DWORD now_ms = GetTickCount();
		bool do_reset = force_reset || g_vk_state.loading_accum_reset;
		float dt_s = 1.0f / 30.0f;
		if (!do_reset && g_vk_state.loading_last_tick_ms != 0 && now_ms >= g_vk_state.loading_last_tick_ms)
		{
			dt_s = (float)(now_ms - g_vk_state.loading_last_tick_ms) * 0.001f;
		}
		g_vk_state.loading_last_tick_ms = now_ms;
		if (dt_s < 0.004f) dt_s = 0.004f;
		if (dt_s > 0.10f) dt_s = 0.10f;

		float dt_exp = dt_s * 30.0f;
		if (dt_exp < 0.25f) dt_exp = 0.25f;
		if (dt_exp > 2.5f) dt_exp = 2.5f;
		float accum_decay = do_reset ? 0.0f : powf(0.70f, dt_exp);
		float fresh_weight = (accum_decay > 0.001f) ? ((1.0f - accum_decay) / 0.30f) : 1.0f;

		float fade_out_alpha = 1.0f - progress * progress;
		if (fade_out_alpha < 0.0f) fade_out_alpha = 0.0f;
		if (fade_out_alpha > 1.0f) fade_out_alpha = 1.0f;
		float ticker_phase = 2.0f * progress - 1.0f;
		float ticker_fade = 1.0f - ticker_phase * ticker_phase;
		float blue_boost = ticker_fade * ticker_fade * 0.66f;
		if (blue_boost < 0.0f) blue_boost = 0.0f;
		if (blue_boost > 1.0f) blue_boost = 1.0f;
		float final_scale = 1.0f - (progress * progress * progress - 0.25f);
		if (final_scale < 0.0f) final_scale = 0.0f;
		if (final_scale > 1.0f) final_scale = 1.0f;

		if (progress > 0.15f && g_vk_state.loading_spinner_start_s < 0.0f)
		{
			g_vk_state.loading_spinner_start_s = elapsed_s;
		}

		int bg_h = g_vk_state.loading_tex[0];
		int sp0_h = g_vk_state.loading_tex[1];
		int sw_h = g_vk_state.loading_tex[3];
		float bg_w = (float)(g_vk_state.textures[bg_h].width > 0 ? g_vk_state.textures[bg_h].width : 1024);
		float bg_hpx = (float)(g_vk_state.textures[bg_h].height > 0 ? g_vk_state.textures[bg_h].height : 512);
		float sw_w = (is_tex_live(sw_h) && g_vk_state.textures[sw_h].width > 0) ? (float)g_vk_state.textures[sw_h].width : 2048.0f;
		float sp_w = (is_tex_live(sp0_h) && g_vk_state.textures[sp0_h].width > 0) ? (float)g_vk_state.textures[sp0_h].width : 512.0f;
		float sp_hpx = (is_tex_live(sp0_h) && g_vk_state.textures[sp0_h].height > 0) ? (float)g_vk_state.textures[sp0_h].height : 512.0f;

		float bg_u1 = (640.0f / bg_w) < 1.0f ? (640.0f / bg_w) : 1.0f;
		float bg_v1 = (480.0f / bg_hpx) < 1.0f ? (480.0f / bg_hpx) : 1.0f;
		float sweep_du = 640.0f / sw_w;
		float sweep_u0 = (1.0f - progress) * sweep_du;
		float aspect_fix = g_vk_state.ui_pillarbox ? 1.0f : ((fw / fh) / (4.0f / 3.0f));
		if (aspect_fix < 1.0f) aspect_fix = 1.0f;

		float *pc = g_vk_state.loading_compose_pc;
		memset(pc, 0, sizeof(g_vk_state.loading_compose_pc));
		pc[0] = progress;
		pc[1] = fade_out_alpha;
		pc[2] = blue_boost;
		pc[3] = final_scale;
		pc[4] = bg_u1;
		pc[5] = bg_v1;
		pc[6] = sweep_u0;
		pc[7] = sweep_du;
		for (int si = 0; si < 3; si++)
		{
			float sp_phase = 0.0f;
			if (g_vk_state.loading_spinner_start_s >= 0.0f)
			{
				sp_phase = elapsed_s - g_vk_state.loading_spinner_start_s;
				if (sp_phase < 0.0f) sp_phase = 0.0f;
				float ramp = (float)si * 0.5f + g_vk_state.loading_spinner_start_s * 1.1f;
				if (ramp > 0.0f)
				{
					if (ramp >= sp_phase)
						sp_phase = powf(sp_phase / ramp, 2.0f);
					else
						sp_phase = (sp_phase - ramp) / ramp * 2.0f + 1.0f;
				}
				else
				{
					sp_phase *= 2.0f;
				}
			}
			pc[8 + si] = sp_phase * (6.2831853f / 15.0f) * ((float)si + 1.0f) * 1.1f;
			pc[12 + si] = -sp_phase * (6.2831853f / 10.0f) * ((float)si + 1.0f) * 1.1f;
			float denom = 1.0f - progress * 0.7f;
			if (denom < 0.3f) denom = 0.3f;
			pc[16 + si] = (0.8f * 0.9f) / denom / (2.0f * progress * (float)si + 1.0f);
		}
		pc[11] = accum_decay;
		pc[15] = sp_w / 640.0f;
		pc[19] = sp_hpx / 480.0f;
		pc[20] = 0.05f;
		pc[21] = aspect_fix;
		pc[22] = fresh_weight;
		pc[23] = 1.0f;

		int cur_idx = g_vk_state.loading_accum_idx & 1;
		g_vk_state.loading_compose_cur_idx = cur_idx;
		g_vk_state.loading_compose_pending = true;

		/* 1. Accumulated Xbox background + spinners + blue-boost sweep + radial zoom blur */
		int accum_handle = (cur_idx == 0) ? k_loading_accum_tex_0 : k_loading_accum_tex_1;
		emit_tex_quad_uv(accum_handle, 0.0f, 0.0f, fw, fh, 0.0f, 0.0f, 1.0f, 1.0f,
			(alpha_scale >= 0.999f) ? VK_BLEND_OPAQUE : VK_BLEND_ALPHA, alpha_scale, 1.0f);

		/* 2. Authentic Halo 2 logo (512x64 DXT3, uniform scale, vertical offset -14px in 640x480 space) */
		float sy = fh / 480.0f;
		float sx_logo = g_vk_state.ui_pillarbox ? (fw / 640.0f) : sy;
		if (is_tex_live(g_vk_state.loading_tex[4]))
		{
			float lw = (float)g_vk_state.textures[g_vk_state.loading_tex[4]].width * sx_logo;
			float lh = (float)g_vk_state.textures[g_vk_state.loading_tex[4]].height * sy;
			float cx = fw * 0.5f;
			float cy = fh * 0.5f - 14.0f * sy;
			emit_tex_quad_uv(g_vk_state.loading_tex[4], cx - lw * 0.5f, cy - lh * 0.5f,
				cx + lw * 0.5f, cy + lh * 0.5f, 0.0f, 0.0f, 1.0f, 1.0f,
				VK_BLEND_ALPHA, fade_out_alpha * alpha_scale, 1.0f);
		}

		/* 3. Five scrolling Xbox ticker strips (exact rasterizer_xbox_fog.cpp table) */
		static int const k_ticker_offsets[5] = { 58, 64, -19, -22, 60 };
		static float const k_ticker_speeds[5] = { 0.01f, 0.03f, 0.05f, 0.08f, 0.02f };
		float virt_w = g_vk_state.ui_pillarbox ? 640.0f : (fw / sy);
		for (int ti = 0; ti < 5; ti++)
		{
			int tvk = g_vk_state.loading_tickers[ti];
			if (!is_tex_live(tvk)) continue;
			float tw = (float)(g_vk_state.textures[tvk].width > 0 ? g_vk_state.textures[tvk].width : 1024);
			float th = (float)(g_vk_state.textures[tvk].height > 0 ? g_vk_state.textures[tvk].height : 8);
			float y0 = (240.0f - (float)k_ticker_offsets[ti]) * sy;
			float y1 = y0 + th * sy;
			float u0 = -elapsed_s * k_ticker_speeds[ti];
			float u1 = u0 + virt_w / tw;
			emit_tex_quad_uv(tvk, 0.0f, y0, fw, y1, u0, 0.0f, u1, 1.0f,
				VK_BLEND_ALPHA, fade_out_alpha * alpha_scale, 2.0f);
		}
		return;
	}

	/* Clean deep cobalt-black cold-boot frame before mainmenu.map tags load (zero debug bar or text) */
	oh2_overlay_draw_rect(fw, fh, 0.0f, 0.0f, fw, fh, 0.008f, 0.016f, 0.040f, alpha_scale);
}

void vk_renderer_loading_begin(char const *map_name, char const *stage)
{
	DWORD now = GetTickCount();
	g_vk_state.loading_active = true;
	g_vk_state.loading_ready_to_finish = false;
	g_vk_state.loading_start_ms = now;
	g_vk_state.loading_ready_ms = 0;
	g_vk_state.loading_last_tick_ms = now;
	g_vk_state.loading_last_progress = 0.04f;
	g_vk_state.loading_visual_progress = 0.0f;
	g_vk_state.loading_spinner_start_s = -1.0f;
	g_vk_state.loading_accum_reset = true;
	g_vk_state.loading_fade_alpha = 1.0f;
	if (map_name && map_name[0])
	{
		_snprintf_s(g_vk_state.loading_map, sizeof(g_vk_state.loading_map), _TRUNCATE, "%s", map_name);
	}
	if (stage && stage[0])
	{
		_snprintf_s(g_vk_state.loading_stage, sizeof(g_vk_state.loading_stage), _TRUNCATE, "%s", stage);
	}
	g_vk_state.last_loading_present_ms = 0;
	vk_renderer_present_loading_screen(g_vk_state.loading_map, 0.04f, stage);
}

void vk_renderer_loading_update(char const *map_name, float progress, char const *stage)
{
	if (!g_vk_state.loading_active) return;
	if (map_name && map_name[0])
	{
		_snprintf_s(g_vk_state.loading_map, sizeof(g_vk_state.loading_map), _TRUNCATE, "%s", map_name);
	}
	if (stage && stage[0])
	{
		_snprintf_s(g_vk_state.loading_stage, sizeof(g_vk_state.loading_stage), _TRUNCATE, "%s", stage);
	}
	if (progress < 0.04f) progress = 0.04f;
	if (progress > 0.98f) progress = 0.98f;
	if (progress > g_vk_state.loading_last_progress) g_vk_state.loading_last_progress = progress;
	vk_renderer_present_loading_screen(g_vk_state.loading_map, g_vk_state.loading_last_progress, stage);
}

void vk_renderer_loading_mark_world_ready(void)
{
	if (!g_vk_state.loading_active || g_vk_state.loading_ready_to_finish) return;
	g_vk_state.loading_ready_to_finish = true;
	g_vk_state.loading_ready_ms = GetTickCount();
	g_vk_state.loading_last_progress = 1.0f;
	_snprintf_s(g_vk_state.loading_stage, sizeof(g_vk_state.loading_stage), _TRUNCATE, "READY");
	port_config const *cfg = port_get_config();
	if (cfg && (cfg->headless || cfg->max_frames > 0 || (cfg->screenshot_path && cfg->screenshot_path[0])))
	{
		g_vk_state.loading_active = false;
		g_vk_state.loading_fade_alpha = 0.0f;
	}
}

void vk_renderer_loading_end(void)
{
	g_vk_state.loading_active = false;
	g_vk_state.loading_ready_to_finish = false;
	g_vk_state.loading_fade_alpha = 0.0f;
}

void vk_renderer_present_loading_screen(char const *map_name, float progress, char const *stage)
{
	port_config const *cfg = port_get_config();
	if (!g_vk_state.initialized || (cfg && cfg->headless) ||
		!g_vk_state.hwnd || !IsWindow(g_vk_state.hwnd) || port_is_exit_requested()) return;
	/* Never trigger a swapchain present mid-frame (e.g. during streaming shared.map reads). */
	if (g_vk_state.in_frame || g_vk_state.window_minimized || IsIconic(g_vk_state.hwnd))
	{
		vk_renderer_pump_messages();
		return;
	}

	DWORD now = GetTickCount();
	if (progress > 0.0f && progress < 1.0f && g_vk_state.last_loading_present_ms != 0 &&
		(now - g_vk_state.last_loading_present_ms) < 16)
	{
		vk_renderer_pump_messages();
		return;
	}
	g_vk_state.last_loading_present_ms = now;
	vk_renderer_pump_messages();
	if (!g_vk_state.hwnd || !IsWindow(g_vk_state.hwnd) ||
		g_vk_state.window_minimized || IsIconic(g_vk_state.hwnd) || port_is_exit_requested())
	{
		return;
	}

	float fw = (float)(g_vk_state.swapchain_extent.width ? g_vk_state.swapchain_extent.width : k_default_win_w);
	float fh = (float)(g_vk_state.swapchain_extent.height ? g_vk_state.swapchain_extent.height : k_default_win_h);
	if (progress < 0.0f) progress = 0.0f;
	if (progress > 1.0f) progress = 1.0f;
	if (g_vk_state.loading_start_ms == 0) g_vk_state.loading_start_ms = now;
	float elapsed_s = (float)(now - g_vk_state.loading_start_ms) * 0.001f;

	std::vector<vk_ui_quad_cmd> saved_quads;
	std::vector<vk_ui_3d_pass> saved_ui3d;
	std::vector<vk_ui_cmd> saved_cmds;
	std::vector<vk_world_vertex> saved_wv;
	std::vector<uint32_t> saved_wi;
	std::vector<vk_ui_3d_pass> saved_wviews;
	int saved_active_ui3d = g_vk_state.active_ui_3d_pass;
	int saved_active_wv = g_vk_state.active_world_view;
	float saved_clear[3] = { g_vk_state.clear_color[0], g_vk_state.clear_color[1], g_vk_state.clear_color[2] };

	saved_quads.swap(g_vk_state.queued_quads);
	saved_ui3d.swap(g_vk_state.queued_ui_3d_passes);
	saved_cmds.swap(g_vk_state.queued_ui_cmds);
	saved_wv.swap(g_vk_state.queued_world_verts);
	saved_wi.swap(g_vk_state.queued_world_indices);
	saved_wviews.swap(g_vk_state.queued_world_views);
	g_vk_state.active_ui_3d_pass = -1;
	g_vk_state.active_world_view = -1;

	g_vk_state.clear_color[0] = 0.01f;
	g_vk_state.clear_color[1] = 0.025f;
	g_vk_state.clear_color[2] = 0.055f;

	char const *disp_map = (map_name && map_name[0]) ? map_name : g_vk_state.loading_map;
	emit_loading_screen_overlay_quads(fw, fh, progress, elapsed_s, 1.0f, disp_map, stage);

	vk_renderer_present(disp_map, 0, NULL);

	g_vk_state.queued_quads.swap(saved_quads);
	g_vk_state.queued_ui_3d_passes.swap(saved_ui3d);
	g_vk_state.queued_ui_cmds.swap(saved_cmds);
	g_vk_state.queued_world_verts.swap(saved_wv);
	g_vk_state.queued_world_indices.swap(saved_wi);
	g_vk_state.queued_world_views.swap(saved_wviews);
	g_vk_state.active_ui_3d_pass = saved_active_ui3d;
	g_vk_state.active_world_view = saved_active_wv;
	g_vk_state.clear_color[0] = saved_clear[0];
	g_vk_state.clear_color[1] = saved_clear[1];
	g_vk_state.clear_color[2] = saved_clear[2];
}

void vk_renderer_shutdown(void)
{
	if (g_vk_state.device != VK_NULL_HANDLE)
	{
		port_log("vulkan: peak_verts=%u/%u peak_indices=%u/%u dropped_draws=%llu samplers=%u",
			g_vk_state.peak_world_verts, (unsigned)k_max_world_vertices,
			g_vk_state.peak_world_indices, (unsigned)k_max_world_indices,
			(unsigned long long)g_vk_state.dropped_world_draws,
			(unsigned)g_vk_state.sampler_cache.size());
		if (g_vk_state.upload_open) vk_renderer_flush_uploads();
		g_vk.vkDeviceWaitIdle(g_vk_state.device);
		flush_upload_temp_buffers();
		flush_deferred_destroys(true);
		for (int i = 0; i < k_max_vk_textures; i++)
		{
			if (g_vk_state.textures[i].view != VK_NULL_HANDLE) g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.textures[i].view, NULL);
			if (g_vk_state.textures[i].image != VK_NULL_HANDLE) g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.textures[i].image, NULL);
			if (g_vk_state.textures[i].memory != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.textures[i].memory, NULL);
		}
		for (auto &kv : g_vk_state.sampler_cache)
		{
			if (kv.second != VK_NULL_HANDLE) g_vk.vkDestroySampler(g_vk_state.device, kv.second, NULL);
		}
		g_vk_state.sampler_cache.clear();
		if (g_vk_state.upload_fence != VK_NULL_HANDLE) g_vk.vkDestroyFence(g_vk_state.device, g_vk_state.upload_fence, NULL);
		for (int i = 0; i < k_max_frames_in_flight; i++)
		{
			if (g_vk_state.vb[i] != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, g_vk_state.vb[i], NULL);
			if (g_vk_state.vb_mem[i] != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.vb_mem[i], NULL);
			if (g_vk_state.world_vb[i] != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, g_vk_state.world_vb[i], NULL);
			if (g_vk_state.world_vb_mem[i] != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.world_vb_mem[i], NULL);
			if (g_vk_state.world_ib[i] != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, g_vk_state.world_ib[i], NULL);
			if (g_vk_state.world_ib_mem[i] != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.world_ib_mem[i], NULL);
			if (g_vk_state.world_ubo[i] != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, g_vk_state.world_ubo[i], NULL);
			if (g_vk_state.world_ubo_mem[i] != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.world_ubo_mem[i], NULL);
			if (g_vk_state.img_available[i] != VK_NULL_HANDLE) g_vk.vkDestroySemaphore(g_vk_state.device, g_vk_state.img_available[i], NULL);
			if (g_vk_state.render_finished[i] != VK_NULL_HANDLE) g_vk.vkDestroySemaphore(g_vk_state.device, g_vk_state.render_finished[i], NULL);
			if (g_vk_state.in_flight[i] != VK_NULL_HANDLE) g_vk.vkDestroyFence(g_vk_state.device, g_vk_state.in_flight[i], NULL);
		}
		if (g_vk_state.staging_mapped && g_vk_state.staging_mem != VK_NULL_HANDLE)
		{
			g_vk.vkUnmapMemory(g_vk_state.device, g_vk_state.staging_mem);
			g_vk_state.staging_mapped = NULL;
		}
		if (g_vk_state.staging_buf != VK_NULL_HANDLE) g_vk.vkDestroyBuffer(g_vk_state.device, g_vk_state.staging_buf, NULL);
		if (g_vk_state.staging_mem != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.staging_mem, NULL);
		g_vk_state.world_mat_cache.clear();
		if (g_vk_state.cmd_pool != VK_NULL_HANDLE) g_vk.vkDestroyCommandPool(g_vk_state.device, g_vk_state.cmd_pool, NULL);
		for (int m = 0; m < VK_WORLD_PIPELINE_COUNT; m++)
		{
			if (g_vk_state.world_pipelines[m] != VK_NULL_HANDLE) g_vk.vkDestroyPipeline(g_vk_state.device, g_vk_state.world_pipelines[m], NULL);
		}
		if (g_vk_state.world_pipeline_layout != VK_NULL_HANDLE) g_vk.vkDestroyPipelineLayout(g_vk_state.device, g_vk_state.world_pipeline_layout, NULL);
		if (g_vk_state.world_mat_desc_pool != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorPool(g_vk_state.device, g_vk_state.world_mat_desc_pool, NULL);
		if (g_vk_state.world_frame_desc_pool != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorPool(g_vk_state.device, g_vk_state.world_frame_desc_pool, NULL);
		if (g_vk_state.world_mat_desc_layout != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorSetLayout(g_vk_state.device, g_vk_state.world_mat_desc_layout, NULL);
		if (g_vk_state.world_frame_desc_layout != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorSetLayout(g_vk_state.device, g_vk_state.world_frame_desc_layout, NULL);
		for (int m = 0; m < VK_BLEND_COUNT; m++)
		{
			if (g_vk_state.pipelines[m] != VK_NULL_HANDLE) g_vk.vkDestroyPipeline(g_vk_state.device, g_vk_state.pipelines[m], NULL);
		}
		if (g_vk_state.pipeline_layout != VK_NULL_HANDLE) g_vk.vkDestroyPipelineLayout(g_vk_state.device, g_vk_state.pipeline_layout, NULL);
		if (g_vk_state.desc_pool != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorPool(g_vk_state.device, g_vk_state.desc_pool, NULL);
		if (g_vk_state.desc_set_layout != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorSetLayout(g_vk_state.device, g_vk_state.desc_set_layout, NULL);
		if (g_vk_state.post_composite_pipeline != VK_NULL_HANDLE) g_vk.vkDestroyPipeline(g_vk_state.device, g_vk_state.post_composite_pipeline, NULL);
		if (g_vk_state.post_blur_h_pipeline != VK_NULL_HANDLE) g_vk.vkDestroyPipeline(g_vk_state.device, g_vk_state.post_blur_h_pipeline, NULL);
		if (g_vk_state.post_pipeline_layout != VK_NULL_HANDLE) g_vk.vkDestroyPipelineLayout(g_vk_state.device, g_vk_state.post_pipeline_layout, NULL);
		if (g_vk_state.post_desc_pool != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorPool(g_vk_state.device, g_vk_state.post_desc_pool, NULL);
		if (g_vk_state.post_desc_layout != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorSetLayout(g_vk_state.device, g_vk_state.post_desc_layout, NULL);
		if (g_vk_state.post_sampler != VK_NULL_HANDLE) g_vk.vkDestroySampler(g_vk_state.device, g_vk_state.post_sampler, NULL);
		if (g_vk_state.shadow_pipeline != VK_NULL_HANDLE) g_vk.vkDestroyPipeline(g_vk_state.device, g_vk_state.shadow_pipeline, NULL);
		if (g_vk_state.shadow_pipeline_layout != VK_NULL_HANDLE) g_vk.vkDestroyPipelineLayout(g_vk_state.device, g_vk_state.shadow_pipeline_layout, NULL);
		if (g_vk_state.shadow_framebuffer != VK_NULL_HANDLE) g_vk.vkDestroyFramebuffer(g_vk_state.device, g_vk_state.shadow_framebuffer, NULL);
		if (g_vk_state.shadow_render_pass != VK_NULL_HANDLE) g_vk.vkDestroyRenderPass(g_vk_state.device, g_vk_state.shadow_render_pass, NULL);
		if (g_vk_state.shadow_sampler != VK_NULL_HANDLE) g_vk.vkDestroySampler(g_vk_state.device, g_vk_state.shadow_sampler, NULL);
		if (g_vk_state.shadow_view != VK_NULL_HANDLE) g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.shadow_view, NULL);
		if (g_vk_state.shadow_image != VK_NULL_HANDLE) g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.shadow_image, NULL);
		if (g_vk_state.shadow_memory != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.shadow_memory, NULL);
		if (g_vk_state.loading_compose_pipe != VK_NULL_HANDLE) g_vk.vkDestroyPipeline(g_vk_state.device, g_vk_state.loading_compose_pipe, NULL);
		if (g_vk_state.loading_compose_pl != VK_NULL_HANDLE) g_vk.vkDestroyPipelineLayout(g_vk_state.device, g_vk_state.loading_compose_pl, NULL);
		if (g_vk_state.loading_compose_pool != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorPool(g_vk_state.device, g_vk_state.loading_compose_pool, NULL);
		if (g_vk_state.loading_compose_dsl != VK_NULL_HANDLE) g_vk.vkDestroyDescriptorSetLayout(g_vk_state.device, g_vk_state.loading_compose_dsl, NULL);
		for (int i = 0; i < 2; i++)
		{
			if (g_vk_state.loading_accum_fb[i] != VK_NULL_HANDLE) g_vk.vkDestroyFramebuffer(g_vk_state.device, g_vk_state.loading_accum_fb[i], NULL);
			if (g_vk_state.loading_accum_view[i] != VK_NULL_HANDLE) g_vk.vkDestroyImageView(g_vk_state.device, g_vk_state.loading_accum_view[i], NULL);
			if (g_vk_state.loading_accum_img[i] != VK_NULL_HANDLE) g_vk.vkDestroyImage(g_vk_state.device, g_vk_state.loading_accum_img[i], NULL);
			if (g_vk_state.loading_accum_mem[i] != VK_NULL_HANDLE) g_vk.vkFreeMemory(g_vk_state.device, g_vk_state.loading_accum_mem[i], NULL);
		}
		if (g_vk_state.loading_accum_rp != VK_NULL_HANDLE) g_vk.vkDestroyRenderPass(g_vk_state.device, g_vk_state.loading_accum_rp, NULL);
		if (g_vk_state.loading_accum_sampler != VK_NULL_HANDLE) g_vk.vkDestroySampler(g_vk_state.device, g_vk_state.loading_accum_sampler, NULL);
		destroy_swapchain();
		if (g_vk_state.blur_render_pass != VK_NULL_HANDLE) g_vk.vkDestroyRenderPass(g_vk_state.device, g_vk_state.blur_render_pass, NULL);
		if (g_vk_state.scene_trans_render_pass != VK_NULL_HANDLE) g_vk.vkDestroyRenderPass(g_vk_state.device, g_vk_state.scene_trans_render_pass, NULL);
		if (g_vk_state.scene_render_pass != VK_NULL_HANDLE) g_vk.vkDestroyRenderPass(g_vk_state.device, g_vk_state.scene_render_pass, NULL);
		if (g_vk_state.render_pass != VK_NULL_HANDLE) g_vk.vkDestroyRenderPass(g_vk_state.device, g_vk_state.render_pass, NULL);
		g_vk.vkDestroyDevice(g_vk_state.device, NULL);
	}
	if (g_vk_state.surface != VK_NULL_HANDLE && g_vk_state.instance != VK_NULL_HANDLE)
	{
		g_vk.vkDestroySurfaceKHR(g_vk_state.instance, g_vk_state.surface, NULL);
	}
	if (g_vk_state.instance != VK_NULL_HANDLE)
	{
		g_vk.vkDestroyInstance(g_vk_state.instance, NULL);
	}
	if (g_vk_state.mouse_captured)
	{
		set_mouse_capture(g_vk_state.hwnd, false);
	}
	if (g_vk_state.hwnd)
	{
		DestroyWindow(g_vk_state.hwnd);
	}
	g_vk_state.swapchain_images.clear();
	g_vk_state.swapchain_views.clear();
	g_vk_state.framebuffers.clear();
	g_vk_state.world_mat_cache.clear();
	g_vk_state.queued_quads.clear();
	g_vk_state.queued_ui_3d_passes.clear();
	g_vk_state.queued_ui_cmds.clear();
	g_vk_state.active_ui_3d_pass = -1;
	g_vk_state.queued_world_verts.clear();
	g_vk_state.queued_world_indices.clear();
	g_vk_state.queued_world_views.clear();
	g_vk_state.active_world_view = -1;
	g_vk_state = vk_state{};
	vk_loader_shutdown();
}
