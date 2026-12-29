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

bool oh2_frame_interp_is_cinematic_cut(
	oh2_interp_vec3 const &prev_pos,
	oh2_interp_vec3 const &curr_pos,
	oh2_interp_vec3 const &prev_fwd,
	oh2_interp_vec3 const &curr_fwd,
	float prev_fov,
	float curr_fov,
	long prev_tick,
	long curr_tick,
	unsigned int prev_serial,
	unsigned int curr_serial,
	bool prev_is_cin,
	bool curr_is_cin)
{
	if (prev_serial != curr_serial || prev_is_cin != curr_is_cin) return true;
	if (!fi_finite(prev_fov) || !fi_finite(curr_fov) || fabsf(curr_fov - prev_fov) > 0.05f) return true;
	return oh2_frame_interp_is_cut(prev_pos, curr_pos, prev_fwd, curr_fwd, prev_tick, curr_tick, 2.25f, 0.80f);
}

bool oh2_frame_interp_node_is_cut(
	float const prev_pos[3],
	float const curr_pos[3],
	float max_dist_sq)
{
	if (!prev_pos || !curr_pos || !fi_finite(max_dist_sq) || max_dist_sq < 0.0f) return true;
	float dx = curr_pos[0] - prev_pos[0];
	float dy = curr_pos[1] - prev_pos[1];
	float dz = curr_pos[2] - prev_pos[2];
	float d2 = dx * dx + dy * dy + dz * dz;
	return !fi_finite(d2) || d2 > max_dist_sq;
}

static inline void fi_normalize_quat(oh2_interp_quat *q)
{
	float l2 = q->x * q->x + q->y * q->y + q->z * q->z + q->w * q->w;
	if (!fi_finite(l2) || l2 <= 1e-12f)
	{
		q->x = 0.0f; q->y = 0.0f; q->z = 0.0f; q->w = 1.0f;
		return;
	}
	float inv = 1.0f / sqrtf(l2);
	q->x *= inv; q->y *= inv; q->z *= inv; q->w *= inv;
}

/* Converts a row-basis orthonormal 3x3 rotation matrix (rows r0, r1, r2) to a unit quaternion. */
void oh2_frame_interp_mat3_to_quat(
	float const r0[3],
	float const r1[3],
	float const r2[3],
	oh2_interp_quat *out_q)
{
	if (!out_q) return;
	if (!r0 || !r1 || !r2)
	{
		out_q->x = 0.0f; out_q->y = 0.0f; out_q->z = 0.0f; out_q->w = 1.0f;
		return;
	}
	/* Standard matrix-to-quaternion matching column-vector rotation M[row][col] = r_col[row]
	 * (Halo 2 real_matrix4x3 stores basis vectors forward=col0, left=col1, up=col2).
	 */
	float const m00 = r0[0], m10 = r0[1], m20 = r0[2];
	float const m01 = r1[0], m11 = r1[1], m21 = r1[2];
	float const m02 = r2[0], m12 = r2[1], m22 = r2[2];
	float const trace = m00 + m11 + m22;
	if (trace > 0.0f)
	{
		float s = sqrtf(trace + 1.0f) * 2.0f;
		out_q->w = 0.25f * s;
		out_q->x = (m21 - m12) / s;
		out_q->y = (m02 - m20) / s;
		out_q->z = (m10 - m01) / s;
	}
	else if (m00 > m11 && m00 > m22)
	{
		float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
		out_q->w = (m21 - m12) / s;
		out_q->x = 0.25f * s;
		out_q->y = (m01 + m10) / s;
		out_q->z = (m02 + m20) / s;
	}
	else if (m11 > m22)
	{
		float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
		out_q->w = (m02 - m20) / s;
		out_q->x = (m01 + m10) / s;
		out_q->y = 0.25f * s;
		out_q->z = (m12 + m21) / s;
	}
	else
	{
		float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
		out_q->w = (m10 - m01) / s;
		out_q->x = (m02 + m20) / s;
		out_q->y = (m12 + m21) / s;
		out_q->z = 0.25f * s;
	}
	fi_normalize_quat(out_q);
}

