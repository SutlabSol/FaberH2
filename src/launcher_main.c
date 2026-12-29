/*
 * HALO 2 (FaberH2) - FaberOnline Suite Native Launcher (v0.7.0)
 *
 * Enforces the FaberOnline Suite Exclusive Launch Gate (FABER_SUITE_GAMES_CONTRACT.md):
 *   - Must be launched by a live FaberOnline.exe (HALO_EXTERNAL_LAUNCHPAD=1 + valid PID).
 *   - Supports --check-gate (returns 78 standalone, 0 when launched from Suite).
 *   - Supports --smoke-test (validates gate, env vars, banner load, faberh2_engine.exe & maps).
 *   - Supports --xbox-authentic / --mode xbox (30 FPS, no interp, stock FOV) and --mode faberh2 (60 FPS + interp).
 *   - Loads 32-bit FaberOnlineLite.dll (ABI 1U) when present.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <wincodec.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_DIR_NAME   "FaberH2"
#define APP_SLUG       "faberh2"
#define APP_TITLE      "HALO 2"
#define APP_SUBTITLE   "FaberH2 - Native Halo 2 PC Port (Vulkan)"
#define APP_VERSION    "0.18.0"
#define APP_GAME_ID    2
#define APP_XBOX_EXE   "default.xbe"
#define APP_XBOX_SUB   "halo2_xbox"
#define APP_MCC_REL    "halo2\\h2_maps_win64_dx11"
#define APP_UPSTREAM   "Fork of OpenCommunityEdition/halo2 (AGPL-3.0)"
#define APP_FEATURES   "Vulkan renderer, Modern (60-240+/Uncapped FPS + interp + FaberOnline) & Xbox Authentic (TU1.5 1:1 30 FPS / stock FOV)"
#define APP_ACCENT     ((COLORREF)0x00FFA848)

#define IDC_BTN_TEST_CGNAT 1001
#define IDC_BTN_RETURN_HUB 1002
#define IDC_BTN_OPEN_MAPS  1003

struct app_state
{
	HBITMAP banner_bmp;
	int banner_w;
	int banner_h;
	int com_ok;
	char content_source[32];
	char data_dir[640];
	char xbox_dir[640];
	char mcc_dir[640];
	char relay_addr[160];
	char api_url[256];
	char blam_live_url[256];
	char join_session[32];
	int xbox_maps;
	int mcc_maps;
	int engine_ready;
	int xbox_xbe_ready;
	int xbox_authentic;
	char engine_exe_path[700];
	char resolved_game_dir[700];
	char gamertag[40];
	char cgnat_status[192];
	HWND hwnd;
};

static struct app_state g_st;

static int env_get(const char *name, char *out, size_t cap)
{
	DWORD n;
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	n = GetEnvironmentVariableA(name, out, (DWORD)cap);
	return (n > 0 && n < cap) ? 1 : 0;
}

static int check_suite_launch_gate(DWORD *out_pid)
{
	char lp[16], pid_s[32];
	DWORD pid, code = 0;
	HANDLE hp;

	if (out_pid) *out_pid = 0;
	if (!env_get("HALO_EXTERNAL_LAUNCHPAD", lp, sizeof(lp)) || strcmp(lp, "1") != 0)
		return 0;
	if (!env_get("HALO_SUITE_LAUNCH_PID", pid_s, sizeof(pid_s)) &&
		!env_get("HALO_FABERLIVE_OVERLAY_PID", pid_s, sizeof(pid_s)))
		return 0;
	pid = (DWORD)strtoul(pid_s, NULL, 10);
	if (pid == 0)
		return 0;
	hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!hp)
		return 0;
	if (!GetExitCodeProcess(hp, &code) || code != STILL_ACTIVE)
	{
		CloseHandle(hp);
		return 0;
	}
	{
		char img[MAX_PATH * 2];
		DWORD img_sz = (DWORD)sizeof(img);
		if (!QueryFullProcessImageNameA(hp, 0, img, &img_sz))
		{
			CloseHandle(hp);
			return 0;
		}
		{
			const char *base = strrchr(img, '\\');
			base = base ? (base + 1) : img;
			if (_stricmp(base, "FaberOnline.exe") != 0)
			{
				CloseHandle(hp);
				return 0;
			}
		}
	}
	CloseHandle(hp);
	if (out_pid) *out_pid = pid;
	return 1;
}

static int count_maps_in(const char *dir)
{
	char pat[700];
	WIN32_FIND_DATAA fd;
	HANDLE h;
	int cnt = 0;
	if (!dir || !dir[0]) return 0;
	snprintf(pat, sizeof(pat), "%s\\*.map", dir);
	h = FindFirstFileA(pat, &fd);
	if (h != INVALID_HANDLE_VALUE)
	{
		do
		{
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
				cnt++;
		} while (FindNextFileA(h, &fd));
		FindClose(h);
	}
	return cnt;
}

static void get_exe_dir(char *out, size_t cap)
{
	char full[640], *sl;
	DWORD n = GetModuleFileNameA(NULL, full, (DWORD)sizeof(full));
	if (n == 0 || n >= sizeof(full)) { snprintf(out, cap, "."); return; }
	sl = strrchr(full, '\\');
	if (sl) *sl = '\0';
	snprintf(out, cap, "%s", full);
}

static void load_banner_wic(void)
{
	char exe_dir[640], path[700];
	wchar_t wpath[700];
	IWICImagingFactory *fac = NULL;
	IWICBitmapDecoder *dec = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICFormatConverter *conv = NULL;
	UINT w = 0, h = 0;
	BITMAPINFO bmi;
	void *bits = NULL;
	HBITMAP hbmp = NULL;
	HRESULT hr;

	get_exe_dir(exe_dir, sizeof(exe_dir));
	snprintf(path, sizeof(path), "%s\\banner.jpg", exe_dir);
	if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
		snprintf(path, sizeof(path), "%s\\assets\\banner.jpg", exe_dir);
	if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
		return;
	if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 700))
		return;

	hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	if (SUCCEEDED(hr)) g_st.com_ok = 1;

	hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&fac);
	if (FAILED(hr) || !fac) return;
	hr = IWICImagingFactory_CreateDecoderFromFilename(fac, wpath, NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec);
	if (SUCCEEDED(hr) && dec)
		hr = IWICBitmapDecoder_GetFrame(dec, 0, &frame);
	if (SUCCEEDED(hr) && frame)
		hr = IWICImagingFactory_CreateFormatConverter(fac, &conv);
	if (SUCCEEDED(hr) && conv)
		hr = IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA,
			WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
	if (SUCCEEDED(hr) && conv)
		hr = IWICFormatConverter_GetSize(conv, &w, &h);
	if (SUCCEEDED(hr) && w > 0 && h > 0 && w <= 4096 && h <= 4096)
	{
		memset(&bmi, 0, sizeof(bmi));
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = (LONG)w;
		bmi.bmiHeader.biHeight = -(LONG)h;
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 32;
		bmi.bmiHeader.biCompression = BI_RGB;
		hbmp = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
		if (hbmp && bits)
		{
			UINT stride = w * 4;
			hr = IWICFormatConverter_CopyPixels(conv, NULL, stride, stride * h, (BYTE *)bits);
			if (SUCCEEDED(hr))
			{
				g_st.banner_bmp = hbmp;
				g_st.banner_w = (int)w;
				g_st.banner_h = (int)h;
				hbmp = NULL;
			}
			else
			{
				DeleteObject(hbmp);
			}
		}
	}
	if (conv) IWICFormatConverter_Release(conv);
	if (frame) IWICBitmapFrameDecode_Release(frame);
	if (dec) IWICBitmapDecoder_Release(dec);
	if (fac) IWICImagingFactory_Release(fac);
}

static void probe_cgnat_relay(void)
{
	char host[128] = "127.0.0.1";
	unsigned short port_a = 47800, port_b = 47801;
	const char *colon;
	WSADATA wsa;
	SOCKET sock;
	struct addrinfo hints, *res = NULL;
	char pstr[16];
	unsigned char req[12], rsp[64];
	fd_set rfds;
	struct timeval tv;
	int n, ok_a = 0, ok_b = 0;
	unsigned short pub_a = 0, pub_b = 0;
	char ip_a[32] = "";
	unsigned int nonce = (unsigned int)GetTickCount();

	if (BCryptGenRandom(NULL, (PUCHAR)&nonce, (ULONG)sizeof(nonce), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
		nonce = (unsigned int)(GetTickCount() ^ GetCurrentProcessId());
	if (g_st.relay_addr[0])
	{
		colon = strrchr(g_st.relay_addr, ':');
		if (colon && colon > g_st.relay_addr)
		{
			size_t hl = (size_t)(colon - g_st.relay_addr);
			if (hl >= sizeof(host)) hl = sizeof(host) - 1;
			memcpy(host, g_st.relay_addr, hl);
			host[hl] = '\0';
			port_a = (unsigned short)atoi(colon + 1);
			if (port_a == 0) port_a = 47800;
			port_b = (unsigned short)(port_a + 1);
		}
		else
		{
			snprintf(host, sizeof(host), "%s", g_st.relay_addr);
		}
	}

	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
	{
		snprintf(g_st.cgnat_status, sizeof(g_st.cgnat_status), "Winsock init failed.");
		return;
	}
	sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock == INVALID_SOCKET)
	{
		WSACleanup();
		snprintf(g_st.cgnat_status, sizeof(g_st.cgnat_status), "UDP socket open failed.");
		return;
	}

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	snprintf(pstr, sizeof(pstr), "%u", (unsigned)port_a);
	if (getaddrinfo(host, pstr, &hints, &res) == 0 && res)
	{
		struct sockaddr_storage expected_a;
		int expected_a_len = (int)res->ai_addrlen;
		memcpy(&expected_a, res->ai_addr, (size_t)expected_a_len);
		memcpy(req, "FTSQ", 4); memcpy(req + 4, &nonce, 4); memset(req + 8, 0, 4);
		sendto(sock, (const char *)req, 12, 0, res->ai_addr, (int)res->ai_addrlen);
		freeaddrinfo(res);
		FD_ZERO(&rfds); FD_SET(sock, &rfds);
		tv.tv_sec = 0; tv.tv_usec = 450000;
		if (select(0, &rfds, NULL, NULL, &tv) > 0)
		{
			struct sockaddr_storage from; int fl = (int)sizeof(from);
			n = recvfrom(sock, (char *)rsp, (int)sizeof(rsp), 0, (struct sockaddr *)&from, &fl);
			if (n >= 14 && fl == expected_a_len && memcmp(&from, &expected_a, (size_t)expected_a_len) == 0 &&
				memcmp(rsp, "FTSR", 4) == 0 && memcmp(rsp + 4, &nonce, 4) == 0)
			{
				ok_a = 1;
				snprintf(ip_a, sizeof(ip_a), "%u.%u.%u.%u", rsp[8], rsp[9], rsp[10], rsp[11]);
				pub_a = (unsigned short)(((unsigned)rsp[12] << 8) | rsp[13]);
			}
		}
	}
	if (ok_a)
	{
		nonce ^= 0x5A5A5A5AU;
		snprintf(pstr, sizeof(pstr), "%u", (unsigned)port_b);
		if (getaddrinfo(host, pstr, &hints, &res) == 0 && res)
		{
			struct sockaddr_storage expected_b;
			int expected_b_len = (int)res->ai_addrlen;
			memcpy(&expected_b, res->ai_addr, (size_t)expected_b_len);
			memcpy(req, "FTSQ", 4); memcpy(req + 4, &nonce, 4); memset(req + 8, 0, 4);
			sendto(sock, (const char *)req, 12, 0, res->ai_addr, (int)res->ai_addrlen);
			freeaddrinfo(res);
			FD_ZERO(&rfds); FD_SET(sock, &rfds);
			tv.tv_sec = 0; tv.tv_usec = 450000;
			if (select(0, &rfds, NULL, NULL, &tv) > 0)
			{
				struct sockaddr_storage from; int fl = (int)sizeof(from);
				n = recvfrom(sock, (char *)rsp, (int)sizeof(rsp), 0, (struct sockaddr *)&from, &fl);
				if (n >= 14 && fl == expected_b_len && memcmp(&from, &expected_b, (size_t)expected_b_len) == 0 &&
					memcmp(rsp, "FTSR", 4) == 0 && memcmp(rsp + 4, &nonce, 4) == 0)
				{
					ok_b = 1;
					pub_b = (unsigned short)(((unsigned)rsp[12] << 8) | rsp[13]);
				}
			}
		}
	}

	closesocket(sock);
	WSACleanup();

	if (!ok_a)
		snprintf(g_st.cgnat_status, sizeof(g_st.cgnat_status),
			"Relay %s:%u offline (start FaberRelay.exe for live NAT check; hole-punch ready).", host, (unsigned)port_a);
	else if (ok_b && pub_a != pub_b)
		snprintf(g_st.cgnat_status, sizeof(g_st.cgnat_status),
			"Symmetric CGNAT (%u vs %u) -> Tier 3 FTR1 Encrypted Relay Active.", (unsigned)pub_a, (unsigned)pub_b);
	else
		snprintf(g_st.cgnat_status, sizeof(g_st.cgnat_status),
			"Relay OK! Mapped %s:%u (Cone CGNAT / Hole-Punch Ready).", ip_a, (unsigned)pub_a);
}

static void launch_parent_faberonline(void)
{
	char exe_dir[640], rel[700], parent[700], cmd[896];
	DWORD attr;
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	get_exe_dir(exe_dir, sizeof(exe_dir));
	snprintf(rel, sizeof(rel), "%s\\..\\..\\FaberOnline.exe", exe_dir);
	if (GetFullPathNameA(rel, (DWORD)sizeof(parent), parent, NULL) > 0 &&
		(attr = GetFileAttributesA(parent)) != INVALID_FILE_ATTRIBUTES &&
		!(attr & FILE_ATTRIBUTE_DIRECTORY))
	{
		memset(&si, 0, sizeof(si));
		memset(&pi, 0, sizeof(pi));
		si.cb = sizeof(si);
		snprintf(cmd, sizeof(cmd), "\"%s\" --launch %s", parent, APP_SLUG);
		if (CreateProcessA(parent, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
		{
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
		}
	}
	else
	{
		MessageBoxA(NULL,
			"This title is exclusive to FaberOnline.\n\nPlease launch " APP_DIR_NAME " from inside FaberOnline.exe.",
			APP_TITLE " - FaberOnline Required", MB_ICONINFORMATION | MB_OK);
	}
}

static void draw_card_box(HDC hdc, int x, int y, int w, int h, COLORREF fill, COLORREF border)
{
	HBRUSH br = CreateSolidBrush(fill);
	HPEN pen = CreatePen(PS_SOLID, 1, border);
	HGDIOBJ ob = SelectObject(hdc, br);
	HGDIOBJ op = SelectObject(hdc, pen);
	RoundRect(hdc, x, y, x + w, y + h, 12, 12);
	SelectObject(hdc, op);
	SelectObject(hdc, ob);
	DeleteObject(pen);
	DeleteObject(br);
}

static void paint_window(HWND hwnd)
{
	PAINTSTRUCT ps;
	HDC hdc = BeginPaint(hwnd, &ps);
	RECT rc;
	int w, h, banner_h = 268;
	HBRUSH bg;
	HFONT f_title, f_sub, f_sec, f_body;
	char line[768];

	GetClientRect(hwnd, &rc);
	w = rc.right - rc.left;
	h = rc.bottom - rc.top;
	bg = CreateSolidBrush(RGB(10, 16, 28));
	FillRect(hdc, &rc, bg);
	DeleteObject(bg);

	if (g_st.banner_bmp && g_st.banner_w > 0 && g_st.banner_h > 0)
	{
		HDC mem = CreateCompatibleDC(hdc);
		HGDIOBJ old = SelectObject(mem, g_st.banner_bmp);
		SetStretchBltMode(hdc, HALFTONE);
		StretchBlt(hdc, 0, 0, w, banner_h, mem, 0, 0, g_st.banner_w, g_st.banner_h, SRCCOPY);
		SelectObject(mem, old);
		DeleteDC(mem);
	}
	else
	{
		RECT br = { 0, 0, w, banner_h };
		HBRUSH fallback = CreateSolidBrush(RGB(20, 38, 66));
		FillRect(hdc, &br, fallback);
		DeleteObject(fallback);
	}

	{
		RECT ov = { 0, banner_h - 86, w, banner_h };
		HBRUSH ob = CreateSolidBrush(RGB(8, 12, 22));
		RECT line_rc = { 0, banner_h - 2, w, banner_h };
		HBRUSH ab = CreateSolidBrush(APP_ACCENT);
		FillRect(hdc, &ov, ob);
		FillRect(hdc, &line_rc, ab);
		DeleteObject(ob);
		DeleteObject(ab);
	}

	SetBkMode(hdc, TRANSPARENT);
	f_title = CreateFontA(34, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
	f_sub   = CreateFontA(15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
	f_sec   = CreateFontA(14, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
	f_body  = CreateFontA(14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

	SelectObject(hdc, f_title);
	SetTextColor(hdc, RGB(248, 250, 255));
	TextOutA(hdc, 24, banner_h - 76, APP_TITLE, (int)strlen(APP_TITLE));

	SelectObject(hdc, f_sub);
	SetTextColor(hdc, APP_ACCENT);
	snprintf(line, sizeof(line), "%s   |   v" APP_VERSION "   |   Master game_id=%d", APP_SUBTITLE, APP_GAME_ID);
	TextOutA(hdc, 26, banner_h - 36, line, (int)strlen(line));

	draw_card_box(hdc, 24, banner_h + 20, w - 48, 92, RGB(16, 24, 42), RGB(48, 72, 108));
	SelectObject(hdc, f_sec);
	SetTextColor(hdc, APP_ACCENT);
	TextOutA(hdc, 40, banner_h + 32, "CONTENT STATUS (DUAL XBOX ISO + STEAM MCC)", 42);
	SelectObject(hdc, f_body);
	SetTextColor(hdc, RGB(226, 236, 248));
	snprintf(line, sizeof(line), "Active Source: %s   |   Xbox/360 (%s): %d .map   |   Steam MCC (%s): %d .map",
		g_st.content_source[0] ? g_st.content_source : "none",
		APP_XBOX_EXE, g_st.xbox_maps, APP_MCC_REL, g_st.mcc_maps);
	TextOutA(hdc, 40, banner_h + 56, line, (int)strlen(line));
	SetTextColor(hdc, RGB(148, 174, 206));
	snprintf(line, sizeof(line), "Data Dir: %s", g_st.data_dir[0] ? g_st.data_dir : "(Import ISO or link Steam MCC inside FaberOnline)");
	TextOutA(hdc, 40, banner_h + 80, line, (int)strlen(line));

	draw_card_box(hdc, 24, banner_h + 124, w - 48, 106, RGB(16, 24, 42), RGB(48, 72, 108));
	SelectObject(hdc, f_sec);
	SetTextColor(hdc, APP_ACCENT);
	TextOutA(hdc, 40, banner_h + 136, "CGNAT FABERTUNNEL & UPSTREAM ENGINE SLOT", 40);
	SelectObject(hdc, f_body);
	SetTextColor(hdc, RGB(226, 236, 248));
	snprintf(line, sizeof(line), "NAT / Relay: %s", g_st.cgnat_status);
	TextOutA(hdc, 40, banner_h + 160, line, (int)strlen(line));
	SetTextColor(hdc, RGB(148, 174, 206));
	snprintf(line, sizeof(line), "Upstream Slot: %s", APP_UPSTREAM);
	TextOutA(hdc, 40, banner_h + 184, line, (int)strlen(line));
	snprintf(line, sizeof(line), "%s", APP_FEATURES);
	TextOutA(hdc, 40, banner_h + 205, line, (int)strlen(line));

	(void)h;
	DeleteObject(f_title);
	DeleteObject(f_sub);
	DeleteObject(f_sec);
	DeleteObject(f_body);
	EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
	case WM_CREATE:
		CreateWindowA("BUTTON", "TEST CGNAT / RELAY", WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
			24, 514, 200, 36, hwnd, (HMENU)IDC_BTN_TEST_CGNAT, NULL, NULL);
		CreateWindowA("BUTTON", "OPEN CONTENT FOLDER", WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
			236, 514, 210, 36, hwnd, (HMENU)IDC_BTN_OPEN_MAPS, NULL, NULL);
		CreateWindowA("BUTTON", "RETURN TO FABERONLINE", WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
			706, 514, 230, 36, hwnd, (HMENU)IDC_BTN_RETURN_HUB, NULL, NULL);
		return 0;
	case WM_COMMAND:
		if (LOWORD(wp) == IDC_BTN_TEST_CGNAT)
		{
			probe_cgnat_relay();
			InvalidateRect(hwnd, NULL, TRUE);
		}
		else if (LOWORD(wp) == IDC_BTN_OPEN_MAPS)
		{
			const char *d = g_st.data_dir[0] ? g_st.data_dir : g_st.xbox_dir;
			if (d[0] && !(d[0] == '\\' && d[1] == '\\') && !(d[0] == '/' && d[1] == '/'))
			{
				DWORD attr = GetFileAttributesA(d);
				if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
				{
					char sys_root[MAX_PATH], explorer[MAX_PATH], cmd[1024];
					if (GetWindowsDirectoryA(sys_root, (UINT)sizeof(sys_root)) > 0)
					{
						STARTUPINFOA si;
						PROCESS_INFORMATION pi;
						memset(&si, 0, sizeof(si));
						memset(&pi, 0, sizeof(pi));
						si.cb = sizeof(si);
						snprintf(explorer, sizeof(explorer), "%s\\explorer.exe", sys_root);
						snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\"", explorer, d);
						if (CreateProcessA(explorer, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
						{
							CloseHandle(pi.hThread);
							CloseHandle(pi.hProcess);
						}
					}
				}
			}
		}
		else if (LOWORD(wp) == IDC_BTN_RETURN_HUB)
		{
			DestroyWindow(hwnd);
		}
		return 0;
	case WM_PAINT:
		paint_window(hwnd);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wp, lp);
}

static int file_exists_a(const char *p)
{
	DWORD a;
	if (!p || !p[0]) return 0;
	a = GetFileAttributesA(p);
	return (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
}

static int dir_has_h2_data(const char *dir)
{
	char xbe[720], maps_dir[720];
	if (!dir || !dir[0]) return 0;
	snprintf(xbe, sizeof(xbe), "%s\\" APP_XBOX_EXE, dir);
	if (file_exists_a(xbe)) return 1;
	snprintf(maps_dir, sizeof(maps_dir), "%s\\maps", dir);
	return count_maps_in(maps_dir) > 0 ? 1 : 0;
}

static void ensure_dir_tree(const char *path)
{
	char tmp[720];
	char *p;
	size_t len;
	if (!path || !path[0]) return;
	snprintf(tmp, sizeof(tmp), "%s", path);
	len = strlen(tmp);
	if (len <= 3)
	{
		CreateDirectoryA(tmp, NULL);
		return;
	}
	for (p = tmp + 3; *p; p++)
	{
		if (*p == '\\' || *p == '/')
		{
			char ch = *p;
			*p = '\0';
			CreateDirectoryA(tmp, NULL);
			*p = ch;
		}
	}
	CreateDirectoryA(tmp, NULL);
}

static HMODULE try_load_faberlite32_dll(const char *exe_dir)
{
	char local_app[512], cand[720];
	HMODULE h = NULL;
	if (GetEnvironmentVariableA("LOCALAPPDATA", local_app, (DWORD)sizeof(local_app)) > 0)
	{
		snprintf(cand, sizeof(cand), "%s\\FaberOnline\\runtime\\FaberOnlineLite.dll", local_app);
		if (file_exists_a(cand))
			h = LoadLibraryExA(cand, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	}
	if (!h && exe_dir && exe_dir[0])
	{
		snprintf(cand, sizeof(cand), "%s\\FaberOnlineLite.dll", exe_dir);
		if (file_exists_a(cand))
			h = LoadLibraryExA(cand, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	}
	return h;
}

static void resolve_faberh2_paths(const char *exe_dir)
{
	char cand[720];
	snprintf(g_st.engine_exe_path, sizeof(g_st.engine_exe_path), "%s\\faberh2_engine.exe", exe_dir);
	g_st.engine_ready = file_exists_a(g_st.engine_exe_path);

	if (g_st.xbox_dir[0] && dir_has_h2_data(g_st.xbox_dir))
	{
		snprintf(g_st.resolved_game_dir, sizeof(g_st.resolved_game_dir), "%s", g_st.xbox_dir);
	}
	else if (g_st.data_dir[0] && dir_has_h2_data(g_st.data_dir))
	{
		snprintf(g_st.resolved_game_dir, sizeof(g_st.resolved_game_dir), "%s", g_st.data_dir);
	}
	else
	{
		snprintf(cand, sizeof(cand), "%s\\game_data", exe_dir);
		if (dir_has_h2_data(cand))
			snprintf(g_st.resolved_game_dir, sizeof(g_st.resolved_game_dir), "%s", cand);
		else
			g_st.resolved_game_dir[0] = '\0';
	}
	if (g_st.resolved_game_dir[0])
	{
		snprintf(cand, sizeof(cand), "%s\\" APP_XBOX_EXE, g_st.resolved_game_dir);
		g_st.xbox_xbe_ready = file_exists_a(cand);
	}
	else
	{
		g_st.xbox_xbe_ready = 0;
	}
}

static void normalize_mcc_root_path(const char *in, char *out, size_t out_sz)
{
	size_t len;
	const char leaf[] = "h2_maps_win64_dx11";
	const size_t leaf_len = sizeof(leaf) - 1;
	if (!out || out_sz == 0) return;
	out[0] = '\0';
	if (!in || !in[0]) return;
	len = strlen(in);
	while (len > 0 && (in[len - 1] == '\\' || in[len - 1] == '/'))
	{
		if (len == 3 && in[1] == ':') break;
		len--;
	}
	if (len >= out_sz) len = out_sz - 1;
	memcpy(out, in, len);
	out[len] = '\0';
	if (len > leaf_len + 1)
	{
		char sep = out[len - leaf_len - 1];
		if ((sep == '\\' || sep == '/') && _stricmp(out + len - leaf_len, leaf) == 0)
		{
			size_t cut = len - leaf_len - 1;
			if (cut == 2 && out[1] == ':') cut = 3;
			out[cut] = '\0';
		}
	}
}

static int g_display_override = 0; /* 0=default borderless (unless config.toml says false), 1=fullscreen, -1=windowed */

