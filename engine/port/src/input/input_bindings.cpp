#include "input_bindings.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#define VK_BACK    0x08
#define VK_TAB     0x09
#define VK_RETURN  0x0D
#define VK_SHIFT   0x10
#define VK_CONTROL 0x11
#define VK_MENU    0x12
#define VK_ESCAPE  0x1B
#define VK_SPACE   0x20
#define VK_PRIOR   0x21
#define VK_NEXT    0x22
#define VK_END     0x23
#define VK_HOME    0x24
#define VK_LEFT    0x25
#define VK_UP      0x26
#define VK_RIGHT   0x27
#define VK_DOWN    0x28
#define VK_INSERT  0x2D
#define VK_DELETE  0x2E
#define VK_F1      0x70
#define VK_F2      0x71
#define VK_F3      0x72
#define VK_F4      0x73
#define VK_F5      0x74
#define VK_F6      0x75
#define VK_F7      0x76
#define VK_F8      0x77
#define VK_F9      0x78
#define VK_F10     0x79
#define VK_F11     0x7A
#define VK_F12     0x7B
#define VK_LSHIFT  0xA0
#define VK_RSHIFT  0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU   0xA4
#define VK_RMENU   0xA5
#endif

static int stricmp_ascii(char const *a, char const *b)
{
	if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
	while (*a && *b)
	{
		int ca = tolower((unsigned char)*a++);
		int cb = tolower((unsigned char)*b++);
		if (ca != cb) return ca - cb;
	}
	return (unsigned char)*a - (unsigned char)*b;
}

