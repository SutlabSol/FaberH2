#include "cseries/cseries.h"
#include "input/controllers.h"
#include "input/input.h"
#include "input/input_xbox.h"
#include "interface/user_interface.h"
#include "interface/user_interface_channel.h"
#include "main/console.h"
#include "port/port_runtime.h"
#include "../networking/master_browser.h"
#include "../config/options_overlay.h"
#include "kbm_controls.h"
#include "raw_mouse_aim.h"

#include <xtl.h>
#include <string.h>

/* Native Windows input layer replacing input/input_xbox.cpp.
 * Supports:
 *  - Dynamic XInput (xinput1_4.dll / xinput9_1_0.dll) for up to 4 gamepads + rumble
 *  - Win32 keyboard -> key ring buffer + fallback controller-0 bindings
 *  - Win32 mouse deltas & button state
 */

#pragma pack(push, 1)
struct OH2_XINPUT_GAMEPAD
{
	WORD wButtons;
	BYTE bLeftTrigger;
	BYTE bRightTrigger;
	SHORT sThumbLX;
	SHORT sThumbLY;
	SHORT sThumbRX;
	SHORT sThumbRY;
};
struct OH2_XINPUT_STATE
{
	DWORD dwPacketNumber;
	OH2_XINPUT_GAMEPAD Gamepad;
};
struct OH2_XINPUT_VIBRATION
{
	WORD wLeftMotorSpeed;
	WORD wRightMotorSpeed;
};
#pragma pack(pop)

typedef DWORD (WINAPI *PFN_XInputGetState)(DWORD, OH2_XINPUT_STATE *);
typedef DWORD (WINAPI *PFN_XInputSetState)(DWORD, OH2_XINPUT_VIBRATION *);

static HMODULE g_xinput_dll = NULL;
static PFN_XInputGetState g_xinput_get_state = NULL;
static PFN_XInputSetState g_xinput_set_state = NULL;

bool g_display_rumble_status_lines = false;
s_status_line g_rumble_status_lines[k_number_of_controllers];

static bool g_input_initialized = false;
static bool g_input_active = false;
static bool g_window_focused = false;
static long g_last_msec = 0;

static byte g_key_frames[NUMBER_OF_KEYS];
static word g_key_msec[NUMBER_OF_KEYS];
static bool g_vk_down[256];
static gamepad_state g_gamepads[k_number_of_controllers];
static bool g_xinput_connected[k_number_of_controllers];
static mouse_state g_mouse;
static bool g_mouse_buttons_down[k_oh2_kbm_mouse_count];
static byte g_mouse_button_ticks[NUMBER_OF_MOUSE_BUTTONS];
static word g_mouse_button_msec[NUMBER_OF_MOUSE_BUTTONS];
static oh2_kbm_state g_kbm_state;
static bool g_has_last_mouse = false;
static int g_last_mouse_x = 0;
static int g_last_mouse_y = 0;
static int g_accum_dx = 0;
static int g_accum_dy = 0;
static int g_accum_wheel = 0;
static int g_raw_look_dx = 0;
static int g_raw_look_dy = 0;

enum { k_key_queue_size = 64 };
static key_stroke g_key_queue[k_key_queue_size];
static int g_key_queue_head = 0;
static int g_key_queue_tail = 0;