void oh2_frame_interp_quat_to_mat3(
	oh2_interp_quat const &q_in,
	float out_r0[3],
	float out_r1[3],
	float out_r2[3])
{
	oh2_interp_quat q = q_in;
	fi_normalize_quat(&q);
	float const xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
	float const xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
	float const wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
	if (out_r0)
	{
		out_r0[0] = 1.0f - 2.0f * (yy + zz);
		out_r0[1] = 2.0f * (xy + wz);
		out_r0[2] = 2.0f * (xz - wy);
	}
	if (out_r1)
	{
		out_r1[0] = 2.0f * (xy - wz);
		out_r1[1] = 1.0f - 2.0f * (xx + zz);
		out_r1[2] = 2.0f * (yz + wx);
	}
	if (out_r2)
	{
		out_r2[0] = 2.0f * (xz + wy);
		out_r2[1] = 2.0f * (yz - wx);
		out_r2[2] = 1.0f - 2.0f * (xx + yy);
	}
}

void oh2_frame_interp_quat_nlerp(
	oh2_interp_quat const &a_in,
	oh2_interp_quat const &b_in,
	float t,
	oh2_interp_quat *out_q)
{
	if (!out_q) return;
	if (!fi_finite(t)) t = 1.0f;
	if (t <= 0.0f) { *out_q = a_in; fi_normalize_quat(out_q); return; }
	if (t >= 1.0f) { *out_q = b_in; fi_normalize_quat(out_q); return; }

	oh2_interp_quat a = a_in, b = b_in;
	fi_normalize_quat(&a);
	fi_normalize_quat(&b);
	float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
	if (dot < 0.0f)
	{
		b.x = -b.x; b.y = -b.y; b.z = -b.z; b.w = -b.w;
		dot = -dot;
	}
	if (dot > 1.0f) dot = 1.0f;

	float wa, wb;
	if (dot > 0.9995f)
	{
		wa = 1.0f - t;
		wb = t;
	}
	else
	{
		float theta = acosf(dot);
		float sin_t = sinf(theta);
		if (sin_t > 1e-5f)
		{
			wa = sinf((1.0f - t) * theta) / sin_t;
			wb = sinf(t * theta) / sin_t;
		}
		else
		{
			wa = 1.0f - t;
			wb = t;
		}
	}
	out_q->x = wa * a.x + wb * b.x;
	out_q->y = wa * a.y + wb * b.y;
	out_q->z = wa * a.z + wb * b.z;
	out_q->w = wa * a.w + wb * b.w;
	fi_normalize_quat(out_q);
}

static bool fi_normalize_basis(
	float const in_r0[3], float const in_r1[3], float const in_r2[3],
	float out_r0[3], float out_r1[3], float out_r2[3],
	float *out_scale)
{
	float l0 = sqrtf(in_r0[0] * in_r0[0] + in_r0[1] * in_r0[1] + in_r0[2] * in_r0[2]);
	if (!fi_finite(l0) || l0 <= 1e-4f)
	{
		if (out_scale) *out_scale = 0.0f;
		return false;
	}
	float inv0 = 1.0f / l0;
	out_r0[0] = in_r0[0] * inv0; out_r0[1] = in_r0[1] * inv0; out_r0[2] = in_r0[2] * inv0;

	float d01 = out_r0[0] * in_r1[0] + out_r0[1] * in_r1[1] + out_r0[2] * in_r1[2];
	out_r1[0] = in_r1[0] - d01 * out_r0[0];
	out_r1[1] = in_r1[1] - d01 * out_r0[1];
	out_r1[2] = in_r1[2] - d01 * out_r0[2];
	float l1 = sqrtf(out_r1[0] * out_r1[0] + out_r1[1] * out_r1[1] + out_r1[2] * out_r1[2]);
	if (!fi_finite(l1) || l1 <= 1e-4f)
	{
		if (out_scale) *out_scale = l0;
		return false;
	}
	float inv1 = 1.0f / l1;
	out_r1[0] *= inv1; out_r1[1] *= inv1; out_r1[2] *= inv1;

	/* Enforce right-handed orthonormal frame matching input handedness check. */
	out_r2[0] = out_r0[1] * out_r1[2] - out_r0[2] * out_r1[1];
	out_r2[1] = out_r0[2] * out_r1[0] - out_r0[0] * out_r1[2];
	out_r2[2] = out_r0[0] * out_r1[1] - out_r0[1] * out_r1[0];
	if (out_r2[0] * in_r2[0] + out_r2[1] * in_r2[1] + out_r2[2] * in_r2[2] < 0.0f)
	{
		/* Mirror basis: fall back gracefully so mat3_to_quat stays proper SO(3). */
		if (out_scale) *out_scale = l0;
		return false;
	}
	if (out_scale) *out_scale = l0;
	return true;
}