static void trim_inplace(char *s)
{
	if (!s) return;
	size_t len = strlen(s);
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
		s[--len] = '\0';
	char *p = s;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

struct s_action_meta
{
	char const *key;
	char const *label;
};

static s_action_meta const k_action_meta[k_oh2_bind_action_count] = {
	{ "move_forward",    "Move Forward" },
	{ "move_backward",   "Move Backward" },
	{ "move_left",       "Move Left" },
	{ "move_right",      "Move Right" },
	{ "jump",            "Jump / Accept (A)" },
	{ "melee",           "Melee / Back (B)" },
	{ "reload_action",   "Reload / Action (X)" },
	{ "switch_weapon",   "Switch Weapon (Y)" },
	{ "flashlight_dual", "Flashlight / Dual (White)" },
	{ "switch_grenade",  "Switch Grenade (Black)" },
	{ "throw_grenade",   "Throw Grenade (LT)" },
	{ "fire",            "Fire Weapon (RT)" },
	{ "crouch",          "Crouch (L-Thumb)" },
	{ "zoom",            "Zoom Scope (R-Thumb)" },
	{ "pause",           "Pause / Menu (Start)" },
	{ "scoreboard",      "Scoreboard (Back)" },
	{ "dpad_up",         "D-Pad Up" },
	{ "dpad_down",       "D-Pad Down" },
	{ "dpad_left",       "D-Pad Left" },
	{ "dpad_right",      "D-Pad Right" }
};

static char const *const k_pad_btn_names[k_oh2_pad_btn_count] = {
	"A", "B", "X", "Y", "BLACK", "WHITE", "LT", "RT",
	"DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT",
	"START", "BACK", "LTHUMB", "RTHUMB"
};

struct s_code_name { int32_t code; char const *name; };
static s_code_name const k_special_codes[] = {
	{ OH2_INPUT_NONE,       "NONE" },
	{ OH2_INPUT_MOUSE_LMB,  "LMB" },
	{ OH2_INPUT_MOUSE_RMB,  "RMB" },
	{ OH2_INPUT_MOUSE_MMB,  "MMB" },
	{ OH2_INPUT_MOUSE_4,    "MOUSE4" },
	{ OH2_INPUT_MOUSE_5,    "MOUSE5" },
	{ OH2_INPUT_WHEEL_UP,   "MWHEEL_UP" },
	{ OH2_INPUT_WHEEL_DOWN, "MWHEEL_DOWN" },
	{ VK_SPACE,    "SPACE" },
	{ VK_RETURN,   "ENTER" },
	{ VK_ESCAPE,   "ESC" },
	{ VK_BACK,     "BACKSPACE" },
	{ VK_TAB,      "TAB" },
	{ VK_SHIFT,    "SHIFT" },
	{ VK_LSHIFT,   "LSHIFT" },
	{ VK_RSHIFT,   "RSHIFT" },
	{ VK_CONTROL,  "CTRL" },
	{ VK_LCONTROL, "LCTRL" },
	{ VK_RCONTROL, "RCTRL" },
	{ VK_MENU,     "ALT" },
	{ VK_LMENU,    "LALT" },
	{ VK_RMENU,    "RALT" },
	{ VK_UP,       "UP" },
	{ VK_DOWN,     "DOWN" },
	{ VK_LEFT,     "LEFT" },
	{ VK_RIGHT,    "RIGHT" },
	{ VK_INSERT,   "INSERT" },
	{ VK_DELETE,   "DELETE" },
	{ VK_HOME,     "HOME" },
	{ VK_END,      "END" },
	{ VK_PRIOR,    "PGUP" },
	{ VK_NEXT,     "PGDN" },
	{ VK_F1, "F1" }, { VK_F2, "F2" }, { VK_F3, "F3" }, { VK_F4, "F4" },
	{ VK_F5, "F5" }, { VK_F6, "F6" }, { VK_F7, "F7" }, { VK_F8, "F8" },
	{ VK_F9, "F9" }, { VK_F10, "F10" }, { VK_F11, "F11" }, { VK_F12, "F12" }
};

void oh2_kbm_bindings_defaults(oh2_kbm_bindings *out)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	out->primary[OH2_ACT_MOVE_FORWARD]    = 'W';
	out->primary[OH2_ACT_MOVE_BACKWARD]   = 'S';
	out->primary[OH2_ACT_MOVE_LEFT]       = 'A';
	out->primary[OH2_ACT_MOVE_RIGHT]      = 'D';
	out->primary[OH2_ACT_JUMP]            = VK_SPACE;
	out->secondary[OH2_ACT_JUMP]          = VK_RETURN;
	out->primary[OH2_ACT_MELEE]           = 'F';
	out->secondary[OH2_ACT_MELEE]         = 'V';
	out->primary[OH2_ACT_RELOAD_ACTION]   = 'E';
	out->secondary[OH2_ACT_RELOAD_ACTION] = 'R';
	out->primary[OH2_ACT_SWITCH_WEAPON]   = 'Q';
	out->secondary[OH2_ACT_SWITCH_WEAPON] = '1';
	out->primary[OH2_ACT_FLASHLIGHT_DUAL] = 'T';
	out->secondary[OH2_ACT_FLASHLIGHT_DUAL] = '4';
	out->primary[OH2_ACT_SWITCH_GRENADE]  = 'X';
	out->secondary[OH2_ACT_SWITCH_GRENADE] = OH2_INPUT_MOUSE_MMB;
	out->primary[OH2_ACT_THROW_GRENADE]   = 'G';
	out->secondary[OH2_ACT_THROW_GRENADE] = OH2_INPUT_MOUSE_RMB;
	out->primary[OH2_ACT_FIRE]            = OH2_INPUT_MOUSE_LMB;
	out->primary[OH2_ACT_CROUCH]          = VK_CONTROL;
	out->secondary[OH2_ACT_CROUCH]        = 'C';
	out->primary[OH2_ACT_ZOOM]            = VK_SHIFT;
	out->secondary[OH2_ACT_ZOOM]          = 'Z';
	out->primary[OH2_ACT_PAUSE]           = VK_F1;
	out->secondary[OH2_ACT_PAUSE]         = VK_ESCAPE;
	out->primary[OH2_ACT_SCOREBOARD]      = VK_TAB;
	out->primary[OH2_ACT_DPAD_UP]         = VK_UP;
	out->primary[OH2_ACT_DPAD_DOWN]       = VK_DOWN;
	out->primary[OH2_ACT_DPAD_LEFT]       = VK_LEFT;
	out->primary[OH2_ACT_DPAD_RIGHT]      = VK_RIGHT;
}