static void load_xinput(void)
{
	if (g_xinput_dll) return;
	g_xinput_dll = LoadLibraryExA("xinput1_4.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!g_xinput_dll) g_xinput_dll = LoadLibraryExA("xinput9_1_0.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (g_xinput_dll)
	{
		g_xinput_get_state = (PFN_XInputGetState)GetProcAddress(g_xinput_dll, "XInputGetState");
		g_xinput_set_state = (PFN_XInputSetState)GetProcAddress(g_xinput_dll, "XInputSetState");
	}
}

static short vk_to_halo_key(int vk)
{
	if (vk >= 'A' && vk <= 'Z') return (short)(_key_a + (vk - 'A'));
	if (vk >= '0' && vk <= '9') return (short)(_key_0 + (vk - '0'));
	switch (vk)
	{
	case VK_ESCAPE: return _key_escape;
	case VK_TAB: return _key_tab;
	case VK_SPACE: return _key_space;
	case VK_RETURN: return _key_return;
	case VK_BACK: return _key_backspace;
	case VK_UP: return _key_up_arrow;
	case VK_DOWN: return _key_down_arrow;
	case VK_LEFT: return _key_left_arrow;
	case VK_RIGHT: return _key_right_arrow;
	case VK_SHIFT:
	case VK_LSHIFT: return _key_left_shift;
	case VK_RSHIFT: return _key_right_shift;
	case VK_CONTROL:
	case VK_LCONTROL: return _key_left_control;
	case VK_RCONTROL: return _key_right_control;
	case VK_MENU:
	case VK_LMENU: return _key_left_alt;
	case VK_RMENU: return _key_right_alt;
	case VK_LWIN: return _key_left_windows;
	case VK_RWIN: return _key_right_windows;
	case VK_APPS: return _key_menu;
	case VK_CAPITAL: return _key_caps_lock;
	case VK_PAUSE: return _key_pause;
	case VK_SCROLL: return _key_scroll_lock;
	case VK_SNAPSHOT: return _key_print_screen;
	case VK_INSERT: return _key_insert;
	case VK_DELETE: return _key_delete;
	case VK_HOME: return _key_home;
	case VK_END: return _key_end;
	case VK_PRIOR: return _key_page_up;
	case VK_NEXT: return _key_page_down;
	case VK_NUMLOCK: return _keypad_num_lock;
	case VK_NUMPAD0: return _keypad_0;
	case VK_NUMPAD1: return _keypad_1;
	case VK_NUMPAD2: return _keypad_2;
	case VK_NUMPAD3: return _keypad_3;
	case VK_NUMPAD4: return _keypad_4;
	case VK_NUMPAD5: return _keypad_5;
	case VK_NUMPAD6: return _keypad_6;
	case VK_NUMPAD7: return _keypad_7;
	case VK_NUMPAD8: return _keypad_8;
	case VK_NUMPAD9: return _keypad_9;
	case VK_ADD: return _keypad_add;
	case VK_SUBTRACT: return _keypad_subtract;
	case VK_MULTIPLY: return _keypad_multiply;
	case VK_DIVIDE: return _keypad_divide;
	case VK_DECIMAL: return _keypad_decimal;
	case VK_F1: return _key_f1;
	case VK_F2: return _key_f2;
	case VK_F3: return _key_f3;
	case VK_F4: return _key_f4;
	case VK_F5: return _key_f5;
	case VK_F6: return _key_f6;
	case VK_F7: return _key_f7;
	case VK_F8: return _key_f8;
	case VK_F9: return _key_f9;
	case VK_F10: return _key_f10;
	case VK_F11: return _key_f11;
	case VK_F12: return _key_f12;
	case VK_OEM_3: return _key_backquote;
	case VK_OEM_MINUS: return _key_dash;
	case VK_OEM_PLUS: return _key_equal;
	case VK_OEM_4: return _key_left_bracket;
	case VK_OEM_6: return _key_right_bracket;
	case VK_OEM_5: return _key_backslash;
	case VK_OEM_1: return _key_semicolon;
	case VK_OEM_7: return _key_apostrophe;
	case VK_OEM_COMMA: return _key_comma;
	case VK_OEM_PERIOD: return _key_period;
	case VK_OEM_2: return _key_forwardslash;
	default: return NONE;
	}
}

void port_input_on_key(int vk_code, bool down, unsigned int repeat_char)
{
	if (vk_code >= 0 && vk_code < 256)
	{
		g_vk_down[vk_code] = down;
	}
	if (!down) return;

	short hk = vk_to_halo_key(vk_code);
	int next = (g_key_queue_head + 1) % k_key_queue_size;
	if (next != g_key_queue_tail && (hk != NONE || repeat_char != 0))
	{
		key_stroke ks;
		memset(&ks, 0, sizeof(ks));
		ks.key_code = (hk != NONE) ? hk : (short)NONE;
		ks.ascii_code = (char)((repeat_char < 128) ? repeat_char : 0);
		ks.modifier_flags = 0;
		if (g_vk_down[VK_SHIFT]) ks.modifier_flags |= FLAG(_key_modifier_shift_bit);
		if (g_vk_down[VK_CONTROL]) ks.modifier_flags |= FLAG(_key_modifier_control_bit);
		if (g_vk_down[VK_MENU]) ks.modifier_flags |= FLAG(_key_modifier_alt_bit);
		g_key_queue[g_key_queue_head] = ks;
		g_key_queue_head = next;
	}
}

void port_input_on_mouse_move(int x, int y)
{
	if (g_has_last_mouse)
	{
		g_accum_dx += (x - g_last_mouse_x);
		g_accum_dy += (y - g_last_mouse_y);
	}
	g_has_last_mouse = true;
	g_last_mouse_x = x;
	g_last_mouse_y = y;
}

void port_input_on_mouse_delta(int dx, int dy)
{
	g_accum_dx += dx;
	g_accum_dy += dy;
}

void port_input_on_focus(bool focused)
{
	g_window_focused = focused;
	if (!focused)
	{
		memset(g_vk_down, 0, sizeof(g_vk_down));
		memset(g_mouse_buttons_down, 0, sizeof(g_mouse_buttons_down));
		g_accum_dx = g_accum_dy = g_accum_wheel = 0;
		g_raw_look_dx = g_raw_look_dy = 0;
		g_has_last_mouse = false;
		oh2_kbm_reset(&g_kbm_state);
	}
}

void port_input_on_mouse_button(int button, bool down)
{
	if (button >= 0 && button < k_oh2_kbm_mouse_count)
	{
		g_mouse_buttons_down[button] = down;
	}
}

void port_input_on_mouse_wheel(int delta)
{
	g_accum_wheel += delta;
}

bool port_input_is_ui_active(void)
{
	return user_interface_is_active();
}

bool port_input_consume_raw_mouse_look(long user_index, float zoom_magnification, float stun_multiplier, bool profile_invert_y, float *out_delta_yaw, float *out_delta_pitch)
{
	if (out_delta_yaw) *out_delta_yaw = 0.0f;
	if (out_delta_pitch) *out_delta_pitch = 0.0f;
	if (user_index != 0) return false;
	port_config const *pcfg = port_get_config();
	if (!pcfg || !pcfg->raw_mouse_aim || pcfg->headless) return false;
	if (!g_input_initialized || !g_input_active || !g_window_focused) return false;
	if (oh2_browser_is_visible() || oh2_options_is_visible()) return false;

	int dx = g_raw_look_dx;
	int dy = g_raw_look_dy;
	g_raw_look_dx = 0;
	g_raw_look_dy = 0;
	if (dx == 0 && dy == 0) return false;

	oh2_raw_mouse_params params;
	params.sensitivity = (pcfg->mouse_sensitivity > 0.0f) ? pcfg->mouse_sensitivity : 1.0f;
	params.invert_y = (pcfg->invert_y != profile_invert_y);
	params.zoom_magnification = zoom_magnification;
	params.stun_multiplier = stun_multiplier;
	return oh2_raw_mouse_compute_deltas(dx, dy, params, out_delta_yaw, out_delta_pitch);
}

bool input_initialize(void)
{
	memset(g_key_frames, 0, sizeof(g_key_frames));
	memset(g_key_msec, 0, sizeof(g_key_msec));
	memset(g_vk_down, 0, sizeof(g_vk_down));
	memset(g_gamepads, 0, sizeof(g_gamepads));
	memset(g_xinput_connected, 0, sizeof(g_xinput_connected));
	memset(&g_mouse, 0, sizeof(g_mouse));
	memset(g_mouse_buttons_down, 0, sizeof(g_mouse_buttons_down));
	memset(g_mouse_button_ticks, 0, sizeof(g_mouse_button_ticks));
	memset(g_mouse_button_msec, 0, sizeof(g_mouse_button_msec));
	oh2_kbm_reset(&g_kbm_state);
	g_raw_look_dx = g_raw_look_dy = 0;
	g_key_queue_head = g_key_queue_tail = 0;
	g_last_msec = (long)GetTickCount();
	load_xinput();
	g_input_initialized = true;
	g_input_active = true;
	return true;
}

void input_dispose(void)
{
	g_input_initialized = false;
	g_input_active = false;
	if (g_xinput_dll)
	{
		FreeLibrary(g_xinput_dll);
		g_xinput_dll = NULL;
		g_xinput_get_state = NULL;
		g_xinput_set_state = NULL;
	}
}

void input_activate(void) { g_input_active = true; }
void input_deactivate(void) { g_input_active = false; }
bool input_is_active(void) { return g_input_active; }
void input_kick(void) {}

void input_flush(void)
{
	memset(g_key_frames, 0, sizeof(g_key_frames));
	memset(g_key_msec, 0, sizeof(g_key_msec));
	memset(g_gamepads, 0, sizeof(g_gamepads));
	g_key_queue_head = g_key_queue_tail = 0;
	g_accum_dx = g_accum_dy = g_accum_wheel = 0;
	g_raw_look_dx = g_raw_look_dy = 0;
	oh2_kbm_reset(&g_kbm_state);
}

static SHORT apply_stick_deadzone(SHORT raw, int deadzone = 9000)
{
	int v = (int)raw;
	if (v > deadzone)
	{
		return (SHORT)(((v - deadzone) * 32767) / (32767 - deadzone));
	}
	if (v < -deadzone)
	{
		int mag = -v;
		if (mag > 32767) mag = 32767;
		return (SHORT)(-(((mag - deadzone) * 32767) / (32767 - deadzone)));
	}
	return 0;
}

static bool xinput_pad_is_idle(OH2_XINPUT_GAMEPAD const *xi)
{
	return xi->wButtons == 0 &&
		xi->bLeftTrigger <= 30 &&
		xi->bRightTrigger <= 30 &&
		apply_stick_deadzone(xi->sThumbLX) == 0 &&
		apply_stick_deadzone(xi->sThumbLY) == 0 &&
		apply_stick_deadzone(xi->sThumbRX) == 0 &&
		apply_stick_deadzone(xi->sThumbRY) == 0;
}

static void apply_xinput_pad(gamepad_state *gp, OH2_XINPUT_GAMEPAD const *xi, int controller_index, long elapsed)
{
	port_config const *pcfg = port_get_config();
	oh2_controller_bindings def_cb;
	oh2_controller_bindings const *cb = NULL;
	if (pcfg && controller_index >= 0 && controller_index < k_oh2_controller_slot_count)
	{
		cb = &pcfg->controller_bindings[controller_index];
	}
	else
	{
		oh2_controller_bindings_defaults(&def_cb);
		cb = &def_cb;
	}
	int dz = cb->stick_deadzone;
	if (dz < 0) dz = 0;
	if (dz > 16000) dz = 16000;

	WORD b = xi->wButtons;
	BYTE lt_val = cb->swap_triggers ? xi->bRightTrigger : xi->bLeftTrigger;
	BYTE rt_val = cb->swap_triggers ? xi->bLeftTrigger : xi->bRightTrigger;

	bool phys_down[k_oh2_pad_btn_count] = {
		(b & 0x1000) != 0, /* OH2_PAD_A */
		(b & 0x2000) != 0, /* OH2_PAD_B */
		(b & 0x4000) != 0, /* OH2_PAD_X */
		(b & 0x8000) != 0, /* OH2_PAD_Y */
		(b & 0x0200) != 0, /* OH2_PAD_BLACK */
		(b & 0x0100) != 0, /* OH2_PAD_WHITE */
		lt_val > 30,       /* OH2_PAD_LT */
		rt_val > 30,       /* OH2_PAD_RT */
		(b & 0x0001) != 0, /* OH2_PAD_DPAD_UP */
		(b & 0x0002) != 0, /* OH2_PAD_DPAD_DOWN */
		(b & 0x0004) != 0, /* OH2_PAD_DPAD_LEFT */
		(b & 0x0008) != 0, /* OH2_PAD_DPAD_RIGHT */
		(b & 0x0010) != 0, /* OH2_PAD_START */
		(b & 0x0020) != 0, /* OH2_PAD_BACK */
		(b & 0x0040) != 0, /* OH2_PAD_LTHUMB */
		(b & 0x0080) != 0  /* OH2_PAD_RTHUMB */
	};
	BYTE phys_analog[k_oh2_pad_btn_count] = {
		(b & 0x1000) ? 255 : 0, (b & 0x2000) ? 255 : 0, (b & 0x4000) ? 255 : 0, (b & 0x8000) ? 255 : 0,
		(b & 0x0200) ? 255 : 0, (b & 0x0100) ? 255 : 0, lt_val, rt_val,
		0, 0, 0, 0, 0, 0, 0, 0
	};
	bool logi_down[k_oh2_pad_btn_count] = {};
	BYTE logi_analog[k_oh2_pad_btn_count] = {};
	for (int p = 0; p < k_oh2_pad_btn_count; p++)
	{
		int l = (int)cb->button_map[p];
		if (l < 0 || l >= k_oh2_pad_btn_count) l = p;
		if (phys_down[p]) logi_down[l] = true;
		BYTE av = (p < 8) ? phys_analog[p] : (phys_down[p] ? 255 : 0);
		if (av > logi_analog[l]) logi_analog[l] = av;
	}

	gp->analog_buttons[_gamepad_analog_button_a] = logi_analog[OH2_PAD_A];
	gp->analog_buttons[_gamepad_analog_button_b] = logi_analog[OH2_PAD_B];
	gp->analog_buttons[_gamepad_analog_button_x] = logi_analog[OH2_PAD_X];
	gp->analog_buttons[_gamepad_analog_button_y] = logi_analog[OH2_PAD_Y];
	gp->analog_buttons[_gamepad_analog_button_black] = logi_analog[OH2_PAD_BLACK];
	gp->analog_buttons[_gamepad_analog_button_white] = logi_analog[OH2_PAD_WHITE];
	gp->analog_buttons[_gamepad_analog_button_left_trigger] = logi_analog[OH2_PAD_LT];
	gp->analog_buttons[_gamepad_analog_button_right_trigger] = logi_analog[OH2_PAD_RT];

	update_button(&gp->button_frames[_gamepad_analog_button_a], &gp->button_msec[_gamepad_analog_button_a], logi_down[OH2_PAD_A], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_b], &gp->button_msec[_gamepad_analog_button_b], logi_down[OH2_PAD_B], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_x], &gp->button_msec[_gamepad_analog_button_x], logi_down[OH2_PAD_X], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_y], &gp->button_msec[_gamepad_analog_button_y], logi_down[OH2_PAD_Y], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_black], &gp->button_msec[_gamepad_analog_button_black], logi_down[OH2_PAD_BLACK], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_white], &gp->button_msec[_gamepad_analog_button_white], logi_down[OH2_PAD_WHITE], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_left_trigger], &gp->button_msec[_gamepad_analog_button_left_trigger], logi_down[OH2_PAD_LT], elapsed);
	update_button(&gp->button_frames[_gamepad_analog_button_right_trigger], &gp->button_msec[_gamepad_analog_button_right_trigger], logi_down[OH2_PAD_RT], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_dpad_up], &gp->button_msec[_gamepad_binary_button_dpad_up], logi_down[OH2_PAD_DPAD_UP], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_dpad_down], &gp->button_msec[_gamepad_binary_button_dpad_down], logi_down[OH2_PAD_DPAD_DOWN], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_dpad_left], &gp->button_msec[_gamepad_binary_button_dpad_left], logi_down[OH2_PAD_DPAD_LEFT], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_dpad_right], &gp->button_msec[_gamepad_binary_button_dpad_right], logi_down[OH2_PAD_DPAD_RIGHT], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_start], &gp->button_msec[_gamepad_binary_button_start], logi_down[OH2_PAD_START], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_back], &gp->button_msec[_gamepad_binary_button_back], logi_down[OH2_PAD_BACK], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_left_thumb], &gp->button_msec[_gamepad_binary_button_left_thumb], logi_down[OH2_PAD_LTHUMB], elapsed);
	update_button(&gp->button_frames[_gamepad_binary_button_right_thumb], &gp->button_msec[_gamepad_binary_button_right_thumb], logi_down[OH2_PAD_RTHUMB], elapsed);

	SHORT lx = apply_stick_deadzone(xi->sThumbLX, dz);
	SHORT ly = apply_stick_deadzone(xi->sThumbLY, dz);
	SHORT rx = apply_stick_deadzone(xi->sThumbRX, dz);
	SHORT ry = apply_stick_deadzone(xi->sThumbRY, dz);
	if (cb->swap_sticks)
	{
		SHORT tx = lx, ty = ly;
		lx = rx; ly = ry;
		rx = tx; ry = ty;
	}
	if (cb->invert_y_override)
	{
		ry = (ry == -32768) ? 32767 : (SHORT)(-ry);
	}
	gp->sticks[_gamepad_stick_left].x = lx;
	gp->sticks[_gamepad_stick_left].y = ly;
	gp->sticks[_gamepad_stick_right].x = rx;
	gp->sticks[_gamepad_stick_right].y = ry;
}

