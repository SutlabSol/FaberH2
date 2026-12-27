#ifndef __OPENH2_KBM_CONTROLS_H__
#define __OPENH2_KBM_CONTROLS_H__
#pragma once

/* Pure, asset-free Keyboard & Mouse -> complete 16-button Xbox Halo 2 controller resolver.
 * Handles:
 *   - All 16 Xbox Halo 2 buttons (including White/Flashlight, Black, L/R thumb, D-pad, Start/Back)
 *   - 5 mouse buttons (0=LMB, 1=RMB, 2=MMB, 3=XBUTTON1, 4=XBUTTON2)
 *   - Smart ESC edge-latch (Start when pressed in gameplay, B/Cancel when pressed in UI)
 *   - Mouse wheel detent pulses (Y switch-weapon in gameplay, D-pad Up/Down in UI)
 */

enum
{
	k_oh2_kbm_mouse_lmb = 0,
	k_oh2_kbm_mouse_rmb = 1,
	k_oh2_kbm_mouse_mmb = 2,
	k_oh2_kbm_mouse_x1  = 3,
	k_oh2_kbm_mouse_x2  = 4,
	k_oh2_kbm_mouse_count = 5
};

struct oh2_kbm_state
{
	int esc_latched_mode; /* 0 = none, 1 = Start (gameplay), 2 = B/Cancel (UI) */
	int wheel_accum;
	bool last_ui_active;
};

struct oh2_kbm_raw_input
{
	bool key_w, key_a, key_s, key_d;
	bool key_space, key_enter;
	bool key_esc, key_backspace, key_f, key_v;
	bool key_e, key_r;
	bool key_q, key_1;
	bool key_t, key_4;       /* Xbox White: Flashlight / Active Camo / Dual-Wield pickup */
	bool key_2, key_x;       /* Xbox Black: Switch Grenade */
	bool key_g;              /* Throw Grenade */
	bool key_f1;             /* Start */
	bool key_tab;            /* Back / Scoreboard */
	bool key_ctrl, key_c;    /* Left Thumb: Crouch */
	bool key_shift, key_z;   /* Right Thumb: Scope Zoom */
	bool key_up, key_down, key_left, key_right;
	bool mouse_down[k_oh2_kbm_mouse_count];
	int wheel_delta;
	bool ui_active;
};

struct oh2_kbm_gamepad_buttons
{
	short left_stick_x;
	short left_stick_y;
	bool a;
	bool b;
	bool x;
	bool y;
	bool white;
	bool black;
	bool left_trigger;
	bool right_trigger;
	bool start;
	bool back;
	bool left_thumb;
	bool right_thumb;
	bool dpad_up;
	bool dpad_down;
	bool dpad_left;
	bool dpad_right;
};

#include "input_bindings.h"

void oh2_kbm_reset(oh2_kbm_state *state);
void oh2_kbm_resolve(oh2_kbm_state *state, oh2_kbm_raw_input const &in, oh2_kbm_gamepad_buttons *out);
void oh2_kbm_resolve_bound(
	oh2_kbm_state *state,
	bool const key_down[256],
	bool const mouse_down[k_oh2_kbm_mouse_count],
	int wheel_delta,
	bool ui_active,
	oh2_kbm_bindings const *bindings,
	oh2_kbm_gamepad_buttons *out);
bool oh2_kbm_has_any_active_input(oh2_kbm_raw_input const &in, int raw_mouse_dx, int raw_mouse_dy);

#endif // __OPENH2_KBM_CONTROLS_H__
