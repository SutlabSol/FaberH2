#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "port_version.h"
#include "port/port_runtime.h"
#include "port/xiso_reader.h"
#include "../config/config_toml.h"
#include "../input/input_bindings.h"
#include "launcher_logic.h"

#pragma comment(lib, "comctl32.lib")

/* Minimal port_runtime shims required by shared config_toml.cpp & xiso_reader.cpp. */
static port_config g_dummy_cfg;
port_config *port_get_config(void) { return &g_dummy_cfg; }
void port_log(char const *format, ...)
{
	char buf[512];
	va_list args;
	va_start(args, format);
	_vsnprintf_s(buf, sizeof(buf), _TRUNCATE, format, args);
	va_end(args);
	OutputDebugStringA(buf);
	OutputDebugStringA("\n");
}

enum
{
	ID_TAB = 100,
	ID_BTN_LAUNCH = 101,
	ID_BTN_SAVE = 102,
	ID_BTN_STOCK = 103,
	ID_LBL_STATUS = 104,

	/* Tab 0: Play & Content */
	ID_EDT_GAMEDIR = 200,
	ID_BTN_BROWSE_GAME = 201,
	ID_BTN_EXTRACT_ISO = 202,
	ID_EDT_MCCDIR = 203,
	ID_BTN_BROWSE_MCC = 204,
	ID_EDT_VISTADIR = 205,
	ID_BTN_BROWSE_VISTA = 206,
	ID_CMB_MAP = 207,
	ID_CMB_DIFF = 208,
	ID_EDT_PLAYER = 209,
	ID_LBL_CONTENT_STATUS = 210,
	ID_PRG_EXTRACT = 211,

	/* Tab 1: Video & Performance */
	ID_CMB_RES = 300,
	ID_EDT_W = 301,
	ID_EDT_H = 302,
	ID_CHK_FULLSCREEN = 303,
	ID_CHK_VSYNC = 304,
	ID_CMB_FPS = 305,
	ID_CHK_INTERP = 306,
	ID_CMB_FOV = 307,
	ID_CHK_CENTERED_CROSSHAIR = 308,

	/* Tab 2: Controls & Rebinding */
	ID_EDT_SENS = 400,
	ID_CHK_RAWMOUSE = 401,
	ID_CHK_INVERTY = 402,
	ID_LV_KBM = 403,
	ID_BTN_BIND_PRI = 404,
	ID_BTN_BIND_SEC = 405,
	ID_BTN_RESET_KBM = 406,
	ID_CMB_PAD_SLOT = 407,
	ID_EDT_PAD_DZ = 408,
	ID_CHK_PAD_SWAPSTICKS = 409,
	ID_CHK_PAD_SWAPTRIG = 410,
	ID_CHK_PAD_INVY = 411,
	ID_CMB_PAD_PHYS = 412,
	ID_CMB_PAD_LOGI = 413,
	ID_BTN_PAD_APPLY = 414,
	ID_BTN_PAD_RESET = 415,

	/* Tab 3: Audio & Network */
	ID_EDT_VOL = 500,
	ID_CHK_MUTE = 501,
	ID_CHK_UTILITY_CACHE = 502,
	ID_CMB_NETMODE = 503,
	ID_EDT_PORT = 504,
	ID_CHK_CONSOLE = 505,
	ID_EDT_MASTER = 506,
	ID_EDT_ARES = 507,

	WM_EXTRACT_PROGRESS = WM_APP + 1,
	WM_EXTRACT_DONE = WM_APP + 2
};

struct s_res_preset { char const *label; int w, h; };
static s_res_preset const k_res_presets[] = {
	{ "640x480 (4:3 Stock Xbox)",   640, 480 },
	{ "1280x720 (16:9 HD)",        1280, 720 },
	{ "1920x1080 (16:9 Full HD)",  1920, 1080 },
	{ "2560x1440 (16:9 QHD)",      2560, 1440 },
	{ "2560x1080 (21:9 Ultrawide)",2560, 1080 },
	{ "3440x1440 (21:9 Ultrawide)",3440, 1440 },
	{ "3840x2160 (16:9 4K)",       3840, 2160 }
};

static int const k_fps_vals[] = { 30, 60, 120, 144, 240, 0 };
static char const *const k_fps_labels[] = {
	"30 FPS (Stock Xbox)",
	"60 FPS",
	"120 FPS",
	"144 FPS",
	"240 FPS",
	"Uncapped (0)"
};

static float const k_fov_vals[] = { 0.0f, 70.0f, 78.0f, 85.0f, 90.0f, 100.0f, 110.0f, 120.0f };
static char const *const k_fov_labels[] = {
	"Stock Xbox (0)", "70 deg", "78 deg", "85 deg", "90 deg", "100 deg", "110 deg", "120 deg"
};

struct s_map_item { char const *label; char const *map; };
static s_map_item const k_maps[] = {
	{ "Main Menu (Stock)",            "mainmenu" },
	{ "Campaign: 01a The Armory",     "01a_tutorial" },
	{ "Campaign: 01b Cairo Station",  "01b_spacestation" },
	{ "Campaign: 03a Outskirts",      "03a_oldmombasa" },
	{ "Campaign: 03b Metropolis",     "03b_newmombasa" },
	{ "Campaign: 04a The Arbiter",    "04a_gasgiant" },
	{ "Campaign: 04b The Oracle",     "04b_floodlab" },
	{ "Campaign: 05a Delta Halo",     "05a_deltaapproach" },
	{ "Campaign: 05b Regret",         "05b_deltatowers" },
	{ "Campaign: 06a Sacred Icon",    "06a_sentinelwalls" },
	{ "Campaign: 06b Quarantine Zone","06b_floodzone" },
	{ "Campaign: 07a Gravemind",      "07a_highcharity" },
	{ "Campaign: 07b Uprising",       "07b_forerunnership" },
	{ "Campaign: 08a High Charity",   "08a_deltacliffs" },
	{ "Campaign: 08b The Great Journey","08b_deltacontrol" },
	{ "MP: Lockout",                  "lockout" },
	{ "MP: Ascension",                "ascension" },
	{ "MP: Midship",                  "midship" },
	{ "MP: Coagulation",              "coagulation" },
	{ "MP: Zanzibar",                 "zanzibar" },
	{ "MP: Beaver Creek",             "beavercreek" },
	{ "MP: Ivory Tower",              "ivorytower" },
	{ "MP: Waterworks",               "waterworks" },
	{ "MP: Burial Mounds",            "burial_mounds" },
	{ "MP: Colossus",                 "colossus" },
	{ "MP: Headlong",                 "headlong" }
};