static int config_toml_has_key(const char *user_dir, const char *key)
{
	char path[760], line[512];
	size_t klen;
	FILE *f;
	if (!user_dir || !user_dir[0] || !key || !key[0]) return 0;
	klen = strlen(key);
	snprintf(path, sizeof(path), "%s\\config.toml", user_dir);
	f = fopen(path, "r");
	if (!f) return 0;
	while (fgets(line, sizeof(line), f))
	{
		char *hash = strchr(line, '#');
		char *p = line;
		if (hash) *hash = '\0';
		while (*p == ' ' || *p == '\t') p++;
		if (strncmp(p, key, klen) == 0 && (p[klen] == ' ' || p[klen] == '\t' || p[klen] == '='))
		{
			if (strchr(p + klen, '='))
			{
				fclose(f);
				return 1;
			}
		}
	}
	fclose(f);
	return 0;
}

static int config_toml_explicitly_windowed(const char *user_dir)
{
	char path[760], line[256];
	FILE *f;
	if (!user_dir || !user_dir[0]) return 0;
	snprintf(path, sizeof(path), "%s\\config.toml", user_dir);
	f = fopen(path, "r");
	if (!f) return 0;
	while (fgets(line, sizeof(line), f))
	{
		char *p = line;
		while (*p == ' ' || *p == '\t') p++;
		if (strncmp(p, "fullscreen", 10) == 0 && (p[10] == ' ' || p[10] == '\t' || p[10] == '='))
		{
			char *eq = strchr(p + 10, '=');
			if (eq)
			{
				eq++;
				while (*eq == ' ' || *eq == '\t') eq++;
				if (strncmp(eq, "false", 5) == 0 || eq[0] == '0')
				{
					fclose(f);
					return 1;
				}
				if (strncmp(eq, "true", 4) == 0 || eq[0] == '1')
				{
					fclose(f);
					return 0;
				}
			}
		}
	}
	fclose(f);
	return 0;
}

