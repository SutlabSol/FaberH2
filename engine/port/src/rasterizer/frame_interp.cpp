#include "frame_interp.h"

#include <math.h>
#include <stdlib.h>

static inline bool fi_finite(float v)
{
	return (v == v) && (v > -1e30f) && (v < 1e30f);
}

int oh2_frame_interp_normalize_fps_cap(int raw_fps_cap)
{
	if (raw_fps_cap <= 0) return 0; /* uncapped */
	if (raw_fps_cap < 30) return 30;
	if (raw_fps_cap > 500) return 500;
	return raw_fps_cap;
}

float oh2_frame_interp_compute_alpha(
	bool interp_enabled,
	int fps_cap,
	long,
	float leftover_ticks,
	bool paused)
{
	if (!interp_enabled || paused) return 1.0f;
	int norm_cap = oh2_frame_interp_normalize_fps_cap(fps_cap);
	if (norm_cap == 30) return 1.0f;
	if (!fi_finite(leftover_ticks)) return 1.0f;
	if (leftover_ticks < 0.0f) return 0.0f;
	if (leftover_ticks > 1.0f) return 1.0f;
	return leftover_ticks;
}

bool oh2_frame_interp_is_cut(
	oh2_interp_vec3 const &prev_pos,
	oh2_interp_vec3 const &curr_pos,
	oh2_interp_vec3 const &prev_fwd,
	oh2_interp_vec3 const &curr_fwd,
	long prev_tick,
	long curr_tick,
	float max_dist_sq,
	float min_fwd_dot)
{
	if (curr_tick < prev_tick) return true; /* checkpoint revert or map restart */
	if ((curr_tick - prev_tick) > 2) return true;

	float dx = curr_pos.x - prev_pos.x;
	float dy = curr_pos.y - prev_pos.y;
	float dz = curr_pos.z - prev_pos.z;
	float d2 = dx * dx + dy * dy + dz * dz;
	if (!fi_finite(d2) || d2 > max_dist_sq) return true;

	if (min_fwd_dot > -1.0f)
	{
		float dot = prev_fwd.x * curr_fwd.x + prev_fwd.y * curr_fwd.y + prev_fwd.z * curr_fwd.z;
		if (!fi_finite(dot) || dot < min_fwd_dot) return true;
	}
	return false;
}

void oh2_frame_interp_blend_mat4x3(
	oh2_interp_mat4x3 const &a,
	oh2_interp_mat4x3 const &b,
	float t,
	oh2_interp_mat4x3 *out)
{
	if (!out) return;
	if (!fi_finite(t)) t = 1.0f;
	if (t <= 0.0f) { *out = a; return; }
	if (t >= 1.0f) { *out = b; return; }
	float s = 1.0f - t;

	for (int i = 0; i < 3; i++)
	{
		out->pos[i] = a.pos[i] * s + b.pos[i] * t;
	}

	float r0[3] = { a.fwd[0] * s + b.fwd[0] * t,   a.fwd[1] * s + b.fwd[1] * t,   a.fwd[2] * s + b.fwd[2] * t };
	float r1[3] = { a.left[0] * s + b.left[0] * t, a.left[1] * s + b.left[1] * t, a.left[2] * s + b.left[2] * t };
	float r2[3] = { a.up[0] * s + b.up[0] * t,     a.up[1] * s + b.up[1] * t,     a.up[2] * s + b.up[2] * t };

	float la = sqrtf(a.fwd[0] * a.fwd[0] + a.fwd[1] * a.fwd[1] + a.fwd[2] * a.fwd[2]);
	float lb = sqrtf(b.fwd[0] * b.fwd[0] + b.fwd[1] * b.fwd[1] + b.fwd[2] * b.fwd[2]);
	float avg_scale = la * s + lb * t;
	if (!(fi_finite(avg_scale) && avg_scale > 1e-4f)) avg_scale = 1.0f;

	float l0 = sqrtf(r0[0] * r0[0] + r0[1] * r0[1] + r0[2] * r0[2]);
	if (l0 > 1e-5f)
	{
		float inv0 = 1.0f / l0;
		r0[0] *= inv0; r0[1] *= inv0; r0[2] *= inv0;
		float d01 = r0[0] * r1[0] + r0[1] * r1[1] + r0[2] * r1[2];
		r1[0] -= d01 * r0[0]; r1[1] -= d01 * r0[1]; r1[2] -= d01 * r0[2];
		float l1 = sqrtf(r1[0] * r1[0] + r1[1] * r1[1] + r1[2] * r1[2]);
		if (l1 > 1e-5f)
		{
			float inv1 = 1.0f / l1;
			r1[0] *= inv1; r1[1] *= inv1; r1[2] *= inv1;
			float c2[3] = {
				r0[1] * r1[2] - r0[2] * r1[1],
				r0[2] * r1[0] - r0[0] * r1[2],
				r0[0] * r1[1] - r0[1] * r1[0]
			};
			if (c2[0] * r2[0] + c2[1] * r2[1] + c2[2] * r2[2] < 0.0f)
			{
				c2[0] = -c2[0]; c2[1] = -c2[1]; c2[2] = -c2[2];
			}
			for (int i = 0; i < 3; i++)
			{
				r0[i] *= avg_scale;
				r1[i] *= avg_scale;
				r2[i] = c2[i] * avg_scale;
			}
		}
	}

	for (int i = 0; i < 3; i++)
	{
		out->fwd[i] = r0[i];
		out->left[i] = r1[i];
		out->up[i] = r2[i];
	}
}