void input_update(void)
{
	if (!g_input_initialized || !g_input_active) return;
	long now = (long)GetTickCount();
	long elapsed = now - g_last_msec;
	if (elapsed < 0) elapsed = 0;
	if (elapsed > 100) elapsed = 100;
	g_last_msec = now;

	port_config const *pcfg = port_get_config();
	bool const headless = pcfg && pcfg->headless;
	bool const browser_open = oh2_browser_is_visible() || oh2_options_is_visible();
	bool const poll_os = (!headless && g_window_focused && !browser_open);

	/* Update mouse state (map port indices 0=LMB,1=RMB,2=MMB to input.h Left=0,Middle=1,Right=2) */
	g_mouse.dx = poll_os ? g_accum_dx : 0;
	g_mouse.dy = poll_os ? g_accum_dy : 0;
	g_mouse.dw = poll_os ? g_accum_wheel : 0;
	g_accum_dx = g_accum_dy = g_accum_wheel = 0;
	if (poll_os && pcfg && pcfg->raw_mouse_aim && !port_input_is_ui_active())
	{
		g_raw_look_dx += g_mouse.dx;
		g_raw_look_dy += g_mouse.dy;
	}
	else
	{
		g_raw_look_dx = 0;
		g_raw_look_dy = 0;
	}
	int const halo_btn_src[NUMBER_OF_MOUSE_BUTTONS] = {
		k_oh2_kbm_mouse_lmb,
		k_oh2_kbm_mouse_mmb,
		k_oh2_kbm_mouse_rmb
	};
	for (int i = 0; i < NUMBER_OF_MOUSE_BUTTONS; i++)
	{
		bool mdown = (!browser_open && poll_os) ? g_mouse_buttons_down[halo_btn_src[i]] : false;
		update_button(&g_mouse_button_ticks[i], &g_mouse_button_msec[i], mdown, elapsed);
		g_mouse.button_frames[i] = g_mouse_button_ticks[i];
		g_mouse.button_msec[i] = g_mouse_button_msec[i];
	}

	/* Snapshot OS keyboard state once per frame (1 syscall instead of 512 GetAsyncKeyState calls) */
	BYTE kb_state[256];
	memset(kb_state, 0, sizeof(kb_state));
	if (poll_os)
	{
		GetKeyboardState(kb_state);
	}

	/* Update keyboard frame/msec tables (aggregate aliased VK pairs before stepping once per Halo key) */
	bool halo_key_down[NUMBER_OF_KEYS];
	memset(halo_key_down, 0, sizeof(halo_key_down));
	if (!browser_open)
	{
		for (int vk = 1; vk < 256; vk++)
		{
			short hk = vk_to_halo_key(vk);
			if (hk >= 0 && hk < NUMBER_OF_KEYS)
			{
				if (g_vk_down[vk] || (poll_os && (kb_state[vk] & 0x80) != 0))
				{
					halo_key_down[hk] = true;
				}
			}
		}
	}
	for (int hk = 0; hk < NUMBER_OF_KEYS; hk++)
	{
		update_button(&g_key_frames[hk], &g_key_msec[hk], halo_key_down[hk], elapsed);
	}

	/* Poll up to 4 XInput controllers */
	bool pad0_idle = true;
	static oh2_browser_xinput_nav_state s_browser_xi_nav;
	bool const server_browser_open = oh2_browser_is_visible();
	if (server_browser_open && !headless && g_window_focused && g_xinput_get_state)
	{
		OH2_XINPUT_STATE st;
		memset(&st, 0, sizeof(st));
		if (g_xinput_get_state(0, &st) == ERROR_SUCCESS)
		{
			int vks[12];
			int vn = oh2_browser_map_xinput_edges(
				&s_browser_xi_nav, true,
				(uint16_t)st.Gamepad.wButtons, (int16_t)st.Gamepad.sThumbLY,
				(uint32_t)now, vks);
			for (int vi = 0; vi < vn; vi++)
			{
				oh2_browser_on_key(vks[vi]);
			}
		}
		else
		{
			int vks[12];
			oh2_browser_map_xinput_edges(&s_browser_xi_nav, false, 0, 0, (uint32_t)now, vks);
		}
	}
	else
	{
		int vks[12];
		oh2_browser_map_xinput_edges(&s_browser_xi_nav, false, 0, 0, (uint32_t)now, vks);
	}
	for (DWORD i = 0; i < k_number_of_controllers; i++)
	{
		g_xinput_connected[i] = false;
		if (poll_os && g_xinput_get_state)
		{
			OH2_XINPUT_STATE st;
			memset(&st, 0, sizeof(st));
			if (g_xinput_get_state(i, &st) == ERROR_SUCCESS)
			{
				g_xinput_connected[i] = true;
				apply_xinput_pad(&g_gamepads[i], &st.Gamepad, (int)i, elapsed);
				if (i == 0) pad0_idle = xinput_pad_is_idle(&st.Gamepad);
			}
		}
	}

	/* Keyboard fallback for controller 0 when no XInput pad is connected or pad 0 is completely idle */
	if (!g_xinput_connected[0] || pad0_idle)
	{
		gamepad_state *gp = &g_gamepads[0];
		if (browser_open || (!headless && !g_window_focused && !(pcfg && (pcfg->test_menu || pcfg->test_xbl || pcfg->test_walk || pcfg->test_grenade || pcfg->test_fire || pcfg->bench_vehicles_path[0] != '\0'))))
		{
			memset(gp, 0, sizeof(*gp));
			g_raw_look_dx = g_raw_look_dy = 0;
			oh2_kbm_reset(&g_kbm_state);
			return;
		}
		auto key = [poll_os, &kb_state](int vk) -> bool { return g_vk_down[vk] || (poll_os && (kb_state[vk] & 0x80) != 0); };

		bool vk_snap[256];
		for (int vk = 0; vk < 256; vk++) vk_snap[vk] = key(vk);
		bool mouse_snap[k_oh2_kbm_mouse_count] = {
			g_mouse_buttons_down[k_oh2_kbm_mouse_lmb] || (poll_os && (kb_state[VK_LBUTTON] & 0x80) != 0),
			g_mouse_buttons_down[k_oh2_kbm_mouse_rmb] || (poll_os && (kb_state[VK_RBUTTON] & 0x80) != 0),
			g_mouse_buttons_down[k_oh2_kbm_mouse_mmb] || (poll_os && (kb_state[VK_MBUTTON] & 0x80) != 0),
			g_mouse_buttons_down[k_oh2_kbm_mouse_x1] || (poll_os && (kb_state[VK_XBUTTON1] & 0x80) != 0),
			g_mouse_buttons_down[k_oh2_kbm_mouse_x2] || (poll_os && (kb_state[VK_XBUTTON2] & 0x80) != 0)
		};

		oh2_kbm_gamepad_buttons kb;
		oh2_kbm_resolve_bound(
			&g_kbm_state,
			vk_snap,
			mouse_snap,
			(int)g_mouse.dw,
			port_input_is_ui_active(),
			pcfg ? &pcfg->kbm_bindings : NULL,
			&kb);

		short lx = kb.left_stick_x;
		short ly = kb.left_stick_y;
		bool a_down = kb.a;
		bool b_down = kb.b;
		bool x_down = kb.x;
		bool y_down = kb.y;
		bool white_down = kb.white;
		bool black_down = kb.black;
		bool start_down = kb.start;
		bool back_down = kb.back;
		bool lt_thumb_down = kb.left_thumb;
		bool rt_thumb_down = kb.right_thumb;
		bool up_down = kb.dpad_up;
		bool dn_down = kb.dpad_down;
		bool lt_down = kb.dpad_left;
		bool rt_down = kb.dpad_right;
		bool rtrig = kb.right_trigger;
		bool ltrig = kb.left_trigger;
		if (pcfg && pcfg->test_fire && (g_mouse_buttons_down[0] || key(VK_SPACE)))
		{
			rtrig = g_mouse_buttons_down[0];
			a_down = a_down || key(VK_SPACE);
		}
		if (pcfg && pcfg->test_walk)
		{
			long f = pcfg->frames_presented;
			if (f >= 90 && f <= 150) { lx = 0; ly = 32000; }
			else if (f >= 151 && f <= 190) { lx = 32000; ly = 0; }
			else if (f >= 191 && f <= 200) { a_down = true; }
		}
		if (pcfg && pcfg->test_grenade)
		{
			long f = pcfg->frames_presented;
			if (f >= 125 && f <= 130) { ltrig = true; }
		}
		if (pcfg && (pcfg->test_menu || pcfg->test_xbl))
		{
			static int s_last_scr = -999;
			static int s_scr_frames = 0;
			static bool s_last_dlg = false;
			static int s_dlg_frames = 0;
			static int s_dlg_seq = 0;
			static int s_mm_step = 0;
			int scr = (int)user_interface_get_current_driving_screen();
			bool has_dlg = user_interface_active_on_channel_in_window(_user_interface_channel_gameshell_dialog, _console_window);
			if (scr != s_last_scr)
			{
				port_log("test_menu: screen=%d (dlg=%d, f=%ld)", scr, (int)has_dlg, pcfg->frames_presented);
				s_last_scr = scr;
				s_scr_frames = 0;
				s_mm_step = 0;
			}
			else s_scr_frames++;
			if (has_dlg != s_last_dlg)
			{
				port_log("test_menu: dlg=%d (screen=%d, f=%ld)", (int)has_dlg, scr, pcfg->frames_presented);
				s_last_dlg = has_dlg;
				s_dlg_frames = 0;
				if (has_dlg) s_dlg_seq++;
			}
			else s_dlg_frames++;

			if (scr == (int)_screen_press_start_introduction)
			{
				if (!has_dlg && s_scr_frames >= 25 && s_scr_frames <= 28)
				{
					a_down = true;
				}
				else if (has_dlg)
				{
					/* Choose Profile (item 0=Create New, 1=Halo0001, 2=Default) -> Sign In to Xbox Live (item 0=Don't Sign In) */
					if (s_dlg_frames >= 25 && s_dlg_frames <= 28) dn_down = true;
					else if (s_dlg_frames >= 50 && s_dlg_frames <= 53) a_down = true;
					else if (s_dlg_frames >= 100 && s_dlg_frames <= 103) a_down = true;
					else if (s_dlg_frames >= 150 && s_dlg_frames <= 153) a_down = true;
				}
			}
			else if (scr == (int)_screen_main_menu)
			{
				if (pcfg->test_xbl)
				{
					/* Navigate Campaign -> Multiplayer/Xbox Live -> handle Choose Player/Sign-In dialogs */
					if (!has_dlg)
					{
						if (s_scr_frames >= 120 && s_scr_frames <= 123) dn_down = true;
						else if (s_scr_frames >= 165 && s_scr_frames <= 168) a_down = true;
					}
					else
					{
						/* On Choose Player / Sign-In dialog, wait then step down once on first dialog and press A */
						if (s_dlg_seq == 1 && s_dlg_frames >= 30 && s_dlg_frames <= 33) dn_down = true;
						else if (s_dlg_frames >= 65 && s_dlg_frames <= 68) a_down = true;
						else if (s_dlg_frames >= 125 && s_dlg_frames <= 128) a_down = true;
					}
				}
				else if (!has_dlg)
				{
					/* Single-frame edge pulses hit Campaign -> Xbox Live -> Split Screen -> A reliably */
					if (s_scr_frames == 80 && s_mm_step == 0) { dn_down = true; s_mm_step = 1; }
					else if (s_scr_frames == 105 && s_mm_step == 1) { dn_down = true; s_mm_step = 2; }
					else if (s_scr_frames == 130 && s_mm_step == 2) { a_down = true; s_mm_step = 3; }
				}
			}
			else if (scr == (int)_screen_4way_signin && !has_dlg)
			{
				if (s_scr_frames == 40) a_down = true;
			}
		}
		bool bench_override = false;
		short bench_rx = 0, bench_ry = 0;
		if (pcfg && pcfg->bench_vehicles_path[0] != '\0')
		{
			short blx = 0, bly = 0, brx = 0, bry = 0;
			bool blt = false, brt = false, ba = false;
			if (oh2_bench_vehicles_get_input(&blx, &bly, &brx, &bry, &blt, &brt, &ba))
			{
				lx = blx;
				ly = bly;
				ltrig = blt;
				rtrig = brt;
				a_down = ba;
				bench_rx = brx;
				bench_ry = bry;
				bench_override = true;
			}
		}
		gp->sticks[_gamepad_stick_left].x = lx;
		gp->sticks[_gamepad_stick_left].y = ly;

		if (bench_override)
		{
			gp->sticks[_gamepad_stick_right].x = bench_rx;
			gp->sticks[_gamepad_stick_right].y = bench_ry;
		}
		else if (pcfg && pcfg->raw_mouse_aim)
		{
			/* Direct raw mouse look is injected in player_control_build_action(). */
			gp->sticks[_gamepad_stick_right].x = 0;
			gp->sticks[_gamepad_stick_right].y = 0;
		}
		else
		{
			float sens = (pcfg && pcfg->mouse_sensitivity > 0.0f) ? pcfg->mouse_sensitivity : 1.0f;
			if (sens < 0.1f) sens = 0.1f;
			if (sens > 5.0f) sens = 5.0f;
			float y_sign = (pcfg && pcfg->invert_y) ? 1.0f : -1.0f;
			long rx = (long)((float)g_mouse.dx * 512.0f * sens);
			long ry = (long)(y_sign * (float)g_mouse.dy * 512.0f * sens);
			if (rx > 32767L) rx = 32767L;
			if (rx < -32767L) rx = -32767L;
			if (ry > 32767L) ry = 32767L;
			if (ry < -32767L) ry = -32767L;
			gp->sticks[_gamepad_stick_right].x = (short)rx;
			gp->sticks[_gamepad_stick_right].y = (short)ry;
		}

		gp->analog_buttons[_gamepad_analog_button_a] = a_down ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_b] = b_down ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_x] = x_down ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_y] = y_down ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_black] = black_down ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_white] = white_down ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_left_trigger] = ltrig ? 255 : 0;
		gp->analog_buttons[_gamepad_analog_button_right_trigger] = rtrig ? 255 : 0;
		update_button(&gp->button_frames[_gamepad_analog_button_a], &gp->button_msec[_gamepad_analog_button_a], a_down, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_b], &gp->button_msec[_gamepad_analog_button_b], b_down, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_x], &gp->button_msec[_gamepad_analog_button_x], x_down, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_y], &gp->button_msec[_gamepad_analog_button_y], y_down, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_black], &gp->button_msec[_gamepad_analog_button_black], black_down, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_white], &gp->button_msec[_gamepad_analog_button_white], white_down, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_left_trigger], &gp->button_msec[_gamepad_analog_button_left_trigger], ltrig, elapsed);
		update_button(&gp->button_frames[_gamepad_analog_button_right_trigger], &gp->button_msec[_gamepad_analog_button_right_trigger], rtrig, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_start], &gp->button_msec[_gamepad_binary_button_start], start_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_back], &gp->button_msec[_gamepad_binary_button_back], back_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_left_thumb], &gp->button_msec[_gamepad_binary_button_left_thumb], lt_thumb_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_right_thumb], &gp->button_msec[_gamepad_binary_button_right_thumb], rt_thumb_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_dpad_up], &gp->button_msec[_gamepad_binary_button_dpad_up], up_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_dpad_down], &gp->button_msec[_gamepad_binary_button_dpad_down], dn_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_dpad_left], &gp->button_msec[_gamepad_binary_button_dpad_left], lt_down, elapsed);
		update_button(&gp->button_frames[_gamepad_binary_button_dpad_right], &gp->button_msec[_gamepad_binary_button_dpad_right], rt_down, elapsed);
	}
	else
	{
		/* Active XInput pad 0 owns look; do not let stale raw mouse deltas leak into player 0. */
		g_raw_look_dx = 0;
		g_raw_look_dy = 0;
	}
}