struct s_app_state
{
	HWND hwnd;
	HWND hTab;
	HWND hPages[4];
	HWND hStatus;
	HFONT hFont;
	HFONT hFontBold;
	oh2_user_settings settings;
	oh2_launch_options opts;
	int cur_pad_slot;
	bool extracting;
};
static s_app_state g_app = {};

static void set_status(char const *msg)
{
	if (g_app.hStatus) SetWindowTextA(g_app.hStatus, msg ? msg : "");
}

static bool get_exe_dir_launcher(char *out, size_t out_sz)
{
	char path[512] = "";
	DWORD n = GetModuleFileNameA(NULL, path, (DWORD)sizeof(path));
	if (n == 0 || n >= sizeof(path)) return false;
	char *sep = NULL;
	for (char *p = path; *p; p++) if (*p == '\\' || *p == '/') sep = p;
	if (!sep) return false;
	*sep = '\0';
	_snprintf_s(out, out_sz, _TRUNCATE, "%s", path);
	return true;
}

static void ensure_parent_dirs(char const *file_path)
{
	char tmp[512];
	_snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s", file_path);
	for (char *p = tmp; *p; p++)
	{
		if (*p == '\\' || *p == '/')
		{
			char s = *p; *p = '\0';
			if (p > tmp && !(p == tmp + 2 && tmp[1] == ':')) CreateDirectoryA(tmp, NULL);
			*p = s;
		}
	}
}

static void refresh_content_status(void)
{
	oh2_content_status st = oh2_launcher_probe_content(g_app.settings);
	char buf[256];
	_snprintf_s(buf, sizeof(buf), _TRUNCATE,
		"Detected:  Xbox Extracted: %s   |   MCC Halo 2: %s   |   Vista: %s",
		st.has_xbox_game_dir ? "READY" : "Not found",
		st.has_mcc_dir ? "READY" : "Not found",
		st.has_vista_dir ? "READY" : "Not found");
	SetDlgItemTextA(g_app.hPages[0], ID_LBL_CONTENT_STATUS, buf);
}

static void populate_kbm_list(void)
{
	HWND lv = GetDlgItem(g_app.hPages[2], ID_LV_KBM);
	if (!lv) return;
	ListView_DeleteAllItems(lv);
	for (int i = 0; i < k_oh2_bind_action_count; i++)
	{
		LVITEMA it = {};
		it.mask = LVIF_TEXT;
		it.iItem = i;
		it.pszText = (LPSTR)oh2_bind_action_label(i);
		ListView_InsertItem(lv, &it);
		ListView_SetItemText(lv, i, 1, (LPSTR)oh2_input_code_to_name(g_app.settings.kbm_bindings.primary[i]));
		ListView_SetItemText(lv, i, 2, (LPSTR)oh2_input_code_to_name(g_app.settings.kbm_bindings.secondary[i]));
	}
}