void oh2_frame_interp_blend_mat4x3_ex(
	oh2_interp_mat4x3 const &a,
	float scale_a,
	oh2_interp_mat4x3 const &b,
	float scale_b,
	float t,
	oh2_interp_mat4x3 *out,
	float *out_scale)
{
	if (!out) return;
	if (!fi_finite(t)) t = 1.0f;
	if (t <= 0.0f)
	{
		*out = a;
		if (out_scale) *out_scale = fi_finite(scale_a) ? scale_a : 1.0f;
		return;
	}
	if (t >= 1.0f)
	{
		*out = b;
		if (out_scale) *out_scale = fi_finite(scale_b) ? scale_b : 1.0f;
		return;
	}
	float s = 1.0f - t;

	for (int i = 0; i < 3; i++)
	{
		out->pos[i] = a.pos[i] * s + b.pos[i] * t;
	}

	float sa_v = fi_finite(scale_a) ? scale_a : 1.0f;
	float sb_v = fi_finite(scale_b) ? scale_b : 1.0f;
	if (out_scale) *out_scale = sa_v * s + sb_v * t;

	float a0[3], a1[3], a2[3], b0[3], b1[3], b2[3];
	float la = 1.0f, lb = 1.0f;
	bool ok_a = fi_normalize_basis(a.fwd, a.left, a.up, a0, a1, a2, &la);
	bool ok_b = fi_normalize_basis(b.fwd, b.left, b.up, b0, b1, b2, &lb);
	if (!ok_a || !ok_b)
	{
		/* Degenerate or mirrored basis fallback: snap to b for stability. */
		out->fwd[0] = b.fwd[0];   out->fwd[1] = b.fwd[1];   out->fwd[2] = b.fwd[2];
		out->left[0] = b.left[0]; out->left[1] = b.left[1]; out->left[2] = b.left[2];
		out->up[0] = b.up[0];     out->up[1] = b.up[1];     out->up[2] = b.up[2];
		return;
	}

	float avg_scale = la * s + lb * t;
	if (!(fi_finite(avg_scale) && avg_scale > 1e-4f)) avg_scale = 1.0f;

	oh2_interp_quat qa, qb, qr;
	oh2_frame_interp_mat3_to_quat(a0, a1, a2, &qa);
	oh2_frame_interp_mat3_to_quat(b0, b1, b2, &qb);
	oh2_frame_interp_quat_nlerp(qa, qb, t, &qr);

	float r0[3], r1[3], r2[3];
	oh2_frame_interp_quat_to_mat3(qr, r0, r1, r2);
	for (int i = 0; i < 3; i++)
	{
		out->fwd[i]  = r0[i] * avg_scale;
		out->left[i] = r1[i] * avg_scale;
		out->up[i]   = r2[i] * avg_scale;
	}
}

void oh2_frame_interp_blend_mat4x3(
	oh2_interp_mat4x3 const &a,
	oh2_interp_mat4x3 const &b,
	float t,
	oh2_interp_mat4x3 *out)
{
	oh2_frame_interp_blend_mat4x3_ex(a, 1.0f, b, 1.0f, t, out, NULL);
}

