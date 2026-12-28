#ifndef __OPENH2_FRAME_INTERP_H__
#define __OPENH2_FRAME_INTERP_H__
#pragma once

/* Pure, asset-free continuous sub-tick frame interpolation & pacing helpers.
 * Keeps Halo 2's simulation locked strictly at 30 Hz while enabling smooth
 * rendering at 30, 60, 120, 144, 240, or uncapped FPS.
 */

struct oh2_interp_vec3
{
	float x, y, z;
};

struct oh2_interp_mat4x3
{
	/* Basis rows matching Halo 2's real_matrix4x3 (forward, left, up) + translation */
	float fwd[3];
	float left[3];
	float up[3];
	float pos[3];
};

/* Normalizes user fps_cap to valid range: 0 (uncapped) or clamped [30, 500]. */
int oh2_frame_interp_normalize_fps_cap(int raw_fps_cap);

/* Computes continuous sub-tick interpolation factor alpha in [0.0f, 1.0f].
 * Returns 1.0f when interpolation is disabled, paused, or locked to stock 30 Hz.
 */
float oh2_frame_interp_compute_alpha(
	bool interp_enabled,
	int fps_cap,
	long cur_tick,
	float leftover_ticks,
	bool paused);

/* Returns true when the camera or object jumped too far, rotated sharply,
 * skipped ticks, or reverted backwards (checkpoint revert / cutscene cut).
 */
bool oh2_frame_interp_is_cut(
	oh2_interp_vec3 const &prev_pos,
	oh2_interp_vec3 const &curr_pos,
	oh2_interp_vec3 const &prev_fwd,
	oh2_interp_vec3 const &curr_fwd,
	long prev_tick,
	long curr_tick,
	float max_dist_sq,
	float min_fwd_dot);

/* Orthonormalized Gram-Schmidt rotation + linear translation + uniform scale blend. */
void oh2_frame_interp_blend_mat4x3(
	oh2_interp_mat4x3 const &a,
	oh2_interp_mat4x3 const &b,
	float t,
	oh2_interp_mat4x3 *out);

/* Maps active viewport bounds within full screen to a deterministic split-screen slot [0..3]. */
int oh2_frame_interp_viewport_slot(
	float vp_x0, float vp_y0, float vp_x1, float vp_y1,
	float full_w, float full_h);

/* Target frame interval in seconds for fps_cap (0.0 for uncapped). */
double oh2_frame_interp_target_dt(int fps_cap);

/* Row-major 3x4 skinning matrix matching Halo 2's s_model_skinning_matrix:
 * row[r] = { m_r0, m_r1, m_r2, t_r }.
 */
struct oh2_interp_skin_mat
{
	float m[3][4];
};

/* Builds an orthonormal camera basis (F, L, U) from camera forward/up vectors
 * matching Halo 2's +X forward / +Y left / +Z up convention.
 */
void oh2_frame_interp_build_cam_basis(
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_vec3 *out_fwd,
	oh2_interp_vec3 *out_left,
	oh2_interp_vec3 *out_up);

/* Transforms a world-space 3x4 skinning matrix into camera-local space relative
 * to (cam_pos, F, L, U) so FP animations can be interpolated without walk jitter
 * or mouse-look lag.
 */
void oh2_frame_interp_world_to_cam_local_skin_mat(
	oh2_interp_vec3 const &cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_skin_mat const &world_m,
	oh2_interp_skin_mat *out_local_m);

/* Transforms a camera-local 3x4 skinning matrix back into world space using the
 * interpolated camera position and live camera orientation (F, L, U).
 */
void oh2_frame_interp_cam_local_to_world_skin_mat(
	oh2_interp_vec3 const &interp_cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_skin_mat const &local_m,
	oh2_interp_skin_mat *out_world_m);

/* Transforms a world-space mat4x3 (basis columns forward/left/up + pos) to/from camera-local space. */
void oh2_frame_interp_world_to_cam_local_mat4x3(
	oh2_interp_vec3 const &cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_mat4x3 const &world_m,
	oh2_interp_mat4x3 *out_local_m);

void oh2_frame_interp_cam_local_to_world_mat4x3(
	oh2_interp_vec3 const &interp_cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_mat4x3 const &local_m,
	oh2_interp_mat4x3 *out_world_m);

/* Applies sub-tick 30 Hz focus-pivot interpolation to a live 60+ FPS camera position:
 * out = live_cam_pos - (1 - alpha) * (curr_pivot - prev_pivot).
 * Preserves 100% of live 60+ FPS 3rd-person orbit rotation & 1st-person look/recoil
 * while phase-locking the camera anchor to the interpolated 30 Hz vehicle/biped.
 */
oh2_interp_vec3 oh2_frame_interp_apply_pivot_delta(
	oh2_interp_vec3 const &live_cam_pos,
	oh2_interp_vec3 const &prev_pivot,
	oh2_interp_vec3 const &curr_pivot,
	float alpha);

/* Builds a column-major camera-relative view-projection matrix directly from
 * Halo 2's real_matrix4x3 basis in double precision (avoiding float32
 * cancellation from transforming unit basis points and subtracting origin).
 * Pair with `aPos - uCameraPos` in the vertex shader.
 */
bool oh2_build_camera_relative_view_proj(
	float w2v_scale,
	float const w2v_fwd[3],
	float const w2v_left[3],
	float const w2v_up[3],
	float const w2v_pos[3],
	float const cam_origin[3],
	float const proj_row_major[16],
	bool flip_vulkan_y,
	float out_vp_col_major[16]);

#endif // __OPENH2_FRAME_INTERP_H__
