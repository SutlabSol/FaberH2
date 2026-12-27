#include "kbm_controls.h"

#include <string.h>

static int const k_wheel_detent = 120;

void oh2_kbm_reset(oh2_kbm_state *state)
{
	if (!state) return;
	memset(state, 0, sizeof(*state));
}

void oh2_kbm_resolve(oh2_kbm_state *state, oh2_kbm_raw_input const &in, oh2_kbm_gamepad_buttons *out)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!state) return;

	if (in.ui_active != state->last_ui_active)
	{
		/* Clear pending scroll detents across gameplay <-> UI transitions so leftover wheel
		 * ticks do not unexpectedly switch weapons or scroll menus on the first frame.
		 */
		state->wheel_accum = 0;
		state->last_ui_active = in.ui_active;
	}

	/* Smart ESC edge-latch: opening Pause in gameplay holds Start until released
	 * so frame 2 (now ui_active==true) never immediately bounces into B/Cancel.
	 */
	if (!in.key_esc)
	{
		state->esc_latched_mode = 0;
	}
	else if (state->esc_latched_mode == 0)
	{
		state->esc_latched_mode = in.ui_active ? 2 : 1;
	}

	/* Consume at most one wheel detent per frame to emit crisp single-frame button pulses. */
	state->wheel_accum += in.wheel_delta;
	int wheel_pulse = 0;
	if (state->wheel_accum >= k_wheel_detent)
	{
		wheel_pulse = 1;
		state->wheel_accum -= k_wheel_detent;
	}
	else if (state->wheel_accum <= -k_wheel_detent)
	{
		wheel_pulse = -1;
		state->wheel_accum += k_wheel_detent;
	}

	short lx = 0, ly = 0;
	if (in.key_w) ly = (short)(ly + 32000);
	if (in.key_s) ly = (short)(ly - 32000);
	if (in.key_d) lx = (short)(lx + 32000);
	if (in.key_a) lx = (short)(lx - 32000);
	out->left_stick_x = lx;
	out->left_stick_y = ly;

	out->a = in.key_space || in.key_enter;
	out->b = in.key_f || in.key_v || in.mouse_down[k_oh2_kbm_mouse_x1] || in.key_backspace || (state->esc_latched_mode == 2);
	out->x = in.key_e || in.key_r;
	out->y = in.key_q || in.key_1 || (!in.ui_active && wheel_pulse != 0);
	out->white = in.key_t || in.key_4;
	out->black = in.key_2 || in.key_x || in.mouse_down[k_oh2_kbm_mouse_mmb];

	/* Suppress gameplay mouse fire/grenade triggers while any UI screen or dialog is active. */
	out->right_trigger = (!in.ui_active && in.mouse_down[k_oh2_kbm_mouse_lmb]);
	out->left_trigger = in.key_g || (!in.ui_active && (in.mouse_down[k_oh2_kbm_mouse_rmb] || in.mouse_down[k_oh2_kbm_mouse_x2]));

	out->start = in.key_f1 || (state->esc_latched_mode == 1);
	out->back = in.key_tab;
	out->left_thumb = in.key_ctrl || in.key_c;
	out->right_thumb = in.key_shift || in.key_z;

	out->dpad_up = in.key_up || (in.ui_active && wheel_pulse > 0);
	out->dpad_down = in.key_down || (in.ui_active && wheel_pulse < 0);
	out->dpad_left = in.key_left;
	out->dpad_right = in.key_right;
}