void oh2_frame_interp_blend_skin_mat(
	oh2_interp_skin_mat const &a,
	oh2_interp_skin_mat const &b,
	float t,
	oh2_interp_skin_mat *out)
{
	if (!out) return;
	if (!fi_finite(t)) t = 1.0f;
	if (t <= 0.0f) { *out = a; return; }
	if (t >= 1.0f) { *out = b; return; }
	float s = 1.0f - t;

	/* Lerp translation directly. */
	out->m[0][3] = a.m[0][3] * s + b.m[0][3] * t;
	out->m[1][3] = a.m[1][3] * s + b.m[1][3] * t;
	out->m[2][3] = a.m[2][3] * s + b.m[2][3] * t;

	/* s_model_skinning_matrix stores rotation columns in row-major 3x3:
	 * col0 = { m[0][0], m[1][0], m[2][0] }, etc.
	 */
	float ac0[3] = { a.m[0][0], a.m[1][0], a.m[2][0] };
	float ac1[3] = { a.m[0][1], a.m[1][1], a.m[2][1] };
	float ac2[3] = { a.m[0][2], a.m[1][2], a.m[2][2] };
	float bc0[3] = { b.m[0][0], b.m[1][0], b.m[2][0] };
	float bc1[3] = { b.m[0][1], b.m[1][1], b.m[2][1] };
	float bc2[3] = { b.m[0][2], b.m[1][2], b.m[2][2] };

	float na0[3], na1[3], na2[3], nb0[3], nb1[3], nb2[3];
	float la = 0.0f, lb = 0.0f;
	bool ok_a = fi_normalize_basis(ac0, ac1, ac2, na0, na1, na2, &la);
	bool ok_b = fi_normalize_basis(bc0, bc1, bc2, nb0, nb1, nb2, &lb);
	if (la <= 1e-4f && lb <= 1e-4f)
	{
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				out->m[r][c] = 0.0f;
		return;
	}
	if (!ok_a || !ok_b)
	{
		/* Fallback when a bone has non-uniform/mirrored/collapsed matrix: lerp linearly if one is zero-scale, else snap to b. */
		if (la <= 1e-4f || lb <= 1e-4f)
		{
			for (int r = 0; r < 3; r++)
				for (int c = 0; c < 3; c++)
					out->m[r][c] = a.m[r][c] * s + b.m[r][c] * t;
		}
		else
		{
			for (int r = 0; r < 3; r++)
				for (int c = 0; c < 3; c++)
					out->m[r][c] = b.m[r][c];
		}
		return;
	}

	float avg_scale = la * s + lb * t;
	if (!(fi_finite(avg_scale) && avg_scale >= 0.0f)) avg_scale = 0.0f;

	oh2_interp_quat qa, qb, qr;
	oh2_frame_interp_mat3_to_quat(na0, na1, na2, &qa);
	oh2_frame_interp_mat3_to_quat(nb0, nb1, nb2, &qb);
	oh2_frame_interp_quat_nlerp(qa, qb, t, &qr);

	float rc0[3], rc1[3], rc2[3];
	oh2_frame_interp_quat_to_mat3(qr, rc0, rc1, rc2);
	for (int r = 0; r < 3; r++)
	{
		out->m[r][0] = rc0[r] * avg_scale;
		out->m[r][1] = rc1[r] * avg_scale;
		out->m[r][2] = rc2[r] * avg_scale;
	}
}