int oh2_frame_interp_viewport_slot(
	float vp_x0, float vp_y0, float vp_x1, float vp_y1,
	float full_w, float full_h)
{
	if (full_w <= 1.0f || full_h <= 1.0f) return 0;
	float cx = (vp_x0 + vp_x1) * 0.5f / full_w;
	float cy = (vp_y0 + vp_y1) * 0.5f / full_h;
	int col = (cx >= 0.5f && (vp_x1 - vp_x0) < full_w * 0.75f) ? 1 : 0;
	int row = (cy >= 0.5f && (vp_y1 - vp_y0) < full_h * 0.75f) ? 1 : 0;
	return (row * 2 + col) & 3;
}

double oh2_frame_interp_target_dt(int fps_cap)
{
	int norm = oh2_frame_interp_normalize_fps_cap(fps_cap);
	if (norm <= 0) return 0.0;
	return 1.0 / (double)norm;
}

static inline float fi_dot3(oh2_interp_vec3 const &a, float bx, float by, float bz)
{
	return a.x * bx + a.y * by + a.z * bz;
}

void oh2_frame_interp_build_cam_basis(
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_vec3 *out_fwd,
	oh2_interp_vec3 *out_left,
	oh2_interp_vec3 *out_up)
{
	float fx = cam_fwd.x, fy = cam_fwd.y, fz = cam_fwd.z;
	float fl = sqrtf(fx * fx + fy * fy + fz * fz);
	if (fi_finite(fl) && fl > 1e-5f) { fx /= fl; fy /= fl; fz /= fl; }
	else { fx = 1.0f; fy = 0.0f; fz = 0.0f; }

	float ux = cam_up.x, uy = cam_up.y, uz = cam_up.z;
	float ul = sqrtf(ux * ux + uy * uy + uz * uz);
	if (!(fi_finite(ul) && ul > 1e-5f)) { ux = 0.0f; uy = 0.0f; uz = 1.0f; }

	/* Halo 2 right-handed +X fwd / +Y left / +Z up: L = U x F, U = F x L */
	float lx = uy * fz - uz * fy;
	float ly = uz * fx - ux * fz;
	float lz = ux * fy - uy * fx;
	float ll = sqrtf(lx * lx + ly * ly + lz * lz);
	if (fi_finite(ll) && ll > 1e-5f)
	{
		lx /= ll; ly /= ll; lz /= ll;
	}
	else
	{
		/* Fallback when looking nearly straight up/down */
		lx = -fy; ly = fx; lz = 0.0f;
		ll = sqrtf(lx * lx + ly * ly);
		if (ll > 1e-5f) { lx /= ll; ly /= ll; }
		else { lx = 0.0f; ly = 1.0f; lz = 0.0f; }
	}
	ux = fy * lz - fz * ly;
	uy = fz * lx - fx * lz;
	uz = fx * ly - fy * lx;

	if (out_fwd)  { out_fwd->x = fx;  out_fwd->y = fy;  out_fwd->z = fz; }
	if (out_left) { out_left->x = lx; out_left->y = ly; out_left->z = lz; }
	if (out_up)   { out_up->x = ux;   out_up->y = uy;   out_up->z = uz; }
}