void oh2_kbm_resolve_bound(
	oh2_kbm_state *state,
	bool const key_down[256],
	bool const mouse_down[k_oh2_kbm_mouse_count],
	int wheel_delta,
	bool ui_active,
	oh2_kbm_bindings const *bindings,
	oh2_kbm_gamepad_buttons *out)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!state) return;

	oh2_kbm_bindings def_bind;
	if (!bindings)
	{
		oh2_kbm_bindings_defaults(&def_bind);
		bindings = &def_bind;
	}

	if (ui_active != state->last_ui_active)
	{
		state->wheel_accum = 0;
		state->last_ui_active = ui_active;
	}

	bool esc_down = key_down && key_down[0x1B /* VK_ESCAPE */];
	if (!esc_down)
	{
		state->esc_latched_mode = 0;
	}
	else if (state->esc_latched_mode == 0)
	{
		state->esc_latched_mode = ui_active ? 2 : 1;
	}

	state->wheel_accum += wheel_delta;
	int wheel_pulse = 0;
	if (state->wheel_accum >= k_wheel_detent)
	{
		wheel_pulse = 1;
		state->wheel_accum -= k_wheel_detent;
	}
	else if (state->wheel_accum <= -k_wheel_detent)
	{
		wheel_pulse = -1;
		state->wheel_accum += k_wheel_detent;
	}

	auto act = [&](int action_id, bool ignore_esc = false, bool suppress_gameplay_mouse = false) -> bool {
		if (action_id < 0 || action_id >= k_oh2_bind_action_count) return false;
		int32_t codes[2] = { bindings->primary[action_id], bindings->secondary[action_id] };
		for (int i = 0; i < 2; i++)
		{
			int32_t c = codes[i];
			if (c == OH2_INPUT_NONE) continue;
			if (ignore_esc && c == 0x1B /* VK_ESCAPE */) continue;
			if (suppress_gameplay_mouse && ui_active && c >= OH2_INPUT_MOUSE_LMB && c <= OH2_INPUT_MOUSE_5) continue;
			if (oh2_input_code_is_active(c, key_down, mouse_down, wheel_pulse)) return true;
		}
		return false;
	};

	short lx = 0, ly = 0;
	if (act(OH2_ACT_MOVE_FORWARD))  ly = (short)(ly + 32000);
	if (act(OH2_ACT_MOVE_BACKWARD)) ly = (short)(ly - 32000);
	if (act(OH2_ACT_MOVE_RIGHT))    lx = (short)(lx + 32000);
	if (act(OH2_ACT_MOVE_LEFT))     lx = (short)(lx - 32000);
	out->left_stick_x = lx;
	out->left_stick_y = ly;

	bool back_key = key_down && key_down[0x08 /* VK_BACK */];
	bool x1_down = mouse_down && mouse_down[k_oh2_kbm_mouse_x1];
	bool x2_down = mouse_down && mouse_down[k_oh2_kbm_mouse_x2];

	out->a = act(OH2_ACT_JUMP);
	out->b = act(OH2_ACT_MELEE) || x1_down || back_key || (state->esc_latched_mode == 2);
	out->x = act(OH2_ACT_RELOAD_ACTION);
	out->y = act(OH2_ACT_SWITCH_WEAPON) || (!ui_active && wheel_pulse != 0);
	out->white = act(OH2_ACT_FLASHLIGHT_DUAL);
	out->black = act(OH2_ACT_SWITCH_GRENADE);

	out->right_trigger = act(OH2_ACT_FIRE, false, true);
	out->left_trigger = act(OH2_ACT_THROW_GRENADE, false, true) || (!ui_active && x2_down);

	out->start = act(OH2_ACT_PAUSE, true) || (state->esc_latched_mode == 1);
	out->back = act(OH2_ACT_SCOREBOARD);
	out->left_thumb = act(OH2_ACT_CROUCH);
	out->right_thumb = act(OH2_ACT_ZOOM);

	out->dpad_up = act(OH2_ACT_DPAD_UP) || (ui_active && wheel_pulse > 0);
	out->dpad_down = act(OH2_ACT_DPAD_DOWN) || (ui_active && wheel_pulse < 0);
	out->dpad_left = act(OH2_ACT_DPAD_LEFT);
	out->dpad_right = act(OH2_ACT_DPAD_RIGHT);
}

bool oh2_kbm_has_any_active_input(oh2_kbm_raw_input const &in, int raw_mouse_dx, int raw_mouse_dy)
{
	if (raw_mouse_dx != 0 || raw_mouse_dy != 0 || in.wheel_delta != 0) return true;
	for (int i = 0; i < k_oh2_kbm_mouse_count; i++)
	{
		if (in.mouse_down[i]) return true;
	}
	return in.key_w || in.key_a || in.key_s || in.key_d ||
		in.key_space || in.key_enter || in.key_esc || in.key_backspace ||
		in.key_f || in.key_v || in.key_e || in.key_r ||
		in.key_q || in.key_1 || in.key_t || in.key_4 ||
		in.key_2 || in.key_x || in.key_g || in.key_f1 ||
		in.key_tab || in.key_ctrl || in.key_c || in.key_shift || in.key_z ||
		in.key_up || in.key_down || in.key_left || in.key_right;
}
