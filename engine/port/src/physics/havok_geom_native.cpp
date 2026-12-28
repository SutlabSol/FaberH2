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

bool oh2_superbounce_evaluate(
	bool enabled,
	bool crouch_loaded,
	float landing_vz,
	bool seam_detected,
	float *out_launch_vz)
{
	if (out_launch_vz) *out_launch_vz = 0.0f;
	if (!enabled || !crouch_loaded || !seam_detected || landing_vz > -2.8f)
		return false;
	float launch = fabsf(landing_vz) * 3.4f;
	if (launch < 9.0f) launch = 9.0f;
	if (launch > 22.0f) launch = 22.0f;
	if (out_launch_vz) *out_launch_vz = launch;
	return true;
}