void oh2_controller_bindings_defaults(oh2_controller_bindings *out)
{
	if (!out) return;
	for (int i = 0; i < k_oh2_pad_btn_count; i++) out->button_map[i] = (uint8_t)i;
	out->swap_sticks = false;
	out->swap_triggers = false;
	out->stick_deadzone = 9000;
	out->invert_y_override = false;
}

void oh2_controller_bindings_clamp(oh2_controller_bindings *cb)
{
	if (!cb) return;
	for (int i = 0; i < k_oh2_pad_btn_count; i++)
	{
		if (cb->button_map[i] >= k_oh2_pad_btn_count) cb->button_map[i] = (uint8_t)i;
	}
	if (cb->stick_deadzone < 0) cb->stick_deadzone = 0;
	if (cb->stick_deadzone > 16000) cb->stick_deadzone = 16000;
}

bool oh2_controller_bindings_is_default(oh2_controller_bindings const &cb)
{
	if (cb.swap_sticks || cb.swap_triggers || cb.invert_y_override || cb.stick_deadzone != 9000)
		return false;
	for (int i = 0; i < k_oh2_pad_btn_count; i++)
	{
		if (cb.button_map[i] != (uint8_t)i) return false;
	}
	return true;
}

char const *oh2_bind_action_key(int action)
{
	if (action < 0 || action >= k_oh2_bind_action_count) return "";
	return k_action_meta[action].key;
}

char const *oh2_bind_action_label(int action)
{
	if (action < 0 || action >= k_oh2_bind_action_count) return "";
	return k_action_meta[action].label;
}

int oh2_bind_action_from_key(char const *key)
{
	if (!key || !key[0]) return -1;
	for (int i = 0; i < k_oh2_bind_action_count; i++)
	{
		if (stricmp_ascii(key, k_action_meta[i].key) == 0) return i;
	}
	return -1;
}

char const *oh2_pad_btn_name(int btn)
{
	if (btn < 0 || btn >= k_oh2_pad_btn_count) return "";
	return k_pad_btn_names[btn];
}

int oh2_pad_btn_from_name(char const *name)
{
	if (!name || !name[0]) return -1;
	for (int i = 0; i < k_oh2_pad_btn_count; i++)
	{
		if (stricmp_ascii(name, k_pad_btn_names[i]) == 0) return i;
	}
	return -1;
}

char const *oh2_input_code_to_name(int32_t code)
{
	if (code >= 'A' && code <= 'Z')
	{
		static char const k_alpha[26][2] = {
			"A","B","C","D","E","F","G","H","I","J","K","L","M",
			"N","O","P","Q","R","S","T","U","V","W","X","Y","Z"
		};
		return k_alpha[code - 'A'];
	}
	if (code >= '0' && code <= '9')
	{
		static char const k_digit[10][2] = { "0","1","2","3","4","5","6","7","8","9" };
		return k_digit[code - '0'];
	}
	for (size_t i = 0; i < sizeof(k_special_codes) / sizeof(k_special_codes[0]); i++)
	{
		if (k_special_codes[i].code == code) return k_special_codes[i].name;
	}
	static char s_vk_buf[16];
	if (code > 0 && code < 256)
	{
		snprintf(s_vk_buf, sizeof(s_vk_buf), "VK_%d", (int)code);
		return s_vk_buf;
	}
	return "NONE";
}

