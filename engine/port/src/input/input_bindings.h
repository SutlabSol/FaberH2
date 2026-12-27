#ifndef __OPENH2_INPUT_BINDINGS_H__
#define __OPENH2_INPUT_BINDINGS_H__
#pragma once

#include <stdint.h>

/* Portable, asset-free per-player KBM + 4-controller rebinding model.
 * Stored in config.toml strictly outside retail Xbox profile files (u:\).
 *
 * Portable input code encoding (int32_t):
 *   0           = unbound
 *   1..255      = Win32 virtual key codes (VK_*, 'A'..'Z', '0'..'9')
 *   0x100..0x104 = mouse buttons (LMB, RMB, MMB, MOUSE4, MOUSE5)
 *   0x110..0x111 = mouse wheel (MWHEEL_UP, MWHEEL_DOWN)
 */

enum oh2_input_code_consts
{
	OH2_INPUT_NONE        = 0,
	OH2_INPUT_MOUSE_LMB   = 0x100,
	OH2_INPUT_MOUSE_RMB   = 0x101,
	OH2_INPUT_MOUSE_MMB   = 0x102,
	OH2_INPUT_MOUSE_4     = 0x103,
	OH2_INPUT_MOUSE_5     = 0x104,
	OH2_INPUT_WHEEL_UP    = 0x110,
	OH2_INPUT_WHEEL_DOWN  = 0x111
};

enum oh2_bind_action
{
	OH2_ACT_MOVE_FORWARD = 0,
	OH2_ACT_MOVE_BACKWARD,
	OH2_ACT_MOVE_LEFT,
	OH2_ACT_MOVE_RIGHT,
	OH2_ACT_JUMP,           /* Xbox A */
	OH2_ACT_MELEE,          /* Xbox B */
	OH2_ACT_RELOAD_ACTION,  /* Xbox X */
	OH2_ACT_SWITCH_WEAPON,  /* Xbox Y */
	OH2_ACT_FLASHLIGHT_DUAL,/* Xbox White */
	OH2_ACT_SWITCH_GRENADE, /* Xbox Black */
	OH2_ACT_THROW_GRENADE,  /* Xbox Left Trigger */
	OH2_ACT_FIRE,           /* Xbox Right Trigger */
	OH2_ACT_CROUCH,         /* Xbox Left Thumb */
	OH2_ACT_ZOOM,           /* Xbox Right Thumb */
	OH2_ACT_PAUSE,          /* Xbox Start */
	OH2_ACT_SCOREBOARD,     /* Xbox Back */
	OH2_ACT_DPAD_UP,
	OH2_ACT_DPAD_DOWN,
	OH2_ACT_DPAD_LEFT,
	OH2_ACT_DPAD_RIGHT,
	k_oh2_bind_action_count
};

/* Logical Xbox button indices (0..15) for per-controller button_map[physical] = logical. */
enum oh2_pad_btn
{
	OH2_PAD_A = 0,
	OH2_PAD_B,
	OH2_PAD_X,
	OH2_PAD_Y,
	OH2_PAD_BLACK,
	OH2_PAD_WHITE,
	OH2_PAD_LT,
	OH2_PAD_RT,
	OH2_PAD_DPAD_UP,
	OH2_PAD_DPAD_DOWN,
	OH2_PAD_DPAD_LEFT,
	OH2_PAD_DPAD_RIGHT,
	OH2_PAD_START,
	OH2_PAD_BACK,
	OH2_PAD_LTHUMB,
	OH2_PAD_RTHUMB,
	k_oh2_pad_btn_count
};

enum { k_oh2_controller_slot_count = 4 };

struct oh2_kbm_bindings
{
	int32_t primary[k_oh2_bind_action_count];
	int32_t secondary[k_oh2_bind_action_count];
};

struct oh2_controller_bindings
{
	uint8_t button_map[k_oh2_pad_btn_count];
	bool swap_sticks;
	bool swap_triggers;
	int stick_deadzone; /* default 9000, clamped [0, 16000] */
	bool invert_y_override;
};

void oh2_kbm_bindings_defaults(oh2_kbm_bindings *out);
void oh2_controller_bindings_defaults(oh2_controller_bindings *out);
void oh2_controller_bindings_clamp(oh2_controller_bindings *cb);
bool oh2_controller_bindings_is_default(oh2_controller_bindings const &cb);

char const *oh2_bind_action_key(int action);
char const *oh2_bind_action_label(int action);
int oh2_bind_action_from_key(char const *key);

char const *oh2_pad_btn_name(int btn);
int oh2_pad_btn_from_name(char const *name);

char const *oh2_input_code_to_name(int32_t code);
int32_t oh2_input_name_to_code(char const *name);

/* Parse comma-separated pair like "SPACE, ENTER" into primary & secondary. */
void oh2_parse_binding_pair(char const *text, int32_t *out_primary, int32_t *out_secondary);
void oh2_format_binding_pair(int32_t primary, int32_t secondary, char *out_buf, int out_buf_size);

/* Query whether a single input code is currently active. */
bool oh2_input_code_is_active(
	int32_t code,
	bool const key_down[256],
	bool const mouse_down[5],
	int wheel_pulse);

#endif // __OPENH2_INPUT_BINDINGS_H__