byte input_key_frames_down(short key_code)
{
	return (key_code >= 0 && key_code < NUMBER_OF_KEYS) ? g_key_frames[key_code] : 0;
}

word input_key_msec_down(short key_code)
{
	return (key_code >= 0 && key_code < NUMBER_OF_KEYS) ? g_key_msec[key_code] : 0;
}

bool input_peek_key(key_stroke *out_key)
{
	if (g_key_queue_head == g_key_queue_tail) return false;
	if (out_key) *out_key = g_key_queue[g_key_queue_tail];
	return true;
}

bool input_get_key(key_stroke *out_key)
{
	if (g_key_queue_head == g_key_queue_tail) return false;
	if (out_key) *out_key = g_key_queue[g_key_queue_tail];
	g_key_queue_tail = (g_key_queue_tail + 1) % k_key_queue_size;
	return true;
}

mouse_state const *input_get_mouse_state(void) { return &g_mouse; }
void input_suppress(void) {}
void input_feedback_suppress(bool) {}

byte input_mouse_button_ticks_down(short button)
{
	return (button >= 0 && button < 3) ? g_mouse_button_ticks[button] : 0;
}

word input_mouse_button_msec_down(short button)
{
	return (button >= 0 && button < 3) ? g_mouse_button_msec[button] : 0;
}