static int append_raw(char *dst, size_t cap, size_t *off, const char *txt)
{
	size_t n = strlen(txt);
	if (*off + n + 1 > cap) return 0;
	memcpy(dst + *off, txt, n);
	*off += n;
	dst[*off] = '\0';
	return 1;
}

static int append_quoted_win32_arg(char *dst, size_t cap, size_t *off, const char *flag, const char *val)
{
	size_t i, bs = 0;
	if (flag && flag[0])
	{
		if (!append_raw(dst, cap, off, " ") || !append_raw(dst, cap, off, flag)) return 0;
	}
	if (!append_raw(dst, cap, off, flag && flag[0] ? " \"" : "\"")) return 0;
	for (i = 0; val && val[i]; i++)
	{
		char c = val[i];
		if (c == '\r' || c == '\n') continue;
		if (c == '\\')
		{
			bs++;
		}
		else if (c == '"')
		{
			size_t k;
			for (k = 0; k < bs * 2 + 1; k++) if (!append_raw(dst, cap, off, "\\")) return 0;
			if (!append_raw(dst, cap, off, "\"")) return 0;
			bs = 0;
		}
		else
		{
			char ch[2] = { c, '\0' };
			size_t k;
			for (k = 0; k < bs; k++) if (!append_raw(dst, cap, off, "\\")) return 0;
			if (!append_raw(dst, cap, off, ch)) return 0;
			bs = 0;
		}
	}
	{
		size_t k;
		for (k = 0; k < bs * 2; k++) if (!append_raw(dst, cap, off, "\\")) return 0;
	}
	return append_raw(dst, cap, off, "\"");
}

