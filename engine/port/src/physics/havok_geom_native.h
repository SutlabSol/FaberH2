#ifndef __OPENH2_HAVOK_GEOM_NATIVE_H__
#define __OPENH2_HAVOK_GEOM_NATIVE_H__
#pragma once

#include <math.h>

/* Clean-room native 3D shape geometry & raycast math backing OpenH2's physics
 * query layer (authored strictly from standard analytic geometry, zero GPL imports).
 */

struct oh2_hk_vec3
{
	float x, y, z;
};

struct oh2_hk_aabb
{
	oh2_hk_vec3 min_pt;
	oh2_hk_vec3 max_pt;
};

struct oh2_hk_ray_hit
{
	bool hit;
	float fraction;      /* [0, 1] along (from -> to) */
	oh2_hk_vec3 normal;  /* unit outward normal at hit point */
};

struct oh2_hk_xform
{
	oh2_hk_vec3 col0;
	oh2_hk_vec3 col1;
	oh2_hk_vec3 col2;
	oh2_hk_vec3 pos;
};

struct oh2_hk_sphere
{
	oh2_hk_vec3 center;
	float radius;
};

void oh2_geom_sphere_aabb(oh2_hk_vec3 const &center, float radius, float tolerance, oh2_hk_aabb *out);
void oh2_geom_capsule_aabb(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b, float radius, float tolerance, oh2_hk_aabb *out);
void oh2_geom_aabb_merge(oh2_hk_aabb const &a, oh2_hk_aabb const &b, oh2_hk_aabb *out);

oh2_hk_vec3 oh2_geom_xform_point(oh2_hk_xform const &xf, oh2_hk_vec3 const &p);
oh2_hk_vec3 oh2_geom_xform_inv_point(oh2_hk_xform const &xf, oh2_hk_vec3 const &p);
oh2_hk_vec3 oh2_geom_xform_dir(oh2_hk_xform const &xf, oh2_hk_vec3 const &d);
oh2_hk_vec3 oh2_geom_xform_inv_dir(oh2_hk_xform const &xf, oh2_hk_vec3 const &d);

bool oh2_geom_ray_sphere(
	oh2_hk_vec3 const &from, oh2_hk_vec3 const &to,
	oh2_hk_vec3 const &center, float radius,
	oh2_hk_ray_hit *out);

bool oh2_geom_ray_multi_sphere(
	oh2_hk_vec3 const &from, oh2_hk_vec3 const &to,
	oh2_hk_sphere const *spheres, int count,
	float max_fraction,
	oh2_hk_ray_hit *out,
	int *hit_index);

bool oh2_geom_ray_capsule(
	oh2_hk_vec3 const &from, oh2_hk_vec3 const &to,
	oh2_hk_vec3 const &a, oh2_hk_vec3 const &b, float radius,
	oh2_hk_ray_hit *out);

oh2_hk_vec3 oh2_geom_sphere_support(oh2_hk_vec3 const &center, float radius, oh2_hk_vec3 const &dir);
oh2_hk_vec3 oh2_geom_capsule_support(oh2_hk_vec3 const &a, oh2_hk_vec3 const &b, float radius, oh2_hk_vec3 const &dir);

/* Analytic vertical biped-vs-biped capsule radial slide + gentle push-out separation.
 * Returns true if capsules overlap horizontally and vertically.
 */
static inline bool oh2_biped_capsule_slide(
	float ax, float ay, float az, float ah, float ar,
	float bx, float by, float bz, float bh, float br,
	float *io_vx, float *io_vy,
	float *out_nx, float *out_ny, float *out_push)
{
	if (az + ah <= bz || bz + bh <= az) return false;
	float dx = ax - bx;
	float dy = ay - by;
	float min_d = ar + br;
	float dsq = dx * dx + dy * dy;
	if (dsq >= min_d * min_d) return false;
	float dist = sqrtf(dsq);
	float nx = (dist > 1e-4f) ? (dx / dist) : 1.0f;
	float ny = (dist > 1e-4f) ? (dy / dist) : 0.0f;
	if (io_vx && io_vy)
	{
		float vn = (*io_vx) * nx + (*io_vy) * ny;
		if (vn < 0.0f)
		{
			*io_vx -= vn * nx;
			*io_vy -= vn * ny;
		}
	}
	float push = (min_d - dist) * 0.5f;
	if (push > 0.08f) push = 0.08f;
	if (out_nx) *out_nx = nx;
	if (out_ny) *out_ny = ny;
	if (out_push) *out_push = push;
	return true;
}