bool input_has_gamepad(short gamepad_index)
{
	if (gamepad_index == 0) return true;
	if (gamepad_index >= 0 && gamepad_index < k_number_of_controllers) return g_xinput_connected[gamepad_index];
	return false;
}

gamepad_state const *input_get_gamepad_state(short gamepad_index)
{
	if (gamepad_index < 0 || gamepad_index >= k_number_of_controllers) return &g_gamepads[0];
	return &g_gamepads[gamepad_index];
}

e_gamepad_type input_get_gamepad_type(short gamepad_index)
{
	return input_has_gamepad(gamepad_index) ? _gamepad_type_s : _gamepad_type_unknown;
}

bool input_gamepad_has_memory_unit(e_memory_unit memory_unit, char *drive_letter)
{
	if (memory_unit == _memory_unit_hard_drive)
	{
		if (drive_letter) *drive_letter = 'u';
		return true;
	}
	return false;
}

void input_clear_all_rumblers(void)
{
	for (short i = 0; i < k_number_of_controllers; i++)
	{
		input_set_gamepad_rumbler_state(i, 0, 0);
	}
}

void input_set_gamepad_rumbler_state(short gamepad_index, word left, word right)
{
	if (!g_xinput_set_state || gamepad_index < 0 || gamepad_index >= k_number_of_controllers) return;
	if (!g_xinput_connected[gamepad_index]) return;
	OH2_XINPUT_VIBRATION vib = { left, right };
	g_xinput_set_state((DWORD)gamepad_index, &vib);
}

void input_vertical_blank_interrupt(void) {}
long input_get_memory_units_last_change_time(void) { return 0; }
void input_get_raw_data_string(char *buffer, short size)
{
	if (buffer && size > 0) buffer[0] = '\0';
}
