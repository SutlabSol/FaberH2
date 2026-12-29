#include "iso_setup_ui.h"
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#include "port/xiso_reader.h"
#include "port_version.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <string.h>

namespace {

struct s_headless_extract_state
{
	int last_bucket;
};

static bool headless_progress_cb(xiso_extract_progress const *p, void *user_data)
{
	s_headless_extract_state *st = (s_headless_extract_state *)user_data;
	double pct = p->bytes_total > 0 ? (100.0 * (double)p->bytes_done / (double)p->bytes_total) : 100.0;
	int bucket = (int)(pct / 5.0);
	if (bucket != st->last_bucket || p->bytes_done == p->bytes_total)
	{
		st->last_bucket = bucket;
		port_log("ISO extract: %.1f%% (%d/%d files, %.1f / %.1f MB) %s",
			pct,
			p->files_done,
			p->files_total,
			(double)p->bytes_done / (1024.0 * 1024.0),
			(double)p->bytes_total / (1024.0 * 1024.0),
			p->current_file);
	}
	return true;
}

struct s_ui_extract_state
{
	HWND hwnd;
	HWND btn_cancel;
	HFONT font_title;
	HFONT font_body;
	bool cancelled;
	char dest_dir[512];
	char last_file[260];
	DWORD last_paint_ms;
	xiso_extract_progress progress;
};

static void paint_extract_window(HWND hwnd, s_ui_extract_state *st)
{
	PAINTSTRUCT ps;
	HDC hdc = BeginPaint(hwnd, &ps);

	RECT rc;
	GetClientRect(hwnd, &rc);
	int w = rc.right - rc.left;
	int h = rc.bottom - rc.top;

	HDC mem = CreateCompatibleDC(hdc);
	HBITMAP bmp = CreateCompatibleBitmap(hdc, w > 0 ? w : 1, h > 0 ? h : 1);
	HGDIOBJ old_bmp = SelectObject(mem, bmp);

	HBRUSH bg = CreateSolidBrush(RGB(24, 28, 36));
	FillRect(mem, &rc, bg);
	DeleteObject(bg);

	SetBkMode(mem, TRANSPARENT);

	HGDIOBJ old_font = SelectObject(mem, st->font_title);
	SetTextColor(mem, RGB(232, 238, 248));
	RECT r_title = { 22, 18, w - 22, 46 };
	DrawTextA(mem, "Extracting Halo 2 (Xbox) game files...", -1, &r_title, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

	SelectObject(mem, st->font_body);
	SetTextColor(mem, RGB(166, 178, 196));
	char dest_line[600];
	_snprintf_s(dest_line, sizeof(dest_line), _TRUNCATE, "Destination: %s", st->dest_dir);
	RECT r_dest = { 22, 48, w - 22, 68 };
	DrawTextA(mem, dest_line, -1, &r_dest, DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS | DT_NOPREFIX);

	SetTextColor(mem, RGB(214, 222, 236));
	char file_line[340];
	_snprintf_s(file_line, sizeof(file_line), _TRUNCATE, "File: %s",
		st->progress.current_file[0] ? st->progress.current_file : "Preparing...");
	RECT r_file = { 22, 74, w - 22, 94 };
	DrawTextA(mem, file_line, -1, &r_file, DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS | DT_NOPREFIX);

	/* Progress bar */
	RECT bar = { 22, 104, w - 22, 130 };
	HBRUSH bar_bg = CreateSolidBrush(RGB(42, 49, 62));
	FillRect(mem, &bar, bar_bg);
	DeleteObject(bar_bg);

	double frac = st->progress.bytes_total > 0
		? ((double)st->progress.bytes_done / (double)st->progress.bytes_total)
		: 0.0;
	if (frac < 0.0) frac = 0.0;
	if (frac > 1.0) frac = 1.0;

	int fill_w = (int)((double)(bar.right - bar.left - 2) * frac);
	if (fill_w > 0)
	{
		RECT fill = { bar.left + 1, bar.top + 1, bar.left + 1 + fill_w, bar.bottom - 1 };
		HBRUSH br_fill = CreateSolidBrush(RGB(66, 150, 235));
		FillRect(mem, &fill, br_fill);
		DeleteObject(br_fill);
	}
	HBRUSH br_border = CreateSolidBrush(RGB(78, 92, 114));
	FrameRect(mem, &bar, br_border);
	DeleteObject(br_border);

	SetTextColor(mem, RGB(200, 210, 226));
	char stats[256];
	_snprintf_s(stats, sizeof(stats), _TRUNCATE,
		"%.1f%%   |   %.1f / %.1f MB   |   %d / %d files",
		frac * 100.0,
		(double)st->progress.bytes_done / (1024.0 * 1024.0),
		(double)st->progress.bytes_total / (1024.0 * 1024.0),
		st->progress.files_done,
		st->progress.files_total);
	RECT r_stats = { 22, 140, w - 120, 166 };
	DrawTextA(mem, stats, -1, &r_stats, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

	SelectObject(mem, old_font);
	BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
	SelectObject(mem, old_bmp);
	DeleteObject(bmp);
	DeleteDC(mem);
	EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK extract_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	s_ui_extract_state *st = (s_ui_extract_state *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
	switch (msg)
	{
	case WM_NCCREATE:
	{
		CREATESTRUCTA *cs = (CREATESTRUCTA *)lp;
		SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
		return TRUE;
	}
	case WM_COMMAND:
		if (LOWORD(wp) == IDCANCEL && st)
		{
			st->cancelled = true;
			EnableWindow(st->btn_cancel, FALSE);
			return 0;
		}
		break;
	case WM_CLOSE:
		if (st)
		{
			st->cancelled = true;
			if (st->btn_cancel) EnableWindow(st->btn_cancel, FALSE);
		}
		return 0;
	case WM_PAINT:
		if (st)
		{
			paint_extract_window(hwnd, st);
			return 0;
		}
		break;
	case WM_ERASEBKGND:
		return 1;
	}
	return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump_messages(void)
{
	MSG msg;
	while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
	{
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}
}

static bool ui_progress_cb(xiso_extract_progress const *p, void *user_data)
{
	s_ui_extract_state *st = (s_ui_extract_state *)user_data;
	st->progress = *p;
	pump_messages();

	DWORD now = GetTickCount();
	bool file_changed = strcmp(st->last_file, p->current_file) != 0;
	bool done = (p->bytes_total > 0 && p->bytes_done >= p->bytes_total);
	if (file_changed || done || (now - st->last_paint_ms) >= 50)
	{
		_snprintf_s(st->last_file, sizeof(st->last_file), _TRUNCATE, "%s", p->current_file);
		st->last_paint_ms = now;
		InvalidateRect(st->hwnd, NULL, FALSE);
		UpdateWindow(st->hwnd);
	}
	return !st->cancelled;
}

} // namespace

bool oh2_extract_iso_with_ui(
	char const *iso_path,
	char const *dest_dir,
	bool show_window,
	char *out_error,
	size_t out_error_size)
{
	if (!show_window)
	{
		s_headless_extract_state hst = { -1 };
		port_log("ISO extract: extracting '%s' -> '%s'", iso_path ? iso_path : "", dest_dir ? dest_dir : "");
		return xiso_extract_all(iso_path, dest_dir, headless_progress_cb, &hst, out_error, out_error_size);
	}

	HINSTANCE hinst = GetModuleHandleA(NULL);
	static char const *k_class_name = "OpenH2IsoExtractWnd";
	WNDCLASSA wc = {};
	wc.lpfnWndProc = extract_wnd_proc;
	wc.hInstance = hinst;
	wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
	wc.lpszClassName = k_class_name;
	RegisterClassA(&wc);

	s_ui_extract_state st;
	memset(&st, 0, sizeof(st));
	_snprintf_s(st.dest_dir, sizeof(st.dest_dir), _TRUNCATE, "%s", dest_dir ? dest_dir : "");
	st.font_title = CreateFontA(-18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
		DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
		DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
	st.font_body = CreateFontA(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
		DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
		DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");

	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
	RECT win_rc = { 0, 0, 560, 196 };
	AdjustWindowRect(&win_rc, style, FALSE);
	int ww = win_rc.right - win_rc.left;
	int wh = win_rc.bottom - win_rc.top;
	int sx = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2;
	int sy = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;

	char title[128];
	_snprintf_s(title, sizeof(title), _TRUNCATE, "FaberH2 v%s — First-Launch ISO Extraction", OPENH2_VERSION_STRING);
	st.hwnd = CreateWindowExA(
		0, k_class_name, title, style,
		sx > 0 ? sx : 100, sy > 0 ? sy : 100, ww, wh,
		NULL, NULL, hinst, &st);

	if (!st.hwnd)
	{
		if (st.font_title) DeleteObject(st.font_title);
		if (st.font_body) DeleteObject(st.font_body);
		UnregisterClassA(k_class_name, hinst);
		s_headless_extract_state hst = { -1 };
		return xiso_extract_all(iso_path, dest_dir, headless_progress_cb, &hst, out_error, out_error_size);
	}

	st.btn_cancel = CreateWindowExA(
		0, "BUTTON", "Cancel",
		WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
		450, 146, 88, 28,
		st.hwnd, (HMENU)(UINT_PTR)IDCANCEL, hinst, NULL);
	if (st.btn_cancel && st.font_body)
	{
		SendMessageA(st.btn_cancel, WM_SETFONT, (WPARAM)st.font_body, TRUE);
	}

	ShowWindow(st.hwnd, SW_SHOW);
	UpdateWindow(st.hwnd);
	pump_messages();

	port_log("ISO extract (UI): extracting '%s' -> '%s'", iso_path ? iso_path : "", dest_dir ? dest_dir : "");
	bool ok = xiso_extract_all(iso_path, dest_dir, ui_progress_cb, &st, out_error, out_error_size);

	DestroyWindow(st.hwnd);
	if (st.font_title) DeleteObject(st.font_title);
	if (st.font_body) DeleteObject(st.font_body);
	UnregisterClassA(k_class_name, hinst);
	return ok;
}

bool oh2_run_first_launch_iso_setup(
	char const *default_dest_dir,
	char *out_game_dir,
	size_t out_game_dir_size,
	char *out_mcc_dir,
	size_t out_mcc_dir_size)
{
	if (out_game_dir && out_game_dir_size > 0) out_game_dir[0] = '\0';
	if (out_mcc_dir && out_mcc_dir_size > 0) out_mcc_dir[0] = '\0';

	char intro[1024];
	_snprintf_s(intro, sizeof(intro), _TRUNCATE,
		"No extracted Halo 2 (Xbox) game files were found.\n\n"
		"FaberH2 will extract your Halo 2 Xbox ISO once into:\n"
		"  %s\n\n"
		"After extraction completes, the game runs directly from those extracted files "
		"and the ISO is no longer needed.\n\n"
		"Click OK to select your Halo 2 (Xbox) .iso file.",
		default_dest_dir ? default_dest_dir : "game_data");

	char cap[128];
	_snprintf_s(cap, sizeof(cap), _TRUNCATE, "FaberH2 v%s — First-Launch Setup", OPENH2_VERSION_STRING);
	bool xbox_auth = (port_get_config() && port_get_config()->xbox_authentic);

	int choice = IDYES;
	if (xbox_auth)
	{
		/* Strict Xbox Authentic mode: Xbox ISO only, never fall back to MCC. */
		char intro_auth[1024];
		_snprintf_s(intro_auth, sizeof(intro_auth), _TRUNCATE,
			"No extracted Halo 2 (Xbox) game files were found.\n\n"
			"Xbox Authentic mode requires a Halo 2 (Xbox) ISO.\n"
			"Files will be extracted once into:\n"
			"  %s\n\n"
			"Click OK to select your Halo 2 (Xbox) .iso file.",
			default_dest_dir ? default_dest_dir : "game_data");
		choice = (MessageBoxA(NULL, intro_auth, cap, MB_OKCANCEL | MB_ICONINFORMATION) == IDOK) ? IDYES : IDCANCEL;
	}
	else
	{
		char intro[1280];
		_snprintf_s(intro, sizeof(intro), _TRUNCATE,
			"No Halo 2 game files were found yet.\n\n"
			"FaberH2 supports BOTH Halo 2 (Xbox) AND Halo: MCC (Halo 2 Classic):\n\n"
			"  • YES  — Extract a Halo 2 (Xbox) .iso file once into:\n"
			"           %s\n"
			"  • NO   — Link an installed Halo: MCC (Halo 2 Classic) folder\n"
			"  • CANCEL — Exit setup",
			default_dest_dir ? default_dest_dir : "game_data");
		choice = MessageBoxA(NULL, intro, cap, MB_YESNOCANCEL | MB_ICONINFORMATION);
	}

	if (choice == IDYES)
	{
		for (;;)
		{
			char iso_buf[512] = "";
			OPENFILENAMEA ofn;
			memset(&ofn, 0, sizeof(ofn));
			ofn.lStructSize = sizeof(ofn);
			ofn.hwndOwner = NULL;
			ofn.lpstrFilter = "Halo 2 Xbox ISO (*.iso;*.xiso)\0*.iso;*.xiso\0All Files (*.*)\0*.*\0";
			ofn.lpstrFile = iso_buf;
			ofn.nMaxFile = sizeof(iso_buf);
			ofn.lpstrTitle = "Select Halo 2 (Xbox) ISO File";
			ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

			if (!GetOpenFileNameA(&ofn))
			{
				break;
			}

			char err[512] = "";
			if (oh2_extract_iso_with_ui(iso_buf, default_dest_dir, true, err, sizeof(err)))
			{
				if (out_game_dir && out_game_dir_size > 0)
				{
					_snprintf_s(out_game_dir, out_game_dir_size, _TRUNCATE, "%s", default_dest_dir);
				}
				return true;
			}

			if (strstr(err, "cancelled") != NULL)
			{
				break;
			}

			int retry = MessageBoxA(
				NULL,
				err[0] ? err : "Failed to extract the selected ISO file.",
				"FaberH2 — ISO Extraction Failed",
				MB_RETRYCANCEL | MB_ICONERROR);
			if (retry != IDRETRY)
			{
				break;
			}
		}
	}

	if (xbox_auth || choice == IDCANCEL)
	{
		return false;
	}

	/* Dual install: link Halo: MCC (Halo 2 Classic) either via auto-detect or file picker */
	char detected_mcc[512] = "";
	if (mcc_content_auto_detect(detected_mcc, sizeof(detected_mcc)))
	{
		char msg[1024];
		_snprintf_s(msg, sizeof(msg), _TRUNCATE,
			"An installed copy of Halo: MCC (Halo 2 Classic) was detected at:\n"
			"  %s\n\n"
			"Click YES to use this installation, or NO to browse manually.",
			detected_mcc);
		int use_det = MessageBoxA(NULL, msg, cap, MB_YESNOCANCEL | MB_ICONQUESTION);
		if (use_det == IDYES)
		{
			if (out_mcc_dir && out_mcc_dir_size > 0)
				_snprintf_s(out_mcc_dir, out_mcc_dir_size, _TRUNCATE, "%s", detected_mcc);
			return true;
		}
		if (use_det == IDCANCEL)
		{
			return false;
		}
	}

	/* Manual MCC folder pick: user selects mainmenu.map (or any .map) inside h2_maps_win64_dx11\ */
	for (;;)
	{
		char map_buf[512] = "";
		OPENFILENAMEA ofn;
		memset(&ofn, 0, sizeof(ofn));
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = NULL;
		ofn.lpstrFilter = "MCC Halo 2 Map (mainmenu.map;*.map)\0mainmenu.map;*.map\0All Files (*.*)\0*.*\0";
		ofn.lpstrFile = map_buf;
		ofn.nMaxFile = sizeof(map_buf);
		ofn.lpstrTitle = "Select mainmenu.map inside Halo MCC\\halo2\\h2_maps_win64_dx11";
		ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameA(&ofn))
		{
			return false;
		}
		char *sl = strrchr(map_buf, '\\');
		char *fsl = strrchr(map_buf, '/');
		if (fsl > sl) sl = fsl;
		if (sl) *sl = '\0';
		char norm_mcc[512] = "";
		mcc_strip_maps_subdir(map_buf, norm_mcc, sizeof(norm_mcc));
		if (norm_mcc[0] && mcc_content_initialize(norm_mcc))
		{
			if (out_mcc_dir && out_mcc_dir_size > 0)
				_snprintf_s(out_mcc_dir, out_mcc_dir_size, _TRUNCATE, "%s", norm_mcc);
			return true;
		}
		if (MessageBoxA(NULL,
			"Could not find Halo 2 Classic MCC files (h2_maps_win64_dx11\\mainmenu.map) in that folder.",
			"FaberH2 — Invalid MCC Folder", MB_RETRYCANCEL | MB_ICONERROR) != IDRETRY)
		{
			return false;
		}
	}
}