void oh2_frame_interp_world_to_cam_local_skin_mat(
	oh2_interp_vec3 const &cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_skin_mat const &world_m,
	oh2_interp_skin_mat *out_local_m)
{
	if (!out_local_m) return;
	for (int c = 0; c < 3; c++)
	{
		float cx = world_m.m[0][c];
		float cy = world_m.m[1][c];
		float cz = world_m.m[2][c];
		out_local_m->m[0][c] = fi_dot3(cam_fwd,  cx, cy, cz);
		out_local_m->m[1][c] = fi_dot3(cam_left, cx, cy, cz);
		out_local_m->m[2][c] = fi_dot3(cam_up,   cx, cy, cz);
	}
	float dx = world_m.m[0][3] - cam_pos.x;
	float dy = world_m.m[1][3] - cam_pos.y;
	float dz = world_m.m[2][3] - cam_pos.z;
	out_local_m->m[0][3] = fi_dot3(cam_fwd,  dx, dy, dz);
	out_local_m->m[1][3] = fi_dot3(cam_left, dx, dy, dz);
	out_local_m->m[2][3] = fi_dot3(cam_up,   dx, dy, dz);
}

void oh2_frame_interp_cam_local_to_world_skin_mat(
	oh2_interp_vec3 const &interp_cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_skin_mat const &local_m,
	oh2_interp_skin_mat *out_world_m)
{
	if (!out_world_m) return;
	for (int c = 0; c < 3; c++)
	{
		float l0 = local_m.m[0][c];
		float l1 = local_m.m[1][c];
		float l2 = local_m.m[2][c];
		out_world_m->m[0][c] = cam_fwd.x * l0 + cam_left.x * l1 + cam_up.x * l2;
		out_world_m->m[1][c] = cam_fwd.y * l0 + cam_left.y * l1 + cam_up.y * l2;
		out_world_m->m[2][c] = cam_fwd.z * l0 + cam_left.z * l1 + cam_up.z * l2;
	}
	float t0 = local_m.m[0][3];
	float t1 = local_m.m[1][3];
	float t2 = local_m.m[2][3];
	out_world_m->m[0][3] = cam_fwd.x * t0 + cam_left.x * t1 + cam_up.x * t2 + interp_cam_pos.x;
	out_world_m->m[1][3] = cam_fwd.y * t0 + cam_left.y * t1 + cam_up.y * t2 + interp_cam_pos.y;
	out_world_m->m[2][3] = cam_fwd.z * t0 + cam_left.z * t1 + cam_up.z * t2 + interp_cam_pos.z;
}

void oh2_frame_interp_world_to_cam_local_mat4x3(
	oh2_interp_vec3 const &cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_mat4x3 const &world_m,
	oh2_interp_mat4x3 *out_local_m)
{
	if (!out_local_m) return;
	auto proj = [&](float const v[3], float out[3])
	{
		out[0] = fi_dot3(cam_fwd,  v[0], v[1], v[2]);
		out[1] = fi_dot3(cam_left, v[0], v[1], v[2]);
		out[2] = fi_dot3(cam_up,   v[0], v[1], v[2]);
	};
	proj(world_m.fwd,  out_local_m->fwd);
	proj(world_m.left, out_local_m->left);
	proj(world_m.up,   out_local_m->up);
	float d[3] = {
		world_m.pos[0] - cam_pos.x,
		world_m.pos[1] - cam_pos.y,
		world_m.pos[2] - cam_pos.z
	};
	proj(d, out_local_m->pos);
}

void oh2_frame_interp_cam_local_to_world_mat4x3(
	oh2_interp_vec3 const &interp_cam_pos,
	oh2_interp_vec3 const &cam_fwd,
	oh2_interp_vec3 const &cam_left,
	oh2_interp_vec3 const &cam_up,
	oh2_interp_mat4x3 const &local_m,
	oh2_interp_mat4x3 *out_world_m)
{
	if (!out_world_m) return;
	auto unproj = [&](float const v[3], float out[3])
	{
		out[0] = cam_fwd.x * v[0] + cam_left.x * v[1] + cam_up.x * v[2];
		out[1] = cam_fwd.y * v[0] + cam_left.y * v[1] + cam_up.y * v[2];
		out[2] = cam_fwd.z * v[0] + cam_left.z * v[1] + cam_up.z * v[2];
	};
	unproj(local_m.fwd,  out_world_m->fwd);
	unproj(local_m.left, out_world_m->left);
	unproj(local_m.up,   out_world_m->up);
	unproj(local_m.pos,  out_world_m->pos);
	out_world_m->pos[0] += interp_cam_pos.x;
	out_world_m->pos[1] += interp_cam_pos.y;
	out_world_m->pos[2] += interp_cam_pos.z;
}