void oh2_frame_interp_blend_direction(
	oh2_interp_vec3 const &a,
	oh2_interp_vec3 const &b,
	float t,
	oh2_interp_vec3 *out)
{
	if (!out) return;
	float bx = b.x, by = b.y, bz = b.z;
	float bl = sqrtf(bx * bx + by * by + bz * bz);
	if (fi_finite(bl) && bl > 1e-5f) { bx /= bl; by /= bl; bz /= bl; }
	else { bx = 1.0f; by = 0.0f; bz = 0.0f; }

	if (!fi_finite(t) || t >= 1.0f) { out->x = bx; out->y = by; out->z = bz; return; }
	float ax = a.x, ay = a.y, az = a.z;
	float al = sqrtf(ax * ax + ay * ay + az * az);
	if (!(fi_finite(al) && al > 1e-5f)) { out->x = bx; out->y = by; out->z = bz; return; }
	ax /= al; ay /= al; az /= al;
	if (t <= 0.0f) { out->x = ax; out->y = ay; out->z = az; return; }

	float dot = ax * bx + ay * by + az * bz;
	if (dot > 1.0f) dot = 1.0f;
	if (dot < -1.0f) dot = -1.0f;
	if (dot > 0.9995f)
	{
		float rx = ax * (1.0f - t) + bx * t;
		float ry = ay * (1.0f - t) + by * t;
		float rz = az * (1.0f - t) + bz * t;
		float rl = sqrtf(rx * rx + ry * ry + rz * rz);
		if (fi_finite(rl) && rl > 1e-5f) { out->x = rx / rl; out->y = ry / rl; out->z = rz / rl; return; }
		out->x = bx; out->y = by; out->z = bz; return;
	}
	if (dot < -0.9995f)
	{
		/* Opposite vectors: pick a deterministic perpendicular axis for smooth 180-deg swing. */
		float px = -ay, py = ax, pz = 0.0f;
		float pl = sqrtf(px * px + py * py);
		if (pl < 1e-4f) { px = 0.0f; py = -az; pz = ay; pl = sqrtf(py * py + pz * pz); }
		px /= pl; py /= pl; pz /= pl;
		float ang = t * 3.14159265f;
		float c = cosf(ang), s = sinf(ang);
		out->x = ax * c + px * s;
		out->y = ay * c + py * s;
		out->z = az * c + pz * s;
		return;
	}
	float theta = acosf(dot);
	float sin_t = sinf(theta);
	float wa = sinf((1.0f - t) * theta) / sin_t;
	float wb = sinf(t * theta) / sin_t;
	float rx = wa * ax + wb * bx;
	float ry = wa * ay + wb * by;
	float rz = wa * az + wb * bz;
	float rl = sqrtf(rx * rx + ry * ry + rz * rz);
	if (fi_finite(rl) && rl > 1e-5f) { out->x = rx / rl; out->y = ry / rl; out->z = rz / rl; }
	else { out->x = bx; out->y = by; out->z = bz; }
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

bool oh2_frame_interp_blend_third_person_camera(
	oh2_interp_vec3 const &prev_pos,
	oh2_interp_vec3 const &prev_pivot,
	float const prev_fwd[3],
	float const prev_left[3],
	float const prev_up[3],
	oh2_interp_vec3 const &curr_pos,
	oh2_interp_vec3 const &curr_pivot,
	float const curr_fwd[3],
	float const curr_left[3],
	float const curr_up[3],
	float alpha,
	oh2_interp_vec3 *out_pos,
	float out_fwd[3],
	float out_left[3],
	float out_up[3])
{
	if (!out_pos || !out_fwd || !out_left || !out_up ||
		!prev_fwd || !prev_left || !prev_up || !curr_fwd || !curr_left || !curr_up)
	{
		return false;
	}
	if (!fi_finite(alpha)) alpha = 1.0f;
	if (alpha < 0.0f) alpha = 0.0f;
	if (alpha > 1.0f) alpha = 1.0f;
	float const s = 1.0f - alpha;

	/* Interpolate focus pivot linearly. */
	oh2_interp_vec3 piv = {
		prev_pivot.x * s + curr_pivot.x * alpha,
		prev_pivot.y * s + curr_pivot.y * alpha,
		prev_pivot.z * s + curr_pivot.z * alpha
	};
	if (!fi_finite(piv.x) || !fi_finite(piv.y) || !fi_finite(piv.z)) return false;

	/* Polar/spherical interpolation of camera orbit offset around focus pivot. */
	float ox0 = prev_pos.x - prev_pivot.x, oy0 = prev_pos.y - prev_pivot.y, oz0 = prev_pos.z - prev_pivot.z;
	float ox1 = curr_pos.x - curr_pivot.x, oy1 = curr_pos.y - curr_pivot.y, oz1 = curr_pos.z - curr_pivot.z;
	float r0 = sqrtf(ox0 * ox0 + oy0 * oy0 + oz0 * oz0);
	float r1 = sqrtf(ox1 * ox1 + oy1 * oy1 + oz1 * oz1);
	if (fi_finite(r0) && fi_finite(r1) && r0 > 0.05f && r1 > 0.05f)
	{
		oh2_interp_vec3 d0 = { ox0 / r0, oy0 / r0, oz0 / r0 };
		oh2_interp_vec3 d1 = { ox1 / r1, oy1 / r1, oz1 / r1 };
		oh2_interp_vec3 db;
		oh2_frame_interp_blend_direction(d0, d1, alpha, &db);
		float rb = r0 * s + r1 * alpha;
		out_pos->x = piv.x + db.x * rb;
		out_pos->y = piv.y + db.y * rb;
		out_pos->z = piv.z + db.z * rb;
	}
	else
	{
		out_pos->x = prev_pos.x * s + curr_pos.x * alpha;
		out_pos->y = prev_pos.y * s + curr_pos.y * alpha;
		out_pos->z = prev_pos.z * s + curr_pos.z * alpha;
	}

	/* Shortest-path quaternion orientation blend. */
	float a0[3], a1[3], a2[3], b0[3], b1[3], b2[3];
	float la = 1.0f, lb = 1.0f;
	if (fi_normalize_basis(prev_fwd, prev_left, prev_up, a0, a1, a2, &la) &&
		fi_normalize_basis(curr_fwd, curr_left, curr_up, b0, b1, b2, &lb))
	{
		oh2_interp_quat qa, qb, qout;
		oh2_frame_interp_mat3_to_quat(a0, a1, a2, &qa);
		oh2_frame_interp_mat3_to_quat(b0, b1, b2, &qb);
		oh2_frame_interp_quat_nlerp(qa, qb, alpha, &qout);
		oh2_frame_interp_quat_to_mat3(qout, out_fwd, out_left, out_up);
		return fi_finite(out_pos->x) && fi_finite(out_pos->y) && fi_finite(out_pos->z);
	}
	for (int i = 0; i < 3; i++)
	{
		out_fwd[i] = curr_fwd[i];
		out_left[i] = curr_left[i];
		out_up[i] = curr_up[i];
	}
	return fi_finite(out_pos->x) && fi_finite(out_pos->y) && fi_finite(out_pos->z);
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