int32_t oh2_input_name_to_code(char const *name)
{
	if (!name || !name[0]) return OH2_INPUT_NONE;
	char buf[64];
	size_t n = strlen(name);
	if (n >= sizeof(buf)) n = sizeof(buf) - 1;
	memcpy(buf, name, n);
	buf[n] = '\0';
	trim_inplace(buf);
	if (!buf[0]) return OH2_INPUT_NONE;

	if (buf[1] == '\0')
	{
		char c = (char)toupper((unsigned char)buf[0]);
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return (int32_t)c;
	}
	for (size_t i = 0; i < sizeof(k_special_codes) / sizeof(k_special_codes[0]); i++)
	{
		if (stricmp_ascii(buf, k_special_codes[i].name) == 0) return k_special_codes[i].code;
	}
	if (stricmp_ascii(buf, "RETURN") == 0) return VK_RETURN;
	if (stricmp_ascii(buf, "ESCAPE") == 0) return VK_ESCAPE;
	if (stricmp_ascii(buf, "CONTROL") == 0) return VK_CONTROL;
	if (stricmp_ascii(buf, "X1") == 0 || stricmp_ascii(buf, "MOUSE_4") == 0) return OH2_INPUT_MOUSE_4;
	if (stricmp_ascii(buf, "X2") == 0 || stricmp_ascii(buf, "MOUSE_5") == 0) return OH2_INPUT_MOUSE_5;
	if ((buf[0] == 'V' || buf[0] == 'v') && (buf[1] == 'K' || buf[1] == 'k') && buf[2] == '_')
	{
		int v = atoi(buf + 3);
		if (v > 0 && v < 256) return (int32_t)v;
	}
	return OH2_INPUT_NONE;
}

void oh2_parse_binding_pair(char const *text, int32_t *out_primary, int32_t *out_secondary)
{
	if (!text) return;
	char buf[128];
	size_t n = strlen(text);
	if (n >= sizeof(buf)) n = sizeof(buf) - 1;
	memcpy(buf, text, n);
	buf[n] = '\0';
	char *comma = strchr(buf, ',');
	if (comma)
	{
		*comma = '\0';
		char *sec = comma + 1;
		trim_inplace(buf);
		trim_inplace(sec);
		if (out_primary) *out_primary = oh2_input_name_to_code(buf);
		if (out_secondary) *out_secondary = oh2_input_name_to_code(sec);
	}
	else
	{
		trim_inplace(buf);
		if (out_primary) *out_primary = oh2_input_name_to_code(buf);
		if (out_secondary) *out_secondary = OH2_INPUT_NONE;
	}
}

void oh2_format_binding_pair(int32_t primary, int32_t secondary, char *out_buf, int out_buf_size)
{
	if (!out_buf || out_buf_size <= 0) return;
	char p_str[32], s_str[32];
	snprintf(p_str, sizeof(p_str), "%s", oh2_input_code_to_name(primary));
	snprintf(s_str, sizeof(s_str), "%s", oh2_input_code_to_name(secondary));
	if (secondary != OH2_INPUT_NONE)
		snprintf(out_buf, (size_t)out_buf_size, "%s, %s", p_str, s_str);
	else
		snprintf(out_buf, (size_t)out_buf_size, "%s", p_str);
}

bool oh2_input_code_is_active(
	int32_t code,
	bool const key_down[256],
	bool const mouse_down[5],
	int wheel_pulse)
{
	if (code == OH2_INPUT_NONE) return false;
	if (code >= 1 && code < 256)
	{
		if (!key_down) return false;
		if (code == VK_SHIFT) return key_down[VK_SHIFT] || key_down[VK_LSHIFT] || key_down[VK_RSHIFT];
		if (code == VK_CONTROL) return key_down[VK_CONTROL] || key_down[VK_LCONTROL] || key_down[VK_RCONTROL];
		if (code == VK_MENU) return key_down[VK_MENU] || key_down[VK_LMENU] || key_down[VK_RMENU];
		return key_down[code];
	}
	if (code >= OH2_INPUT_MOUSE_LMB && code <= OH2_INPUT_MOUSE_5)
	{
		return mouse_down ? mouse_down[code - OH2_INPUT_MOUSE_LMB] : false;
	}
	if (code == OH2_INPUT_WHEEL_UP) return wheel_pulse > 0;
	if (code == OH2_INPUT_WHEEL_DOWN) return wheel_pulse < 0;
	return false;
}