oh2_interp_vec3 oh2_frame_interp_apply_pivot_delta(
	oh2_interp_vec3 const &live_cam_pos,
	oh2_interp_vec3 const &prev_pivot,
	oh2_interp_vec3 const &curr_pivot,
	float alpha)
{
	if (!fi_finite(live_cam_pos.x) || !fi_finite(live_cam_pos.y) || !fi_finite(live_cam_pos.z) ||
		!fi_finite(prev_pivot.x) || !fi_finite(prev_pivot.y) || !fi_finite(prev_pivot.z) ||
		!fi_finite(curr_pivot.x) || !fi_finite(curr_pivot.y) || !fi_finite(curr_pivot.z))
	{
		return live_cam_pos;
	}
	if (!fi_finite(alpha)) alpha = 1.0f;
	if (alpha < 0.0f) alpha = 0.0f;
	if (alpha > 1.0f) alpha = 1.0f;
	float back = 1.0f - alpha;
	return {
		live_cam_pos.x - back * (curr_pivot.x - prev_pivot.x),
		live_cam_pos.y - back * (curr_pivot.y - prev_pivot.y),
		live_cam_pos.z - back * (curr_pivot.z - prev_pivot.z)
	};
}

bool oh2_build_camera_relative_view_proj(
	float w2v_scale,
	float const w2v_fwd[3],
	float const w2v_left[3],
	float const w2v_up[3],
	float const w2v_pos[3],
	float const cam_origin[3],
	float const proj_row_major[16],
	bool flip_vulkan_y,
	float out_vp_col_major[16])
{
	if (!w2v_fwd || !w2v_left || !w2v_up || !w2v_pos || !cam_origin || !proj_row_major || !out_vp_col_major)
		return false;
	if (!fi_finite(w2v_scale))
		return false;
	for (int i = 0; i < 3; i++)
	{
		if (!fi_finite(w2v_fwd[i]) || !fi_finite(w2v_left[i]) || !fi_finite(w2v_up[i]) ||
			!fi_finite(w2v_pos[i]) || !fi_finite(cam_origin[i]))
			return false;
	}
	for (int i = 0; i < 16; i++)
	{
		if (!fi_finite(proj_row_major[i]))
			return false;
	}

	double const sc = (double)w2v_scale;
	double V[4][4] = {};
	for (int r = 0; r < 3; r++)
	{
		V[0][r] = sc * (double)w2v_fwd[r];
		V[1][r] = sc * (double)w2v_left[r];
		V[2][r] = sc * (double)w2v_up[r];
	}

	double const ox = (double)cam_origin[0];
	double const oy = (double)cam_origin[1];
	double const oz = (double)cam_origin[2];
	for (int r = 0; r < 3; r++)
	{
		double const t0 = V[0][r] * ox;
		double const t1 = V[1][r] * oy;
		double const t2 = V[2][r] * oz;
		double const tp = (double)w2v_pos[r];
		double res = tp + (t0 + t1 + t2);
		double const mag = fabs(t0) + fabs(t1) + fabs(t2) + fabs(tp);
		if (fabs(res) <= 8.0 * 1.1920929e-7 * mag)
		{
			res = 0.0;
		}
		V[3][r] = res;
	}
	V[3][3] = 1.0;

	/* Halo 2 projection_matrix uses row-vector multiplication: clip[k] = sum_r v[r] * P[r][k].
	 * Store column-major out_vp_col_major[col * 4 + row] for GLSL uViewProj * vec4(relPos, 1.0).
	 */
	for (int col = 0; col < 4; col++)
	{
		for (int row = 0; row < 4; row++)
		{
			double s = 0.0;
			for (int k = 0; k < 4; k++)
			{
				s += V[col][k] * (double)proj_row_major[k * 4 + row];
			}
			if (flip_vulkan_y && row == 1) s = -s;
			float fs = (float)s;
			if (!fi_finite(fs)) return false;
			out_vp_col_major[col * 4 + row] = fs;
		}
	}
	return true;
}
