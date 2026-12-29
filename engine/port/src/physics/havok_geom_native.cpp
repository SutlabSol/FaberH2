#include "havok_geom_native.h"

#include <math.h>

static inline float dot3(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline oh2_hk_vec3 sub3(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b)
{
	return { a.x - b.x, a.y - b.y, a.z - b.z };
}

static inline oh2_hk_vec3 add3(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b)
{
	return { a.x + b.x, a.y + b.y, a.z + b.z };
}

static inline oh2_hk_vec3 scale3(oh2_hk_vec3 const &a, float s)
{
	return { a.x * s, a.y * s, a.z * s };
}

static inline oh2_hk_vec3 norm3(oh2_hk_vec3 const &v)
{
	float l2 = dot3(v, v);
	if (l2 <= 1e-12f) return { 0.0f, 0.0f, 1.0f };
	float inv = 1.0f / sqrtf(l2);
	return { v.x * inv, v.y * inv, v.z * inv };
}

void oh2_geom_sphere_aabb(oh2_hk_vec3 const &center, float radius, float tolerance, oh2_hk_aabb *out)
{
	if (!out) return;
	float r = (radius > 0.0f ? radius : 0.0f) + (tolerance > 0.0f ? tolerance : 0.0f);
	out->min_pt = { center.x - r, center.y - r, center.z - r };
	out->max_pt = { center.x + r, center.y + r, center.z + r };
}

void oh2_geom_capsule_aabb(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b, float radius, float tolerance, oh2_hk_aabb *out)
{
	if (!out) return;
	float r = (radius > 0.0f ? radius : 0.0f) + (tolerance > 0.0f ? tolerance : 0.0f);
	float minx = (a.x < b.x) ? a.x : b.x;
	float miny = (a.y < b.y) ? a.y : b.y;
	float minz = (a.z < b.z) ? a.z : b.z;
	float maxx = (a.x > b.x) ? a.x : b.x;
	float maxy = (a.y > b.y) ? a.y : b.y;
	float maxz = (a.z > b.z) ? a.z : b.z;
	out->min_pt = { minx - r, miny - r, minz - r };
	out->max_pt = { maxx + r, maxy + r, maxz + r };
}

void oh2_geom_aabb_merge(oh2_hk_aabb const &a, oh2_hk_aabb const &b, oh2_hk_aabb *out)
{
	if (!out) return;
	out->min_pt.x = (a.min_pt.x < b.min_pt.x) ? a.min_pt.x : b.min_pt.x;
	out->min_pt.y = (a.min_pt.y < b.min_pt.y) ? a.min_pt.y : b.min_pt.y;
	out->min_pt.z = (a.min_pt.z < b.min_pt.z) ? a.min_pt.z : b.min_pt.z;
	out->max_pt.x = (a.max_pt.x > b.max_pt.x) ? a.max_pt.x : b.max_pt.x;
	out->max_pt.y = (a.max_pt.y > b.max_pt.y) ? a.max_pt.y : b.max_pt.y;
	out->max_pt.z = (a.max_pt.z > b.max_pt.z) ? a.max_pt.z : b.max_pt.z;
}

bool oh2_geom_ray_sphere(
	oh2_hk_vec3 const &from, oh2_hk_vec3 const &to,
	oh2_hk_vec3 const &center, float radius,
	oh2_hk_ray_hit *out)
{
	if (out) { out->hit = false; out->fraction = 1.0f; out->normal = { 0.0f, 0.0f, 1.0f }; }
	if (radius < 0.0f) return false;
	oh2_hk_vec3 d = sub3(to, from);
	oh2_hk_vec3 m = sub3(from, center);
	float a = dot3(d, d);
	float c = dot3(m, m) - radius * radius;
	if (c <= 0.0f)
	{
		if (out) { out->hit = true; out->fraction = 0.0f; out->normal = norm3(m); }
		return true;
	}
	if (a <= 1e-12f) return false;
	float b = dot3(m, d);
	if (b > 0.0f) return false;
	float disc = b * b - a * c;
	if (disc < 0.0f) return false;
	float t = (-b - sqrtf(disc)) / a;
	if (t < 0.0f || t > 1.0f) return false;
	if (out)
	{
		oh2_hk_vec3 hp = add3(from, scale3(d, t));
		out->hit = true;
		out->fraction = t;
		out->normal = norm3(sub3(hp, center));
	}
	return true;
}

bool oh2_geom_ray_capsule(
	oh2_hk_vec3 const &from, oh2_hk_vec3 const &to,
	oh2_hk_vec3 const &a, oh2_hk_vec3 const &b, float radius,
	oh2_hk_ray_hit *out)
{
	if (out) { out->hit = false; out->fraction = 1.0f; out->normal = { 0.0f, 0.0f, 1.0f }; }
	oh2_hk_vec3 ab = sub3(b, a);
	float ab2 = dot3(ab, ab);
	if (ab2 <= 1e-10f)
	{
		return oh2_geom_ray_sphere(from, to, a, radius, out);
	}

	oh2_hk_ray_hit best = { false, 2.0f, { 0.0f, 0.0f, 1.0f } };

	/* Test both hemispherical end caps */
	oh2_hk_ray_hit cap_hit;
	if (oh2_geom_ray_sphere(from, to, a, radius, &cap_hit) && cap_hit.fraction < best.fraction)
		best = cap_hit;
	if (oh2_geom_ray_sphere(from, to, b, radius, &cap_hit) && cap_hit.fraction < best.fraction)
		best = cap_hit;

	/* Test infinite cylinder body clamped to [0, 1] along segment AB */
	oh2_hk_vec3 d = sub3(to, from);
	oh2_hk_vec3 m = sub3(from, a);
	float md = dot3(m, ab);
	float nd = dot3(d, ab);
	float dd = dot3(d, d);
	float qa = ab2 * dd - nd * nd;
	if (qa > 1e-10f)
	{
		float k = dot3(m, m) - radius * radius;
		float qb = ab2 * dot3(m, d) - nd * md;
		float qc = ab2 * k - md * md;
		float disc = qb * qb - qa * qc;
		if (disc >= 0.0f)
		{
			float t = (-qb - sqrtf(disc)) / qa;
			if (t >= 0.0f && t <= 1.0f && t < best.fraction)
			{
				float proj = md + t * nd;
				if (proj >= 0.0f && proj <= ab2)
				{
					float u = proj / ab2;
					oh2_hk_vec3 axis_pt = add3(a, scale3(ab, u));
					oh2_hk_vec3 hp = add3(from, scale3(d, t));
					best.hit = true;
					best.fraction = t;
					best.normal = norm3(sub3(hp, axis_pt));
				}
			}
		}
	}

	if (best.hit)
	{
		if (out) *out = best;
		return true;
	}
	return false;
}

oh2_hk_vec3 oh2_geom_sphere_support(oh2_hk_vec3 const &center, float radius, oh2_hk_vec3 const &dir)
{
	float r = (radius > 0.0f) ? radius : 0.0f;
	oh2_hk_vec3 n = norm3(dir);
	return add3(center, scale3(n, r));
}

oh2_hk_vec3 oh2_geom_xform_point(oh2_hk_xform const &xf, oh2_hk_vec3 const &p)
{
	return {
		xf.col0.x * p.x + xf.col1.x * p.y + xf.col2.x * p.z + xf.pos.x,
		xf.col0.y * p.x + xf.col1.y * p.y + xf.col2.y * p.z + xf.pos.y,
		xf.col0.z * p.x + xf.col1.z * p.y + xf.col2.z * p.z + xf.pos.z
	};
}

oh2_hk_vec3 oh2_geom_xform_inv_point(oh2_hk_xform const &xf, oh2_hk_vec3 const &p)
{
	oh2_hk_vec3 d = sub3(p, xf.pos);
	return {
		dot3(xf.col0, d),
		dot3(xf.col1, d),
		dot3(xf.col2, d)
	};
}

oh2_hk_vec3 oh2_geom_xform_dir(oh2_hk_xform const &xf, oh2_hk_vec3 const &d)
{
	return {
		xf.col0.x * d.x + xf.col1.x * d.y + xf.col2.x * d.z,
		xf.col0.y * d.x + xf.col1.y * d.y + xf.col2.y * d.z,
		xf.col0.z * d.x + xf.col1.z * d.y + xf.col2.z * d.z
	};
}

oh2_hk_vec3 oh2_geom_xform_inv_dir(oh2_hk_xform const &xf, oh2_hk_vec3 const &d)
{
	return {
		dot3(xf.col0, d),
		dot3(xf.col1, d),
		dot3(xf.col2, d)
	};
}

bool oh2_geom_ray_multi_sphere(
	oh2_hk_vec3 const &from, oh2_hk_vec3 const &to,
	oh2_hk_sphere const *spheres, int count,
	float max_fraction,
	oh2_hk_ray_hit *out,
	int *hit_index)
{
	if (out) { out->hit = false; out->fraction = max_fraction; out->normal = { 0.0f, 0.0f, 1.0f }; }
	if (hit_index) *hit_index = -1;
	if (!spheres || count <= 0) return false;

	bool any_hit = false;
	oh2_hk_ray_hit best = { false, max_fraction, { 0.0f, 0.0f, 1.0f } };
	int best_idx = -1;
	for (int i = 0; i < count; ++i)
	{
		oh2_hk_ray_hit h;
		if (oh2_geom_ray_sphere(from, to, spheres[i].center, spheres[i].radius, &h) && h.fraction < best.fraction)
		{
			best = h;
			best_idx = i;
			any_hit = true;
		}
	}
	if (any_hit)
	{
		if (out) *out = best;
		if (hit_index) *hit_index = best_idx;
	}
	return any_hit;
}

oh2_hk_vec3 oh2_geom_capsule_support(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b, float radius, oh2_hk_vec3 const &dir)
{
	float r = (radius > 0.0f) ? radius : 0.0f;
	oh2_hk_vec3 n = norm3(dir);
	oh2_hk_vec3 chosen = (dot3(b, n) >= dot3(a, n)) ? b : a;
	return add3(chosen, scale3(n, r));
}

static inline bool is_finite_geom_f(float v)
{
	return (v == v) && (v >= -3.402823e38f && v <= 3.402823e38f);
}

float oh2_vehicle_hull_friction(
	bool frictionless_with_driver,
	bool occupied,
	bool has_suspension,
	bool flipped,
	float normal_k)
{
	if (frictionless_with_driver && occupied)
	{
		return 0.0f;
	}
	if (occupied && has_suspension && !flipped)
	{
		return (normal_k > 0.60f) ? 0.15f : 0.22f;
	}
	return (normal_k > 0.60f) ? 0.35f : 0.20f;
}

float oh2_vehicle_hull_restitution(float vn, float normal_k)
{
	if (normal_k > 0.60f)
	{
		return (fabsf(vn) < 2.5f) ? 0.0f : 0.02f;
	}
	return (fabsf(vn) < 1.5f) ? 0.05f : 0.15f;
}

float oh2_vehicle_impact_accel(float vn, float jn, float inv_mass)
{
	if (!is_finite_geom_f(vn) || !is_finite_geom_f(jn) || !is_finite_geom_f(inv_mass))
	{
		return 0.0f;
	}
	if (vn >= -1.8f || jn <= 0.0f || inv_mass <= 0.0f)
	{
		return 0.0f;
	}
	return jn * inv_mass;
}

bool oh2_vehicle_sphere_probe_distance(
	float cx, float cy, float cz,
	float hx, float hy, float hz,
	float nx, float ny, float nz,
	float radius,
	bool is_center_probe,
	float *out_dist)
{
	if (!out_dist || !is_finite_geom_f(radius) || radius <= 0.0f)
	{
		return false;
	}
	float dx = cx - hx;
	float dy = cy - hy;
	float dz = cz - hz;
	float perp = dx * nx + dy * ny + dz * nz;
	if (!is_finite_geom_f(perp) || perp <= -0.35f)
	{
		return false;
	}
	float d = 0.0f;
	if (is_center_probe)
	{
		if (perp > radius + 0.02f)
		{
			return false;
		}
		d = perp;
	}
	else
	{
		float d3_sq = dx * dx + dy * dy + dz * dz;
		if (!is_finite_geom_f(d3_sq))
		{
			return false;
		}
		float d3 = sqrtf(d3_sq);
		if (d3 > radius)
		{
			return false;
		}
		d = d3;
	}
	if (d < 0.0f) d = 0.0f;
	if (d > radius) d = radius;
	*out_dist = d;
	return true;
}

float oh2_vehicle_center_belly_clearance(
	float aabb_center_k,
	float aabb_half_k,
	float com_k,
	bool has_suspension,
	bool flipped)
{
	if (flipped)
	{
		float half_span = aabb_half_k * 0.5f;
		return (half_span > 0.05f) ? half_span : 0.05f;
	}
	float hull_min_z = -(aabb_center_k - aabb_half_k);
	float com_guard = (com_k < 0.0f) ? (-com_k + 0.08f) : (has_suspension ? -0.25f : -0.05f);
	return (hull_min_z > com_guard) ? hull_min_z : com_guard;
}

float oh2_vehicle_effective_belly_clearance(
	float center_belly_clear,
	bool veh_flipped,
	long veh_fp_count,
	long veh_ag_count,
	bool veh_occupied,
	float veh_driver_power)
{
	/* Enforce hover floor only while occupied/powered; powered-off hover vehicles settle onto terrain like MCC/Xbox. */
	if (!veh_flipped && veh_fp_count == 0 && veh_ag_count > 0 &&
		(veh_occupied || veh_driver_power > 0.05f) && center_belly_clear < 0.16f)
	{
		return 0.16f;
	}
	return center_belly_clear;
}

float oh2_vehicle_contact_separation(
	bool veh_occupied,
	bool veh_has_suspension,
	float veh_driver_power)
{
	if (!veh_occupied && veh_has_suspension && veh_driver_power <= 0.05f)
	{
		return 0.02f;
	}
	return 0.08f;
}

float oh2_vehicle_ground_band(
	bool veh_has_suspension,
	long veh_fp_count,
	bool veh_occupied,
	float veh_driver_power)
{
	if (!veh_has_suspension)
	{
		return 0.15f;
	}
	if (veh_fp_count > 0 || veh_occupied || veh_driver_power > 0.05f)
	{
		return 0.45f;
	}
	return 0.03f;
}

bool oh2_vehicle_has_active_control(
	bool has_motion_unit,
	bool has_weapon_unit,
	float driver_power,
	float gunner_power,
	bool is_alien_fighter,
	bool override_deactivation)
{
	if (has_motion_unit || has_weapon_unit || driver_power > 0.01f || gunner_power > 0.01f)
	{
		return true;
	}
	/* Halo 2's vehicle_update_control() forces throttle.i = 0.4f (cruising throttle)
	 * on alien_fighter (Banshee) even when empty and unpowered. */
	if (is_alien_fighter)
	{
		return false;
	}
	return override_deactivation;
}

static inline oh2_hk_vec3 cross3(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b)
{
	return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

void oh2_prop_solve_impact_3d(
	oh2_hk_vec3 const &vel,
	oh2_hk_vec3 const &omega,
	oh2_hk_vec3 const &r_arm,
	oh2_hk_vec3 const &normal,
	float inv_mass,
	float inv_inertia_x,
	float inv_inertia_y,
	float inv_inertia_z,
	float restitution,
	float friction_mu,
	oh2_prop_impact_result *out)
{
	if (!out) return;
	out->new_vel = vel;
	out->new_omega = omega;
	out->normal_impulse = 0.0f;

	if (inv_mass <= 0.0f) return;
	oh2_hk_vec3 n = norm3(normal);
	oh2_hk_vec3 v_rot = cross3(omega, r_arm);
	oh2_hk_vec3 v_pt = add3(vel, v_rot);
	float vn = dot3(v_pt, n);
	if (vn >= 0.0f) return;

	oh2_hk_vec3 rn = cross3(r_arm, n);
	oh2_hk_vec3 invI_rn = { rn.x * inv_inertia_x, rn.y * inv_inertia_y, rn.z * inv_inertia_z };
	oh2_hk_vec3 ang_vec = cross3(invI_rn, r_arm);
	float ang_term = dot3(n, ang_vec);
	if (ang_term < 0.0f) ang_term = 0.0f;
	float denom = inv_mass + ang_term;
	if (denom < 1e-6f) denom = 1e-6f;

	float e = (restitution < 0.0f) ? 0.0f : ((restitution > 0.8f) ? 0.8f : restitution);
	if (fabsf(vn) < 0.45f) e = 0.0f; /* prevent micro-bounce jitter on resting props */
	float jn = -(1.0f + e) * vn / denom;
	out->normal_impulse = jn;
	out->new_vel = add3(out->new_vel, scale3(n, jn * inv_mass));
	out->new_omega = add3(out->new_omega, scale3(invI_rn, jn));

	/* Tangential Coulomb friction impulse (drives realistic tumbling/rolling on props) */
	oh2_hk_vec3 vt = sub3(v_pt, scale3(n, vn));
	float vt_len = sqrtf(dot3(vt, vt));
	if (vt_len > 0.03f && friction_mu > 0.0f)
	{
		oh2_hk_vec3 tdir = scale3(vt, 1.0f / vt_len);
		oh2_hk_vec3 rt = cross3(r_arm, tdir);
		oh2_hk_vec3 invI_rt = { rt.x * inv_inertia_x, rt.y * inv_inertia_y, rt.z * inv_inertia_z };
		float ang_t = dot3(tdir, cross3(invI_rt, r_arm));
		float denom_t = inv_mass + ((ang_t > 0.0f) ? ang_t : 0.0f);
		if (denom_t < 1e-6f) denom_t = 1e-6f;
		float jt = vt_len / denom_t;
		float jt_max = friction_mu * jn;
		if (jt > jt_max) jt = jt_max;
		out->new_vel = sub3(out->new_vel, scale3(tdir, jt * inv_mass));
		out->new_omega = sub3(out->new_omega, scale3(invI_rt, jt));
	}
}

bool oh2_geom_obb_vs_obb(oh2_hk_obb const &a, oh2_hk_obb const &b, oh2_obb_contact *out)
{
	if (out)
	{
		out->hit = false;
		out->normal = { 0.0f, 0.0f, 1.0f };
		out->penetration = 0.0f;
		out->contact_point = { 0.0f, 0.0f, 0.0f };
	}
	if (!out) return false;

	oh2_hk_vec3 t = sub3(a.center, b.center);
	float ha[3] = { a.half_extents.x, a.half_extents.y, a.half_extents.z };
	float hb[3] = { b.half_extents.x, b.half_extents.y, b.half_extents.z };
	for (int i = 0; i < 3; i++)
	{
		if (ha[i] <= 1e-5f) ha[i] = 1e-5f;
		if (hb[i] <= 1e-5f) hb[i] = 1e-5f;
	}

	float R[3][3], AbsR[3][3];
	for (int i = 0; i < 3; i++)
	{
		for (int j = 0; j < 3; j++)
		{
			R[i][j] = dot3(a.axes[i], b.axes[j]);
			AbsR[i][j] = fabsf(R[i][j]) + 1e-6f;
		}
	}

	float min_pen = 1e30f;
	oh2_hk_vec3 best_axis = { 0.0f, 0.0f, 1.0f };
	int best_type = 0; /* 0 = A face, 1 = B face, 2 = edge-edge */

	auto test_axis = [&](oh2_hk_vec3 const &axis, float ra, float rb, float dist_signed, int type) -> bool
	{
		float len2 = dot3(axis, axis);
		if (len2 < 1e-10f) return true; /* parallel edge pair */
		float pen = (ra + rb) - fabsf(dist_signed);
		if (pen <= 0.0f) return false;
		/* Slight bias favoring face axes over edge-edge axes for stable flat-face stacking */
		float score = (type == 2) ? (pen * 1.05f) : pen;
		if (score < min_pen)
		{
			min_pen = pen;
			float inv_l = 1.0f / sqrtf(len2);
			best_axis = scale3(axis, inv_l);
			if (dist_signed < 0.0f)
			{
				best_axis = scale3(best_axis, -1.0f);
			}
			best_type = type;
		}
		return true;
	};

	/* 3 face axes of A */
	for (int i = 0; i < 3; i++)
	{
		float ra = ha[i];
		float rb = hb[0] * AbsR[i][0] + hb[1] * AbsR[i][1] + hb[2] * AbsR[i][2];
		float d = dot3(t, a.axes[i]);
		if (!test_axis(a.axes[i], ra, rb, d, 0)) return false;
	}

	/* 3 face axes of B */
	for (int j = 0; j < 3; j++)
	{
		float ra = ha[0] * AbsR[0][j] + ha[1] * AbsR[1][j] + ha[2] * AbsR[2][j];
		float rb = hb[j];
		float d = dot3(t, b.axes[j]);
		if (!test_axis(b.axes[j], ra, rb, d, 1)) return false;
	}

	/* 9 edge cross-product axes Ai x Bj with parallel-edge epsilon guard */
	for (int i = 0; i < 3; i++)
	{
		for (int j = 0; j < 3; j++)
		{
			oh2_hk_vec3 cross_ax = cross3(a.axes[i], b.axes[j]);
			float cl2 = dot3(cross_ax, cross_ax);
			if (cl2 < 1e-6f) continue; /* parallel edges */
			float inv_l = 1.0f / sqrtf(cl2);
			oh2_hk_vec3 un = scale3(cross_ax, inv_l);
			float ra = ha[0] * fabsf(dot3(a.axes[0], un)) + ha[1] * fabsf(dot3(a.axes[1], un)) + ha[2] * fabsf(dot3(a.axes[2], un));
			float rb = hb[0] * fabsf(dot3(b.axes[0], un)) + hb[1] * fabsf(dot3(b.axes[1], un)) + hb[2] * fabsf(dot3(b.axes[2], un));
			float d = dot3(t, un);
			if (!test_axis(un, ra, rb, d, 2)) return false;
		}
	}

	if (min_pen >= 1e29f) return false;

	/* Ensure normal points B -> A */
	if (dot3(best_axis, t) < 0.0f)
	{
		best_axis = scale3(best_axis, -1.0f);
	}

	/* Approximate world contact point using support points clamped onto the opposing box */
	oh2_hk_vec3 neg_n = scale3(best_axis, -1.0f);
	auto support_obb = [](oh2_hk_obb const &box, oh2_hk_vec3 const &dir) -> oh2_hk_vec3
	{
		float sx = (dot3(dir, box.axes[0]) >= 0.0f) ? box.half_extents.x : -box.half_extents.x;
		float sy = (dot3(dir, box.axes[1]) >= 0.0f) ? box.half_extents.y : -box.half_extents.y;
		float sz = (dot3(dir, box.axes[2]) >= 0.0f) ? box.half_extents.z : -box.half_extents.z;
		oh2_hk_vec3 p = box.center;
		p = add3(p, scale3(box.axes[0], sx));
		p = add3(p, scale3(box.axes[1], sy));
		p = add3(p, scale3(box.axes[2], sz));
		return p;
	};
	auto clamp_to_obb = [](oh2_hk_obb const &box, oh2_hk_vec3 const &pt) -> oh2_hk_vec3
	{
		oh2_hk_vec3 rel = sub3(pt, box.center);
		oh2_hk_vec3 outp = box.center;
		float hs[3] = { box.half_extents.x, box.half_extents.y, box.half_extents.z };
		for (int i = 0; i < 3; i++)
		{
			float q = dot3(rel, box.axes[i]);
			if (q > hs[i]) q = hs[i];
			if (q < -hs[i]) q = -hs[i];
			outp = add3(outp, scale3(box.axes[i], q));
		}
		return outp;
	};
	oh2_hk_vec3 sa = support_obb(a, neg_n);
	oh2_hk_vec3 sb = support_obb(b, best_axis);
	oh2_hk_vec3 ca = clamp_to_obb(b, sa);
	oh2_hk_vec3 cb = clamp_to_obb(a, sb);
	oh2_hk_vec3 cp = (best_type == 0) ? cb : ((best_type == 1) ? ca : scale3(add3(ca, cb), 0.5f));

	out->hit = true;
	out->normal = best_axis;
	out->penetration = min_pen;
	out->contact_point = cp;
	return true;
}

void oh2_solve_pair_impulse_3d(
	oh2_hk_vec3 const &vel_a,
	oh2_hk_vec3 const &omega_a,
	oh2_hk_vec3 const &r_a,
	float inv_mass_a,
	oh2_hk_vec3 const &inv_inertia_world_a,
	oh2_hk_vec3 const &vel_b,
	oh2_hk_vec3 const &omega_b,
	oh2_hk_vec3 const &r_b,
	float inv_mass_b,
	oh2_hk_vec3 const &inv_inertia_world_b,
	oh2_hk_vec3 const &normal_b_to_a,
	float penetration,
	float dt,
	float restitution,
	float friction_mu,
	bool apply_baumgarte,
	oh2_pair_impulse_result *out)
{
	if (!out) return;
	out->vel_a = vel_a;
	out->omega_a = omega_a;
	out->vel_b = vel_b;
	out->omega_b = omega_b;
	out->normal_impulse = 0.0f;
	out->tangent_impulse = 0.0f;

	float inv_m_sum = inv_mass_a + inv_mass_b;
	if (inv_m_sum <= 1e-9f) return;

	oh2_hk_vec3 n = norm3(normal_b_to_a);
	oh2_hk_vec3 va_pt = add3(vel_a, cross3(omega_a, r_a));
	oh2_hk_vec3 vb_pt = add3(vel_b, cross3(omega_b, r_b));
	oh2_hk_vec3 rv = sub3(va_pt, vb_pt);
	float vn = dot3(rv, n);

	oh2_hk_vec3 rna = cross3(r_a, n);
	oh2_hk_vec3 rnb = cross3(r_b, n);
	oh2_hk_vec3 ia_rna = { rna.x * inv_inertia_world_a.x, rna.y * inv_inertia_world_a.y, rna.z * inv_inertia_world_a.z };
	oh2_hk_vec3 ib_rnb = { rnb.x * inv_inertia_world_b.x, rnb.y * inv_inertia_world_b.y, rnb.z * inv_inertia_world_b.z };
	float ang_a = dot3(n, cross3(ia_rna, r_a));
	float ang_b = dot3(n, cross3(ib_rnb, r_b));
	if (ang_a < 0.0f) ang_a = 0.0f;
	if (ang_b < 0.0f) ang_b = 0.0f;
	float denom = inv_m_sum + ang_a + ang_b;
	if (denom < 1e-6f) denom = 1e-6f;

	float bias = 0.0f;
	if (apply_baumgarte && dt > 1e-4f)
	{
		float slop = 0.004f;
		float pen_corr = (penetration > slop) ? (penetration - slop) : 0.0f;
		bias = (0.20f / dt) * pen_corr;
		if (bias > 2.5f) bias = 2.5f;
	}

	float e = (restitution < 0.0f) ? 0.0f : ((restitution > 0.8f) ? 0.8f : restitution);
	if (fabsf(vn) < 0.35f) e = 0.0f; /* low-speed restitution deadband */

	float jn = (-(1.0f + e) * vn + bias) / denom;
	if (jn < 0.0f) jn = 0.0f;
	if (jn > 0.0f)
	{
		out->normal_impulse = jn;
		out->vel_a = add3(out->vel_a, scale3(n, jn * inv_mass_a));
		out->omega_a = add3(out->omega_a, scale3(ia_rna, jn));
		out->vel_b = sub3(out->vel_b, scale3(n, jn * inv_mass_b));
		out->omega_b = sub3(out->omega_b, scale3(ib_rnb, jn));
	}

	/* Tangential Coulomb friction impulse */
	oh2_hk_vec3 vt = sub3(rv, scale3(n, vn));
	float vt_len = sqrtf(dot3(vt, vt));
	if (vt_len > 0.02f && friction_mu > 0.0f && jn > 0.0f)
	{
		oh2_hk_vec3 tdir = scale3(vt, 1.0f / vt_len);
		oh2_hk_vec3 rta = cross3(r_a, tdir);
		oh2_hk_vec3 rtb = cross3(r_b, tdir);
		oh2_hk_vec3 ia_rta = { rta.x * inv_inertia_world_a.x, rta.y * inv_inertia_world_a.y, rta.z * inv_inertia_world_a.z };
		oh2_hk_vec3 ib_rtb = { rtb.x * inv_inertia_world_b.x, rtb.y * inv_inertia_world_b.y, rtb.z * inv_inertia_world_b.z };
		float ang_ta = dot3(tdir, cross3(ia_rta, r_a));
		float ang_tb = dot3(tdir, cross3(ib_rtb, r_b));
		float denom_t = inv_m_sum + ((ang_ta > 0.0f) ? ang_ta : 0.0f) + ((ang_tb > 0.0f) ? ang_tb : 0.0f);
		if (denom_t < 1e-6f) denom_t = 1e-6f;
		float jt = vt_len / denom_t;
		float jt_max = friction_mu * jn;
		if (jt > jt_max) jt = jt_max;
		out->tangent_impulse = jt;
		out->vel_a = sub3(out->vel_a, scale3(tdir, jt * inv_mass_a));
		out->omega_a = sub3(out->omega_a, scale3(ia_rta, jt));
		out->vel_b = add3(out->vel_b, scale3(tdir, jt * inv_mass_b));
		out->omega_b = add3(out->omega_b, scale3(ib_rtb, jt));
	}
}

bool oh2_superbounce_evaluate(
	bool enabled,
	bool crouch_loaded,
	float landing_vz,
	bool seam_detected,
	float *out_launch_vz)
{
	if (out_launch_vz) *out_launch_vz = 0.0f;
	if (!enabled || !crouch_loaded || !seam_detected || landing_vz > -2.4f)
		return false;
	float launch = fabsf(landing_vz) * 3.6f;
	if (launch < 10.5f) launch = 10.5f;
	if (launch > 24.0f) launch = 24.0f;
	if (out_launch_vz) *out_launch_vz = launch;
	return true;
}