/* Computes synthetic bump-contact Z height strictly above character_physics_mode_ground's
 * contact_point_within_range() foot sphere (max distance = 0.20f from center at z + r)
 * so biped-vs-biped bump contacts trigger ai_handle_bump() without ever tilting ground_plane.
 */
static inline float oh2_biped_bump_contact_z(float base_z, float waist_z, float radius)
{
	float min_clear = radius + 0.45f;
	return base_z + ((waist_z > min_clear) ? waist_z : min_clear);
}

/* Only run uphill radial stair-edge foot probes when on a nearly-flat surface (n.k >= 0.96f)
 * and moving horizontally, so bipeds turning/stopping on sloped ramps never pop vertically by 8cm.
 */
static inline bool oh2_biped_should_use_radial_foot_probe(bool center_found, float center_normal_k, float horiz_speed_sq)
{
	if (!center_found) return true;
	return (center_normal_k >= 0.96f) && (horiz_speed_sq > 0.04f);
}

/* Vehicle chassis hull contact helpers (matching Halo 2 havok_component.cpp / havok_utilities.cpp). */
float oh2_vehicle_hull_friction(
	bool frictionless_with_driver,
	bool occupied,
	bool has_suspension,
	bool flipped,
	float normal_k);

float oh2_vehicle_hull_restitution(float vn, float normal_k);

float oh2_vehicle_impact_accel(float vn, float jn, float inv_mass);

bool oh2_vehicle_sphere_probe_distance(
	float cx, float cy, float cz,
	float hx, float hy, float hz,
	float nx, float ny, float nz,
	float radius,
	bool is_center_probe,
	float *out_dist);

float oh2_vehicle_center_belly_clearance(
	float aabb_center_k,
	float aabb_half_k,
	float com_k,
	bool has_suspension,
	bool flipped);

float oh2_vehicle_effective_belly_clearance(
	float center_belly_clear,
	bool veh_flipped,
	long veh_fp_count,
	long veh_ag_count,
	bool veh_occupied,
	float veh_driver_power);

float oh2_vehicle_contact_separation(
	bool veh_occupied,
	bool veh_has_suspension,
	float veh_driver_power);

float oh2_vehicle_ground_band(
	bool veh_has_suspension,
	long veh_fp_count,
	bool veh_occupied,
	float veh_driver_power);

bool oh2_vehicle_has_active_control(
	bool has_motion_unit,
	bool has_weapon_unit,
	float driver_power,
	float gunner_power,
	bool is_alien_fighter,
	bool override_deactivation);

/* Exact 3D rigid-body prop contact impulse (normal + Coulomb friction + r x J angular torque). */
struct oh2_prop_impact_result
{
	oh2_hk_vec3 new_vel;
	oh2_hk_vec3 new_omega;
	float normal_impulse;
};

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
	oh2_prop_impact_result *out);

/* Modular 3D OBB SAT + two-body Sequential Impulse (PGS) solver for props & vehicles. */
struct oh2_hk_obb
{
	oh2_hk_vec3 center;
	oh2_hk_vec3 axes[3]; /* unit world-space local X (forward), Y (left), Z (up) */
	oh2_hk_vec3 half_extents;
};

struct oh2_obb_contact
{
	bool hit;
	oh2_hk_vec3 normal; /* unit normal oriented B -> A */
	float penetration;
	oh2_hk_vec3 contact_point;
};

bool oh2_geom_obb_vs_obb(oh2_hk_obb const &a, oh2_hk_obb const &b, oh2_obb_contact *out);

struct oh2_pair_impulse_result
{
	oh2_hk_vec3 vel_a;
	oh2_hk_vec3 omega_a;
	oh2_hk_vec3 vel_b;
	oh2_hk_vec3 omega_b;
	float normal_impulse;
	float tangent_impulse;
};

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
	oh2_pair_impulse_result *out);

/* Opt-in classic Halo 2 superbounce evaluator (Baumgarte crouch-load seam launch). */
bool oh2_superbounce_evaluate(
	bool enabled,
	bool crouch_loaded,
	float landing_vz,
	bool seam_detected,
	float *out_launch_vz);

#endif // __OPENH2_HAVOK_GEOM_NATIVE_H__
