#include "options_overlay.h"
#include "config_toml.h"
#include "../networking/master_browser.h"
#include "../rasterizer/vulkan/vk_renderer.h"
#include "port/port_runtime.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

enum
{
	k_row_display_mode = 0,
	k_row_fov,
	k_row_crosshair,
	k_row_fps_cap,
	k_row_interp,
	k_row_sens,
	k_row_raw_mouse,
	k_row_invert_y,
	k_row_volume,
	k_row_mute,
	k_row_theater_rec,
	k_row_console,
	k_row_save,
	k_row_count
};

static bool oh2_theater_resolve_cfg_path(char *out, size_t cap)
{
	if (!out || cap == 0) return false;
	out[0] = '\0';
	char env_root[512] = "";
	DWORD rn = GetEnvironmentVariableA("HALO_THEATER_SHARED_ROOT", env_root, (DWORD)sizeof(env_root));
	if (rn > 0 && rn < sizeof(env_root))
	{
		_snprintf_s(out, cap, _TRUNCATE, "%s\\theater_config.toml", env_root);
		return true;
	}
	char local_app[512] = "";
	DWORD ln = GetEnvironmentVariableA("LOCALAPPDATA", local_app, (DWORD)sizeof(local_app));
	if (ln > 0 && ln < sizeof(local_app))
	{
		_snprintf_s(out, cap, _TRUNCATE, "%s\\FaberOnline\\Theater\\theater_config.toml", local_app);
		return true;
	}
	return false;
}

} // namespace

bool oh2_theater_get_auto_record(void)
{
	char path[600];
	if (!oh2_theater_resolve_cfg_path(path, sizeof(path))) return true;
	FILE *fp = fopen(path, "rb");
	if (!fp) return true;
	char line[512];
	bool val = true;
	while (fgets(line, (int)sizeof(line), fp))
	{
		char *hash = strchr(line, '#');
		if (hash) *hash = '\0';
		char *p = line;
		while (*p == ' ' || *p == '\t') p++;
		if (strncmp(p, "auto_record", 11) == 0 && (p[11] == ' ' || p[11] == '\t' || p[11] == '='))
		{
			char *eq = strchr(p, '=');
			if (eq)
			{
				eq++;
				while (*eq == ' ' || *eq == '\t' || *eq == '"' || *eq == '\'') eq++;
				val = !(eq[0] == '0' || eq[0] == 'f' || eq[0] == 'F' || eq[0] == 'n' || eq[0] == 'N');
			}
		}
	}
	fclose(fp);
	return val;
}

bool oh2_theater_set_auto_record(bool enabled)
{
	char path[600];
	if (!oh2_theater_resolve_cfg_path(path, sizeof(path))) return false;
	char dir[600];
	_snprintf_s(dir, sizeof(dir), _TRUNCATE, "%s", path);
	char *sl = strrchr(dir, '\\');
	if (sl) { *sl = '\0'; CreateDirectoryA(dir, NULL); }
	char lines[64][512];
	int count = 0;
	bool updated = false;
	bool has_hdr = false;
	FILE *fp = fopen(path, "rb");
	if (fp)
	{
		while (count < 64 && fgets(lines[count], (int)sizeof(lines[0]), fp))
		{
			char *p = lines[count];
			while (*p == ' ' || *p == '\t') p++;
			if (strstr(lines[count], "[theater]")) has_hdr = true;
			if (strncmp(p, "auto_record", 11) == 0 && (p[11] == ' ' || p[11] == '\t' || p[11] == '='))
			{
				_snprintf_s(lines[count], sizeof(lines[0]), _TRUNCATE, "auto_record = %s\n", enabled ? "true" : "false");
				updated = true;
			}
			count++;
		}
		fclose(fp);
	}
	fp = fopen(path, "wb");
	if (!fp) return false;
	if (count == 0)
	{
		fprintf(fp, "# FaberTheater configuration\n[theater]\nauto_record = %s\n", enabled ? "true" : "false");
	}
	else
	{
		for (int i = 0; i < count; i++) fputs(lines[i], fp);
		if (!updated)
		{
			if (!has_hdr) fprintf(fp, "\n[theater]\n");
			fprintf(fp, "auto_record = %s\n", enabled ? "true" : "false");
		}
	}
	fclose(fp);
	return true;
}