static void sync_pad_ui_from_state(void)
{
	HWND p = g_app.hPages[2];
	oh2_controller_bindings const &cb = g_app.settings.controller_bindings[g_app.cur_pad_slot];
	char buf[32];
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", cb.stick_deadzone);
	SetDlgItemTextA(p, ID_EDT_PAD_DZ, buf);
	CheckDlgButton(p, ID_CHK_PAD_SWAPSTICKS, cb.swap_sticks ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(p, ID_CHK_PAD_SWAPTRIG, cb.swap_triggers ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(p, ID_CHK_PAD_INVY, cb.invert_y_override ? BST_CHECKED : BST_UNCHECKED);
	int phys = (int)SendDlgItemMessageA(p, ID_CMB_PAD_PHYS, CB_GETCURSEL, 0, 0);
	if (phys < 0 || phys >= k_oh2_pad_btn_count) phys = 0;
	SendDlgItemMessageA(p, ID_CMB_PAD_LOGI, CB_SETCURSEL, (WPARAM)cb.button_map[phys], 0);
}

static void sync_ui_from_settings(void)
{
	oh2_user_settings const &s = g_app.settings;
	char buf[64];

	/* Tab 0 */
	SetDlgItemTextA(g_app.hPages[0], ID_EDT_GAMEDIR, s.game_dir);
	SetDlgItemTextA(g_app.hPages[0], ID_EDT_MCCDIR, s.mcc_dir);
	SetDlgItemTextA(g_app.hPages[0], ID_EDT_VISTADIR, s.vista_dir);
	SetDlgItemTextA(g_app.hPages[0], ID_EDT_PLAYER, s.player_name);
	refresh_content_status();

	/* Tab 1 */
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", s.width);
	SetDlgItemTextA(g_app.hPages[1], ID_EDT_W, buf);
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", s.height);
	SetDlgItemTextA(g_app.hPages[1], ID_EDT_H, buf);
	CheckDlgButton(g_app.hPages[1], ID_CHK_FULLSCREEN, s.fullscreen ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(g_app.hPages[1], ID_CHK_VSYNC, s.vsync ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(g_app.hPages[1], ID_CHK_INTERP, s.frame_interpolation ? BST_CHECKED : BST_UNCHECKED);
	int fps_sel = 0;
	for (size_t i = 0; i < sizeof(k_fps_vals) / sizeof(k_fps_vals[0]); i++)
		if (s.fps_cap == k_fps_vals[i]) fps_sel = (int)i;
	SendDlgItemMessageA(g_app.hPages[1], ID_CMB_FPS, CB_SETCURSEL, fps_sel, 0);
	int fov_sel = 0;
	for (size_t i = 0; i < sizeof(k_fov_vals) / sizeof(k_fov_vals[0]); i++)
		if (fabs(s.fov_degrees - k_fov_vals[i]) < 0.5f) fov_sel = (int)i;
	SendDlgItemMessageA(g_app.hPages[1], ID_CMB_FOV, CB_SETCURSEL, fov_sel, 0);
	CheckDlgButton(g_app.hPages[1], ID_CHK_CENTERED_CROSSHAIR, s.centered_crosshair ? BST_CHECKED : BST_UNCHECKED);

	/* Tab 2 */
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%.2f", s.mouse_sensitivity);
	SetDlgItemTextA(g_app.hPages[2], ID_EDT_SENS, buf);
	CheckDlgButton(g_app.hPages[2], ID_CHK_RAWMOUSE, s.raw_mouse_aim ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(g_app.hPages[2], ID_CHK_INVERTY, s.invert_y ? BST_CHECKED : BST_UNCHECKED);
	populate_kbm_list();
	sync_pad_ui_from_state();

	/* Tab 3 */
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", (int)(s.master_volume * 100.0f + 0.5f));
	SetDlgItemTextA(g_app.hPages[3], ID_EDT_VOL, buf);
	CheckDlgButton(g_app.hPages[3], ID_CHK_MUTE, s.mute ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(g_app.hPages[3], ID_CHK_UTILITY_CACHE, s.utility_drive_cache ? BST_CHECKED : BST_UNCHECKED);
	SendDlgItemMessageA(g_app.hPages[3], ID_CMB_NETMODE, CB_SETCURSEL, strcmp(s.network_compat_mode, "profile") == 0 ? 1 : 0, 0);
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "%u", (unsigned)s.listen_port);
	SetDlgItemTextA(g_app.hPages[3], ID_EDT_PORT, buf);
	CheckDlgButton(g_app.hPages[3], ID_CHK_CONSOLE, s.debug_console ? BST_CHECKED : BST_UNCHECKED);
	SetDlgItemTextA(g_app.hPages[3], ID_EDT_MASTER, s.master_url);
	SetDlgItemTextA(g_app.hPages[3], ID_EDT_ARES, s.ares_url);
}

static void sync_settings_from_ui(void)
{
	oh2_user_settings &s = g_app.settings;
	char buf[512];

	GetDlgItemTextA(g_app.hPages[0], ID_EDT_GAMEDIR, s.game_dir, sizeof(s.game_dir));
	GetDlgItemTextA(g_app.hPages[0], ID_EDT_MCCDIR, s.mcc_dir, sizeof(s.mcc_dir));
	GetDlgItemTextA(g_app.hPages[0], ID_EDT_VISTADIR, s.vista_dir, sizeof(s.vista_dir));
	GetDlgItemTextA(g_app.hPages[0], ID_EDT_PLAYER, s.player_name, sizeof(s.player_name));
	int msel = (int)SendDlgItemMessageA(g_app.hPages[0], ID_CMB_MAP, CB_GETCURSEL, 0, 0);
	if (msel >= 0 && msel < (int)(sizeof(k_maps) / sizeof(k_maps[0])))
		_snprintf_s(g_app.opts.initial_map, sizeof(g_app.opts.initial_map), _TRUNCATE, "%s", k_maps[msel].map);
	g_app.opts.difficulty = (int)SendDlgItemMessageA(g_app.hPages[0], ID_CMB_DIFF, CB_GETCURSEL, 0, 0);

	GetDlgItemTextA(g_app.hPages[1], ID_EDT_W, buf, sizeof(buf)); s.width = atoi(buf);
	GetDlgItemTextA(g_app.hPages[1], ID_EDT_H, buf, sizeof(buf)); s.height = atoi(buf);
	s.fullscreen = (IsDlgButtonChecked(g_app.hPages[1], ID_CHK_FULLSCREEN) == BST_CHECKED);
	s.vsync = (IsDlgButtonChecked(g_app.hPages[1], ID_CHK_VSYNC) == BST_CHECKED);
	s.frame_interpolation = (IsDlgButtonChecked(g_app.hPages[1], ID_CHK_INTERP) == BST_CHECKED);
	int fps_sel = (int)SendDlgItemMessageA(g_app.hPages[1], ID_CMB_FPS, CB_GETCURSEL, 0, 0);
	if (fps_sel >= 0 && fps_sel < (int)(sizeof(k_fps_vals) / sizeof(k_fps_vals[0])))
		s.fps_cap = k_fps_vals[fps_sel];
	int fov_sel = (int)SendDlgItemMessageA(g_app.hPages[1], ID_CMB_FOV, CB_GETCURSEL, 0, 0);
	if (fov_sel >= 0 && fov_sel < (int)(sizeof(k_fov_vals) / sizeof(k_fov_vals[0])))
		s.fov_degrees = k_fov_vals[fov_sel];
	s.centered_crosshair = (IsDlgButtonChecked(g_app.hPages[1], ID_CHK_CENTERED_CROSSHAIR) == BST_CHECKED);

	GetDlgItemTextA(g_app.hPages[2], ID_EDT_SENS, buf, sizeof(buf)); s.mouse_sensitivity = (float)atof(buf);
	s.raw_mouse_aim = (IsDlgButtonChecked(g_app.hPages[2], ID_CHK_RAWMOUSE) == BST_CHECKED);
	s.invert_y = (IsDlgButtonChecked(g_app.hPages[2], ID_CHK_INVERTY) == BST_CHECKED);
	oh2_controller_bindings &cb = s.controller_bindings[g_app.cur_pad_slot];
	GetDlgItemTextA(g_app.hPages[2], ID_EDT_PAD_DZ, buf, sizeof(buf)); cb.stick_deadzone = atoi(buf);
	cb.swap_sticks = (IsDlgButtonChecked(g_app.hPages[2], ID_CHK_PAD_SWAPSTICKS) == BST_CHECKED);
	cb.swap_triggers = (IsDlgButtonChecked(g_app.hPages[2], ID_CHK_PAD_SWAPTRIG) == BST_CHECKED);
	cb.invert_y_override = (IsDlgButtonChecked(g_app.hPages[2], ID_CHK_PAD_INVY) == BST_CHECKED);
	oh2_controller_bindings_clamp(&cb);

	GetDlgItemTextA(g_app.hPages[3], ID_EDT_VOL, buf, sizeof(buf)); s.master_volume = (float)atoi(buf) / 100.0f;
	s.mute = (IsDlgButtonChecked(g_app.hPages[3], ID_CHK_MUTE) == BST_CHECKED);
	s.utility_drive_cache = (IsDlgButtonChecked(g_app.hPages[3], ID_CHK_UTILITY_CACHE) == BST_CHECKED);
	int nm = (int)SendDlgItemMessageA(g_app.hPages[3], ID_CMB_NETMODE, CB_GETCURSEL, 0, 0);
	_snprintf_s(s.network_compat_mode, sizeof(s.network_compat_mode), _TRUNCATE, "%s", (nm == 1) ? "profile" : "retail");
	GetDlgItemTextA(g_app.hPages[3], ID_EDT_PORT, buf, sizeof(buf)); s.listen_port = (uint16_t)atoi(buf);
	s.debug_console = (IsDlgButtonChecked(g_app.hPages[3], ID_CHK_CONSOLE) == BST_CHECKED);
	GetDlgItemTextA(g_app.hPages[3], ID_EDT_MASTER, s.master_url, sizeof(s.master_url));
	GetDlgItemTextA(g_app.hPages[3], ID_EDT_ARES, s.ares_url, sizeof(s.ares_url));
}

static bool save_config_now(void)
{
	sync_settings_from_ui();
	ensure_parent_dirs(g_app.opts.config_path);
	bool ok = oh2_config_save_file(g_app.opts.config_path, g_app.settings);
	set_status(ok ? "Settings saved to config.toml." : "Failed to save config.toml!");
	refresh_content_status();
	return ok;
}

static bool browse_folder(HWND parent, char const *title, char *out, size_t out_sz)
{
	BROWSEINFOA bi = {};
	bi.hwndOwner = parent;
	bi.lpszTitle = title;
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
	if (!pidl) return false;
	bool ok = (out_sz >= MAX_PATH) && (SHGetPathFromIDListA(pidl, out) != FALSE);
	CoTaskMemFree(pidl);
	return ok;
}

/* Interactive modal input capture dialog for KBM rebinding */
struct s_capture_ctx { int32_t captured; bool done; };
static LRESULT CALLBACK capture_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM)
{
	s_capture_ctx *ctx = (s_capture_ctx *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
	if (ctx)
	{
		if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
		{
			if (wp == VK_ESCAPE) { ctx->captured = -1; ctx->done = true; DestroyWindow(hwnd); return 0; }
			if (wp == VK_BACK) { ctx->captured = OH2_INPUT_NONE; ctx->done = true; DestroyWindow(hwnd); return 0; }
			ctx->captured = (int32_t)wp;
			ctx->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		if (msg == WM_LBUTTONDOWN) { ctx->captured = OH2_INPUT_MOUSE_LMB; ctx->done = true; DestroyWindow(hwnd); return 0; }
		if (msg == WM_RBUTTONDOWN) { ctx->captured = OH2_INPUT_MOUSE_RMB; ctx->done = true; DestroyWindow(hwnd); return 0; }
		if (msg == WM_MBUTTONDOWN) { ctx->captured = OH2_INPUT_MOUSE_MMB; ctx->done = true; DestroyWindow(hwnd); return 0; }
		if (msg == WM_XBUTTONDOWN)
		{
			ctx->captured = (GET_XBUTTON_WPARAM(wp) == XBUTTON1) ? OH2_INPUT_MOUSE_4 : OH2_INPUT_MOUSE_5;
			ctx->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		if (msg == WM_MOUSEWHEEL)
		{
			ctx->captured = (GET_WHEEL_DELTA_WPARAM(wp) > 0) ? OH2_INPUT_WHEEL_UP : OH2_INPUT_WHEEL_DOWN;
			ctx->done = true;
			DestroyWindow(hwnd);
			return 0;
		}
		if (msg == WM_CLOSE) { ctx->captured = -1; ctx->done = true; }
	}
	return DefWindowProcA(hwnd, msg, wp, 0);
}

static int32_t run_capture_dialog(HWND parent, char const *action_label)
{
	static bool reg = false;
	if (!reg)
	{
		WNDCLASSEXA wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = capture_wndproc;
		wc.hInstance = GetModuleHandleA(NULL);
		wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
		wc.lpszClassName = "OpenH2CaptureDlg";
		RegisterClassExA(&wc);
		reg = true;
	}
	s_capture_ctx ctx = { -1, false };
	char title[128];
	_snprintf_s(title, sizeof(title), _TRUNCATE, "Bind: %s", action_label);
	RECT pr = {};
	GetWindowRect(parent, &pr);
	HWND dlg = CreateWindowExA(WS_EX_DLGMODALFRAME, "OpenH2CaptureDlg", title,
		WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
		pr.left + 140, pr.top + 180, 380, 120, parent, NULL, GetModuleHandleA(NULL), NULL);
	SetWindowLongPtrA(dlg, GWLP_USERDATA, (LONG_PTR)&ctx);
	CreateWindowExA(0, "STATIC",
		"Press any key, mouse button, or scroll wheel...\n(ESC = cancel, Backspace = clear)",
		WS_CHILD | WS_VISIBLE | SS_CENTER, 16, 22, 340, 50, dlg, NULL, GetModuleHandleA(NULL), NULL);
	EnableWindow(parent, FALSE);
	MSG msg;
	while (!ctx.done && GetMessageA(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}
	EnableWindow(parent, TRUE);
	SetForegroundWindow(parent);
	return ctx.captured;
}

struct s_extract_args { char iso[512]; char dest[512]; };
static bool launcher_extract_cb(xiso_extract_progress const *p, void *)
{
	int pct = (p->bytes_total > 0) ? (int)((p->bytes_done * 100ULL) / p->bytes_total) : 0;
	PostMessageA(g_app.hwnd, WM_EXTRACT_PROGRESS, (WPARAM)pct, 0);
	return true;
}
static DWORD WINAPI launcher_extract_thread(LPVOID raw)
{
	s_extract_args *a = (s_extract_args *)raw;
	char err[256] = "";
	bool ok = xiso_extract_all(a->iso, a->dest, launcher_extract_cb, NULL, err, sizeof(err));
	char *msg = _strdup(ok ? "Xbox ISO extraction complete!" : (err[0] ? err : "Extraction failed."));
	PostMessageA(g_app.hwnd, WM_EXTRACT_DONE, ok ? 1 : 0, (LPARAM)msg);
	delete a;
	return 0;
}

static HWND add_ctrl(HWND parent, char const *cls, char const *text, DWORD style, int x, int y, int w, int h, int id, HFONT font)
{
	HWND hw = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
	if (font) SendMessageA(hw, WM_SETFONT, (WPARAM)font, TRUE);
	return hw;
}

static LRESULT CALLBACK page_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_COMMAND || msg == WM_NOTIFY)
	{
		return SendMessageA(g_app.hwnd, msg, wp, lp);
	}
	return DefWindowProcA(hwnd, msg, wp, lp);
}

static void show_tab(int idx)
{
	for (int i = 0; i < 4; i++) ShowWindow(g_app.hPages[i], (i == idx) ? SW_SHOW : SW_HIDE);
}

static void launch_game(void)
{
	if (!save_config_now()) return;
	char exe_path[512];
	_snprintf_s(exe_path, sizeof(exe_path), _TRUNCATE, "%s\\openh2.exe", g_app.opts.exe_dir);
	std::string args = oh2_launcher_build_args(g_app.opts, g_app.settings);
	std::string cmd = "\"" + std::string(exe_path) + "\" " + args;
	STARTUPINFOA si = { sizeof(si) };
	PROCESS_INFORMATION pi = {};
	std::vector<char> mutable_cmd(cmd.begin(), cmd.end());
	mutable_cmd.push_back('\0');
	if (!CreateProcessA(exe_path, mutable_cmd.data(), NULL, NULL, FALSE, 0, NULL, g_app.opts.exe_dir, &si, &pi))
	{
		set_status("Failed to launch openh2.exe! Make sure it is in the same folder.");
		return;
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	set_status("Launched openh2.exe.");
}

static LRESULT CALLBACK main_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
	case WM_EXTRACT_PROGRESS:
		SendDlgItemMessageA(g_app.hPages[0], ID_PRG_EXTRACT, PBM_SETPOS, wp, 0);
		return 0;
	case WM_EXTRACT_DONE:
	{
		g_app.extracting = false;
		char *text = (char *)lp;
		set_status(text ? text : "Done.");
		if (text) free(text);
		if (wp == 1)
		{
			char def_game[512];
			oh2_launcher_default_paths(g_app.opts.exe_dir, NULL, 0, def_game, sizeof(def_game));
			_snprintf_s(g_app.settings.game_dir, sizeof(g_app.settings.game_dir), _TRUNCATE, "%s", def_game);
			SetDlgItemTextA(g_app.hPages[0], ID_EDT_GAMEDIR, def_game);
			save_config_now();
		}
		EnableWindow(GetDlgItem(g_app.hPages[0], ID_BTN_EXTRACT_ISO), TRUE);
		return 0;
	}
	case WM_NOTIFY:
	{
		NMHDR *nm = (NMHDR *)lp;
		if (nm && nm->idFrom == ID_TAB && nm->code == TCN_SELCHANGE)
		{
			show_tab(TabCtrl_GetCurSel(g_app.hTab));
		}
		return 0;
	}
	case WM_COMMAND:
	{
		int id = LOWORD(wp);
		int code = HIWORD(wp);
		if (id == ID_BTN_SAVE) { save_config_now(); return 0; }
		if (id == ID_BTN_LAUNCH) { launch_game(); return 0; }
		if (id == ID_BTN_STOCK)
		{
			oh2_launcher_apply_preset("stock_xbox", &g_app.settings);
			sync_ui_from_settings();
			set_status("Reset all desktop options to stock Xbox defaults (Save to apply).");
			return 0;
		}
		if (id == ID_BTN_BROWSE_GAME)
		{
			char dir[512] = "";
			if (browse_folder(hwnd, "Select extracted Xbox Halo 2 folder (contains maps\\mainmenu.map)", dir, sizeof(dir)))
			{
				SetDlgItemTextA(g_app.hPages[0], ID_EDT_GAMEDIR, dir);
				_snprintf_s(g_app.settings.game_dir, sizeof(g_app.settings.game_dir), _TRUNCATE, "%s", dir);
				refresh_content_status();
			}
			return 0;
		}
		if (id == ID_BTN_BROWSE_MCC)
		{
			char dir[512] = "";
			if (browse_folder(hwnd, "Select MCC Halo 2 folder", dir, sizeof(dir)))
			{
				SetDlgItemTextA(g_app.hPages[0], ID_EDT_MCCDIR, dir);
				_snprintf_s(g_app.settings.mcc_dir, sizeof(g_app.settings.mcc_dir), _TRUNCATE, "%s", dir);
				refresh_content_status();
			}
			return 0;
		}
		if (id == ID_BTN_BROWSE_VISTA)
		{
			char dir[512] = "";
			if (browse_folder(hwnd, "Select Halo 2 Vista installation folder", dir, sizeof(dir)))
			{
				SetDlgItemTextA(g_app.hPages[0], ID_EDT_VISTADIR, dir);
				_snprintf_s(g_app.settings.vista_dir, sizeof(g_app.settings.vista_dir), _TRUNCATE, "%s", dir);
				refresh_content_status();
			}
			return 0;
		}
		if (id == ID_BTN_EXTRACT_ISO && !g_app.extracting)
		{
			char iso[512] = "";
			OPENFILENAMEA ofn = { sizeof(ofn) };
			ofn.hwndOwner = hwnd;
			ofn.lpstrFilter = "Xbox ISO Images (*.iso;*.xiso)\0*.iso;*.xiso\0All Files\0*.*\0";
			ofn.lpstrFile = iso;
			ofn.nMaxFile = sizeof(iso);
			ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
			if (GetOpenFileNameA(&ofn))
			{
				s_extract_args *args = new s_extract_args();
				_snprintf_s(args->iso, sizeof(args->iso), _TRUNCATE, "%s", iso);
				oh2_launcher_default_paths(g_app.opts.exe_dir, NULL, 0, args->dest, sizeof(args->dest));
				g_app.extracting = true;
				EnableWindow(GetDlgItem(g_app.hPages[0], ID_BTN_EXTRACT_ISO), FALSE);
				SendDlgItemMessageA(g_app.hPages[0], ID_PRG_EXTRACT, PBM_SETPOS, 0, 0);
				set_status("Extracting Xbox ISO to game_data...");
				CloseHandle(CreateThread(NULL, 0, launcher_extract_thread, args, 0, NULL));
			}
			return 0;
		}
		if (id == ID_CMB_RES && code == CBN_SELCHANGE)
		{
			int sel = (int)SendDlgItemMessageA(g_app.hPages[1], ID_CMB_RES, CB_GETCURSEL, 0, 0);
			if (sel >= 0 && sel < (int)(sizeof(k_res_presets) / sizeof(k_res_presets[0])))
			{
				char b[16];
				_snprintf_s(b, sizeof(b), _TRUNCATE, "%d", k_res_presets[sel].w);
				SetDlgItemTextA(g_app.hPages[1], ID_EDT_W, b);
				_snprintf_s(b, sizeof(b), _TRUNCATE, "%d", k_res_presets[sel].h);
				SetDlgItemTextA(g_app.hPages[1], ID_EDT_H, b);
			}
			return 0;
		}
		if (id == ID_BTN_BIND_PRI || id == ID_BTN_BIND_SEC)
		{
			HWND lv = GetDlgItem(g_app.hPages[2], ID_LV_KBM);
			int row = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
			if (row < 0 || row >= k_oh2_bind_action_count)
			{
				set_status("Select an action in the list first.");
				return 0;
			}
			int32_t c = run_capture_dialog(hwnd, oh2_bind_action_label(row));
			if (c >= 0)
			{
				if (id == ID_BTN_BIND_PRI) g_app.settings.kbm_bindings.primary[row] = c;
				else g_app.settings.kbm_bindings.secondary[row] = c;
				populate_kbm_list();
				set_status("Binding updated (Save to persist).");
			}
			return 0;
		}
		if (id == ID_BTN_RESET_KBM)
		{
			oh2_kbm_bindings_defaults(&g_app.settings.kbm_bindings);
			populate_kbm_list();
			set_status("KBM bindings reset to defaults.");
			return 0;
		}
		if (id == ID_CMB_PAD_SLOT && code == CBN_SELCHANGE)
		{
			sync_settings_from_ui();
			g_app.cur_pad_slot = (int)SendDlgItemMessageA(g_app.hPages[2], ID_CMB_PAD_SLOT, CB_GETCURSEL, 0, 0);
			if (g_app.cur_pad_slot < 0 || g_app.cur_pad_slot >= k_oh2_controller_slot_count) g_app.cur_pad_slot = 0;
			sync_pad_ui_from_state();
			return 0;
		}
		if (id == ID_CMB_PAD_PHYS && code == CBN_SELCHANGE)
		{
			sync_pad_ui_from_state();
			return 0;
		}
		if (id == ID_BTN_PAD_APPLY)
		{
			int phys = (int)SendDlgItemMessageA(g_app.hPages[2], ID_CMB_PAD_PHYS, CB_GETCURSEL, 0, 0);
			int logi = (int)SendDlgItemMessageA(g_app.hPages[2], ID_CMB_PAD_LOGI, CB_GETCURSEL, 0, 0);
			if (phys >= 0 && phys < k_oh2_pad_btn_count && logi >= 0 && logi < k_oh2_pad_btn_count)
			{
				g_app.settings.controller_bindings[g_app.cur_pad_slot].button_map[phys] = (uint8_t)logi;
				set_status("Controller button remap applied (Save to persist).");
			}
			return 0;
		}
		if (id == ID_BTN_PAD_RESET)
		{
			oh2_controller_bindings_defaults(&g_app.settings.controller_bindings[g_app.cur_pad_slot]);
			sync_pad_ui_from_state();
			set_status("Selected player's controller bindings reset to stock Xbox.");
			return 0;
		}
		return 0;
	}
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR lpCmdLine, int nCmdShow)
{
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	SetDllDirectoryA("");
	if (!get_exe_dir_launcher(g_app.opts.exe_dir, sizeof(g_app.opts.exe_dir)))
		_snprintf_s(g_app.opts.exe_dir, sizeof(g_app.opts.exe_dir), _TRUNCATE, ".");
	char def_game[512];
	oh2_launcher_default_paths(g_app.opts.exe_dir,
		g_app.opts.config_path, sizeof(g_app.opts.config_path),
		def_game, sizeof(def_game));
	oh2_config_defaults(&g_app.settings);
	oh2_config_load_file(g_app.opts.config_path, &g_app.settings);

	/* Headless CLI validation path for automated smoke testing */
	if (lpCmdLine && strstr(lpCmdLine, "--validate-only") != NULL)
	{
		std::string s = oh2_config_serialize(g_app.settings);
		oh2_user_settings check;
		oh2_config_defaults(&check);
		if (!oh2_config_parse_string(s.c_str(), &check)) return 2;
		std::string args = oh2_launcher_build_args(g_app.opts, check);
		return args.empty() ? 3 : 0;
	}

	SetProcessDPIAware();
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS };
	InitCommonControlsEx(&icc);

	g_app.hFont = CreateFontA(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
	g_app.hFontBold = CreateFontA(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

	WNDCLASSEXA wc = { sizeof(wc) };
	wc.lpfnWndProc = main_wndproc;
	wc.hInstance = hInst;
	wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
	wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
	wc.lpszClassName = "OpenH2LauncherMain";
	RegisterClassExA(&wc);

	WNDCLASSEXA pwc = { sizeof(pwc) };
	pwc.lpfnWndProc = page_wndproc;
	pwc.hInstance = hInst;
	pwc.hCursor = LoadCursorA(NULL, IDC_ARROW);
	pwc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
	pwc.lpszClassName = "OpenH2LauncherPage";
	RegisterClassExA(&pwc);

	char title[128];
	_snprintf_s(title, sizeof(title), _TRUNCATE, "OpenH2 Launcher v%s (No Tag Injection)", OPENH2_VERSION_STRING);
	g_app.hwnd = CreateWindowExA(0, "OpenH2LauncherMain", title,
		WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
		CW_USEDEFAULT, CW_USEDEFAULT, 760, 560, NULL, NULL, hInst, NULL);

	g_app.hTab = CreateWindowExA(0, WC_TABCONTROLA, "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
		12, 12, 720, 444, g_app.hwnd, (HMENU)(INT_PTR)ID_TAB, hInst, NULL);
	SendMessageA(g_app.hTab, WM_SETFONT, (WPARAM)g_app.hFontBold, TRUE);
	char const *tabs[4] = { "Play & Content", "Video & Performance", "Controls & Rebinding", "Audio & Network" };
	for (int i = 0; i < 4; i++)
	{
		TCITEMA ti = {}; ti.mask = TCIF_TEXT; ti.pszText = (LPSTR)tabs[i];
		TabCtrl_InsertItem(g_app.hTab, i, &ti);
		g_app.hPages[i] = CreateWindowExA(0, "OpenH2LauncherPage", "", WS_CHILD,
			16, 42, 712, 408, g_app.hwnd, NULL, hInst, NULL);
	}

	/* --- Tab 0: Play & Content --- */
	HWND p0 = g_app.hPages[0];
	add_ctrl(p0, "STATIC", "Extracted Xbox Halo 2 Folder (game_dir):", 0, 16, 16, 360, 20, 0, g_app.hFontBold);
	add_ctrl(p0, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 16, 38, 440, 24, ID_EDT_GAMEDIR, g_app.hFont);
	add_ctrl(p0, "BUTTON", "Browse...", 0, 466, 38, 92, 24, ID_BTN_BROWSE_GAME, g_app.hFont);
	add_ctrl(p0, "BUTTON", "Extract ISO...", 0, 566, 38, 120, 24, ID_BTN_EXTRACT_ISO, g_app.hFont);
	add_ctrl(p0, PROGRESS_CLASSA, "", 0, 16, 68, 670, 14, ID_PRG_EXTRACT, g_app.hFont);

	add_ctrl(p0, "STATIC", "MCC Halo 2 Folder (mcc_dir):", 0, 16, 98, 360, 20, 0, g_app.hFontBold);
	add_ctrl(p0, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 16, 120, 542, 24, ID_EDT_MCCDIR, g_app.hFont);
	add_ctrl(p0, "BUTTON", "Browse...", 0, 566, 120, 120, 24, ID_BTN_BROWSE_MCC, g_app.hFont);

	add_ctrl(p0, "STATIC", "Halo 2 Vista Folder (vista_dir, optional):", 0, 16, 158, 360, 20, 0, g_app.hFontBold);
	add_ctrl(p0, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 16, 180, 542, 24, ID_EDT_VISTADIR, g_app.hFont);
	add_ctrl(p0, "BUTTON", "Browse...", 0, 566, 180, 120, 24, ID_BTN_BROWSE_VISTA, g_app.hFont);

	add_ctrl(p0, "STATIC", "", 0, 16, 222, 670, 22, ID_LBL_CONTENT_STATUS, g_app.hFont);

	add_ctrl(p0, "STATIC", "Start Map:", 0, 16, 266, 100, 20, 0, g_app.hFontBold);
	HWND cmbMap = add_ctrl(p0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 16, 288, 320, 260, ID_CMB_MAP, g_app.hFont);
	for (auto const &m : k_maps) SendMessageA(cmbMap, CB_ADDSTRING, 0, (LPARAM)m.label);
	SendMessageA(cmbMap, CB_SETCURSEL, 0, 0);

	add_ctrl(p0, "STATIC", "Campaign Difficulty:", 0, 356, 266, 150, 20, 0, g_app.hFontBold);
	HWND cmbDiff = add_ctrl(p0, "COMBOBOX", "", CBS_DROPDOWNLIST, 356, 288, 150, 120, ID_CMB_DIFF, g_app.hFont);
	SendMessageA(cmbDiff, CB_ADDSTRING, 0, (LPARAM)"Easy");
	SendMessageA(cmbDiff, CB_ADDSTRING, 0, (LPARAM)"Normal");
	SendMessageA(cmbDiff, CB_ADDSTRING, 0, (LPARAM)"Heroic");
	SendMessageA(cmbDiff, CB_ADDSTRING, 0, (LPARAM)"Legendary");
	SendMessageA(cmbDiff, CB_SETCURSEL, 1, 0);

	add_ctrl(p0, "STATIC", "Player Name:", 0, 526, 266, 150, 20, 0, g_app.hFontBold);
	add_ctrl(p0, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 526, 288, 160, 24, ID_EDT_PLAYER, g_app.hFont);
	add_ctrl(p0, "STATIC", "Note: OpenH2 never bundles game files or patches mainmenu.map.\nAll settings are stored externally in openh2_user_data\\config.toml.", 0, 16, 338, 670, 42, 0, g_app.hFont);

	/* --- Tab 1: Video & Performance --- */
	HWND p1 = g_app.hPages[1];
	add_ctrl(p1, "STATIC", "Resolution Preset:", 0, 16, 20, 160, 20, 0, g_app.hFontBold);
	HWND cmbRes = add_ctrl(p1, "COMBOBOX", "", CBS_DROPDOWNLIST, 16, 44, 280, 200, ID_CMB_RES, g_app.hFont);
	for (auto const &rp : k_res_presets) SendMessageA(cmbRes, CB_ADDSTRING, 0, (LPARAM)rp.label);
	SendMessageA(cmbRes, CB_SETCURSEL, 1, 0);
	add_ctrl(p1, "STATIC", "Width:", 0, 320, 20, 60, 20, 0, g_app.hFontBold);
	add_ctrl(p1, "EDIT", "", WS_BORDER | ES_NUMBER, 320, 44, 90, 24, ID_EDT_W, g_app.hFont);
	add_ctrl(p1, "STATIC", "Height:", 0, 430, 20, 60, 20, 0, g_app.hFontBold);
	add_ctrl(p1, "EDIT", "", WS_BORDER | ES_NUMBER, 430, 44, 90, 24, ID_EDT_H, g_app.hFont);

	add_ctrl(p1, "BUTTON", "Borderless Fullscreen (Alt+Enter in-game)", BS_AUTOCHECKBOX, 16, 92, 320, 24, ID_CHK_FULLSCREEN, g_app.hFont);
	add_ctrl(p1, "BUTTON", "Vertical Sync (VSync)", BS_AUTOCHECKBOX, 360, 92, 220, 24, ID_CHK_VSYNC, g_app.hFont);

	add_ctrl(p1, "STATIC", "Frame Rate Cap:", 0, 16, 140, 160, 20, 0, g_app.hFontBold);
	HWND cmbFps = add_ctrl(p1, "COMBOBOX", "", CBS_DROPDOWNLIST, 16, 164, 240, 180, ID_CMB_FPS, g_app.hFont);
	for (auto const *fl : k_fps_labels) SendMessageA(cmbFps, CB_ADDSTRING, 0, (LPARAM)fl);

	add_ctrl(p1, "STATIC", "Field of View (FOV Override):", 0, 300, 140, 220, 20, 0, g_app.hFontBold);
	HWND cmbFov = add_ctrl(p1, "COMBOBOX", "", CBS_DROPDOWNLIST, 300, 164, 220, 180, ID_CMB_FOV, g_app.hFont);
	for (auto const *fv : k_fov_labels) SendMessageA(cmbFov, CB_ADDSTRING, 0, (LPARAM)fv);

	add_ctrl(p1, "BUTTON", "Enable Continuous Sub-Tick Frame Interpolation (simulation stays locked at 30 Hz)", BS_AUTOCHECKBOX, 16, 214, 660, 24, ID_CHK_INTERP, g_app.hFont);
	add_ctrl(p1, "BUTTON", "Centered Crosshair (PC / MCC style; Stock Xbox uses Lowered Crosshair)", BS_AUTOCHECKBOX, 16, 242, 660, 24, ID_CHK_CENTERED_CROSSHAIR, g_app.hFont);
	add_ctrl(p1, "STATIC", "Stock Xbox parity mode uses 30 FPS cap, Interpolation OFF, Lowered Crosshair, and FOV = Stock Xbox (0).\nUltrawide (21:9 / 32:9) automatically adjusts projection while keeping UI hitboxes centered.", 0, 16, 276, 660, 44, 0, g_app.hFont);

	/* --- Tab 2: Controls & Rebinding --- */
	HWND p2 = g_app.hPages[2];
	add_ctrl(p2, "STATIC", "Mouse Sens (0.1-5.0):", 0, 16, 14, 150, 20, 0, g_app.hFontBold);
	add_ctrl(p2, "EDIT", "", WS_BORDER, 166, 12, 70, 22, ID_EDT_SENS, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Raw Mouse Aim", BS_AUTOCHECKBOX, 256, 12, 140, 22, ID_CHK_RAWMOUSE, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Invert Y Axis", BS_AUTOCHECKBOX, 410, 12, 120, 22, ID_CHK_INVERTY, g_app.hFont);

	HWND lv = add_ctrl(p2, WC_LISTVIEWA, "", LVS_REPORT | LVS_SINGLESEL | WS_BORDER | LVS_SHOWSELALWAYS,
		16, 44, 520, 226, ID_LV_KBM, g_app.hFont);
	ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
	LVCOLUMNA col = {}; col.mask = LVCF_TEXT | LVCF_WIDTH;
	col.pszText = (LPSTR)"Action"; col.cx = 230; ListView_InsertColumn(lv, 0, &col);
	col.pszText = (LPSTR)"Primary"; col.cx = 135; ListView_InsertColumn(lv, 1, &col);
	col.pszText = (LPSTR)"Secondary"; col.cx = 135; ListView_InsertColumn(lv, 2, &col);

	add_ctrl(p2, "BUTTON", "Bind Primary...", 0, 548, 44, 140, 28, ID_BTN_BIND_PRI, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Bind Secondary...", 0, 548, 80, 140, 28, ID_BTN_BIND_SEC, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Reset KBM Defaults", 0, 548, 124, 140, 28, ID_BTN_RESET_KBM, g_app.hFont);

	add_ctrl(p2, "STATIC", "Per-Player Controller Remap (outside Xbox profile saves):", 0, 16, 284, 420, 20, 0, g_app.hFontBold);
	HWND cmbPad = add_ctrl(p2, "COMBOBOX", "", CBS_DROPDOWNLIST, 16, 308, 160, 140, ID_CMB_PAD_SLOT, g_app.hFont);
	for (int i = 0; i < k_oh2_controller_slot_count; i++)
	{
		char pb[32]; _snprintf_s(pb, sizeof(pb), _TRUNCATE, "Player %d (Pad %d)", i + 1, i);
		SendMessageA(cmbPad, CB_ADDSTRING, 0, (LPARAM)pb);
	}
	SendMessageA(cmbPad, CB_SETCURSEL, 0, 0);
	add_ctrl(p2, "STATIC", "Deadzone:", 0, 190, 311, 70, 20, 0, g_app.hFont);
	add_ctrl(p2, "EDIT", "", WS_BORDER | ES_NUMBER, 260, 308, 66, 22, ID_EDT_PAD_DZ, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Swap Sticks", BS_AUTOCHECKBOX, 340, 308, 100, 22, ID_CHK_PAD_SWAPSTICKS, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Swap Triggers", BS_AUTOCHECKBOX, 446, 308, 114, 22, ID_CHK_PAD_SWAPTRIG, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Invert Y", BS_AUTOCHECKBOX, 566, 308, 90, 22, ID_CHK_PAD_INVY, g_app.hFont);

	add_ctrl(p2, "STATIC", "Physical:", 0, 16, 348, 60, 20, 0, g_app.hFont);
	HWND cmbPhys = add_ctrl(p2, "COMBOBOX", "", CBS_DROPDOWNLIST, 76, 344, 130, 200, ID_CMB_PAD_PHYS, g_app.hFont);
	add_ctrl(p2, "STATIC", "-> Logical:", 0, 216, 348, 70, 20, 0, g_app.hFont);
	HWND cmbLogi = add_ctrl(p2, "COMBOBOX", "", CBS_DROPDOWNLIST, 286, 344, 130, 200, ID_CMB_PAD_LOGI, g_app.hFont);
	for (int b = 0; b < k_oh2_pad_btn_count; b++)
	{
		SendMessageA(cmbPhys, CB_ADDSTRING, 0, (LPARAM)oh2_pad_btn_name(b));
		SendMessageA(cmbLogi, CB_ADDSTRING, 0, (LPARAM)oh2_pad_btn_name(b));
	}
	SendMessageA(cmbPhys, CB_SETCURSEL, 0, 0);
	add_ctrl(p2, "BUTTON", "Apply Map", 0, 428, 344, 100, 26, ID_BTN_PAD_APPLY, g_app.hFont);
	add_ctrl(p2, "BUTTON", "Reset Player", 0, 538, 344, 120, 26, ID_BTN_PAD_RESET, g_app.hFont);

	/* --- Tab 3: Audio & Network --- */
	HWND p3 = g_app.hPages[3];
	add_ctrl(p3, "STATIC", "Master Volume (0-100%):", 0, 16, 20, 180, 20, 0, g_app.hFontBold);
	add_ctrl(p3, "EDIT", "", WS_BORDER | ES_NUMBER, 200, 18, 70, 24, ID_EDT_VOL, g_app.hFont);
	add_ctrl(p3, "BUTTON", "Mute Audio", BS_AUTOCHECKBOX, 290, 18, 120, 24, ID_CHK_MUTE, g_app.hFont);
	add_ctrl(p3, "BUTTON", "Utility Drive Cache (X/Y/Z)", BS_AUTOCHECKBOX, 16, 56, 240, 24, ID_CHK_UTILITY_CACHE, g_app.hFont);
	add_ctrl(p3, "BUTTON", "Show Profile Debug Console", BS_AUTOCHECKBOX, 290, 56, 240, 24, ID_CHK_CONSOLE, g_app.hFont);

	add_ctrl(p3, "STATIC", "Network Compatibility Mode:", 0, 16, 108, 220, 20, 0, g_app.hFontBold);
	HWND cmbNet = add_ctrl(p3, "COMBOBOX", "", CBS_DROPDOWNLIST, 16, 132, 300, 100, ID_CMB_NETMODE, g_app.hFont);
	SendMessageA(cmbNet, CB_ADDSTRING, 0, (LPARAM)"Retail Xbox Shipping (Type 4 - Default)");
	SendMessageA(cmbNet, CB_ADDSTRING, 0, (LPARAM)"Sep27 Profile Fallback (Type 3)");
	add_ctrl(p3, "STATIC", "Listen Port (0=auto):", 0, 340, 108, 160, 20, 0, g_app.hFontBold);
	add_ctrl(p3, "EDIT", "", WS_BORDER | ES_NUMBER, 340, 132, 120, 24, ID_EDT_PORT, g_app.hFont);

	add_ctrl(p3, "STATIC", "Optional Post-1.0 Services (leave blank for stock Xbox / System Link):", 0, 16, 190, 540, 20, 0, g_app.hFontBold);
	add_ctrl(p3, "STATIC", "Master Server URL:", 0, 16, 218, 160, 20, 0, g_app.hFont);
	add_ctrl(p3, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 180, 216, 480, 24, ID_EDT_MASTER, g_app.hFont);
	add_ctrl(p3, "STATIC", "Ares Live API URL:", 0, 16, 254, 160, 20, 0, g_app.hFont);
	add_ctrl(p3, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 180, 252, 480, 24, ID_EDT_ARES, g_app.hFont);

	/* Bottom bar */
	g_app.hStatus = add_ctrl(g_app.hwnd, "STATIC", "Ready. Direct openh2.exe launch also reads config.toml.", 0, 16, 474, 340, 36, ID_LBL_STATUS, g_app.hFont);
	add_ctrl(g_app.hwnd, "BUTTON", "Stock Xbox Defaults", 0, 362, 474, 144, 34, ID_BTN_STOCK, g_app.hFont);
	add_ctrl(g_app.hwnd, "BUTTON", "Save Settings", 0, 514, 474, 102, 34, ID_BTN_SAVE, g_app.hFont);
	add_ctrl(g_app.hwnd, "BUTTON", "Launch OpenH2", BS_DEFPUSHBUTTON, 624, 474, 110, 34, ID_BTN_LAUNCH, g_app.hFontBold);

	sync_ui_from_settings();
	show_tab(0);
	ShowWindow(g_app.hwnd, nCmdShow);
	UpdateWindow(g_app.hwnd);

	MSG msg;
	while (GetMessageA(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}
	CoUninitialize();
	return 0;
}