static void json_escape_str(const char *src, char *dst, size_t cap)
{
	size_t i, o = 0;
	if (!dst || cap == 0) return;
	for (i = 0; src && src[i] && o + 2 < cap; i++)
	{
		unsigned char c = (unsigned char)src[i];
		if (c == '"' || c == '\\')
		{
			if (o + 3 >= cap) break;
			dst[o++] = '\\';
			dst[o++] = (char)c;
		}
		else if (c < 0x20)
		{
			if (o + 7 >= cap) break;
			o += (size_t)snprintf(dst + o, cap - o, "\\u%04x", (unsigned)c);
		}
		else
		{
			dst[o++] = (char)c;
		}
	}
	dst[o] = '\0';
}

static int launch_real_faberh2(const char *exe_dir)
{
	char user_dir[720], logs_dir[720], log_path[760], engine_log_path[760], mcc_norm[720], cmd[2048];
	size_t off;
	int use_fullscreen;
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	SECURITY_ATTRIBUTES sa;
	HANDLE h_log = INVALID_HANDLE_VALUE;
	DWORD exit_code = 0;
	FILE *lf;

	snprintf(user_dir, sizeof(user_dir), "%s\\saves\\%s", exe_dir, g_st.xbox_authentic ? "xbox" : "faberh2");
	snprintf(logs_dir, sizeof(logs_dir), "%s\\logs", exe_dir);
	snprintf(log_path, sizeof(log_path), "%s\\launcher_last.log", logs_dir);
	snprintf(engine_log_path, sizeof(engine_log_path), "%s\\engine_last.log", logs_dir);
	ensure_dir_tree(user_dir);
	ensure_dir_tree(logs_dir);

	if (g_display_override == 1) use_fullscreen = 1;
	else if (g_display_override == -1) use_fullscreen = 0;
	else use_fullscreen = !config_toml_explicitly_windowed(user_dir);

	mcc_norm[0] = '\0';
	if (!g_st.xbox_authentic && g_st.mcc_dir[0] && g_st.mcc_maps > 0 && _stricmp(g_st.content_source, "xbox") != 0)
		normalize_mcc_root_path(g_st.mcc_dir, mcc_norm, sizeof(mcc_norm));

	off = 0;
	cmd[0] = '\0';
	if (!append_quoted_win32_arg(cmd, sizeof(cmd), &off, NULL, g_st.engine_exe_path) ||
		!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--user-dir", user_dir) ||
		!append_raw(cmd, sizeof(cmd), &off, " --retail-net ") ||
		!append_raw(cmd, sizeof(cmd), &off, use_fullscreen ? "--fullscreen" : "--windowed"))
		return 1;
	if (g_st.resolved_game_dir[0] &&
		!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--game-dir", g_st.resolved_game_dir))
		return 1;
	if (g_st.xbox_authentic)
	{
		if (!append_raw(cmd, sizeof(cmd), &off, " --xbox-authentic --fps 30 --no-interp --tu15-balance")) return 1;
		SetEnvironmentVariableA("HALO_FABERONLINE_HOST_OVERLAY", NULL);
		SetEnvironmentVariableA("HALO_FABERLIVE_OVERLAY", NULL);
		SetEnvironmentVariableA("HALO_FABERLIVE_OVERLAY_PID", NULL);
		SetEnvironmentVariableA("HALO_FABER_IDENTITY_FILE", NULL);
		SetEnvironmentVariableA("HALO_FABER_GAMERTAG", NULL);
		SetEnvironmentVariableA("HALO_FABER_PROFILE_NAME", NULL);
		SetEnvironmentVariableA("HALO_FABER_PROFILE_FILE", NULL);
		SetEnvironmentVariableA("HALO_FABER_COSMETICS_FILE", NULL);
		SetEnvironmentVariableA("HALO_FABER_COSMETICS_DIR", NULL);
		SetEnvironmentVariableA("HALO_FABER_MCC_DIR", NULL);
		SetEnvironmentVariableA("HALO_FABER_WORKSHOP_DIR", NULL);
		SetEnvironmentVariableA("HALO_FABER_HUBS_FILE", NULL);
		SetEnvironmentVariableA("HALO_FABER_RELAY_ADDR", NULL);
		SetEnvironmentVariableA("HALO_FABER_API_URL", NULL);
		SetEnvironmentVariableA("HALO_FABER_BLAM_LIVE_URL", NULL);
		SetEnvironmentVariableA("HALO_FABER_PLAYER_ID", NULL);
		SetEnvironmentVariableA("HALO_FABER_XUID", NULL);
		SetEnvironmentVariableA("HALO_MASTER_URL", NULL);
		SetEnvironmentVariableA("HALO_MASTER_KEY", NULL);
		SetEnvironmentVariableA("HALO_NAMEPLATE_ENABLED", "false");
	}
	else
	{
		char master_url[256], master_key[128];
		DWORD mn, kn;
		if (!append_raw(cmd, sizeof(cmd), &off, " --tu15-balance")) return 1;
		if (!config_toml_has_key(user_dir, "fps_cap"))
		{
			if (!append_raw(cmd, sizeof(cmd), &off, " --fps 60")) return 1;
		}
		if (!config_toml_has_key(user_dir, "frame_interpolation"))
		{
			if (!append_raw(cmd, sizeof(cmd), &off, " --interp")) return 1;
		}
		if (g_st.gamertag[0] &&
			!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--player-name", g_st.gamertag))
			return 1;
		if (mcc_norm[0] &&
			!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--mcc-dir", mcc_norm))
			return 1;
		mn = GetEnvironmentVariableA("HALO_MASTER_URL", master_url, (DWORD)sizeof(master_url));
		if (mn == 0 || mn >= sizeof(master_url))
			snprintf(master_url, sizeof(master_url), "https://master.opencommunityedition.com");
		kn = GetEnvironmentVariableA("HALO_MASTER_KEY", master_key, (DWORD)sizeof(master_key));
		if (kn == 0 || kn >= sizeof(master_key))
			snprintf(master_key, sizeof(master_key), "ed25519:89f4eda71229f11f3538679f49ef7fb0c2b407b380093f7f4fe02105b92225aa");
		if (!strpbrk(master_url, "\"\r\n") &&
			!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--master", master_url))
			return 1;
		if (!strpbrk(master_key, "\"\r\n") &&
			!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--master-key", master_key))
			return 1;
		{
			const char *blam_u = (g_st.blam_live_url[0] &&
				(strncmp(g_st.blam_live_url, "https://", 8) == 0 || strncmp(g_st.blam_live_url, "http://", 7) == 0) &&
				!strpbrk(g_st.blam_live_url, "\"\r\n"))
				? g_st.blam_live_url
				: "https://live.halostats.cc";
			if (!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--blam-live-url", blam_u)) return 1;
		}
		if (g_st.join_session[0])
		{
			if (!append_quoted_win32_arg(cmd, sizeof(cmd), &off, "--join-session", g_st.join_session)) return 1;
		}
	}

	lf = fopen(log_path, "wb");
	if (lf)
	{
		fprintf(lf, "version=%s\nmode=%s\nfullscreen=%d\ncontent_source=%s\nresolved_game_dir=%s\nmcc_dir_in=%s\nmcc_dir_norm=%s\nengine_log=%s\ncmd=%s\n",
			APP_VERSION,
			g_st.xbox_authentic ? "xbox" : "faberh2",
			use_fullscreen,
			g_st.content_source[0] ? g_st.content_source : "none",
			g_st.resolved_game_dir,
			g_st.mcc_dir,
			mcc_norm,
			engine_log_path,
			cmd);
		fflush(lf);
		fclose(lf);
	}

	memset(&sa, 0, sizeof(sa));
	sa.nLength = sizeof(sa);
	sa.bInheritHandle = TRUE;
	h_log = CreateFileA(engine_log_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

	memset(&si, 0, sizeof(si));
	memset(&pi, 0, sizeof(pi));
	si.cb = sizeof(si);
	if (h_log != INVALID_HANDLE_VALUE)
	{
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdOutput = h_log;
		si.hStdError = h_log;
		si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	}
	if (!CreateProcessA(g_st.engine_exe_path, cmd, NULL, NULL, h_log != INVALID_HANDLE_VALUE ? TRUE : FALSE, 0, NULL, exe_dir, &si, &pi))
	{
		if (h_log != INVALID_HANDLE_VALUE) CloseHandle(h_log);
		lf = fopen(log_path, "ab");
		if (lf) { fprintf(lf, "create_process_error=%lu\n", (unsigned long)GetLastError()); fclose(lf); }
		return 1;
	}
	if (h_log != INVALID_HANDLE_VALUE) CloseHandle(h_log);
	WaitForSingleObject(pi.hProcess, INFINITE);
	GetExitCodeProcess(pi.hProcess, &exit_code);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	lf = fopen(log_path, "ab");
	if (lf) { fprintf(lf, "exit_code=%lu\n", (unsigned long)exit_code); fclose(lf); }
	return (int)exit_code;
}

int main(int argc, char **argv)
{
	DWORD parent_pid = 0;
	int check_gate = 0, smoke_test = 0, no_exec = 0, i;
	int gate_ok;
	char exe_dir[640], xbox_maps_dir[700], xmode_env[16];
	HMODULE h_lite = NULL;
	WNDCLASSA wc;
	MSG msg;

	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	SetDllDirectoryA("");

	for (i = 1; i < argc; i++)
	{
		if (strcmp(argv[i], "--check-gate") == 0) check_gate = 1;
		else if (strcmp(argv[i], "--smoke-test") == 0) smoke_test = 1;
		else if (strcmp(argv[i], "--no-exec") == 0) no_exec = 1;
		else if (strcmp(argv[i], "--xbox-authentic") == 0) g_st.xbox_authentic = 1;
		else if (strcmp(argv[i], "--fullscreen") == 0) g_display_override = 1;
		else if (strcmp(argv[i], "--windowed") == 0) g_display_override = -1;
		else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc)
		{
			i++;
			if (_stricmp(argv[i], "xbox") == 0) g_st.xbox_authentic = 1;
			else if (_stricmp(argv[i], "faberh2") == 0) g_st.xbox_authentic = 0;
		}
	}
	if (env_get("HALO_XBOX_MODE", xmode_env, sizeof(xmode_env)) && strcmp(xmode_env, "1") == 0)
		g_st.xbox_authentic = 1;

	gate_ok = check_suite_launch_gate(&parent_pid);
	if (!gate_ok)
	{
		if (check_gate || smoke_test)
		{
			fprintf(stderr, "GATE_BLOCKED: %s must be launched via FaberOnline.exe\n", APP_DIR_NAME);
			return 78;
		}
		launch_parent_faberonline();
		return 78;
	}
	if (check_gate)
	{
		printf("GATE_OK app=%s parent_pid=%lu game_id=%d\n", APP_DIR_NAME, (unsigned long)parent_pid, APP_GAME_ID);
		return 0;
	}

	{
		int save_xb = g_st.xbox_authentic;
		memset(&g_st, 0, sizeof(g_st));
		g_st.xbox_authentic = save_xb;
	}
	env_get("HALO_FABER_CONTENT_SOURCE", g_st.content_source, sizeof(g_st.content_source));
	env_get("HALO_FABER_DATA_DIR", g_st.data_dir, sizeof(g_st.data_dir));
	env_get("HALO_FABER_XBOX_DIR", g_st.xbox_dir, sizeof(g_st.xbox_dir));
	env_get("HALO_FABER_MCC_DIR", g_st.mcc_dir, sizeof(g_st.mcc_dir));
	env_get("HALO_FABER_RELAY_ADDR", g_st.relay_addr, sizeof(g_st.relay_addr));
	env_get("HALO_FABER_API_URL", g_st.api_url, sizeof(g_st.api_url));
	env_get("HALO_FABER_BLAM_LIVE_URL", g_st.blam_live_url, sizeof(g_st.blam_live_url));
	{
		char jbuf[64];
		if (env_get("HALO_FABER_JOIN_SESSION", jbuf, sizeof(jbuf)) && strlen(jbuf) == 16)
		{
			size_t ji;
			int jvalid = 1;
			for (ji = 0; ji < 16; ji++)
			{
				char ch = jbuf[ji];
				if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
				{
					jvalid = 0;
					break;
				}
			}
			if (jvalid) snprintf(g_st.join_session, sizeof(g_st.join_session), "%s", jbuf);
		}
	}
	env_get("HALO_FABER_GAMERTAG", g_st.gamertag, sizeof(g_st.gamertag));
	snprintf(g_st.cgnat_status, sizeof(g_st.cgnat_status),
		"Ready (relay=%s). Click TEST CGNAT / RELAY to probe.", g_st.relay_addr[0] ? g_st.relay_addr : "127.0.0.1:47800");

	get_exe_dir(exe_dir, sizeof(exe_dir));
	resolve_faberh2_paths(exe_dir);
	if (g_st.resolved_game_dir[0])
		snprintf(xbox_maps_dir, sizeof(xbox_maps_dir), "%s\\maps", g_st.resolved_game_dir);
	else
		snprintf(xbox_maps_dir, sizeof(xbox_maps_dir), "%s\\maps", g_st.xbox_dir);
	g_st.xbox_maps = count_maps_in(xbox_maps_dir);
	g_st.mcc_maps = count_maps_in(g_st.mcc_dir);
	load_banner_wic();

	if (smoke_test)
	{
		char src_esc[128];
		json_escape_str(g_st.content_source[0] ? g_st.content_source : "none", src_esc, sizeof(src_esc));
		printf("{\"ok\":true,\"app\":\"%s\",\"slug\":\"%s\",\"version\":\"%s\",\"engine\":\"FaberH2-Vulkan\",\"mode\":\"%s\",\"game_id\":%d,\"parent_pid\":%lu,\"banner_loaded\":%s,\"banner_w\":%d,\"banner_h\":%d,\"source\":\"%s\",\"faberh2_engine_ready\":%s,\"xbox_xbe_ready\":%s,\"xbox_maps\":%d,\"mcc_maps\":%d,\"blam_live_configured\":%s}\n",
			APP_DIR_NAME, APP_SLUG, APP_VERSION,
			g_st.xbox_authentic ? "xbox" : "faberh2",
			APP_GAME_ID, (unsigned long)parent_pid,
			g_st.banner_bmp ? "true" : "false", g_st.banner_w, g_st.banner_h,
			src_esc,
			g_st.engine_ready ? "true" : "false",
			g_st.xbox_xbe_ready ? "true" : "false",
			g_st.xbox_maps, g_st.mcc_maps,
			g_st.blam_live_url[0] ? "true" : "false");
		if (g_st.banner_bmp) DeleteObject(g_st.banner_bmp);
		if (g_st.com_ok) CoUninitialize();
		return 0;
	}

	if (!no_exec && g_st.engine_ready && (g_st.xbox_xbe_ready || (!g_st.xbox_authentic && g_st.mcc_maps > 0)))
	{
		int rc;
		h_lite = try_load_faberlite32_dll(exe_dir);
		rc = launch_real_faberh2(exe_dir);
		if (h_lite) FreeLibrary(h_lite);
		if (g_st.banner_bmp) DeleteObject(g_st.banner_bmp);
		if (g_st.com_ok) CoUninitialize();
		return rc;
	}

	memset(&wc, 0, sizeof(wc));
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = GetModuleHandleA(NULL);
	wc.lpszClassName = "FaberPlaceholderWnd_" APP_SLUG;
	wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
	wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
	RegisterClassA(&wc);

	g_st.hwnd = CreateWindowExA(0, wc.lpszClassName, APP_TITLE " - FaberOnline Suite Launcher",
		WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
		CW_USEDEFAULT, CW_USEDEFAULT, 968, 602, NULL, NULL, wc.hInstance, NULL);
	if (!g_st.hwnd)
	{
		if (g_st.banner_bmp) DeleteObject(g_st.banner_bmp);
		if (g_st.com_ok) CoUninitialize();
		return 1;
	}
	ShowWindow(g_st.hwnd, SW_SHOWNORMAL);
	UpdateWindow(g_st.hwnd);

	while (GetMessageA(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}

	if (g_st.banner_bmp) DeleteObject(g_st.banner_bmp);
	if (g_st.com_ok) CoUninitialize();
	return 0;
}