namespace {

static int const k_fps_steps[] = { 30, 60, 120, 144, 240, 0 };
static int const k_fps_step_count = (int)(sizeof(k_fps_steps) / sizeof(k_fps_steps[0]));

static void step_fps_cap(port_config *cfg, int dir)
{
	int cur = 0;
	for (int i = 0; i < k_fps_step_count; i++)
	{
		if (cfg->fps_cap == k_fps_steps[i]) { cur = i; break; }
	}
	cur = (cur + k_fps_step_count + dir) % k_fps_step_count;
	cfg->fps_cap = k_fps_steps[cur];
	cfg->fps_mode = (cfg->fps_cap == 60 || (cfg->fps_cap != 30 && cfg->frame_interpolation)) ? 60 : 30;
}

static float const k_fov_steps[] = { 0.0f, 60.0f, 70.0f, 78.0f, 85.0f, 90.0f, 100.0f, 110.0f, 120.0f };
static int const k_fov_step_count = (int)(sizeof(k_fov_steps) / sizeof(k_fov_steps[0]));

struct s_options_ui_state
{
	bool visible = false;
	int selected = 0;
	char status[128] = "";
	DWORD status_until_ms = 0;
};

static s_options_ui_state g_opt;

static void step_fov(port_config *cfg, int dir)
{
	int cur = 0;
	float best = 1e9f;
	for (int i = 0; i < k_fov_step_count; i++)
	{
		float d = fabsf(cfg->fov_degrees - k_fov_steps[i]);
		if (d < best) { best = d; cur = i; }
	}
	cur = std::max(0, std::min(k_fov_step_count - 1, cur + dir));
	cfg->fov_degrees = k_fov_steps[cur];
}

static void save_now(port_config *cfg)
{
	oh2_user_settings s;
	oh2_config_capture_from_port_config(cfg, &s);
	char const *path = cfg->config_path[0] ? cfg->config_path : "faberh2_user_data\\config.toml";
	if (oh2_config_save_file(path, s))
	{
		_snprintf_s(g_opt.status, sizeof(g_opt.status), _TRUNCATE, "SAVED!");
		port_log("options: saved settings to '%s'", path);
	}
	else
	{
		_snprintf_s(g_opt.status, sizeof(g_opt.status), _TRUNCATE, "SAVE FAILED");
	}
	g_opt.status_until_ms = GetTickCount() + 2500;
}

} // namespace

bool oh2_options_is_visible(void)
{
	return g_opt.visible;
}

void oh2_options_set_visible(bool visible)
{
	g_opt.visible = visible;
}

bool oh2_options_on_key(int vk_code)
{
	if (vk_code == VK_F10)
	{
		g_opt.visible = !g_opt.visible;
		return true;
	}
	if (!g_opt.visible) return false;
	if (vk_code == VK_ESCAPE)
	{
		g_opt.visible = false;
		return true;
	}
	if (vk_code == VK_UP)
	{
		g_opt.selected = (g_opt.selected + k_row_count - 1) % k_row_count;
		return true;
	}
	if (vk_code == VK_DOWN)
	{
		g_opt.selected = (g_opt.selected + 1) % k_row_count;
		return true;
	}
	port_config *cfg = port_get_config();
	if (!cfg) return true;

	int dir = 0;
	if (vk_code == VK_LEFT) dir = -1;
	else if (vk_code == VK_RIGHT) dir = 1;

	if (dir != 0)
	{
		switch (g_opt.selected)
		{
		case k_row_display_mode: cfg->fullscreen = !cfg->fullscreen; vk_renderer_set_fullscreen(cfg->fullscreen); break;
		case k_row_fov:       if (!cfg->xbox_authentic) step_fov(cfg, dir); break;
		case k_row_crosshair: if (!cfg->xbox_authentic) cfg->centered_crosshair = !cfg->centered_crosshair; break;
		case k_row_fps_cap:   if (!cfg->xbox_authentic) step_fps_cap(cfg, dir); break;
		case k_row_interp:    if (!cfg->xbox_authentic) { cfg->frame_interpolation = !cfg->frame_interpolation; cfg->fps_mode = (cfg->fps_cap == 60 || (cfg->fps_cap != 30 && cfg->frame_interpolation)) ? 60 : 30; } break;
		case k_row_sens:      cfg->mouse_sensitivity = std::max(0.2f, std::min(4.0f, cfg->mouse_sensitivity + 0.1f * dir)); break;
		case k_row_raw_mouse: cfg->raw_mouse_aim = !cfg->raw_mouse_aim; break;
		case k_row_invert_y:  cfg->invert_y = !cfg->invert_y; break;
		case k_row_volume:      cfg->master_volume = std::max(0.0f, std::min(1.0f, cfg->master_volume + 0.05f * dir)); break;
		case k_row_mute:        cfg->audio_mute = !cfg->audio_mute; break;
		case k_row_theater_rec: oh2_theater_set_auto_record(!oh2_theater_get_auto_record()); break;
		case k_row_console:     cfg->debug_console = !cfg->debug_console; break;
		default: break;
		}
		return true;
	}

	if (vk_code == VK_RETURN)
	{
		switch (g_opt.selected)
		{
		case k_row_display_mode: cfg->fullscreen = !cfg->fullscreen; vk_renderer_set_fullscreen(cfg->fullscreen); break;
		case k_row_crosshair: if (!cfg->xbox_authentic) cfg->centered_crosshair = !cfg->centered_crosshair; break;
		case k_row_fps_cap:   if (!cfg->xbox_authentic) step_fps_cap(cfg, 1); break;
		case k_row_interp:    if (!cfg->xbox_authentic) { cfg->frame_interpolation = !cfg->frame_interpolation; cfg->fps_mode = (cfg->fps_cap == 60 || (cfg->fps_cap != 30 && cfg->frame_interpolation)) ? 60 : 30; } break;
		case k_row_raw_mouse: cfg->raw_mouse_aim = !cfg->raw_mouse_aim; break;
		case k_row_invert_y:  cfg->invert_y = !cfg->invert_y; break;
		case k_row_mute:        cfg->audio_mute = !cfg->audio_mute; break;
		case k_row_theater_rec: oh2_theater_set_auto_record(!oh2_theater_get_auto_record()); break;
		case k_row_console:     cfg->debug_console = !cfg->debug_console; break;
		case k_row_save:        save_now(cfg); break;
		default: break;
		}
		return true;
	}
	return false;
}

void oh2_options_render_overlay(float viewport_w, float viewport_h)
{
	if (!g_opt.visible || !vk_renderer_is_initialized()) return;
	port_config const *cfg = port_get_config();
	if (!cfg) return;

	float pw = std::min(560.0f, viewport_w - 80.0f);
	float ph = 505.0f;
	float px = (viewport_w - pw) * 0.5f;
	float py = (viewport_h - ph) * 0.5f;

	oh2_overlay_draw_rect(viewport_w, viewport_h, px - 2, py - 2, pw + 4, ph + 4, 0.30f, 0.65f, 0.90f, 0.92f);
	oh2_overlay_draw_rect(viewport_w, viewport_h, px, py, pw, ph, 0.04f, 0.07f, 0.12f, 0.94f);
	oh2_overlay_draw_rect(viewport_w, viewport_h, px, py, pw, 40.0f, 0.08f, 0.18f, 0.30f, 0.96f);

	oh2_overlay_draw_text(viewport_w, viewport_h, px + 16.0f, py + 12.0f, 1.8f,
		cfg->xbox_authentic ? "XBOX AUTHENTIC OPTIONS (F10)" : "FABERH2 OPTIONS (F10)", 0.72f, 0.90f, 1.0f, 1.0f);
	oh2_overlay_draw_text(viewport_w, viewport_h, px + 16.0f, py + 50.0f, 1.3f,
		"UP/DOWN: SELECT | LEFT/RIGHT: ADJUST | ENTER: TOGGLE/SAVE", 0.60f, 0.72f, 0.85f, 1.0f);

	char fov_buf[32];
	if (cfg->xbox_authentic) _snprintf_s(fov_buf, sizeof(fov_buf), _TRUNCATE, "STOCK (XBOX 1:1)");
	else if (cfg->fov_degrees < 1.0f) _snprintf_s(fov_buf, sizeof(fov_buf), _TRUNCATE, "STOCK");
	else _snprintf_s(fov_buf, sizeof(fov_buf), _TRUNCATE, "%.0f DEG", cfg->fov_degrees);

	char sens_buf[32];
	_snprintf_s(sens_buf, sizeof(sens_buf), _TRUNCATE, "%.1f", cfg->mouse_sensitivity);

	char vol_buf[32];
	_snprintf_s(vol_buf, sizeof(vol_buf), _TRUNCATE, "%d%%", (int)(cfg->master_volume * 100.0f + 0.5f));

	char fps_buf[32];
	if (cfg->xbox_authentic) _snprintf_s(fps_buf, sizeof(fps_buf), _TRUNCATE, "30 FPS (XBOX 1:1)");
	else if (cfg->fps_cap <= 0) _snprintf_s(fps_buf, sizeof(fps_buf), _TRUNCATE, "UNCAPPED");
	else if (cfg->fps_cap == 30) _snprintf_s(fps_buf, sizeof(fps_buf), _TRUNCATE, "30 FPS (STOCK)");
	else _snprintf_s(fps_buf, sizeof(fps_buf), _TRUNCATE, "%d FPS", cfg->fps_cap);

	char const *labels[k_row_count] = {
		"DISPLAY MODE",
		"FOV OVERRIDE",
		"CROSSHAIR",
		"FPS CAP",
		"FRAME INTERPOLATION",
		"MOUSE SENSITIVITY",
		"RAW MOUSE AIM",
		"INVERT Y AXIS",
		"MASTER VOLUME",
		"MUTE AUDIO",
		"THEATER AUTO-RECORD",
		"DEBUG CONSOLE",
		"SAVE TO config.toml"
	};
	char const *values[k_row_count] = {
		cfg->fullscreen ? "BORDERLESS" : "WINDOWED",
		fov_buf,
		cfg->xbox_authentic ? "LOWERED (XBOX)" : (cfg->centered_crosshair ? "CENTERED" : "LOWERED (XBOX)"),
		fps_buf,
		cfg->xbox_authentic ? "OFF (XBOX 1:1)" : (cfg->frame_interpolation ? "ON" : "OFF"),
		sens_buf,
		cfg->raw_mouse_aim ? "ON" : "OFF",
		cfg->invert_y ? "ON" : "OFF",
		vol_buf,
		cfg->audio_mute ? "ON" : "OFF",
		oh2_theater_get_auto_record() ? "ON" : "OFF",
		cfg->debug_console ? "ON" : "OFF",
		(g_opt.status[0] && GetTickCount() < g_opt.status_until_ms) ? g_opt.status : "[ENTER]"
	};

	float ry = py + 82.0f;
	for (int i = 0; i < k_row_count; i++)
	{
		if (i == g_opt.selected)
		{
			oh2_overlay_draw_rect(viewport_w, viewport_h, px + 12.0f, ry - 4.0f, pw - 24.0f, 24.0f, 0.18f, 0.42f, 0.68f, 0.80f);
		}
		char line[128];
		_snprintf_s(line, sizeof(line), _TRUNCATE, "%-24s %s", labels[i], values[i]);
		oh2_overlay_draw_text(viewport_w, viewport_h, px + 22.0f, ry + 1.0f, 1.5f, line,
			(i == k_row_save) ? 0.45f : 0.94f,
			(i == k_row_save) ? 0.96f : 0.97f,
			(i == k_row_save) ? 0.55f : 1.0f,
			1.0f);
		ry += 31.0f;
	}
}
