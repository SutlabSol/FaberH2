#include "cseries/cseries.h"
#include "cseries/allocation.h"
#include "math/real_math.h"
#include "physics/physics_constants.h"
#include "physics/physics_model_definitions.h"

#define private public
#define protected public
#include "physics/havok_component.h"
#include "physics/character_physics.h"
#include "physics/character_physics_input.h"
#include "physics/character_physics_mode_dead.h"
#include "physics/character_physics_mode_flying.h"
#include "physics/character_physics_mode_ground.h"
#include "physics/character_physics_mode_melee.h"
#include "physics/character_physics_mode_sentinel.h"
#undef protected
#undef private

#include "cache/cache_files.h"
#include "animations/animation_manager.h"
#include "cutscene/cinematics.h"
#include "game/game.h"
#include "game/game_globals.h"
#include "game/game_time.h"
#include "math/real_math.h"
#include "memory/data.h"
#include "models/model_definitions.h"
#include "models/models.h"
#include "models/render_models.h"
#include "objects/objects.h"
#include "objects/object_definitions.h"
#include "creatures/creatures.h"
#include "units/bipeds.h"
#include "units/biped_definitions.h"
#include "units/unit_action_system.h"
#include "units/vehicles.h"
#include "main/main.h"
#include "main/main_game.h"
#include "units/vehicle_definitions.h"
#include "physics/havok_vehicle_physics_definitions.h"
#include "physics/collisions.h"
#include "physics/collision_bsp_definitions.h"
#include "physics/collision_bsp_physics_definitions.h"
#include "physics/collision_instanced_geometry.h"
#include "physics/havok.h"
#include "physics/havok_constants.h"
#include "physics/havok_profile.h"
#include "physics/havok_utilities.h"
#include "physics/impacts.h"
#include "physics/physics_models.h"
#include "tag_files/string_ids.h"
#include "havok_geom_native.h"
#include "havok_native_bridge.h"
#include "port/port_runtime.h"
#include "port_version.h"
#include "saved_games/game_state_procs.h"
#include "../rasterizer/vulkan/vk_renderer.h"
#include "scenario/scenario.h"
#include "game/players.h"
#include "items/projectiles.h"
#include "effects/effects.h"
#include "effects/particle_system.h"
#include "structures/structure_bsp_definitions.h"
#include "structures/structures.h"
#include "shaders/shaders.h"
#include "tag_files/tag_groups.h"

#include <math.h>
#include <new>
#include <string.h>
#include <algorithm>
#include <chrono>

/* Native Win32 physics & collision replacement for Halo 2 Xbox Havok.
 * Drives rigid bodies, crates, weapons, bipeds, and projectiles directly against
 * Halo 2's real BSP, instanced geometry, and object collision routines.
 */

#define THIS_FILE "\\port\\src\\physics\\physics_native.cpp"

extern s_data_array *g_impact_array_data;
s_data_array *g_havok_component_data = NULL;

struct s_native_havok_body
{
	bool in_use;
	bool active;
	bool connected;
	bool is_fixed;
	bool is_keyframed;
	bool is_character;
	bool is_vehicle;
	bool ignores_gravity;
	bool on_ground;
	long object_index;
	long havok_component_index;
	real_matrix4x3 transform;
	real_point3d pre_sim_position;
	real_vector3d linear_velocity;
	real_vector3d angular_velocity;
	real_vector3d pre_sim_linear_velocity;
	real_vector3d pre_sim_angular_velocity;
	real_vector3d ground_normal;
	real_vector3d center_of_mass;
	real_matrix3x3 local_inertia;
	real_matrix3x3 local_inv_inertia;
	real linear_damping;
	real angular_damping;
	real mass;
	real restitution;
	real radius;
	real local_bottom_z;
	real_vector3d local_aabb_center;
	real_vector3d local_aabb_half_extents;
	bool has_local_aabb;
	real height_standing;
	real height_crouching;
	bool last_velocity_clipped;
	bool crouch_loaded;
	real last_velocity_clipped_dv;
	long ragdoll_index;
	c_havok_component::c_rigid_body rigid_body_slot;
	c_havok_component::s_contact_point_buffer contact_slots[4];

	s_native_havok_body() :
		in_use(false), active(false), connected(false), is_fixed(false), is_keyframed(false),
		is_character(false), is_vehicle(false), ignores_gravity(false), on_ground(false),
		object_index(NONE), havok_component_index(NONE),
		linear_damping(0.05f), angular_damping(0.10f),
		mass(100.0f), restitution(0.25f), radius(0.25f), local_bottom_z(0.0f), has_local_aabb(false),
		height_standing(0.70f), height_crouching(0.50f),
		last_velocity_clipped(false), crouch_loaded(false), last_velocity_clipped_dv(0.0f), ragdoll_index(NONE),
		rigid_body_slot(NULL, NULL, 0, false)
	{
		memset(&local_aabb_center, 0, sizeof(local_aabb_center));
		memset(&local_aabb_half_extents, 0, sizeof(local_aabb_half_extents));
		memset(&transform, 0, sizeof(transform));
		transform.matrix3x3.forward.i = 1.0f;
		transform.matrix3x3.left.j = 1.0f;
		transform.matrix3x3.up.k = 1.0f;
		memset(&pre_sim_position, 0, sizeof(pre_sim_position));
		memset(&linear_velocity, 0, sizeof(linear_velocity));
		memset(&angular_velocity, 0, sizeof(angular_velocity));
		memset(&pre_sim_linear_velocity, 0, sizeof(pre_sim_linear_velocity));
		memset(&pre_sim_angular_velocity, 0, sizeof(pre_sim_angular_velocity));
		memset(&center_of_mass, 0, sizeof(center_of_mass));
		memset(&local_inertia, 0, sizeof(local_inertia));
		memset(&local_inv_inertia, 0, sizeof(local_inv_inertia));
		local_inertia.forward.i = local_inertia.left.j = local_inertia.up.k = 1.0f;
		local_inv_inertia.forward.i = local_inv_inertia.left.j = local_inv_inertia.up.k = 1.0f;
		ground_normal.i = 0.0f; ground_normal.j = 0.0f; ground_normal.k = 1.0f;
		memset(contact_slots, 0, sizeof(contact_slots));
	}
};

static s_native_havok_body g_native_bodies[c_havok_component::k_maximum_havok_component_count];

/* Bounded multi-body articulated ragdoll pool (up to 32 simultaneous ragdolls, <=32 bodies each per LONG_BITS assert) */
enum
{
	k_max_native_ragdolls = 32,
	k_max_ragdoll_bodies = 32,
	k_max_ragdoll_constraints = 48
};

struct s_native_ragdoll_body
{
	long rig_index;
	long rb_index;
	long hc_index;
	short node_index;
	short pm_rb_index;
	real_matrix4x3 transform;
	real_point3d prev_pos;
	real_vector3d linear_velocity;
	real_vector3d angular_velocity;
	real_vector3d local_com;
	float mass;
	float inv_mass;
	float radius;
	float linear_damping;
	float angular_damping;
};

struct s_native_ragdoll_constraint
{
	long rig_index;
	long rb_a;
	long rb_b;
	real_point3d pivot_in_a;
	real_point3d pivot_in_b;
	float min_dist;
	float max_dist;
	float cone_cos;
	float limit_scale;
	e_physics_model_constraint_type ctype;
	short ctype_index;
};

struct s_native_ragdoll_rig
{
	bool in_use;
	long body_slot_index;
	long object_index;
	long body_count;
	long constraint_count;
	long root_rb_index;
	long sleep_ticks;
	long age_ticks;
	s_native_ragdoll_body bodies[k_max_ragdoll_bodies];
	s_native_ragdoll_constraint constraints[k_max_ragdoll_constraints];
	alignas(16) byte rb_storage[k_max_ragdoll_bodies * sizeof(c_havok_component::c_rigid_body)];
	alignas(16) byte constraint_storage[k_max_ragdoll_constraints * sizeof(c_havok_component::c_constraint)];
	char node_to_rb[MAXIMUM_NODES_PER_MODEL];
	short node_parent[MAXIMUM_NODES_PER_MODEL];
	long node_count;

	c_havok_component::c_rigid_body *rb_slots() { return reinterpret_cast<c_havok_component::c_rigid_body *>(rb_storage); }
	c_havok_component::c_constraint *constraint_slots() { return reinterpret_cast<c_havok_component::c_constraint *>(constraint_storage); }
};

static s_native_ragdoll_rig g_native_ragdolls[k_max_native_ragdolls];

static void free_native_ragdoll(s_native_havok_body &body)
{
	if (body.ragdoll_index >= 0 && body.ragdoll_index < k_max_native_ragdolls)
	{
		s_native_ragdoll_rig &rig = g_native_ragdolls[body.ragdoll_index];
		rig.in_use = false;
		rig.body_slot_index = NONE;
		rig.object_index = NONE;
		rig.body_count = 0;
		rig.constraint_count = 0;
		rig.root_rb_index = 0;
		rig.sleep_ticks = 0;
		rig.age_ticks = 0;
		rig.node_count = 0;
	}
	body.ragdoll_index = NONE;
}

static void free_all_native_ragdolls(void)
{
	for (long i = 0; i < k_max_native_ragdolls; i++)
	{
		g_native_ragdolls[i].in_use = false;
		g_native_ragdolls[i].body_slot_index = NONE;
		g_native_ragdolls[i].object_index = NONE;
		g_native_ragdolls[i].body_count = 0;
		g_native_ragdolls[i].constraint_count = 0;
	}
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		g_native_bodies[i].ragdoll_index = NONE;
	}
}

static s_native_ragdoll_rig *get_ragdoll_rig(s_native_havok_body const *body)
{
	if (!body || body->ragdoll_index < 0 || body->ragdoll_index >= k_max_native_ragdolls) return NULL;
	s_native_ragdoll_rig *rig = &g_native_ragdolls[body->ragdoll_index];
	return rig->in_use ? rig : NULL;
}

static s_native_ragdoll_body *get_ragdoll_body(s_native_havok_body const *body, long rb_idx)
{
	s_native_ragdoll_rig *rig = get_ragdoll_rig(body);
	if (!rig || rb_idx < 0 || rb_idx >= rig->body_count) return NULL;
	return &rig->bodies[rb_idx];
}

static bool g_in_havok_update = false;
static bool g_rigid_bodies_active = false;
static uint64_t g_phys_ticks = 0;
static uint64_t g_phys_bodies_created = 0;
static uint64_t g_phys_dynamic_steps = 0;
static uint64_t g_phys_collision_hits = 0;

static inline bool is_finite_f(float v);
static inline bool is_finite_p3(real_point3d const &p);
static inline bool is_finite_v3(real_vector3d const &v);
static bool is_native_vehicle_occupied(object_datum const *obj, long object_index);

/* ---------- v0.50.0 Physics Parity Trace & Anomaly Auditor (read-only) */

static char s_phys_trace_path[512] = "";
static FILE *s_phys_trace_fp = NULL;
static bool s_phys_trace_opened = false;
static bool s_phys_trace_closed = false;
static long s_phys_trace_records = 0;
static uint64_t s_phys_trace_hits_prev = 0;
static oh2_physics_audit_summary s_phys_audit = {};

struct s_phys_audit_prev_slot
{
	bool valid;
	bool on_ground;
	real_point3d pos;
	float speed;
	long last_ground_flip_tick;
	bool was_grounded_flip;
};
static s_phys_audit_prev_slot s_audit_prev[c_havok_component::k_maximum_havok_component_count];

static void phys_audit_reset_state(void)
{
	memset(&s_phys_audit, 0, sizeof(s_phys_audit));
	memset(s_audit_prev, 0, sizeof(s_audit_prev));
	s_phys_trace_hits_prev = g_phys_collision_hits;
}

static inline float q4(float v)
{
	if (!_finite(v)) return 0.0f;
	float r = floorf(v * 10000.0f + 0.5f) / 10000.0f;
	return (fabsf(r) < 1e-4f) ? 0.0f : r;
}

void oh2_havok_trace_configure(char const *path)
{
	if (s_phys_trace_fp)
	{
		fclose(s_phys_trace_fp);
		s_phys_trace_fp = NULL;
	}
	s_phys_trace_path[0] = '\0';
	s_phys_trace_opened = false;
	s_phys_trace_closed = false;
	s_phys_trace_records = 0;
	phys_audit_reset_state();
	if (path && path[0])
	{
		_snprintf_s(s_phys_trace_path, sizeof(s_phys_trace_path), _TRUNCATE, "%s", path);
	}
}

void oh2_havok_get_audit_summary(oh2_physics_audit_summary *out)
{
	if (out) *out = s_phys_audit;
}

void oh2_havok_trace_flush_and_close(void)
{
	if (s_phys_trace_closed) return;
	if (s_phys_trace_fp)
	{
		fprintf(s_phys_trace_fp, "\n  ]\n}\n");
		fflush(s_phys_trace_fp);
		fclose(s_phys_trace_fp);
		s_phys_trace_fp = NULL;
		s_phys_trace_closed = true;
	}
	if (s_phys_trace_path[0])
	{
		char sum_path[544];
		_snprintf_s(sum_path, sizeof(sum_path), _TRUNCATE, "%s.summary.json", s_phys_trace_path);
		FILE *sf = fopen(sum_path, "wb");
		if (sf)
		{
			double avg_ms = s_phys_audit.ticks > 0 ? (s_phys_audit.total_step_ms / (double)s_phys_audit.ticks) : 0.0;
			fprintf(sf,
				"{\n"
				"  \"schema\": 1,\n"
				"  \"engine_version\": \"%s\",\n"
				"  \"ticks\": %ld,\n"
				"  \"avg_step_ms\": %.4f,\n"
				"  \"max_step_ms\": %.4f,\n"
				"  \"max_active_bodies\": %ld,\n"
				"  \"max_active_vehicles\": %ld,\n"
				"  \"max_active_props\": %ld,\n"
				"  \"max_active_ragdolls\": %ld,\n"
				"  \"nan_or_runaway_events\": %ld,\n"
				"  \"tunnel_snap_events\": %ld,\n"
				"  \"parked_veh_creep_events\": %ld,\n"
				"  \"biped_ground_flicker_events\": %ld,\n"
				"  \"biped_slope_creep_events\": %ld,\n"
				"  \"prop_overlap_events\": %ld,\n"
				"  \"ragdoll_stretch_events\": %ld,\n"
				"  \"ragdoll_midair_freeze_events\": %ld,\n"
				"  \"total_collision_hits\": %ld,\n"
				"  \"trace_records\": %ld\n"
				"}\n",
				OPENH2_VERSION_STRING,
				s_phys_audit.ticks,
				avg_ms,
				s_phys_audit.max_step_ms,
				s_phys_audit.max_active_bodies,
				s_phys_audit.max_active_vehicles,
				s_phys_audit.max_active_props,
				s_phys_audit.max_active_ragdolls,
				s_phys_audit.nan_or_runaway_events,
				s_phys_audit.tunnel_snap_events,
				s_phys_audit.parked_veh_creep_events,
				s_phys_audit.biped_ground_flicker_events,
				s_phys_audit.biped_slope_creep_events,
				s_phys_audit.prop_overlap_events,
				s_phys_audit.ragdoll_stretch_events,
				s_phys_audit.ragdoll_midair_freeze_events,
				s_phys_audit.total_collision_hits,
				s_phys_trace_records);
			fclose(sf);
		}
		port_log("physics_trace: wrote %ld records to '%s' (ticks=%ld avg=%.3fms max=%.3fms nan=%ld tunnel=%ld veh_creep=%ld bip_flicker=%ld prop_ovlp=%ld rag_stretch=%ld)",
			s_phys_trace_records, s_phys_trace_path, s_phys_audit.ticks,
			s_phys_audit.ticks > 0 ? (s_phys_audit.total_step_ms / (double)s_phys_audit.ticks) : 0.0,
			s_phys_audit.max_step_ms,
			s_phys_audit.nan_or_runaway_events,
			s_phys_audit.tunnel_snap_events,
			s_phys_audit.parked_veh_creep_events,
			s_phys_audit.biped_ground_flicker_events,
			s_phys_audit.prop_overlap_events,
			s_phys_audit.ragdoll_stretch_events);
		s_phys_trace_closed = true;
	}
}

static void phys_audit_record_tick(float dt, float gravity, double step_ms)
{
	if (!s_phys_trace_path[0] && step_ms <= 0.0) return;

	s_phys_audit.ticks++;
	s_phys_audit.total_step_ms += step_ms;
	if (step_ms > s_phys_audit.max_step_ms) s_phys_audit.max_step_ms = step_ms;
	s_phys_audit.total_collision_hits = (long)g_phys_collision_hits;

	long active_total = 0, active_veh = 0, active_prop = 0, active_rag = 0, active_char = 0;
	long prop_slots[64];
	int prop_cnt = 0;
	long trace_slots[32];
	int trace_cnt = 0;

	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		s_native_havok_body const &b = g_native_bodies[i];
		if (!b.in_use || !b.connected || b.is_fixed || b.is_keyframed || !b.active)
		{
			s_audit_prev[i].valid = false;
			continue;
		}
		object_datum *obj = object_try_and_get(b.object_index);
		if (!obj || obj->object.parent_object_index != NONE)
		{
			s_audit_prev[i].valid = false;
			continue;
		}

		active_total++;
		if (b.ragdoll_index >= 0) active_rag++;
		else if (b.is_vehicle) active_veh++;
		else if (b.is_character) active_char++;
		else active_prop++;

		if (!b.is_vehicle && !b.is_character && b.ragdoll_index < 0 && prop_cnt < 64)
			prop_slots[prop_cnt++] = i;
		if (trace_cnt < 32)
			trace_slots[trace_cnt++] = i;

		float vx = b.linear_velocity.i, vy = b.linear_velocity.j, vz = b.linear_velocity.k;
		float spd = sqrtf(vx * vx + vy * vy + vz * vz);
		if (!is_finite_p3(b.transform.position) || !is_finite_v3(b.linear_velocity) || spd > 110.0f)
		{
			s_phys_audit.nan_or_runaway_events++;
		}

		s_phys_audit_prev_slot &pv = s_audit_prev[i];
		if (pv.valid)
		{
			float dx = b.transform.position.x - pv.pos.x;
			float dy = b.transform.position.y - pv.pos.y;
			float dz = b.transform.position.z - pv.pos.z;
			float disp = sqrtf(dx * dx + dy * dy + dz * dz);
			float hdisp = sqrtf(dx * dx + dy * dy);

			if (!b.is_character && disp > 2.0f && pv.speed < 20.0f)
				s_phys_audit.tunnel_snap_events++;

			if (b.is_vehicle && !is_native_vehicle_occupied(obj, b.object_index) && b.on_ground)
			{
				vehicle_datum const *vdat = vehicle_try_and_get(b.object_index);
				float dpwr = vdat ? vdat->unit.seat_power[_powered_seat_driver] : 0.0f;
				if (dpwr <= 0.05f && (hdisp > 0.04f || fabsf(vz) > 0.30f))
					s_phys_audit.parked_veh_creep_events++;
			}

			if (b.is_character && object_get_type(b.object_index) == _object_type_biped &&
				!obj->object.damage_flags.test(_object_dead_bit))
			{
				biped_datum const *bip = (biped_datum const *)obj;
				c_animation_manager const *am = (c_animation_manager const *)OBJECT_HEADER_BLOCK_GET(b.object_index, obj, &obj->object.animation_manager);
				bool in_user_anim = (am && am->valid() && am->get_state_name() == _string_id_user_animation);
				bool in_local_phys = obj->object.physics_flags.test(_object_in_local_physics_bit) ||
					obj->object.physics_flags.test(_object_was_in_local_physics_bit);
				float t2 = bip->unit.throttle.i * bip->unit.throttle.i + bip->unit.throttle.j * bip->unit.throttle.j;
				if (!in_user_anim && !in_local_phys && t2 < 0.0025f)
				{
					if (pv.on_ground != b.on_ground)
					{
						if (pv.last_ground_flip_tick > 0 && s_phys_audit.ticks - pv.last_ground_flip_tick <= 3)
							s_phys_audit.biped_ground_flicker_events++;
						pv.last_ground_flip_tick = s_phys_audit.ticks;
					}
					if (b.on_ground && hdisp > 0.05f)
						s_phys_audit.biped_slope_creep_events++;
				}
			}
		}

		if (s_native_ragdoll_rig const *rig = get_ragdoll_rig(&b))
		{
			for (long ci = 0; ci < rig->constraint_count; ci++)
			{
				s_native_ragdoll_constraint const &nc = rig->constraints[ci];
				real_point3d wa, wb;
				matrix4x3_transform_point(&rig->bodies[nc.rb_a].transform, &nc.pivot_in_a, &wa);
				matrix4x3_transform_point(&rig->bodies[nc.rb_b].transform, &nc.pivot_in_b, &wb);
				float ddx = wb.x - wa.x, ddy = wb.y - wa.y, ddz = wb.z - wa.z;
				float dlen = sqrtf(ddx * ddx + ddy * ddy + ddz * ddz);
				if (is_finite_f(dlen) && dlen > nc.max_dist + 0.05f)
					s_phys_audit.ragdoll_stretch_events++;
			}
			if (rig->age_ticks >= 180 && !b.on_ground)
				s_phys_audit.ragdoll_midair_freeze_events++;
		}

		pv.valid = true;
		pv.on_ground = b.on_ground;
		pv.pos = b.transform.position;
		pv.speed = spd;
	}

	/* Pairwise prop overlap audit (first 64 active dynamic props; OBB-aware when both have local AABBs) */
	auto fill_audit_obb = [](s_native_havok_body const &b, oh2_hk_obb &obb)
	{
		obb.axes[0] = { b.transform.matrix3x3.forward.i, b.transform.matrix3x3.forward.j, b.transform.matrix3x3.forward.k };
		obb.axes[1] = { b.transform.matrix3x3.left.i,    b.transform.matrix3x3.left.j,    b.transform.matrix3x3.left.k };
		obb.axes[2] = { b.transform.matrix3x3.up.i,      b.transform.matrix3x3.up.j,      b.transform.matrix3x3.up.k };
		for (int k = 0; k < 3; k++)
		{
			float l = sqrtf(obb.axes[k].x * obb.axes[k].x + obb.axes[k].y * obb.axes[k].y + obb.axes[k].z * obb.axes[k].z);
			if (l > 1e-4f) { obb.axes[k].x /= l; obb.axes[k].y /= l; obb.axes[k].z /= l; }
			else { obb.axes[k] = { (k == 0) ? 1.0f : 0.0f, (k == 1) ? 1.0f : 0.0f, (k == 2) ? 1.0f : 0.0f }; }
		}
		obb.half_extents = { b.local_aabb_half_extents.i, b.local_aabb_half_extents.j, b.local_aabb_half_extents.k };
		obb.center.x = b.transform.position.x + obb.axes[0].x * b.local_aabb_center.i + obb.axes[1].x * b.local_aabb_center.j + obb.axes[2].x * b.local_aabb_center.k;
		obb.center.y = b.transform.position.y + obb.axes[0].y * b.local_aabb_center.i + obb.axes[1].y * b.local_aabb_center.j + obb.axes[2].y * b.local_aabb_center.k;
		obb.center.z = b.transform.position.z + obb.axes[0].z * b.local_aabb_center.i + obb.axes[1].z * b.local_aabb_center.j + obb.axes[2].z * b.local_aabb_center.k;
	};
	for (int a = 0; a < prop_cnt; a++)
	{
		s_native_havok_body const &ba = g_native_bodies[prop_slots[a]];
		if (ba.radius <= 0.05f) continue;
		bool a_has_obb = ba.has_local_aabb &&
			ba.local_aabb_half_extents.i > 0.02f &&
			ba.local_aabb_half_extents.j > 0.02f &&
			ba.local_aabb_half_extents.k > 0.02f;
		for (int c = a + 1; c < prop_cnt; c++)
		{
			s_native_havok_body const &bc = g_native_bodies[prop_slots[c]];
			if (bc.radius <= 0.05f) continue;
			bool c_has_obb = bc.has_local_aabb &&
				bc.local_aabb_half_extents.i > 0.02f &&
				bc.local_aabb_half_extents.j > 0.02f &&
				bc.local_aabb_half_extents.k > 0.02f;
			if (a_has_obb && c_has_obb)
			{
				oh2_hk_obb obb_a, obb_c;
				oh2_obb_contact ohit;
				fill_audit_obb(ba, obb_a);
				fill_audit_obb(bc, obb_c);
				if (oh2_geom_obb_vs_obb(obb_a, obb_c, &ohit) && ohit.hit && ohit.penetration > 0.08f)
					s_phys_audit.prop_overlap_events++;
			}
			else
			{
				float dx = ba.transform.position.x - bc.transform.position.x;
				float dy = ba.transform.position.y - bc.transform.position.y;
				float dz = ba.transform.position.z - bc.transform.position.z;
				float min_d = 0.5f * (ba.radius + bc.radius);
				if (dx * dx + dy * dy + dz * dz < min_d * min_d)
					s_phys_audit.prop_overlap_events++;
			}
		}
	}

	if (active_total > s_phys_audit.max_active_bodies) s_phys_audit.max_active_bodies = active_total;
	if (active_veh > s_phys_audit.max_active_vehicles) s_phys_audit.max_active_vehicles = active_veh;
	if (active_prop > s_phys_audit.max_active_props) s_phys_audit.max_active_props = active_prop;
	if (active_rag > s_phys_audit.max_active_ragdolls) s_phys_audit.max_active_ragdolls = active_rag;

	if (!s_phys_trace_path[0] || s_phys_trace_closed || s_phys_trace_records >= 1200)
		return;

	if (!s_phys_trace_opened)
	{
		s_phys_trace_opened = true;
		port_ensure_parent_dirs(s_phys_trace_path);
		s_phys_trace_fp = fopen(s_phys_trace_path, "wb");
		if (s_phys_trace_fp)
		{
			port_config const *scfg = port_get_config();
			unsigned long trace_seed = (scfg && scfg->has_fixed_seed) ? (unsigned long)scfg->fixed_seed : 0ul;
			fprintf(s_phys_trace_fp,
				"{\n"
				"  \"schema\": 1,\n"
				"  \"tool\": \"physics\",\n"
				"  \"source_revision\": \"openh2-v%s\",\n"
				"  \"configuration\": { \"platform\": \"win32-x86\" },\n"
				"  \"seed\": %lu,\n"
				"  \"settings\": { \"step_seconds\": 0.033333 },\n"
				"  \"records\": [\n",
				OPENH2_VERSION_STRING,
				trace_seed);
		}
	}
	if (!s_phys_trace_fp) return;

	long tick_hits = (long)(g_phys_collision_hits - s_phys_trace_hits_prev);
	s_phys_trace_hits_prev = g_phys_collision_hits;

	fprintf(s_phys_trace_fp,
		"%s    { \"tick\": %ld, \"inputs\": { \"dt\": %.6f, \"gravity\": %.3f }, "
		"\"counts\": { \"active\": %ld, \"vehicles\": %ld, \"props\": %ld, \"ragdolls\": %ld, \"characters\": %ld, \"hits\": %ld }, \"bodies\": [",
		s_phys_trace_records > 0 ? ",\n" : "",
		s_phys_audit.ticks,
		dt, gravity,
		active_total, active_veh, active_prop, active_rag, active_char, tick_hits);

	for (int k = 0; k < trace_cnt; k++)
	{
		long slot = trace_slots[k];
		s_native_havok_body const &b = g_native_bodies[slot];
		char const *kind = (b.ragdoll_index >= 0) ? "rag" : (b.is_vehicle ? "veh" : (b.is_character ? "char" : "prop"));
		fprintf(s_phys_trace_fp,
			"%s{\"slot\":%ld,\"kind\":\"%s\",\"p\":[%.4f,%.4f,%.4f],\"v\":[%.4f,%.4f,%.4f],\"g\":%d}",
			k > 0 ? "," : "",
			slot, kind,
			q4(b.transform.position.x), q4(b.transform.position.y), q4(b.transform.position.z),
			q4(b.linear_velocity.i), q4(b.linear_velocity.j), q4(b.linear_velocity.k),
			b.on_ground ? 1 : 0);
	}
	fprintf(s_phys_trace_fp, "] }");
	s_phys_trace_records++;
}

static inline bool is_finite_f(float v) { return _finite(v) != 0; }
static inline bool is_finite_p3(real_point3d const &p) { return is_finite_f(p.x) && is_finite_f(p.y) && is_finite_f(p.z); }
static inline bool is_finite_v3(real_vector3d const &v) { return is_finite_f(v.i) && is_finite_f(v.j) && is_finite_f(v.k); }

/* Proper FLAG()-shifted object collision masks (bare enum indices silently fail bit tests). */
static unsigned long const k_native_solid_object_flags =
	FLAG(_collision_test_objects_bit) |
	FLAG(_collision_test_objects_vehicles_bit) |
	FLAG(_collision_test_objects_scenery_bit) |
	FLAG(_collision_test_objects_machines_bit) |
	FLAG(_collision_test_objects_controls_bit) |
	FLAG(_collision_test_objects_crates_bit);

static unsigned long const k_native_character_static_flags =
	_collision_test_structure_geometry_flags |
	k_native_solid_object_flags;

static unsigned long const k_native_character_collision_flags =
	_collision_test_structure_geometry_flags |
	k_native_solid_object_flags |
	FLAG(_collision_test_objects_bipeds_bit) |
	FLAG(_collision_test_ignore_dead_bipeds_bit) |
	FLAG(_collision_test_ignore_passthrough_bipeds_bit);

static unsigned long const k_native_dynamic_body_collision_flags =
	_collision_test_structure_geometry_flags |
	k_native_solid_object_flags;

static void clamp_vector_len(real_vector3d &v, float max_len)
{
	if (!is_finite_v3(v)) { v.i = v.j = v.k = 0.0f; return; }
	float mag_sq = v.i * v.i + v.j * v.j + v.k * v.k;
	if (mag_sq > max_len * max_len)
	{
		float s = max_len / sqrtf(mag_sq);
		v.i *= s;
		v.j *= s;
		v.k *= s;
	}
}

static s_native_havok_body *get_native_body_for_component(c_havok_component const *hc)
{
	if (!hc || !g_havok_component_data) return NULL;
	if (hc->m_havok_rigid_bodies.m_data && hc->m_havok_rigid_bodies.m_size > 0)
	{
		uintptr_t rb_addr = (uintptr_t)hc->m_havok_rigid_bodies.m_data;
		uintptr_t base = (uintptr_t)g_native_bodies;
		uintptr_t end = base + sizeof(g_native_bodies);
		if (rb_addr >= base && rb_addr < end)
		{
			size_t off = rb_addr - base;
			size_t idx = off / sizeof(s_native_havok_body);
			if (idx < c_havok_component::k_maximum_havok_component_count)
			{
				return &g_native_bodies[idx];
			}
		}
		uintptr_t rbase = (uintptr_t)g_native_ragdolls;
		uintptr_t rend = rbase + sizeof(g_native_ragdolls);
		if (rb_addr >= rbase && rb_addr < rend)
		{
			size_t ridx = (rb_addr - rbase) / sizeof(s_native_ragdoll_rig);
			if (ridx < k_max_native_ragdolls && g_native_ragdolls[ridx].in_use)
			{
				long bslot = g_native_ragdolls[ridx].body_slot_index;
				if (bslot >= 0 && bslot < c_havok_component::k_maximum_havok_component_count)
				{
					return &g_native_bodies[bslot];
				}
			}
		}
	}
	if (g_havok_component_data->valid && g_havok_component_data->data && g_havok_component_data->size == sizeof(c_havok_component))
	{
		uintptr_t haddr = (uintptr_t)hc;
		uintptr_t dbase = (uintptr_t)g_havok_component_data->data;
		uintptr_t dend = dbase + (size_t)g_havok_component_data->maximum_count * (size_t)g_havok_component_data->size;
		if (haddr >= dbase && haddr < dend)
		{
			size_t hidx = (haddr - dbase) / sizeof(c_havok_component);
			if (hidx < c_havok_component::k_maximum_havok_component_count && g_native_bodies[hidx].in_use)
			{
				return &g_native_bodies[hidx];
			}
		}
	}
	return NULL;
}

static s_native_havok_body *get_native_body_by_hc_index(long hc_index)
{
	if (hc_index == NONE || !g_havok_component_data || !g_havok_component_data->valid) return NULL;
	long abs_idx = DATUM_INDEX_TO_ABSOLUTE_INDEX(hc_index);
	if (abs_idx < 0 || abs_idx >= c_havok_component::k_maximum_havok_component_count) return NULL;
	if (!g_native_bodies[abs_idx].in_use) return NULL;
	return &g_native_bodies[abs_idx];
}

static void fixup_structure_bsp_instanced_geometry_physics(structure_bsp *sbsp)
{
	if (!sbsp || sbsp->instanced_geometry_definitions.count <= 0 || !sbsp->instanced_geometry_definitions.address)
		return;
	for (long di = 0; di < sbsp->instanced_geometry_definitions.count; di++)
	{
		structure_instanced_geometry_definition *gdef =
			TAG_BLOCK_GET_ELEMENT(&sbsp->instanced_geometry_definitions, di, structure_instanced_geometry_definition);
		if (!gdef || gdef->bsp_physics.count <= 0 || !gdef->bsp_physics.address)
			continue;
		for (long pi = 0; pi < gdef->bsp_physics.count; pi++)
		{
			s_collision_bsp_physics_definition *cphys =
				TAG_BLOCK_GET_ELEMENT(&gdef->bsp_physics, pi, s_collision_bsp_physics_definition);
			if (cphys)
			{
				cphys->collision_geometry_shape.m_bsp = &gdef->bsp;
			}
		}
	}
}

/* port: exact environment shape_key bit layout matching versions/02.09.27.09809/source/physics/havok_shapes.h
 * (index: 16 bits [0..15], sub_index: 13 bits [16..28], identifier: 3 bits [29..31];
 *  _identifier_key_surface = 1, _identifier_key_virtual_poop_surface = 5).
 * Bounds-check both BSP and instanced geometry surfaces and ensure collision_geometry_shape.m_bsp
 * is initialized so biped_move() never dereferences a stale/null m_bsp pointer. */
static unsigned int encode_native_environment_shape_key(collision_result const *col)
{
	if (!col) return (unsigned int)NONE;
	if (col->type == _collision_result_structure)
	{
		collision_bsp const *bsp = global_collision_bsp_get();
		if (bsp && bsp->surfaces.address != NULL &&
			col->surface_index >= 0 && col->surface_index < bsp->surfaces.count &&
			col->surface_index < (1 << 16))
		{
			return (unsigned int)col->surface_index | (0u << 16) | (1u << 29);
		}
		return (unsigned int)NONE;
	}
	if (col->type == _collision_result_instanced_geometry &&
		global_structure_bsp != NULL &&
		global_structure_bsp->instanced_geometry_instances.address != NULL &&
		col->instanced_geometry_instance_index >= 0 &&
		col->instanced_geometry_instance_index < global_structure_bsp->instanced_geometry_instances.count &&
		col->instanced_geometry_instance_index < (1 << 16))
	{
		structure_instanced_geometry_instance const *inst =
			TAG_BLOCK_GET_ELEMENT(&global_structure_bsp->instanced_geometry_instances, col->instanced_geometry_instance_index, structure_instanced_geometry_instance);
		if (inst && global_structure_bsp->instanced_geometry_definitions.address != NULL &&
			inst->definition_block_index >= 0 &&
			inst->definition_block_index < global_structure_bsp->instanced_geometry_definitions.count)
		{
			structure_instanced_geometry_definition *gdef =
				TAG_BLOCK_GET_ELEMENT(&global_structure_bsp->instanced_geometry_definitions, inst->definition_block_index, structure_instanced_geometry_definition);
			if (gdef && gdef->bsp_physics.count > 0 && gdef->bsp_physics.address != NULL &&
				gdef->bsp.surfaces.address != NULL &&
				col->surface_index >= 0 && col->surface_index < gdef->bsp.surfaces.count &&
				col->surface_index < (1 << 13))
			{
				s_collision_bsp_physics_definition *cphys0 =
					TAG_BLOCK_GET_ELEMENT(&gdef->bsp_physics, 0, s_collision_bsp_physics_definition);
				if (cphys0 && cphys0->collision_geometry_shape.m_bsp != &gdef->bsp)
				{
					cphys0->collision_geometry_shape.m_bsp = &gdef->bsp;
				}
				return (unsigned int)col->instanced_geometry_instance_index |
					((unsigned int)col->surface_index << 16) | (5u << 29);
			}
		}
		return (unsigned int)NONE;
	}
	return (unsigned int)NONE;
}

static void push_contact_point(
	c_havok_component *hc,
	s_native_havok_body *body,
	collision_result const *col,
	real distance,
	real impact_accel)
{
	if (!hc || !body || !col) return;
	if (hc->m_havok_contact_points.m_size >= 4) return;
	real_point3d const &pos = col->point;
	real_vector3d const &normal = col->plane.n;
	long const surface_index = col->surface_index;
	long const hit_object_index = col->object_index;
	unsigned long const surface_flags = col->flags;

	long slot = hc->m_havok_contact_points.m_size++;
	c_havok_contact_point *cp = reinterpret_cast<c_havok_contact_point *>(&body->contact_slots[slot]);
	memset(cp, 0, sizeof(*cp));
	cp->m_contact_point_id = (unsigned short)(slot + 1);
	cp->m_environment_shape_key = encode_native_environment_shape_key(col);
	cp->m_impact_datum_index = NONE;
	cp->m_surface_index = surface_index;
	cp->m_global_material_type_a = c_global_material_type(c_global_material_type::_base_type_default);
	cp->m_global_material_type_b = col->global_material_type.valid()
		? col->global_material_type
		: c_global_material_type(c_global_material_type::_base_type_default);
	cp->m_contact_havok_component_index = NONE;
	cp->m_contact_point_object_index = hit_object_index;
	cp->m_position = pos;
	cp->m_normal = normal;
	cp->m_distance = distance;
	cp->m_instantaneous_acceleration_applied = impact_accel;
	cp->m_friction = 0.5f;
	cp->m_restitution = 0.2f;
	cp->m_surface_flags = (unsigned short)(surface_flags & 0xFFFFu);
	cp->m_rigid_body_index_a = 0;
	cp->m_rigid_body_index_b = (char)NONE;
	if (hit_object_index != NONE)
	{
		object_datum *hit_obj = object_try_and_get(hit_object_index);
		if (hit_obj && hit_obj->object.havok_component_index != NONE)
		{
			cp->m_contact_havok_component_index = hit_obj->object.havok_component_index;
			cp->m_rigid_body_index_b = 0;
		}
	}

	/* Trigger real Halo 2 impact system on significant collisions (calibrated so normal walking/steps never kill bipeds) */
	float const impact_threshold = body->is_character ? 6.5f : 2.5f;
	if (impact_accel >= impact_threshold && g_impact_data && g_impact_data->valid &&
		g_impact_array_data && g_impact_array_data->valid &&
		body->havok_component_index != NONE)
	{
		object_datum *obj_a = object_try_and_get(body->object_index);
		object_definition *odef_a = obj_a ? object_definition_get(obj_a->definition_index) : NULL;
		if (odef_a && IN_RANGE(odef_a->object.sweetener_size, 0, k_sweetener_size_count - 1))
		{
			c_impact::s_contact_description desc;
			c_impact::initialize_contact_description(
				&desc,
				true,
				body->havok_component_index,
				0,
				cp->m_global_material_type_a,
				NONE,
				NONE,
				cp->m_global_material_type_b,
				&pos,
				&normal,
				NONE,
				NULL);
			long impact_idx = hc->find_impact_which_includes_contact(&desc, true);
			if (impact_idx == NONE &&
				c_impact::passes_the_biped_test(
					desc.havok_component_index_a,
					desc.havok_component_index_b,
					&desc.world_space_position,
					&desc.normal))
			{
				c_impact::e_states const state = c_impact::_state_contact;
				real score = c_impact::calculate_score(&desc.world_space_position, state);
				if (hc->make_space_for_new_impact(score, 0))
				{
					impact_idx = impact_new(&desc, state);
					hc->add_impact(impact_idx);
				}
			}
			if (impact_idx != NONE)
			{
				cp->set_impact_datum_index(impact_idx);
				impact_get(impact_idx)->add_reference(impact_idx);
			}
		}
	}
}

/* ---------- c_havok_component::c_rigid_body ctor/dtor (referenced by static array) */

c_havok_component::c_rigid_body::c_rigid_body(hkRigidBody *rb, char const *, long, bool) :
	m_rigid_body(rb),
	m_conveyor_belt_state(_conveyor_belt_state_none),
	m_flags(0),
	m_rigid_body_indexes(false, NULL)
{
	memset(&m_pre_simulation_position, 0, sizeof(m_pre_simulation_position));
	memset(&m_pre_simulation_linear_velocity, 0, sizeof(m_pre_simulation_linear_velocity));
	memset(&m_pre_simulation_angular_velocity, 0, sizeof(m_pre_simulation_angular_velocity));
	memset(&m_conveyor_belt_velocity, 0, sizeof(m_conveyor_belt_velocity));
	m_rigid_body_indexes.m_data = m_rigid_body_indexes.getInternalStorage();
	m_rigid_body_indexes.m_size = 0;
	m_rigid_body_indexes.m_capacityAndDeallocateFlag = k_inplace_rigid_body_indexes | (int)0x80000000u;
}

c_havok_component::c_rigid_body::~c_rigid_body() {}

c_havok_component::c_constraint::c_constraint(hkConstraint *constraint, e_physics_model_constraint_type constraint_type, long constraint_type_index) :
	m_constraint_type((short)constraint_type),
	m_constraint_type_index((short)constraint_type_index),
	m_impact_datum_index(NONE),
	m_constraint(constraint)
{
}

c_havok_component::c_constraint::~c_constraint() {}

/* ---------- Track B1: Conveyor belts & moving surface velocity */

bool calculate_conveyor_surface_velocity(long material_index, real_vector3d *surface_velocity)
{
	if (!surface_velocity) return false;
	surface_velocity->i = 0.0f;
	surface_velocity->j = 0.0f;
	surface_velocity->k = 0.0f;

	structure_bsp *sbsp = global_structure_bsp_get();
	if (!sbsp || material_index < 0 || material_index >= sbsp->collision_materials.count || !sbsp->collision_materials.address)
		return false;

	structure_collision_material const *material = TAG_BLOCK_GET_ELEMENT(&sbsp->collision_materials, material_index, structure_collision_material);
	if (!material || material->conveyor_surface_index == NONE ||
		material->conveyor_surface_index < 0 || material->conveyor_surface_index >= sbsp->conveyor_surfaces.count ||
		!sbsp->conveyor_surfaces.address)
		return false;

	structure_conveyor_surface const *conveyor = TAG_BLOCK_GET_ELEMENT(&sbsp->conveyor_surfaces, material->conveyor_surface_index, structure_conveyor_surface);
	if (!conveyor || !is_finite_v3(conveyor->u) || !is_finite_v3(conveyor->v))
		return false;

	real u_anim = 0.0f, v_anim = 0.0f;
	bool result = false;
	if (material->shader.index != NONE)
	{
		result = shader_get_bitmap_2D_animation_slope(material->shader.index, _shader_bitmap_property_diffuse_map, &u_anim, &v_anim);
		if (!result)
		{
			result = shader_get_bitmap_2D_animation_slope(material->shader.index, _shader_bitmap_property_lightmap_emissive_map, &u_anim, &v_anim);
		}
	}
	if (!result || !is_finite_f(u_anim) || !is_finite_f(v_anim))
		return false;

	surface_velocity->i = -conveyor->u.i * u_anim - conveyor->v.i * v_anim;
	surface_velocity->j = -conveyor->u.j * u_anim - conveyor->v.j * v_anim;
	surface_velocity->k = -conveyor->u.k * u_anim - conveyor->v.k * v_anim;
	if (!is_finite_v3(*surface_velocity))
	{
		surface_velocity->i = surface_velocity->j = surface_velocity->k = 0.0f;
		return false;
	}
	return true;
}

static bool resolve_conveyor_from_collision(
	collision_result const &col,
	real_vector3d *out_vel,
	c_havok_component::e_conveyor_belt_state *out_state)
{
	if (out_vel) { out_vel->i = out_vel->j = out_vel->k = 0.0f; }
	if (out_state) *out_state = c_havok_component::_conveyor_belt_state_none;
	if (col.type != _collision_result_structure || col.material_index == NONE) return false;
	if (!TEST_BIT(col.flags, _collision_surface_conveyor_bit)) return false;

	real_vector3d cvel = { 0.0f, 0.0f, 0.0f };
	if (!calculate_conveyor_surface_velocity(col.material_index, &cvel))
		return false;

	float spd_sq = cvel.i * cvel.i + cvel.j * cvel.j + cvel.k * cvel.k;
	if (out_vel) *out_vel = cvel;
	if (out_state) *out_state = (spd_sq > 1e-4f) ? c_havok_component::_conveyor_belt_state_moving : c_havok_component::_conveyor_belt_state_stopped;
	return true;
}

c_havok_component::e_conveyor_belt_state c_havok_component::get_rigid_body_conveyor_belt_state(long rigid_body_index)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body) return _conveyor_belt_state_none;
	if (rigid_body_index == 0) return (e_conveyor_belt_state)body->rigid_body_slot.m_conveyor_belt_state;
	return _conveyor_belt_state_none;
}

void c_havok_component::get_rigid_body_conveyor_belt_velocity(long rigid_body_index, real_vector3d *conveyor_belt_velocity)
{
	if (!conveyor_belt_velocity) return;
	conveyor_belt_velocity->i = conveyor_belt_velocity->j = conveyor_belt_velocity->k = 0.0f;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body || rigid_body_index != 0) return;
	hkVector4 const *cv = body->rigid_body_slot.get_conveyor_belt_velocity();
	if (cv)
	{
		conveyor_belt_velocity->i = (*cv)(0);
		conveyor_belt_velocity->j = (*cv)(1);
		conveyor_belt_velocity->k = (*cv)(2);
	}
}

void c_havok_component::update_rigid_body_conveyor_belt_state(long rigid_body_index)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body || rigid_body_index != 0) return;
	/* Conveyor state is updated directly from live ground contacts during havok_update(). */
}

/* ---------- Track B2: Multi-body entity/constraint/mapping helpers */

long havok_entity_get_havok_component_index(hkEntity const *entity)
{
	if (!entity) return NONE;
	uintptr_t addr = (uintptr_t)entity;
	uintptr_t bbase = (uintptr_t)g_native_bodies;
	if (addr >= bbase && addr < bbase + sizeof(g_native_bodies))
	{
		size_t idx = (addr - bbase) / sizeof(s_native_havok_body);
		if (idx < c_havok_component::k_maximum_havok_component_count && g_native_bodies[idx].in_use)
			return g_native_bodies[idx].havok_component_index;
	}
	uintptr_t rbase = (uintptr_t)g_native_ragdolls;
	if (addr >= rbase && addr < rbase + sizeof(g_native_ragdolls))
	{
		size_t ridx = (addr - rbase) / sizeof(s_native_ragdoll_rig);
		if (ridx < k_max_native_ragdolls && g_native_ragdolls[ridx].in_use)
		{
			s_native_ragdoll_rig const &rig = g_native_ragdolls[ridx];
			uintptr_t abase = (uintptr_t)rig.bodies;
			if (addr >= abase && addr < abase + sizeof(rig.bodies))
			{
				size_t bi = (addr - abase) / sizeof(s_native_ragdoll_body);
				if (bi < (size_t)rig.body_count) return rig.bodies[bi].hc_index;
			}
		}
	}
	return NONE;
}

long havok_entity_get_havok_component_rigid_body_index(hkEntity const *entity)
{
	if (!entity) return NONE;
	uintptr_t addr = (uintptr_t)entity;
	uintptr_t bbase = (uintptr_t)g_native_bodies;
	if (addr >= bbase && addr < bbase + sizeof(g_native_bodies)) return 0;
	uintptr_t rbase = (uintptr_t)g_native_ragdolls;
	if (addr >= rbase && addr < rbase + sizeof(g_native_ragdolls))
	{
		size_t ridx = (addr - rbase) / sizeof(s_native_ragdoll_rig);
		if (ridx < k_max_native_ragdolls && g_native_ragdolls[ridx].in_use)
		{
			s_native_ragdoll_rig const &rig = g_native_ragdolls[ridx];
			uintptr_t abase = (uintptr_t)rig.bodies;
			if (addr >= abase && addr < abase + sizeof(rig.bodies))
			{
				size_t bi = (addr - abase) / sizeof(s_native_ragdoll_body);
				if (bi < (size_t)rig.body_count) return rig.bodies[bi].rb_index;
			}
		}
	}
	return NONE;
}

void c_havok_component::c_constraint::get_connected_entities(hkEntity **entity_a, hkEntity **entity_b)
{
	if (entity_a) *entity_a = NULL;
	if (entity_b) *entity_b = NULL;
	if (!m_constraint) return;
	s_native_ragdoll_constraint const *c = reinterpret_cast<s_native_ragdoll_constraint const *>(m_constraint);
	if (c->rig_index >= 0 && c->rig_index < k_max_native_ragdolls && g_native_ragdolls[c->rig_index].in_use)
	{
		s_native_ragdoll_rig &rig = g_native_ragdolls[c->rig_index];
		if (entity_a && c->rb_a >= 0 && c->rb_a < rig.body_count)
			*entity_a = reinterpret_cast<hkEntity *>(&rig.bodies[c->rb_a]);
		if (entity_b && c->rb_b >= 0 && c->rb_b < rig.body_count)
			*entity_b = reinterpret_cast<hkEntity *>(&rig.bodies[c->rb_b]);
	}
}

void c_havok_component::c_constraint::get_pivots(real_point3d *pivot_in_a, real_point3d *pivot_in_b)
{
	if (pivot_in_a) memset(pivot_in_a, 0, sizeof(*pivot_in_a));
	if (pivot_in_b) memset(pivot_in_b, 0, sizeof(*pivot_in_b));
	if (!m_constraint) return;
	s_native_ragdoll_constraint const *c = reinterpret_cast<s_native_ragdoll_constraint const *>(m_constraint);
	if (pivot_in_a) *pivot_in_a = c->pivot_in_a;
	if (pivot_in_b) *pivot_in_b = c->pivot_in_b;
}

void c_havok_component::scale_constraint_limits(long constraint_index, real scale)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	s_native_ragdoll_rig *rig = get_ragdoll_rig(body);
	if (!rig || constraint_index < 0 || constraint_index >= rig->constraint_count) return;
	if (!is_finite_f(scale)) return;
	rig->constraints[constraint_index].limit_scale = std::max<float>(0.0f, std::min<float>(2.0f, scale));
}

long c_havok_component::calculate_rigid_body_index_from_node_index(long node_index)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	s_native_ragdoll_rig *rig = get_ragdoll_rig(body);
	if (!rig) return 0;
	if (node_index < 0 || node_index >= rig->node_count || node_index >= MAXIMUM_NODES_PER_MODEL) return rig->root_rb_index;
	long rb = rig->node_to_rb[node_index];
	return (rb >= 0 && rb < rig->body_count) ? rb : rig->root_rb_index;
}

long havok_object_compute_rigid_body_index_of_node(long object_index, long node_index)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj || obj->object.havok_component_index == NONE) return NONE;
	c_havok_component *hc = (c_havok_component *)datum_try_and_get(g_havok_component_data, obj->object.havok_component_index);
	if (!hc) return NONE;
	return hc->calculate_rigid_body_index_from_node_index(node_index);
}

c_runtime_node_to_havok_component_rigid_body_index_mapping::c_runtime_node_to_havok_component_rigid_body_index_mapping(long object_index)
{
	m_node_count = 0;
	m_object_space_node_to_rigid_body_mapping = (char)NONE;
	memset(m_node_to_rigid_body_mapping, 0xFF, sizeof(m_node_to_rigid_body_mapping));
	object_datum *obj = object_try_and_get(object_index);
	if (!obj || obj->object.havok_component_index == NONE) return;
	s_native_havok_body *body = get_native_body_by_hc_index(obj->object.havok_component_index);
	if (!body) return;
	s_native_ragdoll_rig *rig = get_ragdoll_rig(body);
	if (rig)
	{
		m_node_count = std::min<long>(rig->node_count, 256);
		m_object_space_node_to_rigid_body_mapping = (char)rig->root_rb_index;
		for (long n = 0; n < m_node_count; n++)
		{
			m_node_to_rigid_body_mapping[n] = rig->node_to_rb[n];
		}
	}
	else
	{
		long ncnt = 0;
		object_get_node_matrices(object_index, &ncnt);
		m_node_count = std::min<long>(std::max<long>(ncnt, 1), 256);
		m_object_space_node_to_rigid_body_mapping = 0;
		for (long n = 0; n < m_node_count; n++) m_node_to_rigid_body_mapping[n] = 0;
	}
}

c_runtime_node_to_physics_model_rigid_body_index_mapping::c_runtime_node_to_physics_model_rigid_body_index_mapping(long object_index, bool)
{
	m_node_count = 0;
	memset(m_node_to_rigid_body_mapping, 0, sizeof(m_node_to_rigid_body_mapping));
	memset(&m_object_space_node_to_rigid_body_mapping, 0, sizeof(m_object_space_node_to_rigid_body_mapping));
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	object_definition const *odef = (object_definition const *)tag_get(OBJECT_DEFINITION_TAG, obj->definition_index);
	if (!odef || odef->object.model.index == NONE) return;
	s_model_definition const *mdef = model_definition_get(odef->object.model.index);
	if (!mdef || mdef->physics_model.index == NONE) return;
	s_physics_model_definition const *pdef = physics_model_definition_get(mdef->physics_model.index);
	if (!pdef) return;
	m_node_count = std::min<long>(pdef->nodes.count, 256);
	for (long rbi = 0; rbi < pdef->rigid_bodies.count && rbi < 127; rbi++)
	{
		s_physics_model_rigid_body const *rb = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, rbi, s_physics_model_rigid_body);
		if (!rb) continue;
		s_node_to_rigid_body_mapping *dst = (rb->node_index >= 0 && rb->node_index < m_node_count)
			? &m_node_to_rigid_body_mapping[rb->node_index]
			: &m_object_space_node_to_rigid_body_mapping;
		if (dst->rigid_body_count < 64)
		{
			dst->rigid_body_indices[dst->rigid_body_count++] = (char)rbi;
		}
	}
}

c_physics_model_constraint_bodies_iterator::c_physics_model_constraint_bodies_iterator(long physics_model_index)
{
	m_physics_model_definition = (physics_model_index != NONE) ? physics_model_definition_get(physics_model_index) : NULL;
	m_constraint_reference.constraint_type = 0;
	m_constraint_reference.constraint_type_index = NONE;
	if (!m_physics_model_definition) return;
	for (short t = 0; t < k_constaint_type_count; t++)
	{
		m_constraint_reference.constraint_type = t;
		m_constraint_reference.constraint_type_index = 0;
		if (physics_model_constraint_reference_get_constraint_bodies(m_physics_model_definition, &m_constraint_reference) != NULL)
			return;
	}
	m_constraint_reference.constraint_type = k_constaint_type_count;
	m_constraint_reference.constraint_type_index = NONE;
}

s_physics_model_constraint_bodies *c_physics_model_constraint_bodies_iterator::get()
{
	if (!m_physics_model_definition || m_constraint_reference.constraint_type >= k_constaint_type_count) return NULL;
	return physics_model_constraint_reference_get_constraint_bodies(m_physics_model_definition, &m_constraint_reference);
}

e_physics_model_constraint_type c_physics_model_constraint_bodies_iterator::get_constraint_type() const
{
	return (e_physics_model_constraint_type)m_constraint_reference.constraint_type;
}

long c_physics_model_constraint_bodies_iterator::get_constraint_type_index() const
{
	return m_constraint_reference.constraint_type_index;
}

void c_physics_model_constraint_bodies_iterator::next()
{
	if (!m_physics_model_definition || m_constraint_reference.constraint_type >= k_constaint_type_count) return;
	m_constraint_reference.constraint_type_index++;
	if (physics_model_constraint_reference_get_constraint_bodies(m_physics_model_definition, &m_constraint_reference) != NULL)
		return;
	for (short t = m_constraint_reference.constraint_type + 1; t < k_constaint_type_count; t++)
	{
		m_constraint_reference.constraint_type = t;
		m_constraint_reference.constraint_type_index = 0;
		if (physics_model_constraint_reference_get_constraint_bodies(m_physics_model_definition, &m_constraint_reference) != NULL)
			return;
	}
	m_constraint_reference.constraint_type = k_constaint_type_count;
	m_constraint_reference.constraint_type_index = NONE;
}

string_id physics_model_compute_best_material_rigid_body(long physics_model_index, long, c_global_material_type *global_material_type)
{
	if (global_material_type) *global_material_type = k_global_material_type_default;
	if (physics_model_index == NONE) return (string_id)0;
	s_physics_model_definition const *pdef = physics_model_definition_get(physics_model_index);
	if (!pdef || pdef->materials.count <= 0 || !pdef->materials.address) return (string_id)0;
	s_physics_model_material const *mat = TAG_BLOCK_GET_ELEMENT(&pdef->materials, 0, s_physics_model_material);
	if (!mat) return (string_id)0;
	return mat->global_name;
}

void c_havok_component::body_slam_object_node_matrices(c_static_flags<MAXIMUM_NODES_PER_MODEL> *sim_nodes, real z_offset)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	s_native_ragdoll_rig *rig = get_ragdoll_rig(body);
	if (!rig || m_object_index == NONE) return;
	long node_count = 0;
	real_matrix4x3 *nodes = object_get_node_matrices(m_object_index, &node_count);
	if (!nodes || node_count <= 0) return;

	bool written[MAXIMUM_NODES_PER_MODEL] = {};
	for (long r = 0; r < rig->body_count; r++)
	{
		s_native_ragdoll_body const &rb = rig->bodies[r];
		if (rb.node_index >= 0 && rb.node_index < node_count && rb.node_index < MAXIMUM_NODES_PER_MODEL)
		{
			nodes[rb.node_index] = rb.transform;
			nodes[rb.node_index].position.z += z_offset;
			written[rb.node_index] = true;
			if (sim_nodes) sim_nodes->set(rb.node_index, true);
		}
	}
	/* Follow parent chain for unsimulated child nodes so fingers/attachments stay glued to their limb. */
	for (long n = 0; n < node_count && n < MAXIMUM_NODES_PER_MODEL; n++)
	{
		if (written[n]) continue;
		long rb_i = rig->node_to_rb[n];
		if (rb_i >= 0 && rb_i < rig->body_count)
		{
			s_native_ragdoll_body const &rb = rig->bodies[rb_i];
			if (rb.node_index >= 0 && rb.node_index < node_count && sim_nodes)
			{
				/* Leave relative animation intact for unsimulated nodes so biped limbs keep authored bends. */
			}
		}
	}
}

/* ---------- Instanced geometry cluster collision */

bool collision_instanced_geometry_cluster_test_vector(
	long cluster_index,
	unsigned long flags,
	unsigned long bsp_flags,
	real_point3d const *point,
	real_vector3d const *vector,
	collision_result *collision)
{
	if (!point || !vector || !collision) return false;
	structure_bsp *sbsp = global_structure_bsp_get();
	if (!sbsp || sbsp->instanced_geometry_instances.count <= 0) return false;

	bool hit = false;
	if (cluster_index >= 0 && cluster_index < sbsp->clusters.count)
	{
		structure_cluster const *cl = TAG_BLOCK_GET_ELEMENT(&sbsp->clusters, cluster_index, structure_cluster const);
		if (cl && cl->instanced_geometry_indices.count > 0 && cl->instanced_geometry_indices.address)
		{
			for (long i = 0; i < cl->instanced_geometry_indices.count; i++)
			{
				short const *idx_ptr = TAG_BLOCK_GET_ELEMENT(&cl->instanced_geometry_indices, i, short const);
				if (!idx_ptr) continue;
				long inst_idx = *idx_ptr;
				if (inst_idx >= 0 && inst_idx < sbsp->instanced_geometry_instances.count)
				{
					if (instanced_geometry_test_vector_internal(inst_idx, flags, bsp_flags, point, vector, collision))
					{
						hit = true;
						if (TEST_BIT(flags, _collision_test_allow_early_out_bit)) return true;
					}
				}
			}
			return hit;
		}
	}

	/* Fallback: test all instances if cluster index invalid or lacks list */
	for (long inst_idx = 0; inst_idx < sbsp->instanced_geometry_instances.count; inst_idx++)
	{
		if (instanced_geometry_test_vector_internal(inst_idx, flags, bsp_flags, point, vector, collision))
		{
			hit = true;
			if (TEST_BIT(flags, _collision_test_allow_early_out_bit)) return true;
		}
	}
	return hit;
}

/* ---------- Core Havok lifecycle */

bool havok_rigid_bodies_are_active()
{
	return g_rigid_bodies_active;
}

void havok_initialize()
{
	extern bool debug_objects_disable_relaxation;
	g_rigid_bodies_active = false;
	/* Track B2: native multi-body articulated ragdoll pool enabled */
	debug_objects_disable_relaxation = false;
	free_all_native_ragdolls();
	g_phys_ticks = 0;
	g_phys_bodies_created = 0;
	g_phys_dynamic_steps = 0;
	g_phys_collision_hits = 0;
	havok_components_initialize();
	if (!g_impact_data)
		impacts_initialize_global_allocations();
	impacts_initialize();
}

void havok_dispose()
{
	port_log("physics: disposed (ticks=%llu, bodies_created=%llu, dynamic_steps=%llu, collision_hits=%llu)",
		(unsigned long long)g_phys_ticks,
		(unsigned long long)g_phys_bodies_created,
		(unsigned long long)g_phys_dynamic_steps,
		(unsigned long long)g_phys_collision_hits);
	impacts_dispose();
	if (g_impact_data)
		impacts_dispose_global_allocations();
	havok_components_dispose();
}

void havok_initialize_for_new_map()
{
	vk_renderer_loading_update(port_get_config()->current_map, 0.82f, "INITIALIZING PHYSICS...");
	havok_components_initialize_for_new_map();
	impacts_initialize_for_new_map();
	{
		port_config const *pcfg = port_get_config();
		if (pcfg && pcfg->has_fixed_seed)
		{
			extern void set_random_seed(unsigned long seed);
			set_random_seed((unsigned long)pcfg->fixed_seed);
		}
	}
}

static void havok_dispose_object_rigid_bodies(bool sync_velocities);
static void havok_initialize_object_rigid_bodies();

void havok_dispose_from_old_map()
{
	g_rigid_bodies_active = false;
	impacts_dispose_from_old_map();
	havok_components_dispose_from_old_map();
}

void havok_initialize_for_new_structure_bsp()
{
	fixup_structure_bsp_instanced_geometry_physics(global_structure_bsp);
	if (g_impact_data && !g_impact_data->valid) data_make_valid(g_impact_data);
	if (g_impact_array_data && !g_impact_array_data->valid) data_make_valid(g_impact_array_data);
	g_rigid_bodies_active = true;
	havok_initialize_object_rigid_bodies();
	impacts_initialize_for_new_structure_bsp();
}

void havok_dispose_from_old_structure_bsp()
{
	impacts_dispose_from_old_structure_bsp();
	havok_dispose_object_rigid_bodies(false);
	g_rigid_bodies_active = false;
}

void havok_components_initialize()
{
	if (!g_havok_component_data)
	{
		g_havok_component_data = data_new(
			"havok components",
			c_havok_component::k_maximum_havok_component_count,
			sizeof(c_havok_component),
			0,
			THIS_FILE,
			__LINE__,
			g_normal_allocation);
	}
}

void havok_components_dispose()
{
	havok_components_dispose_from_old_map();
	if (g_havok_component_data)
	{
		data_dispose(g_havok_component_data, THIS_FILE, __LINE__);
		g_havok_component_data = NULL;
	}
}

void havok_components_initialize_global_allocations() {}
void havok_components_dispose_global_allocations() {}

void havok_components_initialize_for_new_map()
{
	if (!g_havok_component_data) havok_components_initialize();
	if (g_havok_component_data)
	{
		data_make_valid(g_havok_component_data);
	}
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		free_native_ragdoll(g_native_bodies[i]);
		g_native_bodies[i].in_use = false;
		g_native_bodies[i].object_index = NONE;
		g_native_bodies[i].havok_component_index = NONE;
	}
}

void havok_components_dispose_from_old_map()
{
	if (g_havok_component_data && g_havok_component_data->valid)
	{
		data_delete_all(g_havok_component_data);
		data_make_invalid(g_havok_component_data);
	}
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		free_native_ragdoll(g_native_bodies[i]);
		g_native_bodies[i].in_use = false;
		g_native_bodies[i].object_index = NONE;
		g_native_bodies[i].havok_component_index = NONE;
	}
}

void havok_components_disconnect_from_havok_world()
{
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		g_native_bodies[i].connected = false;
	}
}

static bool native_phmo_rb_matches_active_permutation(
	long object_index,
	s_model_definition const *mdef,
	s_physics_model_rigid_body const *rb)
{
	if (!rb) return false;
	if (!mdef || mdef->runtime_regions.count <= 0 || !mdef->runtime_regions.address || rb->region_index < 0)
		return true;
	long region_count = 0;
	char *region_permutation_indices = NULL;
	object_get_region_information(object_index, &region_count, &region_permutation_indices, NULL, NULL);
	if (!region_permutation_indices || region_count <= 0)
		return true;
	for (long region_index = 0; region_index < mdef->runtime_regions.count; region_index++)
	{
		s_model_region const *region = TAG_BLOCK_GET_ELEMENT(&mdef->runtime_regions, region_index, s_model_region const);
		if (!region) continue;
		if (region->physics_region_index == rb->region_index)
		{
			if (region_index < region_count &&
				region_permutation_indices[region_index] != NONE &&
				region_permutation_indices[region_index] >= 0 &&
				region_permutation_indices[region_index] < region->permutations.count)
			{
				s_model_permutation const *perm = TAG_BLOCK_GET_ELEMENT(
					&region->permutations,
					region_permutation_indices[region_index],
					s_model_permutation const);
				return perm != NULL && perm->physics_permutation_index == rb->permutation_index;
			}
			return false;
		}
	}
	return false;
}

static void init_native_body_from_object(
	long abs_idx,
	long hc_index,
	c_havok_component *hc,
	long object_index,
	object_datum *obj)
{
	s_native_havok_body &body = g_native_bodies[abs_idx];
	free_native_ragdoll(body);
	body.in_use = true;
	body.active = true;
	body.connected = true;
	body.on_ground = false;
	body.object_index = object_index;
	body.havok_component_index = hc_index;
	body.linear_velocity = obj->object.translational_velocity;
	body.angular_velocity = obj->object.angular_velocity;
	body.pre_sim_linear_velocity = body.linear_velocity;
	body.pre_sim_angular_velocity = body.angular_velocity;

	object_get_world_matrix(object_index, &body.transform);
	body.pre_sim_position = body.transform.position;

	e_object_type otype = (e_object_type)object_get_type(object_index);
	body.is_character = (otype == _object_type_biped || otype == _object_type_creature);
	body.is_vehicle = (otype == _object_type_vehicle);
	body.is_fixed = (otype == _object_type_scenery ||
		otype == _object_type_control || otype == _object_type_light_fixture ||
		otype == _object_type_sound_scenery);
	body.is_keyframed = body.is_fixed || (otype == _object_type_machine);
	body.ignores_gravity = body.is_keyframed;
	long chosen_rb_idx = NONE;
	short chosen_node_idx = NONE;
	bool has_phantoms = false;
	body.mass = 100.0f;
	body.radius = 0.25f;
	body.local_bottom_z = 0.0f;
	body.has_local_aabb = false;
	body.local_aabb_center.i = body.local_aabb_center.j = body.local_aabb_center.k = 0.0f;
	body.local_aabb_half_extents.i = body.local_aabb_half_extents.j = body.local_aabb_half_extents.k = 0.0f;
	body.height_standing = 0.70f;
	body.height_crouching = 0.50f;
	body.linear_damping = 0.05f;
	body.angular_damping = 0.10f;
	body.center_of_mass.i = body.center_of_mass.j = body.center_of_mass.k = 0.0f;
	body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;

	object_definition const *odef = (object_definition const *)tag_get(OBJECT_DEFINITION_TAG, obj->definition_index);
	if (odef)
	{
		if (is_finite_f(odef->object.bounding_radius) && odef->object.bounding_radius > 0.05f)
		{
			body.radius = std::min<float>(4.0f, std::max<float>(0.15f, odef->object.bounding_radius * 0.5f));
		}
		if (otype == _object_type_biped)
		{
			biped_definition const *bdef = (biped_definition const *)odef;
			if (is_finite_f(bdef->biped.physics.collision_radius) && bdef->biped.physics.collision_radius > 0.05f)
				body.radius = bdef->biped.physics.collision_radius;
			else
				body.radius = 0.25f;
			if (is_finite_f(bdef->biped.physics.collision_height_standing) && bdef->biped.physics.collision_height_standing > 0.1f)
				body.height_standing = bdef->biped.physics.collision_height_standing;
			if (is_finite_f(bdef->biped.physics.collision_height_crouching) && bdef->biped.physics.collision_height_crouching > 0.1f)
				body.height_crouching = bdef->biped.physics.collision_height_crouching;
			if (is_finite_f(bdef->biped.physics.collision_mass) && bdef->biped.physics.collision_mass > 0.1f)
				body.mass = bdef->biped.physics.collision_mass;
			body.ignores_gravity = bdef->biped.physics.flags.test(s_character_physics_definition::_flying_bit) ||
				bdef->biped.physics.flags.test(s_character_physics_definition::_not_physical_bit);
		}
		else if (odef->object.model.index != NONE)
		{
			/* Read real mass, COM, damping, and inertia tensor from physics_model_definition */
			s_model_definition const *mdef = model_definition_get(odef->object.model.index);
			if (mdef && mdef->physics_model.index != NONE)
			{
				s_physics_model_definition const *pdef = physics_model_definition_get(mdef->physics_model.index);
				if (pdef)
				{
					if (pdef->phantoms.count > 0 || pdef->phantom_types.count > 0)
					{
						has_phantoms = true;
					}
					if (is_finite_f(pdef->mass) && pdef->mass > 0.05f) body.mass = pdef->mass;
					if (pdef->rigid_bodies.count > 0 && pdef->rigid_bodies.address)
					{
						/* Node-bound rigid bodies (e.g. Warthog hull at node 0, z=+0.420) store COM and shapes
						 * in render_model_node space; transform them into object space to match body.transform. */
						render_model_definition const *rmdef = (mdef->render_model.index != NONE)
							? render_model_definition_get(mdef->render_model.index) : NULL;
						auto get_rb_node_offset = [&](s_physics_model_rigid_body const *rb, float &ox, float &oy, float &oz) {
							ox = oy = oz = 0.0f;
							if (!rb || rb->node_index < 0) return;
							if (rmdef && rb->node_index < rmdef->nodes.count && rmdef->nodes.address)
							{
								render_model_node const *nd = TAG_BLOCK_GET_ELEMENT(&rmdef->nodes, rb->node_index, render_model_node const);
								if (nd)
								{
									real_matrix4x3 node_to_obj = {};
									matrix4x3_inverse(&nd->default_inverse_matrix, &node_to_obj);
									if (is_finite_p3(node_to_obj.position))
									{
										ox = node_to_obj.position.x;
										oy = node_to_obj.position.y;
										oz = node_to_obj.position.z;
										return;
									}
								}
							}
							if (is_finite_p3(rb->bounding_sphere_model_position))
							{
								ox = rb->bounding_sphere_model_position.x;
								oy = rb->bounding_sphere_model_position.y;
								oz = rb->bounding_sphere_model_position.z;
							}
						};

						/* Filter rigid bodies by active model region/permutation (matching havok_utilities.cpp:195-225)
						 * so intact and destroyed permutations are never summed together. */
						bool rb_active[k_maximum_rigid_bodies_per_physics_model];
						long rb_cap = std::min<long>(pdef->rigid_bodies.count, k_maximum_rigid_bodies_per_physics_model);
						long matched_rb_count = 0;
						for (long rbi = 0; rbi < rb_cap; rbi++)
						{
							s_physics_model_rigid_body const *rb = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, rbi, s_physics_model_rigid_body);
							rb_active[rbi] = native_phmo_rb_matches_active_permutation(object_index, mdef, rb);
							if (rb_active[rbi]) matched_rb_count++;
						}
						if (matched_rb_count == 0)
						{
							for (long rbi = 0; rbi < rb_cap; rbi++) rb_active[rbi] = true;
						}

						/* Select the primary/root chassis rigid body (prefer node_index == 0, else largest dynamic mass).
						 * On multi-body vehicles like the Warthog, rigid_bodies[0] can be a tiny child node while
						 * rigid_bodies[1] holds the 3794 kg chassis. */
						long root_idx = NONE;
						float best_mass = -1.0f;
						long fallback_idx = 0;
						float max_fallback_mass = -1.0f;
						float dyn_mass_sum = 0.0f;
						long dyn_count = 0;
						long fixed_count = 0;
						long keyframed_count = 0;
						long early_mover_idx = NONE;
						long first_keyframed_idx = NONE;
						float com_wx = 0.0f, com_wy = 0.0f, com_wz = 0.0f;
						float max_rad = 0.0f;
						for (long rbi = 0; rbi < pdef->rigid_bodies.count; rbi++)
						{
							if (rbi < k_maximum_rigid_bodies_per_physics_model && !rb_active[rbi]) continue;
							s_physics_model_rigid_body const *rb = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, rbi, s_physics_model_rigid_body);
							if (!rb) continue;
							if (early_mover_idx == NONE && TEST_BIT(rb->flags, _rigid_body_flags_best_early_mover_choice_bit))
								early_mover_idx = rbi;
							if (rb->motion_type == _rigid_body_motion_type_fixed)
							{
								fixed_count++;
							}
							if (rb->motion_type == _rigid_body_motion_type_keyframed)
							{
								keyframed_count++;
								if (first_keyframed_idx == NONE) first_keyframed_idx = rbi;
							}
							float rm = (is_finite_f(rb->mass) && rb->mass > 0.0f) ? rb->mass : 0.0f;
							if (rm > max_fallback_mass) { max_fallback_mass = rm; fallback_idx = rbi; }
							if (is_finite_f(rb->bounding_sphere_radius) && rb->bounding_sphere_radius > max_rad)
								max_rad = rb->bounding_sphere_radius;
							if (rb->motion_type != _rigid_body_motion_type_fixed && rm > 0.0f)
							{
								dyn_mass_sum += rm;
								dyn_count++;
								/* center_of_mass already includes center_of_mass_offset (physics_model_definitions.cpp:1444). */
								float nox = 0.0f, noy = 0.0f, noz = 0.0f;
								get_rb_node_offset(rb, nox, noy, noz);
								float rcx = rb->center_of_mass(0) + nox;
								float rcy = rb->center_of_mass(1) + noy;
								float rcz = rb->center_of_mass(2) + noz;
								if (is_finite_f(rcx) && is_finite_f(rcy) && is_finite_f(rcz))
								{
									com_wx += rcx * rm;
									com_wy += rcy * rm;
									com_wz += rcz * rm;
								}
								if (rb->node_index == 0 && rm > best_mass)
								{
									best_mass = rm;
									root_idx = rbi;
								}
							}
						}
						if (early_mover_idx != NONE)
						{
							root_idx = early_mover_idx;
						}
						if (root_idx == NONE)
						{
							float best_dyn = -1.0f;
							for (long rbi = 0; rbi < pdef->rigid_bodies.count; rbi++)
							{
								if (rbi < k_maximum_rigid_bodies_per_physics_model && !rb_active[rbi]) continue;
								s_physics_model_rigid_body const *rb = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, rbi, s_physics_model_rigid_body);
								if (!rb || rb->motion_type == _rigid_body_motion_type_fixed) continue;
								float rm = (is_finite_f(rb->mass) && rb->mass > 0.0f) ? rb->mass : 0.0f;
								if (rm > best_dyn) { best_dyn = rm; root_idx = rbi; }
							}
						}
						if (root_idx == NONE && first_keyframed_idx != NONE) root_idx = first_keyframed_idx;
						if (root_idx == NONE) root_idx = fallback_idx;
						chosen_rb_idx = root_idx;

						s_physics_model_rigid_body const *rb_root = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, root_idx, s_physics_model_rigid_body);
						bool has_constraints = (pdef->node_constraint_edges.count > 0 ||
							pdef->hinge_constraints.count > 0 ||
							pdef->limited_hinge_constraints.count > 0 ||
							pdef->ragdoll_constraints.count > 0 ||
							pdef->ball_and_socket_constraints.count > 0 ||
							pdef->stiff_spring_constraints.count > 0);
						if (rb_root)
						{
							chosen_node_idx = rb_root->node_index;
							if ((rb_root->motion_type == _rigid_body_motion_type_fixed && dyn_count == 0 && keyframed_count == 0) ||
								(otype != _object_type_biped && otype != _object_type_vehicle && fixed_count > 0 && has_constraints))
							{
								body.is_fixed = true;
								body.is_keyframed = true;
								body.ignores_gravity = true;
							}
							else if (rb_root->motion_type == _rigid_body_motion_type_keyframed && (dyn_count <= 1 || otype == _object_type_machine || early_mover_idx != NONE))
							{
								body.is_fixed = false;
								body.is_keyframed = true;
								body.ignores_gravity = true;
							}
							if (dyn_mass_sum > 0.05f)
								body.mass = dyn_mass_sum;
							else if (is_finite_f(rb_root->mass) && rb_root->mass > 0.05f)
								body.mass = rb_root->mass;
							if (max_rad > 0.05f)
								body.radius = std::min<float>(6.0f, max_rad);
							if (is_finite_f(rb_root->linear_damping) && rb_root->linear_damping >= 0.0f)
								body.linear_damping = std::min<float>(10.0f, rb_root->linear_damping);
							if (is_finite_f(rb_root->angular_damping) && rb_root->angular_damping >= 0.0f)
								body.angular_damping = std::min<float>(10.0f, rb_root->angular_damping);
							if (dyn_mass_sum > 0.05f && dyn_count > 1)
							{
								body.center_of_mass.i = com_wx / dyn_mass_sum;
								body.center_of_mass.j = com_wy / dyn_mass_sum;
								body.center_of_mass.k = com_wz / dyn_mass_sum;
							}
							else
							{
								float nox = 0.0f, noy = 0.0f, noz = 0.0f;
								get_rb_node_offset(rb_root, nox, noy, noz);
								float cx = rb_root->center_of_mass(0) + nox;
								float cy = rb_root->center_of_mass(1) + noy;
								float cz = rb_root->center_of_mass(2) + noz;
								if (is_finite_f(cx) && is_finite_f(cy) && is_finite_f(cz))
								{
									body.center_of_mass.i = cx;
									body.center_of_mass.j = cy;
									body.center_of_mass.k = cz;
								}
							}
							/* Compute exact local AABB & bottom Z across boxes, spheres, pills, multi_spheres, and polyhedra. */
							float root_ox = 0.0f, root_oy = 0.0f, root_oz = 0.0f;
							get_rb_node_offset(rb_root, root_ox, root_oy, root_oz);
							bool found_shape_z = false;
							float min_shape_z = 1e6f;
							float aabb_min[3] = { 1e6f, 1e6f, 1e6f };
							float aabb_max[3] = { -1e6f, -1e6f, -1e6f };
							auto expand_local_aabb = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
								x0 += root_ox; y0 += root_oy; z0 += root_oz;
								x1 += root_ox; y1 += root_oy; z1 += root_oz;
								if (!is_finite_f(x0) || !is_finite_f(y0) || !is_finite_f(z0) ||
									!is_finite_f(x1) || !is_finite_f(y1) || !is_finite_f(z1)) return;
								if (x0 < aabb_min[0]) aabb_min[0] = x0;
								if (y0 < aabb_min[1]) aabb_min[1] = y0;
								if (z0 < aabb_min[2]) aabb_min[2] = z0;
								if (x1 > aabb_max[0]) aabb_max[0] = x1;
								if (y1 > aabb_max[1]) aabb_max[1] = y1;
								if (z1 > aabb_max[2]) aabb_max[2] = z1;
								if (z0 < min_shape_z) min_shape_z = z0;
								found_shape_z = true;
							};
							if (pdef->boxes.count > 0 && pdef->boxes.address)
							{
								for (long bi = 0; bi < pdef->boxes.count; bi++)
								{
									s_physics_model_box const *bx = TAG_BLOCK_GET_ELEMENT(&pdef->boxes, bi, s_physics_model_box);
									if (!bx) continue;
									float hx = fabsf(bx->box_shape.m_halfExtents(0));
									float hy = fabsf(bx->box_shape.m_halfExtents(1));
									float hz = fabsf(bx->box_shape.m_halfExtents(2));
									hkTransform const &tf = bx->transform_shape.getTransform();
									float tx = tf.getTranslation()(0);
									float ty = tf.getTranslation()(1);
									float tz = tf.getTranslation()(2);
									float px = fabsf(tf.getRotation().m_col0(0)) * hx + fabsf(tf.getRotation().m_col1(0)) * hy + fabsf(tf.getRotation().m_col2(0)) * hz;
									float py = fabsf(tf.getRotation().m_col0(1)) * hx + fabsf(tf.getRotation().m_col1(1)) * hy + fabsf(tf.getRotation().m_col2(1)) * hz;
									float pz = fabsf(tf.getRotation().m_col0(2)) * hx + fabsf(tf.getRotation().m_col1(2)) * hy + fabsf(tf.getRotation().m_col2(2)) * hz;
									expand_local_aabb(tx - px, ty - py, tz - pz, tx + px, ty + py, tz + pz);
								}
							}
							if (pdef->spheres.count > 0 && pdef->spheres.address)
							{
								for (long si = 0; si < pdef->spheres.count; si++)
								{
									s_physics_model_sphere const *sp = TAG_BLOCK_GET_ELEMENT(&pdef->spheres, si, s_physics_model_sphere);
									if (!sp) continue;
									float sr = fabsf(sp->sphere_shape.getRadius());
									float tx = sp->transform_shape.getTransform().getTranslation()(0);
									float ty = sp->transform_shape.getTransform().getTranslation()(1);
									float tz = sp->transform_shape.getTransform().getTranslation()(2);
									expand_local_aabb(tx - sr, ty - sr, tz - sr, tx + sr, ty + sr, tz + sr);
								}
							}
							if (pdef->multi_spheres.count > 0 && pdef->multi_spheres.address)
							{
								for (long mi = 0; mi < pdef->multi_spheres.count; mi++)
								{
									s_physics_model_multi_sphere const *ms = TAG_BLOCK_GET_ELEMENT(&pdef->multi_spheres, mi, s_physics_model_multi_sphere);
									if (!ms) continue;
									int nsp = ms->multi_sphere_shape.m_numSpheres;
									if (nsp < 0) nsp = 0;
									if (nsp > 8) nsp = 8;
									for (int ki = 0; ki < nsp; ki++)
									{
										hkVector4 const &s = ms->multi_sphere_shape.m_spheres[ki];
										float sr = fabsf(s(3));
										expand_local_aabb(s(0) - sr, s(1) - sr, s(2) - sr, s(0) + sr, s(1) + sr, s(2) + sr);
									}
								}
							}
							if (pdef->pills.count > 0 && pdef->pills.address)
							{
								for (long pi = 0; pi < pdef->pills.count; pi++)
								{
									s_physics_model_pill const *pl = TAG_BLOCK_GET_ELEMENT(&pdef->pills, pi, s_physics_model_pill);
									if (!pl) continue;
									float pr = fabsf(pl->pill_shape.getRadius());
									hkVector4 const &va = pl->pill_shape.getVertex(0);
									hkVector4 const &vb = pl->pill_shape.getVertex(1);
									expand_local_aabb(
										std::min<float>(va(0), vb(0)) - pr, std::min<float>(va(1), vb(1)) - pr, std::min<float>(va(2), vb(2)) - pr,
										std::max<float>(va(0), vb(0)) + pr, std::max<float>(va(1), vb(1)) + pr, std::max<float>(va(2), vb(2)) + pr);
								}
							}
							if (pdef->polyhedra.count > 0 && pdef->polyhedra.address)
							{
								for (long pyi = 0; pyi < pdef->polyhedra.count; pyi++)
								{
									s_physics_model_polyhedron const *py = TAG_BLOCK_GET_ELEMENT(&pdef->polyhedra, pyi, s_physics_model_polyhedron);
									if (!py) continue;
									float hx = fabsf(py->polyhedron_shape.m_aabbHalfExtents(0));
									float hy = fabsf(py->polyhedron_shape.m_aabbHalfExtents(1));
									float hz = fabsf(py->polyhedron_shape.m_aabbHalfExtents(2));
									float cx = py->polyhedron_shape.m_aabbCenter(0);
									float cy = py->polyhedron_shape.m_aabbCenter(1);
									float cz = py->polyhedron_shape.m_aabbCenter(2);
									if (hx > 1e-4f || hy > 1e-4f || hz > 1e-4f)
									{
										expand_local_aabb(cx - hx, cy - hy, cz - hz, cx + hx, cy + hy, cz + hz);
									}
								}
							}
							if (found_shape_z)
							{
								body.local_bottom_z = (min_shape_z < 0.0f) ? min_shape_z : 0.0f;
								body.has_local_aabb = true;
								body.local_aabb_center.i = 0.5f * (aabb_min[0] + aabb_max[0]);
								body.local_aabb_center.j = 0.5f * (aabb_min[1] + aabb_max[1]);
								body.local_aabb_center.k = 0.5f * (aabb_min[2] + aabb_max[2]);
								body.local_aabb_half_extents.i = 0.5f * (aabb_max[0] - aabb_min[0]);
								body.local_aabb_half_extents.j = 0.5f * (aabb_max[1] - aabb_min[1]);
								body.local_aabb_half_extents.k = 0.5f * (aabb_max[2] - aabb_min[2]);
							}
							else if (body.center_of_mass.k >= 0.05f || (is_finite_f(rb_root->bounding_sphere_model_position.z) && rb_root->bounding_sphere_model_position.z >= 0.05f))
							{
								body.local_bottom_z = 0.0f;
							}
							else
							{
								body.local_bottom_z = -std::min<float>(body.radius * 0.5f, 0.25f);
							}
							/* Combine local diagonal inertia across dynamic rigid bodies using the parallel-axis theorem. */
							float sum_ix = 0.0f, sum_iy = 0.0f, sum_iz = 0.0f;
							bool found_inertia = false;
							for (long rbi = 0; rbi < pdef->rigid_bodies.count; rbi++)
							{
								if (rbi < k_maximum_rigid_bodies_per_physics_model && !rb_active[rbi]) continue;
								s_physics_model_rigid_body const *rb = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, rbi, s_physics_model_rigid_body);
								if (!rb) continue;
								if (dyn_count > 0 && rb->motion_type == _rigid_body_motion_type_fixed) continue;
								/* physics_model_definitions.cpp:1451 already bakes inertia_tensor_scale into
								 * rb->inertia_tensor; havok_component.cpp:3821,3884 uses it directly. */
								float rix = rb->inertia_tensor.m_col0(0);
								float riy = rb->inertia_tensor.m_col1(1);
								float riz = rb->inertia_tensor.m_col2(2);
								if (is_finite_f(rix) && is_finite_f(riy) && is_finite_f(riz) && rix > 0.01f && riy > 0.01f && riz > 0.01f)
								{
									sum_ix += rix;
									sum_iy += riy;
									sum_iz += riz;
									if (dyn_count > 1 && is_finite_f(rb->mass) && rb->mass > 0.0f)
									{
										float nox = 0.0f, noy = 0.0f, noz = 0.0f;
										get_rb_node_offset(rb, nox, noy, noz);
										float dx = (rb->center_of_mass(0) + nox) - body.center_of_mass.i;
										float dy = (rb->center_of_mass(1) + noy) - body.center_of_mass.j;
										float dz = (rb->center_of_mass(2) + noz) - body.center_of_mass.k;
										if (is_finite_f(dx) && is_finite_f(dy) && is_finite_f(dz))
										{
											sum_ix += rb->mass * (dy * dy + dz * dz);
											sum_iy += rb->mass * (dx * dx + dz * dz);
											sum_iz += rb->mass * (dx * dx + dy * dy);
										}
									}
									found_inertia = true;
								}
							}
							if (found_inertia && sum_ix > 0.05f && sum_iy > 0.05f && sum_iz > 0.05f)
							{
								body.local_inertia.forward.i = sum_ix; body.local_inertia.forward.j = 0.0f;   body.local_inertia.forward.k = 0.0f;
								body.local_inertia.left.i = 0.0f;      body.local_inertia.left.j = sum_iy;   body.local_inertia.left.k = 0.0f;
								body.local_inertia.up.i = 0.0f;        body.local_inertia.up.j = 0.0f;       body.local_inertia.up.k = sum_iz;
								goto inertia_done;
							}
						}
					}
				}
			}
		}
	}
	{
		/* Solid-sphere fallback inertia I = (2/5) * m * r^2 * Identity */
		float sph_i = std::max<float>(0.05f, 0.4f * body.mass * body.radius * body.radius);
		body.local_inertia.forward.i = sph_i; body.local_inertia.forward.j = 0.0f;  body.local_inertia.forward.k = 0.0f;
		body.local_inertia.left.i = 0.0f;     body.local_inertia.left.j = sph_i;  body.local_inertia.left.k = 0.0f;
		body.local_inertia.up.i = 0.0f;       body.local_inertia.up.j = 0.0f;     body.local_inertia.up.k = sph_i;
	}
inertia_done:
	{
		float d0 = std::max<float>(0.05f, body.local_inertia.forward.i);
		float d1 = std::max<float>(0.05f, body.local_inertia.left.j);
		float d2 = std::max<float>(0.05f, body.local_inertia.up.k);
		body.local_inertia.forward.i = d0;
		body.local_inertia.left.j = d1;
		body.local_inertia.up.k = d2;
		body.local_inv_inertia.forward.i = 1.0f / d0; body.local_inv_inertia.forward.j = 0.0f;      body.local_inv_inertia.forward.k = 0.0f;
		body.local_inv_inertia.left.i = 0.0f;         body.local_inv_inertia.left.j = 1.0f / d1;  body.local_inv_inertia.left.k = 0.0f;
		body.local_inv_inertia.up.i = 0.0f;           body.local_inv_inertia.up.j = 0.0f;         body.local_inv_inertia.up.k = 1.0f / d2;
	}

	/* Respect authored resting state (Xbox havok_component.cpp:1490) so placed crates stay flush until disturbed. */
	if (!body.is_character && !body.is_vehicle && !body.is_fixed &&
		obj->object.physics_flags.test(_object_at_rest_bit))
	{
		float lv2 = body.linear_velocity.i * body.linear_velocity.i + body.linear_velocity.j * body.linear_velocity.j + body.linear_velocity.k * body.linear_velocity.k;
		float av2 = body.angular_velocity.i * body.angular_velocity.i + body.angular_velocity.j * body.angular_velocity.j + body.angular_velocity.k * body.angular_velocity.k;
		if (lv2 < 1e-4f && av2 < 1e-4f)
		{
			body.active = false;
		}
	}

	bool char_is_dead = false;
	bool char_is_sentinel = false;
	if (otype == _object_type_biped)
	{
		biped_datum const *bip_init = (biped_datum const *)obj;
		char_is_dead = (bip_init->biped.physics.get_mode() == c_character_physics_component::_mode_dead);
		char_is_sentinel = bip_init->biped.physics.is_sentinel_mode();
	}
	if (body.is_character)
	{
		body.angular_velocity.i = 0.0f;
		body.angular_velocity.j = 0.0f;
		body.angular_velocity.k = 0.0f;
		body.pre_sim_angular_velocity = body.angular_velocity;
		memset(&body.local_inv_inertia, 0, sizeof(body.local_inv_inertia));
		/* Ground probe on character creation/rebuild so characters restored or spawned
		 * slightly embedded in a ramp or floor start grounded instead of falling through. */
		if (!char_is_dead && !char_is_sentinel &&
			global_structure_bsp_get() != NULL &&
			body.linear_velocity.k <= 0.5f &&
			is_finite_p3(body.transform.position))
		{
			real_point3d pstart = { body.transform.position.x, body.transform.position.y, body.transform.position.z + 0.30f };
			real_vector3d pvec = { 0.0f, 0.0f, -0.45f };
			collision_result gcol = {};
			if (collision_test_vector(k_native_character_collision_flags, &pstart, &pvec, object_index, NONE, &gcol) &&
				is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) && gcol.plane.n.k > 0.55f &&
				gcol.point.z >= body.transform.position.z - 0.12f &&
				gcol.point.z <= body.transform.position.z + 0.18f)
			{
				body.on_ground = true;
				body.ground_normal = gcol.plane.n;
				if (gcol.point.z > body.transform.position.z)
				{
					body.transform.position.z = gcol.point.z;
					body.pre_sim_position.z = gcol.point.z;
				}
			}
		}
	}

	SET_BIT(hc->m_flags, c_havok_component::_has_dynamic_rigid_bodies_bit, !body.is_fixed && !body.is_keyframed);
	SET_BIT(hc->m_flags, c_havok_component::_is_keyframed_bit, body.is_keyframed);
	SET_BIT(hc->m_flags, c_havok_component::_has_phantom_shape_in_at_least_one_rigid_body_bit, has_phantoms);
	if (has_phantoms)
	{
		obj->object.physics_flags.set(_object_has_havok_shape_phantoms_bit, true);
	}
	SET_BIT(hc->m_flags, c_havok_component::_ignores_gravity_bit, body.is_character ? !char_is_dead : body.ignores_gravity);
	SET_BIT(hc->m_flags, c_havok_component::_has_infinite_inertia_tensor_bit, body.is_character);
	SET_BIT(hc->m_flags, c_havok_component::_records_contact_points_bit, true);
	SET_BIT(hc->m_flags, c_havok_component::_is_one_body_object_space_component_bit, body.is_character);
	SET_BIT(hc->m_flags, c_havok_component::_is_sentinel_bit, char_is_sentinel);

	body.rigid_body_slot.m_rigid_body = reinterpret_cast<hkRigidBody *>(&body);
	body.rigid_body_slot.m_pre_simulation_position = body.pre_sim_position;
	body.rigid_body_slot.m_pre_simulation_linear_velocity = body.pre_sim_linear_velocity;
	body.rigid_body_slot.m_pre_simulation_angular_velocity = body.pre_sim_angular_velocity;
	body.rigid_body_slot.m_conveyor_belt_state = c_havok_component::_conveyor_belt_state_none;
	body.rigid_body_slot.m_flags = FLAG(c_havok_component::c_rigid_body::_plays_impact_effects_bit);
	body.rigid_body_slot.m_rigid_body_indexes.m_data = body.rigid_body_slot.m_rigid_body_indexes.getInternalStorage();
	body.rigid_body_slot.m_rigid_body_indexes.m_capacityAndDeallocateFlag = 4 | (int)0x80000000u;
	if (chosen_rb_idx != NONE && chosen_rb_idx >= 0 && chosen_rb_idx < 127)
	{
		body.rigid_body_slot.m_rigid_body_indexes.m_data[0] = (char)chosen_rb_idx;
		body.rigid_body_slot.m_rigid_body_indexes.m_size = 1;
	}
	else
	{
		body.rigid_body_slot.m_rigid_body_indexes.m_size = 0;
	}
	if (chosen_node_idx != NONE)
	{
		hc->m_object_postion_controlling_node_index = chosen_node_idx;
	}

	hc->m_havok_rigid_bodies.m_data = &body.rigid_body_slot;
	hc->m_havok_rigid_bodies.m_size = 1;
	hc->m_havok_rigid_bodies.m_capacityAndDeallocateFlag = 1 | (int)0x80000000u;

	hc->m_havok_contact_points.m_data = body.contact_slots;
	hc->m_havok_contact_points.m_size = 0;
	hc->m_havok_contact_points.m_capacityAndDeallocateFlag = 4 | (int)0x80000000u;

	/* Track B2: build multi-body articulated ragdoll rig when relaxing a dead biped */
	if (otype == _object_type_biped)
	{
		biped_datum const *bip_rag = (biped_datum const *)obj;
		if (bip_rag->biped.relaxation_state == _biped_relaxation_state_in_progress && odef && odef->object.model.index != NONE)
		{
			s_model_definition const *mdef = model_definition_get(odef->object.model.index);
			s_physics_model_definition *pdef = (mdef && mdef->physics_model.index != NONE) ? physics_model_definition_get(mdef->physics_model.index) : NULL;
			long node_count = 0;
			real_matrix4x3 *nodes = object_get_node_matrices(object_index, &node_count);
			if (pdef && pdef->rigid_bodies.count > 0 && pdef->rigid_bodies.address && nodes && node_count > 0)
			{
				long free_rig = NONE;
				for (long ri = 0; ri < k_max_native_ragdolls; ri++)
				{
					if (!g_native_ragdolls[ri].in_use) { free_rig = ri; break; }
				}
				if (free_rig != NONE)
				{
					s_native_ragdoll_rig &rig = g_native_ragdolls[free_rig];
					rig.in_use = true;
					rig.body_slot_index = abs_idx;
					rig.object_index = object_index;
					rig.body_count = 0;
					rig.constraint_count = 0;
					rig.root_rb_index = 0;
					rig.sleep_ticks = 0;
					rig.age_ticks = 0;
					rig.node_count = std::min<long>(node_count, MAXIMUM_NODES_PER_MODEL);
					memset(rig.node_to_rb, 0xFF, sizeof(rig.node_to_rb));
					memset(rig.node_parent, 0xFF, sizeof(rig.node_parent));
					for (long n = 0; n < pdef->nodes.count && n < MAXIMUM_NODES_PER_MODEL; n++)
					{
						s_physics_model_node const *pn = TAG_BLOCK_GET_ELEMENT(&pdef->nodes, n, s_physics_model_node);
						if (pn) rig.node_parent[n] = pn->parent_node_index;
					}

					for (long rbi = 0; rbi < pdef->rigid_bodies.count && rig.body_count < k_max_ragdoll_bodies; rbi++)
					{
						s_physics_model_rigid_body const *prb = TAG_BLOCK_GET_ELEMENT(&pdef->rigid_bodies, rbi, s_physics_model_rigid_body);
						if (!prb || prb->motion_type == _rigid_body_motion_type_fixed) continue;
						short nidx = prb->node_index;
						if (nidx < 0 || nidx >= rig.node_count) continue;
						if (rig.node_to_rb[nidx] != (char)NONE) continue;

						long idx = rig.body_count++;
						s_native_ragdoll_body &nb = rig.bodies[idx];
						nb.rig_index = free_rig;
						nb.rb_index = idx;
						nb.hc_index = hc_index;
						nb.node_index = nidx;
						nb.pm_rb_index = (short)rbi;
						nb.transform = is_finite_p3(nodes[nidx].position) ? nodes[nidx] : body.transform;
						nb.prev_pos = nb.transform.position;
						nb.linear_velocity = obj->object.translational_velocity;
						clamp_vector_len(nb.linear_velocity, 12.0f);
						nb.angular_velocity.i = nb.angular_velocity.j = nb.angular_velocity.k = 0.0f;
						float cx = prb->center_of_mass(0) + prb->center_of_mass_offset.i;
						float cy = prb->center_of_mass(1) + prb->center_of_mass_offset.j;
						float cz = prb->center_of_mass(2) + prb->center_of_mass_offset.k;
						nb.local_com = (is_finite_f(cx) && is_finite_f(cy) && is_finite_f(cz)) ? real_vector3d{ cx, cy, cz } : real_vector3d{ 0.0f, 0.0f, 0.0f };
						nb.mass = (is_finite_f(prb->mass) && prb->mass > 0.25f) ? prb->mass : 10.0f;
						nb.inv_mass = 1.0f / nb.mass;
						nb.radius = (is_finite_f(prb->bounding_sphere_radius) && prb->bounding_sphere_radius > 0.04f)
							? std::min<float>(nidx == 0 ? 0.22f : 0.14f, prb->bounding_sphere_radius * 0.48f) : 0.10f;
						nb.linear_damping = (is_finite_f(prb->linear_damping) && prb->linear_damping >= 0.0f) ? std::min<float>(6.0f, prb->linear_damping) : 1.5f;
						nb.angular_damping = (is_finite_f(prb->angular_damping) && prb->angular_damping >= 0.0f) ? std::min<float>(8.0f, prb->angular_damping) : 2.5f;
						if (nidx == 0) rig.root_rb_index = idx;
						rig.node_to_rb[nidx] = (char)idx;

						char pm_idx_c = (char)rbi;
						c_havok_component::c_rigid_body *slot = &rig.rb_slots()[idx];
						new (slot) c_havok_component::c_rigid_body(reinterpret_cast<hkRigidBody *>(&nb), &pm_idx_c, 1, true);
						slot->m_pre_simulation_position = nb.transform.position;
						slot->m_pre_simulation_linear_velocity = nb.linear_velocity;
					}

					if (rig.body_count > 0)
					{
						/* Propagate owning rigid body down to unsimulated child nodes */
						for (long n = 0; n < rig.node_count; n++)
						{
							if (rig.node_to_rb[n] != (char)NONE) continue;
							short p = rig.node_parent[n];
							long guard = 0;
							while (p >= 0 && p < rig.node_count && guard++ < 32)
							{
								if (rig.node_to_rb[p] != (char)NONE)
								{
									rig.node_to_rb[n] = rig.node_to_rb[p];
									break;
								}
								p = rig.node_parent[p];
							}
							if (rig.node_to_rb[n] == (char)NONE)
								rig.node_to_rb[n] = (char)rig.root_rb_index;
						}

						bool connected[k_max_ragdoll_bodies] = {};
						connected[rig.root_rb_index] = true;
						auto add_constraint_pair = [&](long ra, long rb, real_point3d const &pa, real_point3d const &pb, e_physics_model_constraint_type ct, short ci) {
							if (rig.constraint_count >= k_max_ragdoll_constraints) return;
							if (ra < 0 || ra >= rig.body_count || rb < 0 || rb >= rig.body_count || ra == rb) return;
							long idx = rig.constraint_count++;
							s_native_ragdoll_constraint &nc = rig.constraints[idx];
							nc.rig_index = free_rig;
							nc.rb_a = ra;
							nc.rb_b = rb;
							nc.pivot_in_a = (is_finite_p3(pa)) ? pa : real_point3d{ 0, 0, 0 };
							nc.pivot_in_b = (is_finite_p3(pb)) ? pb : real_point3d{ 0, 0, 0 };
							nc.min_dist = 0.0f;
							nc.max_dist = 0.02f;
							nc.cone_cos = -1.0f;
							nc.limit_scale = 1.0f;
							nc.ctype = ct;
							nc.ctype_index = ci;
							/* port: populate real per-joint angular limits from phmo ragdoll / limited-hinge blocks */
							if (mdef && mdef->physics_model.index != NONE)
							{
								s_physics_model_definition const *pmdef = physics_model_definition_get(mdef->physics_model.index);
								if (pmdef)
								{
									if (ct == _physics_model_constraint_type_ragdoll && ci >= 0 && ci < pmdef->ragdoll_constraints.count)
									{
										s_physics_model_ragdoll_constraint const *rc = TAG_BLOCK_GET_ELEMENT(&pmdef->ragdoll_constraints, ci, s_physics_model_ragdoll_constraint);
										float max_a = rc ? fabsf(rc->max_cone) : 1.5f;
										if (rc && fabsf(rc->min_cone) > max_a) max_a = fabsf(rc->min_cone);
										if (is_finite_f(max_a) && max_a > 0.01f && max_a < 3.10f)
											nc.cone_cos = cosf(max_a);
									}
									else if (ct == _physics_model_constraint_type_limited_hinge && ci >= 0 && ci < pmdef->limited_hinge_constraints.count)
									{
										s_physics_model_limited_hinge_constraint const *hc_def = TAG_BLOCK_GET_ELEMENT(&pmdef->limited_hinge_constraints, ci, s_physics_model_limited_hinge_constraint);
										float span = hc_def ? fabsf(hc_def->limit_max_angle - hc_def->limit_min_angle) : 2.0f;
										if (span > 3.10f) span = 3.10f;
										if (is_finite_f(span) && span > 0.01f)
											nc.cone_cos = cosf(span * 0.5f);
									}
								}
							}
							c_havok_component::c_constraint *cslot = &rig.constraint_slots()[idx];
							new (cslot) c_havok_component::c_constraint(reinterpret_cast<hkConstraint *>(&nc), ct, ci);
						};

						c_physics_model_constraint_bodies_iterator cit(mdef->physics_model.index);
						while (s_physics_model_constraint_bodies *cb = cit.get())
						{
							if (cb->node_index_a >= 0 && cb->node_index_a < rig.node_count &&
								cb->node_index_b >= 0 && cb->node_index_b < rig.node_count)
							{
								long ra = rig.node_to_rb[cb->node_index_a];
								long rb = rig.node_to_rb[cb->node_index_b];
								if (ra != rb && ra >= 0 && rb >= 0)
								{
									add_constraint_pair(ra, rb, cb->transform_a.position, cb->transform_b.position,
										cit.get_constraint_type(), (short)cit.get_constraint_type_index());
								}
							}
							cit.next();
						}

						/* Ensure every ragdoll body is reachable from root_rb_index for biped_bring_ragdoll_inside_world_recursive() */
						for (long iter = 0; iter < rig.body_count; iter++)
						{
							bool changed = false;
							for (long ci = 0; ci < rig.constraint_count; ci++)
							{
								long ra = rig.constraints[ci].rb_a, rb = rig.constraints[ci].rb_b;
								if (connected[ra] && !connected[rb]) { connected[rb] = true; changed = true; }
								if (connected[rb] && !connected[ra]) { connected[ra] = true; changed = true; }
							}
							if (!changed) break;
						}
						for (long bi = 0; bi < rig.body_count; bi++)
						{
							if (!connected[bi])
							{
								real_point3d pa = { 0, 0, 0 }, pb = { 0, 0, 0 };
								real_vector3d d = {
									rig.bodies[bi].transform.position.x - rig.bodies[rig.root_rb_index].transform.position.x,
									rig.bodies[bi].transform.position.y - rig.bodies[rig.root_rb_index].transform.position.y,
									rig.bodies[bi].transform.position.z - rig.bodies[rig.root_rb_index].transform.position.z
								};
								float dl = sqrtf(d.i * d.i + d.j * d.j + d.k * d.k);
								if (dl < 1.5f)
								{
									add_constraint_pair(rig.root_rb_index, bi, pa, pb, _physics_model_constraint_type_ball_and_socket, (short)bi);
									rig.constraints[rig.constraint_count - 1].max_dist = std::max<float>(0.08f, dl);
								}
							}
						}

						body.ragdoll_index = free_rig;
						body.is_character = false;
						body.ignores_gravity = false;
						body.active = true;
						hc->m_havok_rigid_bodies.m_data = rig.rb_slots();
						hc->m_havok_rigid_bodies.m_size = rig.body_count;
						hc->m_havok_rigid_bodies.m_capacityAndDeallocateFlag = k_max_ragdoll_bodies | (int)0x80000000u;
						hc->m_constraints.m_data = rig.constraint_slots();
						hc->m_constraints.m_size = rig.constraint_count;
						hc->m_constraints.m_capacityAndDeallocateFlag = k_max_ragdoll_constraints | (int)0x80000000u;
						hc->m_object_postion_controlling_rigid_body_index = (char)rig.root_rb_index;
						hc->m_object_postion_controlling_node_index = rig.bodies[rig.root_rb_index].node_index;
						SET_BIT(hc->m_flags, c_havok_component::_is_physics_model_havok_component_bit, true);
						SET_BIT(hc->m_flags, c_havok_component::_is_one_body_object_space_component_bit, false);
						SET_BIT(hc->m_flags, c_havok_component::_ignores_gravity_bit, false);
					}
					else
					{
						rig.in_use = false;
					}
				}
			}
		}
	}

	obj->object.havok_component_index = hc_index;
	obj->object.physics_flags.set(_object_allocated_havok_component_bit, true);
}

static void safe_release_contact_impacts(c_havok_component *hc, s_native_havok_body *body)
{
	if (!hc) return;
	if (body && g_impact_data && g_impact_data->valid && hc->m_havok_contact_points.m_data == body->contact_slots)
	{
		long n = hc->m_havok_contact_points.m_size;
		if (n < 0) n = 0;
		if (n > 4) n = 4;
		for (long ci = 0; ci < n; ci++)
		{
			c_havok_contact_point *old_cp = reinterpret_cast<c_havok_contact_point *>(&body->contact_slots[ci]);
			long old_imp = old_cp->get_impact_datum_index();
			if (old_imp != NONE && datum_try_and_get(g_impact_data, old_imp))
			{
				impact_get(old_imp)->remove_reference(old_imp);
			}
			old_cp->set_impact_datum_index(NONE);
		}
	}
	hc->m_havok_contact_points.m_size = 0;
}

static void havok_dispose_object_rigid_bodies(bool sync_velocities)
{
	if (sync_velocities)
	{
		for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
		{
			s_native_havok_body &body = g_native_bodies[i];
			if (!body.in_use || body.havok_component_index == NONE || body.object_index == NONE) continue;
			object_datum *obj = object_try_and_get(body.object_index);
			if (obj && obj->object.havok_component_index == body.havok_component_index)
			{
				obj->object.translational_velocity = body.linear_velocity;
				obj->object.angular_velocity = body.angular_velocity;
			}
		}
	}

	if (g_havok_component_data && g_havok_component_data->valid)
	{
		for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
		{
			s_native_havok_body &body = g_native_bodies[i];
			if (!body.in_use || body.havok_component_index == NONE) continue;
			c_havok_component *hc = (c_havok_component *)datum_try_and_get(g_havok_component_data, body.havok_component_index);
			if (hc)
			{
				safe_release_contact_impacts(hc, &body);
				hc->m_impact_array_index = NONE;
			}
		}
	}

	if (g_impact_data && g_impact_data->valid && g_impact_array_data && g_impact_array_data->valid)
	{
		impacts_flush();
	}

	if (object_header_data && object_header_data->valid)
	{
		c_object_iterator<object_datum> iterator;
		iterator.begin(0, 0);
		while (iterator.next())
		{
			object_datum *obj = iterator.get_datum();
			if (obj)
			{
				obj->object.havok_component_index = NONE;
				obj->object.physics_flags.set(_object_allocated_havok_component_bit, false);
			}
		}
	}

	if (g_havok_component_data && g_havok_component_data->valid)
	{
		data_delete_all(g_havok_component_data);
	}

	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		free_native_ragdoll(g_native_bodies[i]);
		g_native_bodies[i].in_use = false;
		g_native_bodies[i].active = false;
		g_native_bodies[i].connected = false;
		g_native_bodies[i].object_index = NONE;
		g_native_bodies[i].havok_component_index = NONE;
	}
}

static void havok_initialize_object_rigid_bodies()
{
	if (g_havok_component_data && !g_havok_component_data->valid)
	{
		data_make_valid(g_havok_component_data);
	}
	if (g_impact_data && g_impact_data->valid && g_impact_array_data && g_impact_array_data->valid)
	{
		impacts_flush();
	}
	if (g_havok_component_data && g_havok_component_data->valid)
	{
		data_delete_all(g_havok_component_data);
	}
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		g_native_bodies[i].in_use = false;
		g_native_bodies[i].active = false;
		g_native_bodies[i].connected = false;
		g_native_bodies[i].object_index = NONE;
		g_native_bodies[i].havok_component_index = NONE;
	}

	if (!object_header_data || !object_header_data->valid) return;

	/* Pass 1: clear any stale havok_component_index values (including saves from older builds). */
	{
		c_object_iterator<object_datum> iterator;
		iterator.begin(0, 0);
		while (iterator.next())
		{
			object_datum *obj = iterator.get_datum();
			if (obj)
			{
				obj->object.havok_component_index = NONE;
				obj->object.physics_flags.set(_object_allocated_havok_component_bit, false);
			}
		}
	}

	/* Pass 2: rebuild rigid bodies for all objects resident in the active BSP. */
	{
		c_object_iterator<object_datum> iterator;
		iterator.begin(0, 0);
		while (iterator.next())
		{
			object_datum *obj = iterator.get_datum();
			if (obj && obj->object.havok_component_index == NONE)
			{
				havok_object_new(iterator.get_index());
			}
		}
	}

	long restored = (g_havok_component_data && g_havok_component_data->valid) ? g_havok_component_data->actual_count : 0;
	port_log("physics: havok_initialize_object_rigid_bodies rebuilt %ld bodies", restored);
}

void havok_save_to_game_state(long game_state_proc_flags)
{
	if (!TEST_BIT(game_state_proc_flags, _dont_rebuild_havok_bit))
	{
		havok_dispose_object_rigid_bodies(true);
		g_rigid_bodies_active = false;
		return;
	}

	if (!g_havok_component_data || !g_havok_component_data->valid) return;
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		s_native_havok_body &body = g_native_bodies[i];
		if (!body.in_use || body.havok_component_index == NONE) continue;
		c_havok_component *hc = (c_havok_component *)datum_try_and_get(g_havok_component_data, body.havok_component_index);
		if (hc)
		{
			safe_release_contact_impacts(hc, &body);
			hc->m_impact_array_index = NONE;
		}
		if (body.object_index != NONE)
		{
			object_datum *obj = object_try_and_get(body.object_index);
			if (obj && obj->object.havok_component_index == body.havok_component_index)
			{
				obj->object.translational_velocity = body.linear_velocity;
				obj->object.angular_velocity = body.angular_velocity;
			}
		}
	}
	if (g_impact_data && g_impact_data->valid && g_impact_array_data && g_impact_array_data->valid)
	{
		impacts_flush();
	}
}

void havok_load_from_game_state(long game_state_proc_flags)
{
	if (!TEST_BIT(game_state_proc_flags, _dont_rebuild_havok_bit))
	{
		fixup_structure_bsp_instanced_geometry_physics(global_structure_bsp);
		g_rigid_bodies_active = true;
		havok_initialize_object_rigid_bodies();
	}
}

long havok_component_new(long object_index)
{
	if (!g_havok_component_data || !g_havok_component_data->valid) return NONE;
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return NONE;
	e_object_type otype_check = (e_object_type)object_get_type(object_index);
	if (!TEST_MASK(FLAG(otype_check), _object_mask_physically_simulated))
		return NONE;

	long hc_index = datum_new(g_havok_component_data);
	if (hc_index == NONE) return NONE;

	long abs_idx = DATUM_INDEX_TO_ABSOLUTE_INDEX(hc_index);
	if (abs_idx < 0 || abs_idx >= c_havok_component::k_maximum_havok_component_count)
	{
		datum_delete(g_havok_component_data, hc_index);
		return NONE;
	}

	c_havok_component *hc = DATUM_GET(g_havok_component_data, hc_index, c_havok_component);
	short saved_id = hc->identifier;
	memset(hc, 0, sizeof(*hc));
	hc->identifier = saved_id;
	hc->m_object_index = object_index;
	hc->m_last_back_step_tick = NONE;
	hc->m_last_velocity_clipped_tick = NONE;
	hc->m_object_postion_controlling_rigid_body_index = 0;
	hc->m_object_postion_controlling_node_index = NONE;
	hc->m_impact_array_index = NONE;
	SET_BIT(hc->m_flags, c_havok_component::_records_contact_points_bit, true);
	SET_BIT(hc->m_flags, c_havok_component::_connected_to_world_bit, true);
	SET_BIT(hc->m_flags, c_havok_component::_was_constructed_active_bit, true);

	init_native_body_from_object(abs_idx, hc_index, hc, object_index, obj);
	g_phys_bodies_created++;
	return hc_index;
}

void havok_component_construct_rigid_bodies(long) {}

void havok_component_delete(long hc_index)
{
	if (!g_havok_component_data || !g_havok_component_data->valid || hc_index == NONE) return;
	c_havok_component *hc = (c_havok_component *)datum_try_and_get(g_havok_component_data, hc_index);
	if (!hc) return;
	if (g_impact_data && g_impact_data->valid && g_impact_array_data && g_impact_array_data->valid)
	{
		long guard = 0;
		while (hc->get_impact_count() > 0 && guard++ < 16)
		{
			long imp_idx = hc->get_impact_datum_index(0);
			c_impact *imp_chk = (imp_idx != NONE) ? (c_impact *)datum_try_and_get(g_impact_data, imp_idx) : NULL;
			if (!imp_chk || imp_chk->m_havok_component_index_a != hc_index)
			{
				hc->m_impact_array_index = NONE;
				break;
			}
			impact_delete(imp_idx);
		}
	}
	else
	{
		hc->m_impact_array_index = NONE;
	}
	long abs_c = DATUM_INDEX_TO_ABSOLUTE_INDEX(hc_index);
	safe_release_contact_impacts(hc, (abs_c >= 0 && abs_c < c_havok_component::k_maximum_havok_component_count) ? &g_native_bodies[abs_c] : NULL);
	long abs_idx = DATUM_INDEX_TO_ABSOLUTE_INDEX(hc_index);
	if (abs_idx >= 0 && abs_idx < c_havok_component::k_maximum_havok_component_count)
	{
		s_native_havok_body &body = g_native_bodies[abs_idx];
		if (body.object_index != NONE)
		{
			object_datum *obj = object_try_and_get(body.object_index);
			if (obj && obj->object.havok_component_index == hc_index)
			{
				obj->object.havok_component_index = NONE;
				obj->object.physics_flags.set(_object_allocated_havok_component_bit, false);
			}
		}
		free_native_ragdoll(body);
		body.in_use = false;
		body.active = false;
		body.connected = false;
		body.object_index = NONE;
		body.havok_component_index = NONE;
	}
	datum_delete(g_havok_component_data, hc_index);
}

void havok_object_new(long object_index)
{
	if (!g_rigid_bodies_active) return;
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	object_header_datum *ohdr = DATUM_GET(object_header_data, object_index, object_header_datum);
	if (!ohdr || !TEST_MASK(FLAG(ohdr->type), _object_mask_physically_simulated) ||
		TEST_BIT(ohdr->flags, _object_header_being_deleted_bit))
		return;
	long up_idx = object_get_ultimate_parent(object_index);
	object_header_datum *up_hdr = (up_idx != NONE) ? DATUM_GET(object_header_data, up_idx, object_header_datum) : NULL;
	if (!up_hdr || up_hdr->cluster_index == NONE)
		return;
	if (obj->object.havok_component_index != NONE)
	{
		havok_component_delete(obj->object.havok_component_index);
		obj->object.havok_component_index = NONE;
	}
	long hc_idx = havok_component_new(object_index);
	if (hc_idx != NONE)
	{
		s_native_havok_body *body = get_native_body_by_hc_index(hc_idx);
		if (body)
		{
			bool connected = obj->object.physics_flags.test(_object_connected_to_physics_bit);
			body->connected = connected;
			c_havok_component *hc = (c_havok_component *)datum_try_and_get(g_havok_component_data, hc_idx);
			if (hc) SET_BIT(hc->m_flags, c_havok_component::_connected_to_world_bit, connected);
		}
	}
}

void havok_object_new_recursive(long object_index)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	havok_object_new(object_index);
	for (long child = obj->object.first_child_object_index; child != NONE; )
	{
		object_datum *cobj = object_try_and_get(child);
		if (!cobj) break;
		havok_object_new_recursive(child);
		child = cobj->object.next_object_index;
	}
}

void havok_object_rebuild(long object_index)
{
	havok_object_new(object_index);
}

void havok_object_rebuild(long object_index, long)
{
	havok_object_new(object_index);
}

void havok_object_delete(long object_index)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	if (obj->object.havok_component_index != NONE)
	{
		havok_component_delete(obj->object.havok_component_index);
	}
}

void havok_object_activate(long object_index)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	s_native_havok_body *body = get_native_body_by_hc_index(obj->object.havok_component_index);
	if (body) body->active = true;
}

void havok_object_deactivate(long object_index)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	s_native_havok_body *body = get_native_body_by_hc_index(obj->object.havok_component_index);
	if (body && !body->is_character) body->active = false;
}

void havok_object_set_position(long object_index, bool, bool)
{
	if (g_in_havok_update) return;
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	s_native_havok_body *body = get_native_body_by_hc_index(obj->object.havok_component_index);
	if (body)
	{
		object_get_world_matrix(object_index, &body->transform);
		body->pre_sim_position = body->transform.position;
	}
}

void havok_object_set_velocities(long object_index, real_vector3d const *linear, real_vector3d const *angular, bool force_active)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return;
	s_native_havok_body *body = get_native_body_by_hc_index(obj->object.havok_component_index);
	if (!body) return;
	if (linear && is_finite_v3(*linear))
	{
		body->linear_velocity = *linear;
		body->pre_sim_linear_velocity = *linear;
	}
	if (angular && is_finite_v3(*angular))
	{
		body->angular_velocity = *angular;
		body->pre_sim_angular_velocity = *angular;
	}
	if (force_active)
	{
		if (!body->active) object_set_at_rest(object_index, false);
		body->active = true;
	}
}

static void compute_native_body_world_com(s_native_havok_body const *body, real_point3d *out_com);
static void rotate_diag_tensor_to_world(real_matrix3x3 const &R, real_matrix3x3 const &D, real_matrix3x3 *out);

bool havok_object_apply_acceleration(
	long object_index,
	long,
	real_point3d const *world_point,
	real_vector3d const *accel,
	real_vector3d const *ang_accel,
	long *out_obj,
	real_vector3d *out_lin,
	real_vector3d *out_ang)
{
	object_datum *obj = object_try_and_get(object_index);
	if (!obj) return false;
	s_native_havok_body *body = get_native_body_by_hc_index(obj->object.havok_component_index);
	if (!body || body->is_fixed) return false;

	if (accel && is_finite_v3(*accel))
	{
		body->linear_velocity.i += accel->i;
		body->linear_velocity.j += accel->j;
		body->linear_velocity.k += accel->k;
		clamp_vector_len(body->linear_velocity, 40.0f);
		obj->object.translational_velocity = body->linear_velocity;
	}
	if (ang_accel && is_finite_v3(*ang_accel))
	{
		body->angular_velocity.i += ang_accel->i;
		body->angular_velocity.j += ang_accel->j;
		body->angular_velocity.k += ang_accel->k;
		clamp_vector_len(body->angular_velocity, 12.0f);
		obj->object.angular_velocity = body->angular_velocity;
	}
	else if (world_point && accel && !body->is_character && body->mass > 0.05f &&
		is_finite_p3(*world_point) && is_finite_v3(*accel))
	{
		/* port: apply off-center AOE/grenade torque (r x J) using world COM and inertia tensor
		 * so explosions flip Warthogs and props instead of translating them flatly. */
		real_point3d com = {};
		compute_native_body_world_com(body, &com);
		real_vector3d r = { world_point->x - com.x, world_point->y - com.y, world_point->z - com.z };
		if (body->is_vehicle && r.k < 0.0f)
		{
			r.k = std::min<float>(r.k, -0.45f);
		}
		float r_len = sqrtf(r.i * r.i + r.j * r.j + r.k * r.k);
		float max_r = std::min<float>(std::max<float>(0.35f, body->radius * 0.9f), 1.8f);
		if (r_len > max_r && r_len > 1e-4f)
		{
			float sc = max_r / r_len;
			r.i *= sc; r.j *= sc; r.k *= sc;
		}
		real_vector3d J = { accel->i * body->mass, accel->j * body->mass, accel->k * body->mass };
		real_vector3d L = { r.j * J.k - r.k * J.j, r.k * J.i - r.i * J.k, r.i * J.j - r.j * J.i };
		real_matrix3x3 invI;
		rotate_diag_tensor_to_world(body->transform.matrix3x3, body->local_inv_inertia, &invI);
		real_vector3d dw = {
			invI.forward.i * L.i + invI.left.i * L.j + invI.up.i * L.k,
			invI.forward.j * L.i + invI.left.j * L.j + invI.up.j * L.k,
			invI.forward.k * L.i + invI.left.k * L.j + invI.up.k * L.k
		};
		if (is_finite_v3(dw))
		{
			body->angular_velocity.i += dw.i;
			body->angular_velocity.j += dw.j;
			body->angular_velocity.k += dw.k;
			clamp_vector_len(body->angular_velocity, 12.0f);
			obj->object.angular_velocity = body->angular_velocity;
		}
	}
	if (!body->active) object_set_at_rest(object_index, false);
	body->active = true;
	if (out_obj) *out_obj = object_index;
	if (out_lin) *out_lin = body->linear_velocity;
	if (out_ang) *out_ang = body->angular_velocity;
	return true;
}

/* ---------- Per-tick real collision physics update */

static void rotate_diag_tensor_to_world(real_matrix3x3 const &R, real_matrix3x3 const &D, real_matrix3x3 *out);

static long find_vehicle_child_turret(object_datum const *obj)
{
	if (!obj) return NONE;
	long child = obj->object.first_child_object_index;
	int guard = 0;
	while (child != NONE && guard++ < 16)
	{
		object_datum const *cobj = object_try_and_get(child);
		if (!cobj) break;
		if (object_get_type(child) == _object_type_vehicle) return child;
		child = cobj->object.next_object_index;
	}
	return NONE;
}

static bool is_native_vehicle_occupied(object_datum const *obj, long object_index)
{
	if (!obj) return false;
	unit_datum const *u = (unit_datum const *)obj;
	vehicle_definition const *vdef = (vehicle_definition const *)tag_get(VEHICLE_DEFINITION_TAG, obj->definition_index);
	bool is_alien_fighter = (vdef && vdef->vehicle.type == _vehicle_type_alien_fighter);
	return oh2_vehicle_has_active_control(
		u->unit.motion_control_unit_index != NONE,
		u->unit.weapon_control_unit_index != NONE,
		u->unit.seat_power[_powered_seat_driver],
		u->unit.seat_power[_powered_seat_gunner],
		is_alien_fighter,
		vehicle_should_override_deactivation(object_index));
}

static void integrate_rotation_rodrigues(real_matrix3x3 &m, real_vector3d const &omega, float dt);

/* Orthonormalize a 3x3 basis after incremental ragdoll rotation to prevent skew/NaN drift. */
static void orthonormalize_mat3x3(real_matrix3x3 &m)
{
	float fl = sqrtf(m.forward.i * m.forward.i + m.forward.j * m.forward.j + m.forward.k * m.forward.k);
	if (is_finite_f(fl) && fl > 1e-4f) { m.forward.i /= fl; m.forward.j /= fl; m.forward.k /= fl; }
	else { m.forward = { 1.0f, 0.0f, 0.0f }; }
	float ud = m.up.i * m.forward.i + m.up.j * m.forward.j + m.up.k * m.forward.k;
	m.up.i -= m.forward.i * ud;
	m.up.j -= m.forward.j * ud;
	m.up.k -= m.forward.k * ud;
	float ul = sqrtf(m.up.i * m.up.i + m.up.j * m.up.j + m.up.k * m.up.k);
	if (is_finite_f(ul) && ul > 1e-4f) { m.up.i /= ul; m.up.j /= ul; m.up.k /= ul; }
	else
	{
		real_vector3d ref = (fabsf(m.forward.k) < 0.9f) ? real_vector3d{ 0.0f, 0.0f, 1.0f } : real_vector3d{ 0.0f, 1.0f, 0.0f };
		float rd = ref.i * m.forward.i + ref.j * m.forward.j + ref.k * m.forward.k;
		m.up = { ref.i - m.forward.i * rd, ref.j - m.forward.j * rd, ref.k - m.forward.k * rd };
		ul = sqrtf(m.up.i * m.up.i + m.up.j * m.up.j + m.up.k * m.up.k);
		if (is_finite_f(ul) && ul > 1e-4f) { m.up.i /= ul; m.up.j /= ul; m.up.k /= ul; }
		else { m.up = { 0.0f, 0.0f, 1.0f }; }
	}
	m.left.i = m.up.j * m.forward.k - m.up.k * m.forward.j;
	m.left.j = m.up.k * m.forward.i - m.up.i * m.forward.k;
	m.left.k = m.up.i * m.forward.j - m.up.j * m.forward.i;
	float ll = sqrtf(m.left.i * m.left.i + m.left.j * m.left.j + m.left.k * m.left.k);
	if (is_finite_f(ll) && ll > 1e-4f) { m.left.i /= ll; m.left.j /= ll; m.left.k /= ll; }
	else { m.left = { 0.0f, 1.0f, 0.0f }; }
}

/* Rotate a ragdoll body orientation gently to satisfy pivot lever-arm torques and anatomical settling. */
static void ragdoll_apply_angular_correction(s_native_ragdoll_body &rb, real_vector3d const &arm, real_vector3d const &corr, float gain)
{
	real_vector3d tau = {
		arm.j * corr.k - arm.k * corr.j,
		arm.k * corr.i - arm.i * corr.k,
		arm.i * corr.j - arm.j * corr.i
	};
	float tlen = sqrtf(tau.i * tau.i + tau.j * tau.j + tau.k * tau.k);
	if (!is_finite_f(tlen) || tlen < 1e-5f) return;
	float angle = std::min<float>(0.22f, tlen * gain);
	real_vector3d w = { (tau.i / tlen) * angle, (tau.j / tlen) * angle, (tau.k / tlen) * angle };
	integrate_rotation_rodrigues(rb.transform.matrix3x3, w, 1.0f);
	orthonormalize_mat3x3(rb.transform.matrix3x3);
}

void havok_update()
{
	if (!g_havok_component_data || !g_havok_component_data->valid) return;
	structure_bsp *sbsp = global_structure_bsp_get();
	if (!sbsp) return;

	float dt = game_tick_length();
	if (!is_finite_f(dt) || dt <= 0.0f || dt > 0.1f) dt = 1.0f / 30.0f;
	float gravity = global_gravity_get();
	if (!is_finite_f(gravity) || gravity <= 0.0f) gravity = 3.57f;

	std::chrono::steady_clock::time_point qpc_t0 = std::chrono::steady_clock::now();

	g_in_havok_update = true;
	g_phys_ticks++;

	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		s_native_havok_body &body = g_native_bodies[i];
		if (body.in_use && body.connected && !body.is_fixed && !body.is_keyframed && body.is_vehicle && !body.active)
		{
			object_datum *wobj = object_try_and_get(body.object_index);
			if (wobj && wobj->object.parent_object_index == NONE && is_native_vehicle_occupied(wobj, body.object_index))
			{
				body.active = true;
				object_set_at_rest(body.object_index, false);
			}
		}
		if (!body.in_use || !body.active || !body.connected || body.is_fixed || body.is_keyframed)
			continue;

		object_datum *obj = object_try_and_get(body.object_index);
		if (!obj || obj->object.parent_object_index != NONE || obj->object.havok_component_index != body.havok_component_index)
			continue;

		/* Anchor objects outside the active BSP and hidden players stashed during cutscenes
		 * so they never plummet under gravity in another cutscene BSP. */
		object_header_datum const *ohdr = object_header_get(body.object_index);
		if (!ohdr || ohdr->cluster_index == NONE)
		{
			body.linear_velocity.i = body.linear_velocity.j = body.linear_velocity.k = 0.0f;
			obj->object.translational_velocity = body.linear_velocity;
			continue;
		}
		if (body.is_character && obj->object.flags.test(_object_hidden_bit) && cinematic_in_progress())
		{
			body.linear_velocity.i = body.linear_velocity.j = body.linear_velocity.k = 0.0f;
			obj->object.translational_velocity = body.linear_velocity;
			continue;
		}

		/* Preserve animated root transforms during disconnected physics and posture/climbing modes.
		 * Cutscene actors playing relative animations clear _object_connected_to_physics_bit. */
		if (!obj->object.physics_flags.test(_object_connected_to_physics_bit))
			continue;
		if (body.is_character && object_get_type(body.object_index) == _object_type_biped)
		{
			biped_datum const *bip_chk = (biped_datum const *)obj;
			byte cmode = bip_chk->biped.physics.get_mode();
			if (cmode == c_character_physics_component::_mode_posture ||
				cmode == c_character_physics_component::_mode_climbing)
				continue;
		}
		if (body.is_character)
		{
			if (is_finite_v3(obj->object.forward) && is_finite_v3(obj->object.up))
			{
				matrix3x3_from_forward_and_up(&body.transform.matrix3x3, &obj->object.forward, &obj->object.up);
			}
			body.angular_velocity.i = 0.0f;
			body.angular_velocity.j = 0.0f;
			body.angular_velocity.k = 0.0f;
		}

		c_havok_component *hc = DATUM_GET(g_havok_component_data, body.havok_component_index, c_havok_component);
		safe_release_contact_impacts(hc, &body);
		body.rigid_body_slot.m_conveyor_belt_state = c_havok_component::_conveyor_belt_state_none;
		memset(&body.rigid_body_slot.m_conveyor_belt_velocity, 0, sizeof(body.rigid_body_slot.m_conveyor_belt_velocity));

		/* Track B2: Multi-body articulated ragdoll simulation (gravity + PBD pivot constraints + BSP collision + sleep) */
		if (s_native_ragdoll_rig *rig = get_ragdoll_rig(&body))
		{
			g_phys_dynamic_steps++;
			rig->age_ticks++;
			float lin_d = expf(-3.2f * dt);
			float ang_d = expf(-5.0f * dt);
			for (long r = 0; r < rig->body_count; r++)
			{
				s_native_ragdoll_body &rb = rig->bodies[r];
				rb.prev_pos = rb.transform.position;
				rb.linear_velocity.k -= gravity * dt;
				rb.linear_velocity.i *= lin_d;
				rb.linear_velocity.j *= lin_d;
				rb.linear_velocity.k *= lin_d;
				rb.angular_velocity.i *= ang_d;
				rb.angular_velocity.j *= ang_d;
				rb.angular_velocity.k *= ang_d;
				clamp_vector_len(rb.linear_velocity, 20.0f);
				clamp_vector_len(rb.angular_velocity, 12.0f);
				rb.transform.position.x += rb.linear_velocity.i * dt;
				rb.transform.position.y += rb.linear_velocity.j * dt;
				rb.transform.position.z += rb.linear_velocity.k * dt;
				integrate_rotation_rodrigues(rb.transform.matrix3x3, rb.angular_velocity, dt);
			}

			/* 6 PBD pivot constraint projection iterations */
			for (int iter = 0; iter < 6; iter++)
			{
				for (long ci = 0; ci < rig->constraint_count; ci++)
				{
					s_native_ragdoll_constraint const &nc = rig->constraints[ci];
					s_native_ragdoll_body &a = rig->bodies[nc.rb_a];
					s_native_ragdoll_body &b = rig->bodies[nc.rb_b];
					real_point3d wa, wb;
					matrix4x3_transform_point(&a.transform, &nc.pivot_in_a, &wa);
					matrix4x3_transform_point(&b.transform, &nc.pivot_in_b, &wb);
					real_vector3d diff = { wb.x - wa.x, wb.y - wa.y, wb.z - wa.z };
					float dlen = sqrtf(diff.i * diff.i + diff.j * diff.j + diff.k * diff.k);
					if (!is_finite_f(dlen) || dlen <= nc.max_dist + 1e-4f) continue;
					float wsum = a.inv_mass + b.inv_mass;
					if (wsum <= 1e-6f) continue;
					float err = dlen - nc.max_dist;
					float nx = diff.i / dlen, ny = diff.j / dlen, nz = diff.k / dlen;
					float sa = (a.inv_mass / wsum) * err * 0.85f;
					float sb = (b.inv_mass / wsum) * err * 0.85f;
					real_vector3d corr_a = { nx * sa, ny * sa, nz * sa };
					real_vector3d corr_b = { -nx * sb, -ny * sb, -nz * sb };
					a.transform.position.x += corr_a.i;
					a.transform.position.y += corr_a.j;
					a.transform.position.z += corr_a.k;
					b.transform.position.x += corr_b.i;
					b.transform.position.y += corr_b.j;
					b.transform.position.z += corr_b.k;
					/* Apply PBD pivot lever-arm angular corrections so bones swing instead of locking upright */
					real_vector3d arm_a = { wa.x - a.transform.position.x, wa.y - a.transform.position.y, wa.z - a.transform.position.z };
					real_vector3d arm_b = { wb.x - b.transform.position.x, wb.y - b.transform.position.y, wb.z - b.transform.position.z };
					ragdoll_apply_angular_correction(a, arm_a, corr_a, 1.35f);
					ragdoll_apply_angular_correction(b, arm_b, corr_b, 1.35f);
					/* Per-joint anatomical swing limit using real phmo cone_cos (plus tighter hinge clamping) */
					float limit_cos = (nc.cone_cos > -0.99f && nc.cone_cos < 0.99f) ? nc.cone_cos : -0.42f;
					float dot_up = a.transform.matrix3x3.up.i * b.transform.matrix3x3.up.i +
						a.transform.matrix3x3.up.j * b.transform.matrix3x3.up.j +
						a.transform.matrix3x3.up.k * b.transform.matrix3x3.up.k;
					if (dot_up < limit_cos)
					{
						real_vector3d fix_ax = {
							b.transform.matrix3x3.up.j * a.transform.matrix3x3.up.k - b.transform.matrix3x3.up.k * a.transform.matrix3x3.up.j,
							b.transform.matrix3x3.up.k * a.transform.matrix3x3.up.i - b.transform.matrix3x3.up.i * a.transform.matrix3x3.up.k,
							b.transform.matrix3x3.up.i * a.transform.matrix3x3.up.j - b.transform.matrix3x3.up.j * a.transform.matrix3x3.up.i
						};
						float fl = sqrtf(fix_ax.i * fix_ax.i + fix_ax.j * fix_ax.j + fix_ax.k * fix_ax.k);
						if (is_finite_f(fl) && fl > 1e-4f)
						{
							float gain = (nc.ctype == _physics_model_constraint_type_limited_hinge) ? 0.14f : 0.08f;
							float ang = gain * (limit_cos - dot_up);
							real_vector3d wb_fix = { (fix_ax.i / fl) * ang, (fix_ax.j / fl) * ang, (fix_ax.k / fl) * ang };
							integrate_rotation_rodrigues(b.transform.matrix3x3, wb_fix, 1.0f);
							orthonormalize_mat3x3(b.transform.matrix3x3);
						}
					}
					if (nc.ctype == _physics_model_constraint_type_limited_hinge)
					{
						/* Gently align limited-hinge side axes (knees/elbows) toward parent hinge plane */
						float d_left = a.transform.matrix3x3.left.i * b.transform.matrix3x3.left.i +
							a.transform.matrix3x3.left.j * b.transform.matrix3x3.left.j +
							a.transform.matrix3x3.left.k * b.transform.matrix3x3.left.k;
						if (d_left < 0.85f)
						{
							real_vector3d h_ax = {
								b.transform.matrix3x3.left.j * a.transform.matrix3x3.left.k - b.transform.matrix3x3.left.k * a.transform.matrix3x3.left.j,
								b.transform.matrix3x3.left.k * a.transform.matrix3x3.left.i - b.transform.matrix3x3.left.i * a.transform.matrix3x3.left.k,
								b.transform.matrix3x3.left.i * a.transform.matrix3x3.left.j - b.transform.matrix3x3.left.j * a.transform.matrix3x3.left.i
							};
							float hl = sqrtf(h_ax.i * h_ax.i + h_ax.j * h_ax.j + h_ax.k * h_ax.k);
							if (is_finite_f(hl) && hl > 1e-4f)
							{
								float hang = 0.06f * (0.85f - d_left);
								real_vector3d wb_h = { (h_ax.i / hl) * hang, (h_ax.j / hl) * hang, (h_ax.k / hl) * hang };
								integrate_rotation_rodrigues(b.transform.matrix3x3, wb_h, 1.0f);
								orthonormalize_mat3x3(b.transform.matrix3x3);
							}
						}
					}
				}
			}

			/* Per-body BSP collision + velocity re-derivation */
			float max_spd_sq = 0.0f;
			for (long r = 0; r < rig->body_count; r++)
			{
				s_native_ragdoll_body &rb = rig->bodies[r];
				real_vector3d move = {
					rb.transform.position.x - rb.prev_pos.x,
					rb.transform.position.y - rb.prev_pos.y,
					rb.transform.position.z - rb.prev_pos.z
				};
				float mlen_sq = move.i * move.i + move.j * move.j + move.k * move.k;
				bool hit_wall = false;
				real_vector3d wall_n = { 0.0f, 0.0f, 1.0f };
				if (mlen_sq > 1e-8f)
				{
					collision_result col;
					if (collision_test_vector(k_native_dynamic_body_collision_flags, &rb.prev_pos, &move, body.object_index, NONE, &col) &&
						is_finite_p3(col.point) && is_finite_v3(col.plane.n))
					{
						g_phys_collision_hits++;
						rb.transform.position.x = col.point.x + col.plane.n.i * rb.radius;
						rb.transform.position.y = col.point.y + col.plane.n.j * rb.radius;
						rb.transform.position.z = col.point.z + col.plane.n.k * rb.radius;
						hit_wall = true;
						wall_n = col.plane.n;
					}
				}
				/* Downward floor support probe */
				real_point3d pstart = { rb.transform.position.x, rb.transform.position.y, rb.transform.position.z + 0.15f };
				real_vector3d pdown = { 0.0f, 0.0f, -(0.15f + rb.radius + 0.06f) };
				collision_result gcol;
				bool on_floor = false;
				if (collision_test_vector(k_native_dynamic_body_collision_flags, &pstart, &pdown, body.object_index, NONE, &gcol) &&
					is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) && gcol.plane.n.k > 0.45f)
				{
					float min_z = gcol.point.z + rb.radius * 0.42f;
					if (rb.transform.position.z < min_z)
					{
						rb.transform.position.z = min_z;
						on_floor = true;
						/* Tip upright ragdoll bones horizontally onto the floor instead of balancing vertically */
						if (fabsf(rb.transform.matrix3x3.up.k) > 0.50f)
						{
							real_vector3d tip_axis = {
								rb.transform.matrix3x3.up.j * gcol.plane.n.k - rb.transform.matrix3x3.up.k * gcol.plane.n.j,
								rb.transform.matrix3x3.up.k * gcol.plane.n.i - rb.transform.matrix3x3.up.i * gcol.plane.n.k,
								rb.transform.matrix3x3.up.i * gcol.plane.n.j - rb.transform.matrix3x3.up.j * gcol.plane.n.i
							};
							float tl = sqrtf(tip_axis.i * tip_axis.i + tip_axis.j * tip_axis.j + tip_axis.k * tip_axis.k);
							if (!is_finite_f(tl) || tl < 1e-3f)
							{
								tip_axis = rb.transform.matrix3x3.left;
								tl = 1.0f;
							}
							float tip_spd = (rb.transform.matrix3x3.up.k > 0.0f ? -1.0f : 1.0f) * 3.8f;
							rb.angular_velocity.i += (tip_axis.i / tl) * tip_spd * dt;
							rb.angular_velocity.j += (tip_axis.j / tl) * tip_spd * dt;
							rb.angular_velocity.k += (tip_axis.k / tl) * tip_spd * dt;
						}
					}
				}
				float inv_dt = (dt > 1e-4f) ? (1.0f / dt) : 30.0f;
				rb.linear_velocity.i = (rb.transform.position.x - rb.prev_pos.x) * inv_dt;
				rb.linear_velocity.j = (rb.transform.position.y - rb.prev_pos.y) * inv_dt;
				rb.linear_velocity.k = (rb.transform.position.z - rb.prev_pos.z) * inv_dt;
				if (hit_wall)
				{
					/* Apply tangential wall friction and low restitution damping (0.08f) on BSP limb hits */
					float vn = rb.linear_velocity.i * wall_n.i + rb.linear_velocity.j * wall_n.j + rb.linear_velocity.k * wall_n.k;
					if (vn < 0.0f)
					{
						float dv_n = -1.08f * vn;
						rb.linear_velocity.i += wall_n.i * dv_n;
						rb.linear_velocity.j += wall_n.j * dv_n;
						rb.linear_velocity.k += wall_n.k * dv_n;
					}
					float wfr = expf(-3.8f * dt);
					float vtn = rb.linear_velocity.i * wall_n.i + rb.linear_velocity.j * wall_n.j + rb.linear_velocity.k * wall_n.k;
					float tx = rb.linear_velocity.i - wall_n.i * vtn;
					float ty = rb.linear_velocity.j - wall_n.j * vtn;
					float tz = rb.linear_velocity.k - wall_n.k * vtn;
					rb.linear_velocity.i = wall_n.i * vtn + tx * wfr;
					rb.linear_velocity.j = wall_n.j * vtn + ty * wfr;
					rb.linear_velocity.k = wall_n.k * vtn + tz * wfr;
				}
				if (on_floor)
				{
					float fr = expf(-4.5f * dt);
					rb.linear_velocity.i *= fr;
					rb.linear_velocity.j *= fr;
					if (rb.linear_velocity.k < 0.0f) rb.linear_velocity.k = -rb.linear_velocity.k * 0.08f;
				}
				clamp_vector_len(rb.linear_velocity, 20.0f);
				float s2 = rb.linear_velocity.i * rb.linear_velocity.i + rb.linear_velocity.j * rb.linear_velocity.j + rb.linear_velocity.k * rb.linear_velocity.k;
				if (s2 > max_spd_sq) max_spd_sq = s2;
			}

			s_native_ragdoll_body const &root = rig->bodies[rig->root_rb_index];
			body.transform = root.transform;
			body.linear_velocity = root.linear_velocity;
			obj->object.translational_velocity = root.linear_velocity;
			if (is_finite_p3(body.transform.position))
			{
				object_set_position(body.object_index, &body.transform.position, NULL, NULL, NULL);
			}
			if (max_spd_sq < 0.18f * 0.18f) rig->sleep_ticks++;
			else rig->sleep_ticks = 0;
			if (rig->sleep_ticks >= 15 || rig->age_ticks >= 180)
			{
				body.active = false;
				object_set_at_rest(body.object_index, true);
			}
			continue;
		}

		real_point3d pos = body.transform.position;
		if (!is_finite_p3(pos)) continue;
		real_vector3d actual_pre_vel = body.linear_velocity;
		body.pre_sim_position = pos;
		body.pre_sim_angular_velocity = body.angular_velocity;
		/* Maintain slight downward contact projection while grounded so character_physics_mode_ground.cpp:475
		 * does not flicker grounded <-> airborne every other tick when vel.k is stripped to 0. */
		real_vector3d reported_pre_vel = actual_pre_vel;
		bool const pre_is_dead = body.is_character &&
			(obj->object.damage_flags.test(_object_dead_bit) ||
			(object_get_type(body.object_index) == _object_type_biped &&
			((biped_datum const *)obj)->biped.physics.get_mode() == c_character_physics_component::_mode_dead));
		if (body.is_character && body.on_ground && !pre_is_dead)
		{
			float vn_pre = reported_pre_vel.i * body.ground_normal.i + reported_pre_vel.j * body.ground_normal.j + reported_pre_vel.k * body.ground_normal.k;
			if (vn_pre >= -0.05f)
			{
				float add = -0.06f - vn_pre;
				reported_pre_vel.i += add * body.ground_normal.i;
				reported_pre_vel.j += add * body.ground_normal.j;
				reported_pre_vel.k += add * body.ground_normal.k;
			}
		}
		body.pre_sim_linear_velocity = reported_pre_vel;
		body.rigid_body_slot.set_pre_simulation_state(&pos, &reported_pre_vel, &body.angular_velocity);

		g_phys_dynamic_steps++;
		bool hit_ground = false;
		bool veh_airborne = false;
		bool rot_changed = false;
		real_point3d new_pos = pos;
		real_vector3d vel = body.linear_velocity;

		if (!body.is_character)
		{
			bool veh_has_suspension = false;
			long veh_fp_count = 0;
			long veh_ag_count = 0;
			vehicle_definition const *vdef_cached = NULL;
			bool veh_occupied = false;
			float veh_driver_power = 0.0f;
			bool veh_frictionless = false;
			bool veh_aligned_with_ground = true;
			bool veh_rot_integrated = false;
			bool veh_unstable_pose = false;
			if (body.is_vehicle)
			{
				vdef_cached = (vehicle_definition const *)tag_get(VEHICLE_DEFINITION_TAG, obj->definition_index);
				if (vdef_cached)
				{
					s_havok_vehicle_physics_definition const &vphys = vdef_cached->vehicle.physics;
					veh_fp_count = vphys.friction_points.count;
					veh_ag_count = vphys.anti_gravity_points.count;
					veh_has_suspension = (veh_fp_count > 0 || veh_ag_count > 0);
				}
				veh_occupied = is_native_vehicle_occupied(obj, body.object_index);
				vehicle_datum const *vdat = vehicle_try_and_get(body.object_index);
				if (vdat) veh_driver_power = vdat->unit.seat_power[_powered_seat_driver];
				if (vdef_cached && vdef_cached->vehicle.flags.test(_vehicle_frictionless_with_driver_bit) && veh_occupied)
				{
					veh_frictionless = true;
				}
			}

			/* Compute world-oriented bottom offset from local AABB so tilted/rotated props rest flush. */
			float floor_clearance = std::max<float>(0.0f, -body.local_bottom_z);
			if (body.has_local_aabb)
			{
				real_matrix3x3 const &R = body.transform.matrix3x3;
				float cz_w = R.forward.k * body.local_aabb_center.i + R.left.k * body.local_aabb_center.j + R.up.k * body.local_aabb_center.k;
				float pz_w = fabsf(R.forward.k) * body.local_aabb_half_extents.i +
					fabsf(R.left.k) * body.local_aabb_half_extents.j +
					fabsf(R.up.k) * body.local_aabb_half_extents.k;
				floor_clearance = std::max<float>(0.0f, -(cz_w - pz_w));
			}
			float wall_clearance = std::min<float>(body.radius * 0.35f, 0.20f);

			if (!body.ignores_gravity)
			{
				real_vector3d grav_acc = { 0.0f, 0.0f, -gravity * dt };
				if (body.is_vehicle && vdef_cached && vehicle_try_and_get(body.object_index) != NULL)
				{
					vehicle_adjust_gravity(body.object_index, &grav_acc);
				}
				vel.i += grav_acc.i;
				vel.j += grav_acc.j;
				vel.k += grav_acc.k;
			}
			clamp_vector_len(vel, body.is_vehicle ? 100.0f : 40.0f);

			real_vector3d delta = { vel.i * dt, vel.j * dt, vel.k * dt };
			float dlen_sq = delta.i * delta.i + delta.j * delta.j + delta.k * delta.k;
			if (body.is_vehicle)
			{
				/* Full 3D vehicle chassis solver (including Banshee):
				 * 1) High-speed biped splatter sweep (never bounces heavy chassis)
				 * 2) COM-pivoted unoccupied hover leveling & rotation BEFORE collision resolution
				 * 3) Static BSP anti-tunneling center guard
				 * 4) 2-iteration 14-point OBB hull perimeter solver (8 corners + 6 face centers) with rigid-body impulses
				 * 5) True hull belly-pan stop preserving full Warthog suspension travel */
				long const turret_idx = find_vehicle_child_turret(obj);
				float com_lift = std::max<float>(0.35f, body.center_of_mass.k);
				float vspd_sq = vel.i * vel.i + vel.j * vel.j + vel.k * vel.k;

				if (dlen_sq > 1e-8f && vspd_sq > 1.5f * 1.5f)
				{
					real_vector3d const &up_pre = body.transform.matrix3x3.up;
					bool veh_flipped_pre = (up_pre.k < 0.35f);
					real_point3d bs = veh_flipped_pre
						? real_point3d{ pos.x, pos.y, pos.z + 0.35f }
						: real_point3d{ pos.x + up_pre.i * com_lift, pos.y + up_pre.j * com_lift, pos.z + up_pre.k * com_lift };
					unsigned long bip_flags = FLAG(_collision_test_objects_bit) |
						FLAG(_collision_test_objects_bipeds_bit) |
						FLAG(_collision_test_ignore_dead_bipeds_bit) |
						FLAG(_collision_test_front_facing_surfaces_bit);
					collision_result bcol = {};
					if (collision_test_vector(bip_flags, &bs, &delta, body.object_index, turret_idx, &bcol) &&
						bcol.object_index != NONE &&
						object_get_ultimate_parent(bcol.object_index) != body.object_index &&
						object_get_type(bcol.object_index) == _object_type_biped)
					{
						g_phys_collision_hits++;
						object_datum *hit_bip = object_try_and_get(bcol.object_index);
						if (hit_bip && hit_bip->object.havok_component_index != NONE)
						{
							s_native_havok_body *bbody = get_native_body_by_hc_index(hit_bip->object.havok_component_index);
							if (bbody)
							{
								bbody->linear_velocity.i += vel.i * 0.85f;
								bbody->linear_velocity.j += vel.j * 0.85f;
								bbody->linear_velocity.k = std::max<float>(bbody->linear_velocity.k, 2.2f);
								clamp_vector_len(bbody->linear_velocity, 22.0f);
								if (!bbody->active) object_set_at_rest(bbody->object_index, false);
								bbody->active = true;
							}
						}
						push_contact_point(hc, &body, &bcol, 0.0f, sqrtf(vspd_sq));
					}
				}

				/* Advance candidate position */
				new_pos.x += delta.i;
				new_pos.y += delta.j;
				new_pos.z += delta.k;

				/* Apply unoccupied powered-off hover/antigrav terrain alignment pivoted around world COM
				 * BEFORE collision resolution so corners can never be tilted back underground. */
				if (!veh_occupied && veh_driver_power <= 0.05f && body.on_ground && veh_has_suspension && veh_fp_count == 0)
				{
					if (vdef_cached && veh_ag_count >= 3 && vdef_cached->vehicle.physics.anti_gravity_points.address)
					{
						s_havok_vehicle_physics_definition const &vphys = vdef_cached->vehicle.physics;
						real_vector3d avg_n = { 0.0f, 0.0f, 0.0f };
						real_point3d hit_pts[3] = {};
						int hits = 0;
						for (long ai = 0; ai < veh_ag_count && ai < 3; ai++)
						{
							s_anti_gravity_point_definition const *ap = TAG_BLOCK_GET_ELEMENT(&vphys.anti_gravity_points, ai, s_anti_gravity_point_definition const);
							if (!ap) continue;
							object_marker mk = {};
							if (object_get_markers_by_string_id(body.object_index, ap->marker_name, &mk, 1) > 0 && is_finite_p3(mk.matrix.position))
							{
								real_point3d ps = { mk.matrix.position.x, mk.matrix.position.y, mk.matrix.position.z + 0.40f };
								real_vector3d pd = { 0.0f, 0.0f, -1.20f };
								collision_result ac = {};
								if (collision_test_vector(k_native_dynamic_body_collision_flags, &ps, &pd, body.object_index, NONE, &ac) &&
									is_finite_p3(ac.point) && is_finite_v3(ac.plane.n) && ac.plane.n.k > 0.45f)
								{
									hit_pts[hits] = ac.point;
									avg_n.i += ac.plane.n.i;
									avg_n.j += ac.plane.n.j;
									avg_n.k += ac.plane.n.k;
									hits++;
								}
							}
						}
						real_vector3d g_nrm = { 0.0f, 0.0f, 1.0f };
						if (hits == 3)
						{
							real_vector3d e1 = { hit_pts[1].x - hit_pts[0].x, hit_pts[1].y - hit_pts[0].y, hit_pts[1].z - hit_pts[0].z };
							real_vector3d e2 = { hit_pts[2].x - hit_pts[0].x, hit_pts[2].y - hit_pts[0].y, hit_pts[2].z - hit_pts[0].z };
							real_vector3d pn = { e1.j * e2.k - e1.k * e2.j, e1.k * e2.i - e1.i * e2.k, e1.i * e2.j - e1.j * e2.i };
							float plen = sqrtf(pn.i * pn.i + pn.j * pn.j + pn.k * pn.k);
							if (plen > 1e-3f)
							{
								if (pn.k < 0.0f) { pn.i = -pn.i; pn.j = -pn.j; pn.k = -pn.k; }
								if (pn.k / plen > 0.5f) { g_nrm.i = pn.i / plen; g_nrm.j = pn.j / plen; g_nrm.k = pn.k / plen; }
							}
							else
							{
								float nlen = sqrtf(avg_n.i * avg_n.i + avg_n.j * avg_n.j + avg_n.k * avg_n.k);
								if (nlen > 1e-3f) { g_nrm.i = avg_n.i / nlen; g_nrm.j = avg_n.j / nlen; g_nrm.k = avg_n.k / nlen; }
							}
						}
						else if (hits > 0)
						{
							float nlen = sqrtf(avg_n.i * avg_n.i + avg_n.j * avg_n.j + avg_n.k * avg_n.k);
							if (nlen > 1e-3f) { g_nrm.i = avg_n.i / nlen; g_nrm.j = avg_n.j / nlen; g_nrm.k = avg_n.k / nlen; }
						}
						real_vector3d target_up = (body.transform.matrix3x3.up.k >= 0.20f)
							? g_nrm
							: real_vector3d{ -g_nrm.i, -g_nrm.j, -g_nrm.k };
						float dot_u = body.transform.matrix3x3.up.i * target_up.i +
							body.transform.matrix3x3.up.j * target_up.j +
							body.transform.matrix3x3.up.k * target_up.k;
						veh_aligned_with_ground = (dot_u > 0.998f);
						if (!veh_aligned_with_ground)
						{
							real_matrix3x3 const &R_ab = body.transform.matrix3x3;
							float old_ax = R_ab.forward.i * body.center_of_mass.i + R_ab.left.i * body.center_of_mass.j + R_ab.up.i * body.center_of_mass.k;
							float old_ay = R_ab.forward.j * body.center_of_mass.i + R_ab.left.j * body.center_of_mass.j + R_ab.up.j * body.center_of_mass.k;
							float old_az = R_ab.forward.k * body.center_of_mass.i + R_ab.left.k * body.center_of_mass.j + R_ab.up.k * body.center_of_mass.k;
							float blend = std::min<float>(1.0f, 8.0f * dt);
							real_vector3d nu = {
								body.transform.matrix3x3.up.i + (target_up.i - body.transform.matrix3x3.up.i) * blend,
								body.transform.matrix3x3.up.j + (target_up.j - body.transform.matrix3x3.up.j) * blend,
								body.transform.matrix3x3.up.k + (target_up.k - body.transform.matrix3x3.up.k) * blend
							};
							float nul = sqrtf(nu.i * nu.i + nu.j * nu.j + nu.k * nu.k);
							if (nul > 1e-4f) { nu.i /= nul; nu.j /= nul; nu.k /= nul; }
							real_vector3d nf = body.transform.matrix3x3.forward;
							float fdot = nf.i * nu.i + nf.j * nu.j + nf.k * nu.k;
							nf.i -= nu.i * fdot; nf.j -= nu.j * fdot; nf.k -= nu.k * fdot;
							float nfl = sqrtf(nf.i * nf.i + nf.j * nf.j + nf.k * nf.k);
							if (nfl > 1e-4f) { nf.i /= nfl; nf.j /= nfl; nf.k /= nfl; }
							else { nf = { 1.0f, 0.0f, 0.0f }; }
							real_vector3d nl = { nu.j * nf.k - nu.k * nf.j, nu.k * nf.i - nu.i * nf.k, nu.i * nf.j - nu.j * nf.i };
							float nll = sqrtf(nl.i * nl.i + nl.j * nl.j + nl.k * nl.k);
							if (nll > 1e-4f) { nl.i /= nll; nl.j /= nll; nl.k /= nll; }
							body.transform.matrix3x3.forward = nf;
							body.transform.matrix3x3.left = nl;
							body.transform.matrix3x3.up = nu;
							float new_ax = nf.i * body.center_of_mass.i + nl.i * body.center_of_mass.j + nu.i * body.center_of_mass.k;
							float new_ay = nf.j * body.center_of_mass.i + nl.j * body.center_of_mass.j + nu.j * body.center_of_mass.k;
							float new_az = nf.k * body.center_of_mass.i + nl.k * body.center_of_mass.j + nu.k * body.center_of_mass.k;
							new_pos.x += (old_ax - new_ax);
							new_pos.y += (old_ay - new_ay);
							new_pos.z += (old_az - new_az);
							rot_changed = true;
						}
					}
				}

				/* Integrate vehicle rotation around world COM BEFORE hull/belly-pan collision resolution
				 * so angular motion never sweeps a corner back underground after floor resolution. */
				{
					real_matrix3x3 const &R_pre = body.transform.matrix3x3;
					float old_com_ox = R_pre.forward.i * body.center_of_mass.i + R_pre.left.i * body.center_of_mass.j + R_pre.up.i * body.center_of_mass.k;
					float old_com_oy = R_pre.forward.j * body.center_of_mass.i + R_pre.left.j * body.center_of_mass.j + R_pre.up.j * body.center_of_mass.k;
					float old_com_oz = R_pre.forward.k * body.center_of_mass.i + R_pre.left.k * body.center_of_mass.j + R_pre.up.k * body.center_of_mass.k;
					integrate_rotation_rodrigues(body.transform.matrix3x3, body.angular_velocity, dt);
					real_matrix3x3 const &R_post = body.transform.matrix3x3;
					float new_com_ox = R_post.forward.i * body.center_of_mass.i + R_post.left.i * body.center_of_mass.j + R_post.up.i * body.center_of_mass.k;
					float new_com_oy = R_post.forward.j * body.center_of_mass.i + R_post.left.j * body.center_of_mass.j + R_post.up.j * body.center_of_mass.k;
					float new_com_oz = R_post.forward.k * body.center_of_mass.i + R_post.left.k * body.center_of_mass.j + R_post.up.k * body.center_of_mass.k;
					new_pos.x += (old_com_ox - new_com_ox);
					new_pos.y += (old_com_oy - new_com_oy);
					new_pos.z += (old_com_oz - new_com_oz);
					veh_rot_integrated = true;
				}

				/* Refresh orientation & hull center offset after COM-pivoted rotation */
				real_matrix3x3 const &R_veh = body.transform.matrix3x3;
				real_vector3d const &up = R_veh.up;
				bool veh_flipped = (up.k < 0.35f);
				veh_unstable_pose = (fabsf(up.k) < 0.65f);

				float c_off_x = body.has_local_aabb
					? (R_veh.forward.i * body.local_aabb_center.i + R_veh.left.i * body.local_aabb_center.j + R_veh.up.i * body.local_aabb_center.k)
					: (veh_flipped ? 0.0f : (up.i * com_lift));
				float c_off_y = body.has_local_aabb
					? (R_veh.forward.j * body.local_aabb_center.i + R_veh.left.j * body.local_aabb_center.j + R_veh.up.j * body.local_aabb_center.k)
					: (veh_flipped ? 0.0f : (up.j * com_lift));
				float c_off_z = body.has_local_aabb
					? (R_veh.forward.k * body.local_aabb_center.i + R_veh.left.k * body.local_aabb_center.j + R_veh.up.k * body.local_aabb_center.k)
					: (veh_flipped ? 0.35f : (up.k * com_lift));
				if (dlen_sq > 1e-8f)
				{
					real_point3d old_c = { pos.x + c_off_x, pos.y + c_off_y, pos.z + c_off_z };
					real_vector3d move_c = { new_pos.x - pos.x, new_pos.y - pos.y, new_pos.z - pos.z };
					collision_result ccol = {};
					if (collision_test_vector(_collision_test_structure_geometry_flags | FLAG(_collision_test_front_facing_surfaces_bit),
						&old_c, &move_c, body.object_index, turret_idx, &ccol) &&
						is_finite_p3(ccol.point) && is_finite_v3(ccol.plane.n))
					{
						g_phys_collision_hits++;
						/* port: prevent wheeled vehicles (Warthog) from hovering ~0.5m above sand on spawn;
						 * keep tighter contact margin for wheeled suspension while preserving hover clearance. */
						float const c_sep = oh2_vehicle_contact_separation(veh_occupied, veh_has_suspension, veh_driver_power);
						new_pos.x = (ccol.point.x - c_off_x) + ccol.plane.n.i * c_sep;
						new_pos.y = (ccol.point.y - c_off_y) + ccol.plane.n.j * c_sep;
						new_pos.z = (ccol.point.z - c_off_z) + ccol.plane.n.k * c_sep;
						float vn = vel.i * ccol.plane.n.i + vel.j * ccol.plane.n.j + vel.k * ccol.plane.n.k;
						if (vn < 0.0f)
						{
							vel.i -= vn * ccol.plane.n.i;
							vel.j -= vn * ccol.plane.n.j;
							vel.k -= vn * ccol.plane.n.k;
						}
						if (ccol.plane.n.k > 0.55f) hit_ground = true;
						push_contact_point(hc, &body, &ccol, 0.0f, (vn < -1.8f) ? -vn : 0.0f);
					}
				}

				/* 2-iteration 14-point OBB hull perimeter solver (8 corners + 6 face centers) */
				if (body.has_local_aabb)
				{
					float const hx = body.local_aabb_half_extents.i;
					float const hy = body.local_aabb_half_extents.j;
					float const hz = body.local_aabb_half_extents.k;
					float const lpts[14][3] = {
						{  hx,  hy,  hz }, {  hx,  hy, -hz }, {  hx, -hy,  hz }, {  hx, -hy, -hz },
						{ -hx,  hy,  hz }, { -hx,  hy, -hz }, { -hx, -hy,  hz }, { -hx, -hy, -hz },
						{  hx, 0.0f, 0.0f }, { -hx, 0.0f, 0.0f },
						{ 0.0f,  hy, 0.0f }, { 0.0f, -hy, 0.0f },
						{ 0.0f, 0.0f,  hz }, { 0.0f, 0.0f, -hz }
					};
					float const inv_m1 = 1.0f / std::max<float>(1.0f, body.mass);
					real_matrix3x3 invI1;
					rotate_diag_tensor_to_world(R_veh, body.local_inv_inertia, &invI1);
					unsigned long const hull_flags = k_native_dynamic_body_collision_flags | FLAG(_collision_test_front_facing_surfaces_bit);
					float com_ox = R_veh.forward.i * body.center_of_mass.i + R_veh.left.i * body.center_of_mass.j + R_veh.up.i * body.center_of_mass.k;
					float com_oy = R_veh.forward.j * body.center_of_mass.i + R_veh.left.j * body.center_of_mass.j + R_veh.up.j * body.center_of_mass.k;
					float com_oz = R_veh.forward.k * body.center_of_mass.i + R_veh.left.k * body.center_of_mass.j + R_veh.up.k * body.center_of_mass.k;

					for (int hull_iter = 0; hull_iter < 2; hull_iter++)
					{
						real_point3d hull_c = { new_pos.x + c_off_x, new_pos.y + c_off_y, new_pos.z + c_off_z };
						real_point3d world_com = { new_pos.x + com_ox, new_pos.y + com_oy, new_pos.z + com_oz };
						for (int pi = 0; pi < 14; pi++)
						{
							real_vector3d ray = {
								R_veh.forward.i * lpts[pi][0] + R_veh.left.i * lpts[pi][1] + R_veh.up.i * lpts[pi][2],
								R_veh.forward.j * lpts[pi][0] + R_veh.left.j * lpts[pi][1] + R_veh.up.j * lpts[pi][2],
								R_veh.forward.k * lpts[pi][0] + R_veh.left.k * lpts[pi][1] + R_veh.up.k * lpts[pi][2]
							};
							float ray_len = sqrtf(ray.i * ray.i + ray.j * ray.j + ray.k * ray.k);
							if (ray_len < 0.05f) continue;
							collision_result hcol = {};
							if (!collision_test_vector(hull_flags, &hull_c, &ray, body.object_index, turret_idx, &hcol) ||
								hcol.t >= 0.999f || !is_finite_p3(hcol.point) || !is_finite_v3(hcol.plane.n))
							{
								continue;
							}
							if (hcol.object_index != NONE && object_get_ultimate_parent(hcol.object_index) == body.object_index)
								continue;
							real_vector3d const &n = hcol.plane.n;
							float rdotn = ray.i * n.i + ray.j * n.j + ray.k * n.k;
							if (rdotn >= -0.05f * ray_len) continue;
							float pw_x = hull_c.x + ray.i, pw_y = hull_c.y + ray.j, pw_z = hull_c.z + ray.k;
							float pen = -((pw_x - hcol.point.x) * n.i + (pw_y - hcol.point.y) * n.j + (pw_z - hcol.point.z) * n.k);
							if (!is_finite_f(pen) || pen <= 0.002f) continue;
							if (pen > 0.50f) pen = 0.50f;

							s_native_havok_body *other = NULL;
							if (hcol.object_index != NONE)
							{
								object_datum *oobj = object_try_and_get(hcol.object_index);
								if (oobj && oobj->object.havok_component_index != NONE)
								{
									s_native_havok_body *cand = get_native_body_by_hc_index(oobj->object.havok_component_index);
									if (cand && !cand->is_fixed && !cand->is_keyframed && !cand->is_character)
										other = cand;
								}
							}
							float inv_m2 = other ? (1.0f / std::max<float>(1.0f, other->mass)) : 0.0f;
							float inv_sum = inv_m1 + inv_m2;
							float w1 = (inv_sum > 1e-9f) ? (inv_m1 / inv_sum) : 1.0f;
							float w2 = (inv_sum > 1e-9f) ? (inv_m2 / inv_sum) : 0.0f;
							float push = pen + 0.002f;
							float p1 = push * w1;
							if (!veh_occupied && veh_driver_power <= 0.05f && n.k > 0.60f && !other)
							{
								/* Pure vertical separation on static sloped floors prevents parked vehicles from creeping downhill. */
								float pz = p1 / n.k;
								new_pos.z += pz;
								hull_c.z += pz;
								world_com.z += pz;
							}
							else
							{
								new_pos.x += n.i * p1; new_pos.y += n.j * p1; new_pos.z += n.k * p1;
								hull_c.x += n.i * p1;  hull_c.y += n.j * p1;  hull_c.z += n.k * p1;
								world_com.x += n.i * p1; world_com.y += n.j * p1; world_com.z += n.k * p1;
							}
							if (other)
							{
								float p2 = push * w2;
								other->transform.position.x -= n.i * p2;
								other->transform.position.y -= n.j * p2;
								other->transform.position.z -= n.k * p2;
								if (!other->active) object_set_at_rest(other->object_index, false);
								other->active = true;
							}

							real_vector3d r1 = { hcol.point.x - world_com.x, hcol.point.y - world_com.y, hcol.point.z - world_com.z };
							real_vector3d v1 = {
								vel.i + (body.angular_velocity.j * r1.k - body.angular_velocity.k * r1.j),
								vel.j + (body.angular_velocity.k * r1.i - body.angular_velocity.i * r1.k),
								vel.k + (body.angular_velocity.i * r1.j - body.angular_velocity.j * r1.i)
							};
							real_vector3d v2 = other ? other->linear_velocity : real_vector3d{ 0.0f, 0.0f, 0.0f };
							real_vector3d vrel = { v1.i - v2.i, v1.j - v2.j, v1.k - v2.k };
							float vn = vrel.i * n.i + vrel.j * n.j + vrel.k * n.k;
							float jn = 0.0f;
							if (vn < 0.0f)
							{
								real_vector3d rn = { r1.j * n.k - r1.k * n.j, r1.k * n.i - r1.i * n.k, r1.i * n.j - r1.j * n.i };
								real_vector3d invI_rn = {
									invI1.forward.i * rn.i + invI1.left.i * rn.j + invI1.up.i * rn.k,
									invI1.forward.j * rn.i + invI1.left.j * rn.j + invI1.up.j * rn.k,
									invI1.forward.k * rn.i + invI1.left.k * rn.j + invI1.up.k * rn.k
								};
								real_vector3d ang_v = {
									invI_rn.j * r1.k - invI_rn.k * r1.j,
									invI_rn.k * r1.i - invI_rn.i * r1.k,
									invI_rn.i * r1.j - invI_rn.j * r1.i
								};
								float ang_term = std::max<float>(0.0f, n.i * ang_v.i + n.j * ang_v.j + n.k * ang_v.k);
								float ang_scale = 1.0f;
								if (!veh_occupied && veh_driver_power <= 0.05f && !veh_unstable_pose)
								{
									if (fabsf(vn) < 1.5f) ang_scale = 0.0f;
									else if (n.k > 0.60f) ang_scale = 0.20f;
									else ang_scale = 0.50f;
								}
								float denom = std::max<float>(1e-6f, inv_m1 + inv_m2 + ang_term * ang_scale);
								float restit = oh2_vehicle_hull_restitution(vn, n.k);
								jn = -(1.0f + restit) * vn / denom;
								vel.i += n.i * (jn * inv_m1);
								vel.j += n.j * (jn * inv_m1);
								vel.k += n.k * (jn * inv_m1);
								if (!veh_occupied && veh_driver_power <= 0.05f && n.k > 0.60f && vel.k > 0.0f && vel.k < 0.25f)
								{
									vel.k = 0.0f;
								}
								body.angular_velocity.i += invI_rn.i * (jn * ang_scale);
								body.angular_velocity.j += invI_rn.j * (jn * ang_scale);
								body.angular_velocity.k += invI_rn.k * (jn * ang_scale);
								clamp_vector_len(body.angular_velocity, 16.0f);
								if (other)
								{
									other->linear_velocity.i -= n.i * (jn * inv_m2);
									other->linear_velocity.j -= n.j * (jn * inv_m2);
									other->linear_velocity.k -= n.k * (jn * inv_m2);
									clamp_vector_len(other->linear_velocity, 30.0f);
								}
								real_vector3d vt = { vrel.i - n.i * vn, vrel.j - n.j * vn, vrel.k - n.k * vn };
								float vt_len = sqrtf(vt.i * vt.i + vt.j * vt.j + vt.k * vt.k);
								if (vt_len > 0.05f)
								{
									float mu = oh2_vehicle_hull_friction(veh_frictionless, veh_occupied, veh_has_suspension, veh_flipped, n.k);
									float jt = std::min<float>(vt_len / denom, mu * jn);
									float tx = vt.i / vt_len, ty = vt.j / vt_len, tz = vt.k / vt_len;
									vel.i -= tx * (jt * inv_m1);
									vel.j -= ty * (jt * inv_m1);
									vel.k -= tz * (jt * inv_m1);
									if (other)
									{
										other->linear_velocity.i += tx * (jt * inv_m2);
										other->linear_velocity.j += ty * (jt * inv_m2);
										other->linear_velocity.k += tz * (jt * inv_m2);
									}
								}
							}
							if (n.k > 0.55f) hit_ground = true;
							push_contact_point(hc, &body, &hcol, 0.0f, oh2_vehicle_impact_accel(vn, jn, inv_m1));
							g_phys_collision_hits++;
						}
					}
				}

				if (!body.ignores_gravity)
				{
					float top_z = std::max<float>(pos.z, new_pos.z) + std::max<float>(0.65f, body.radius * 0.5f);
					float bot_z = std::min<float>(pos.z, new_pos.z) - 0.50f;
					real_point3d probe_start = { new_pos.x, new_pos.y, top_z };
					real_vector3d down = { 0.0f, 0.0f, bot_z - top_z };
					collision_result gcol;
					bool got_floor = collision_test_vector(k_native_dynamic_body_collision_flags, &probe_start, &down, body.object_index, turret_idx, &gcol) &&
						(gcol.object_index == NONE || object_get_ultimate_parent(gcol.object_index) != body.object_index) &&
						is_finite_p3(gcol.point) && gcol.plane.n.k > 0.55f && gcol.point.z <= probe_start.z - 0.02f;
					/* port: swept anti-tunnel recovery probe when falling past thin BSP/instanced floor seams */
					if (!got_floor && vel.k < -1.0f && pos.z > new_pos.z)
					{
						real_point3d sweep_from = { pos.x, pos.y, pos.z + 1.50f };
						real_vector3d sweep_vec = { new_pos.x - pos.x, new_pos.y - pos.y, (new_pos.z - 1.25f) - sweep_from.z };
						if (collision_test_vector(k_native_dynamic_body_collision_flags, &sweep_from, &sweep_vec, body.object_index, turret_idx, &gcol) &&
							(gcol.object_index == NONE || object_get_ultimate_parent(gcol.object_index) != body.object_index) &&
							is_finite_p3(gcol.point) && gcol.plane.n.k > 0.45f)
						{
							got_floor = true;
						}
					}
					if (got_floor)
					{
						/* Non-expanding center-bottom clearance prevents rotating OBB projections
						 * from jacking tilted vehicles upward into the sky (Warthog/Banshee scissor-jack fix).
						 * For hover vehicles (Ghost: veh_fp_count == 0 && veh_ag_count > 0), enforce a small
						 * positive clearance above sand so hulls never sink into terrain. */
						float min_belly_clear = body.has_local_aabb
							? oh2_vehicle_center_belly_clearance(
								body.local_aabb_center.k,
								body.local_aabb_half_extents.k,
								body.center_of_mass.k,
								veh_has_suspension,
								veh_flipped)
							: (veh_flipped ? 0.15f : floor_clearance);
						min_belly_clear = oh2_vehicle_effective_belly_clearance(
							min_belly_clear, veh_flipped, veh_fp_count, veh_ag_count, veh_occupied, veh_driver_power);
						float belly_z = gcol.point.z + min_belly_clear;
						if (new_pos.z < belly_z)
						{
							new_pos.z = belly_z;
							if (vel.k < 0.0f) vel.k = 0.0f;
							hit_ground = true;
							push_contact_point(hc, &body, &gcol, 0.0f, 0.0f);
						}
						else if (vel.k <= 0.35f && new_pos.z <= gcol.point.z + min_belly_clear + oh2_vehicle_ground_band(veh_has_suspension, veh_fp_count, veh_occupied, veh_driver_power))
						{
							hit_ground = true;
						}
						else if (vel.k > 0.35f || !hit_ground)
						{
							veh_airborne = true;
						}
					}
					else
					{
						if (vel.k > 0.35f || !hit_ground)
							veh_airborne = true;
					}
				}
				/* port: never let an unoccupied Warthog/vehicle balance vertically on its nose or side;
				 * apply a natural gravity-topple settling torque so it tips onto wheels or roof. */
				if (hit_ground && !veh_airborne && veh_unstable_pose && !veh_occupied)
				{
					float const tz = (R_veh.up.k >= 0.08f) ? 1.0f : ((R_veh.up.k <= -0.08f) ? -1.0f : ((R_veh.forward.k < 0.0f) ? -1.0f : 1.0f));
					real_vector3d axis = { R_veh.up.j * tz, -R_veh.up.i * tz, 0.0f };
					float ax_len = sqrtf(axis.i * axis.i + axis.j * axis.j);
					if (ax_len < 0.1f)
					{
						axis = R_veh.left;
						ax_len = sqrtf(axis.i * axis.i + axis.j * axis.j + axis.k * axis.k);
					}
					if (ax_len > 1e-4f)
					{
						float const sc = (8.5f * dt) / ax_len;
						body.angular_velocity.i += axis.i * sc;
						body.angular_velocity.j += axis.j * sc;
						body.angular_velocity.k += axis.k * sc;
						clamp_vector_len(body.angular_velocity, 12.0f);
					}
				}
				if (veh_flipped && hit_ground && !veh_unstable_pose)
				{
					float fd_lin = expf(-4.0f * dt);
					float fd_ang = expf(-5.0f * dt);
					vel.i *= fd_lin;
					vel.j *= fd_lin;
					body.angular_velocity.i *= fd_ang;
					body.angular_velocity.j *= fd_ang;
					body.angular_velocity.k *= fd_ang;
				}
			}
			else
			{
				if (dlen_sq > 1e-8f)
				{
					collision_result col;
					if (collision_test_vector(k_native_dynamic_body_collision_flags, &pos, &delta, body.object_index, NONE, &col) &&
						is_finite_p3(col.point) && is_finite_v3(col.plane.n))
					{
						g_phys_collision_hits++;
						float sep = (col.plane.n.k > 0.65f) ? floor_clearance : wall_clearance;
						new_pos.x = col.point.x + col.plane.n.i * sep;
						new_pos.y = col.point.y + col.plane.n.j * sep;
						new_pos.z = col.point.z + col.plane.n.k * sep;
						float vn = vel.i * col.plane.n.i + vel.j * col.plane.n.j + vel.k * col.plane.n.k;
						if (vn < 0.0f)
						{
							/* 3D Havok-parity rigid-body impact with r x J angular torque & material restitution */
							real_point3d local_com = { body.center_of_mass.i, body.center_of_mass.j, body.center_of_mass.k };
							real_point3d wcom = {};
							matrix4x3_transform_point(&body.transform, &local_com, &wcom);
							oh2_hk_vec3 r_arm = { col.point.x - wcom.x, col.point.y - wcom.y, col.point.z - wcom.z };
							float rlen_sq = r_arm.x * r_arm.x + r_arm.y * r_arm.y + r_arm.z * r_arm.z;
							float max_r = std::max<float>(0.25f, body.radius * 1.25f);
							if (rlen_sq > max_r * max_r)
							{
								float rs = max_r / sqrtf(rlen_sq);
								r_arm.x *= rs; r_arm.y *= rs; r_arm.z *= rs;
							}
							float inv_m = (body.mass > 0.05f) ? (1.0f / body.mass) : 0.01f;
							float inv_ix = (body.local_inv_inertia.forward.i > 0.0f) ? body.local_inv_inertia.forward.i : (inv_m * 3.0f);
							float inv_iy = (body.local_inv_inertia.left.j > 0.0f) ? body.local_inv_inertia.left.j : (inv_m * 3.0f);
							float inv_iz = (body.local_inv_inertia.up.k > 0.0f) ? body.local_inv_inertia.up.k : (inv_m * 3.0f);
							oh2_prop_impact_result imp = {};
							oh2_prop_solve_impact_3d(
								{ vel.i, vel.j, vel.k },
								{ body.angular_velocity.i, body.angular_velocity.j, body.angular_velocity.k },
								r_arm,
								{ col.plane.n.i, col.plane.n.j, col.plane.n.k },
								inv_m, inv_ix, inv_iy, inv_iz,
								body.restitution,
								0.48f,
								&imp);
							vel.i = imp.new_vel.x;
							vel.j = imp.new_vel.y;
							vel.k = imp.new_vel.z;
							body.angular_velocity.i = imp.new_omega.x;
							body.angular_velocity.j = imp.new_omega.y;
							body.angular_velocity.k = imp.new_omega.z;
							clamp_vector_len(body.angular_velocity, 12.0f);
							rot_changed = true;
						}
						if (col.plane.n.k > 0.7f)
						{
							hit_ground = true;
							float gf = expf(-4.875f * dt);
							vel.i *= gf;
							vel.j *= gf;
							if (fabsf(vel.k) < 0.2f) vel.k = 0.0f;
							real_vector3d cvel = {};
							c_havok_component::e_conveyor_belt_state cstate = c_havok_component::_conveyor_belt_state_none;
							if (resolve_conveyor_from_collision(col, &cvel, &cstate))
							{
								body.rigid_body_slot.m_conveyor_belt_state = (char)cstate;
								float _cv4[4] = { cvel.i, cvel.j, cvel.k, 0.0f }; memcpy(&body.rigid_body_slot.m_conveyor_belt_velocity, _cv4, sizeof(_cv4));
								if (cstate == c_havok_component::_conveyor_belt_state_moving && !hc->automatic_conveyor_motion_disabled())
								{
									float blend = std::min<float>(0.5f, 6.0f * dt);
									vel.i += (cvel.i - vel.i) * blend;
									vel.j += (cvel.j - vel.j) * blend;
									body.active = true;
								}
							}
						}
						float dv = std::max<float>(0.0f, -(actual_pre_vel.i * col.plane.n.i + actual_pre_vel.j * col.plane.n.j + actual_pre_vel.k * col.plane.n.k));
						push_contact_point(hc, &body, &col, 0.0f, dv);
					}
					else
					{
						new_pos.x += delta.i;
						new_pos.y += delta.j;
						new_pos.z += delta.k;
					}
				}

				/* Downward floor probe using world-oriented bottom clearance (prevents floating crates). */
				if (!hit_ground && !body.ignores_gravity)
				{
					float probe_up = std::max<float>(0.15f, body.center_of_mass.k);
					real_point3d probe_start = { new_pos.x, new_pos.y, new_pos.z + probe_up };
					float probe_len = probe_up + floor_clearance + 0.08f;
					real_vector3d down = { 0.0f, 0.0f, -probe_len };
					collision_result gcol;
					if (collision_test_vector(k_native_dynamic_body_collision_flags, &probe_start, &down, body.object_index, NONE, &gcol) &&
						is_finite_p3(gcol.point) && gcol.plane.n.k > 0.65f && gcol.point.z <= probe_start.z - 0.02f)
					{
						float min_z = gcol.point.z + floor_clearance;
						if (new_pos.z < min_z)
						{
							new_pos.z = min_z;
							if (vel.k < 0.0f) vel.k = 0.0f;
							hit_ground = true;
							real_vector3d cvel = {};
							c_havok_component::e_conveyor_belt_state cstate = c_havok_component::_conveyor_belt_state_none;
							if (resolve_conveyor_from_collision(gcol, &cvel, &cstate))
							{
								body.rigid_body_slot.m_conveyor_belt_state = (char)cstate;
								float _cv4[4] = { cvel.i, cvel.j, cvel.k, 0.0f }; memcpy(&body.rigid_body_slot.m_conveyor_belt_velocity, _cv4, sizeof(_cv4));
								if (cstate == c_havok_component::_conveyor_belt_state_moving && !hc->automatic_conveyor_motion_disabled())
								{
									float blend = std::min<float>(0.5f, 6.0f * dt);
									vel.i += (cvel.i - vel.i) * blend;
									vel.j += (cvel.j - vel.j) * blend;
									body.active = true;
								}
							}
							float dv = std::max<float>(0.0f, -(actual_pre_vel.i * gcol.plane.n.i + actual_pre_vel.j * gcol.plane.n.j + actual_pre_vel.k * gcol.plane.n.k));
							push_contact_point(hc, &body, &gcol, 0.0f, (body.on_ground && dv < 0.5f) ? 0.0f : dv);
						}
					}
				}
			}

			if (hit_ground && !body.is_vehicle)
			{
				/* Surface friction & rolling drag so debris/rocks/vehicle chunks settle instead of sliding forever. */
				float g_drag = expf(-5.5f * dt);
				float a_drag = expf(-6.5f * dt);
				vel.i *= g_drag;
				vel.j *= g_drag;
				float hspd = sqrtf(vel.i * vel.i + vel.j * vel.j);
				float coulomb = 6.0f * dt;
				if (hspd <= coulomb)
				{
					vel.i = 0.0f;
					vel.j = 0.0f;
				}
				else
				{
					float scale = (hspd - coulomb) / hspd;
					vel.i *= scale;
					vel.j *= scale;
				}
				body.angular_velocity.i *= a_drag;
				body.angular_velocity.j *= a_drag;
				body.angular_velocity.k *= a_drag;
				if (sqrtf(vel.i * vel.i + vel.j * vel.j) < 0.08f && fabsf(vel.k) < 0.15f)
				{
					vel.i = vel.j = 0.0f;
				}
				if (body.angular_velocity.i * body.angular_velocity.i + body.angular_velocity.j * body.angular_velocity.j + body.angular_velocity.k * body.angular_velocity.k < 0.15f * 0.15f)
				{
					body.angular_velocity.i = body.angular_velocity.j = body.angular_velocity.k = 0.0f;
				}
			}
			float lin_damp = expf(-body.linear_damping * dt);
			float ang_damp = expf(-body.angular_damping * dt);
			vel.i *= lin_damp;
			vel.j *= lin_damp;
			vel.k *= lin_damp;
			body.angular_velocity.i *= ang_damp;
			body.angular_velocity.j *= ang_damp;
			body.angular_velocity.k *= ang_damp;
			clamp_vector_len(body.angular_velocity, body.is_vehicle ? 50.0f : 12.0f);

			float speed_sq = vel.i * vel.i + vel.j * vel.j + vel.k * vel.k;
			float ang_sq = body.angular_velocity.i * body.angular_velocity.i + body.angular_velocity.j * body.angular_velocity.j + body.angular_velocity.k * body.angular_velocity.k;
			/* Never auto-sleep active/occupied vehicles so Banshees, Ghosts, and Warthogs respond continuously.
			 * For parked unoccupied vehicles, apply strong ground friction/drag and settle cleanly to rest. */
			if (body.is_vehicle && !veh_occupied && veh_driver_power <= 0.05f && hit_ground && !veh_airborne && vel.k <= 0.35f)
			{
				if (veh_fp_count == 0 || speed_sq < 2.25f)
				{
					/* Unoccupied parked vehicle (hover or wheeled parking brake): strong friction, slope lock, and bounce clamp. */
					float g_drag = expf(-7.5f * dt);
					float a_drag = expf(-9.5f * dt);
					vel.i *= g_drag;
					vel.j *= g_drag;
					float hspd = sqrtf(vel.i * vel.i + vel.j * vel.j);
					float coulomb = 5.5f * dt;
					if (hspd <= coulomb) { vel.i = 0.0f; vel.j = 0.0f; }
					else { float sc = (hspd - coulomb) / hspd; vel.i *= sc; vel.j *= sc; }
					if (vel.k > 0.0f && vel.k < 0.35f) vel.k = 0.0f;
					if (speed_sq < 0.36f)
					{
						vel.i = 0.0f;
						vel.j = 0.0f;
						vel.k = (vel.k < -0.35f) ? vel.k : 0.0f;
						new_pos.x = pos.x;
						new_pos.y = pos.y;
					}
					if (!veh_unstable_pose)
					{
						body.angular_velocity.i *= a_drag;
						body.angular_velocity.j *= a_drag;
						body.angular_velocity.k *= a_drag;
					}
				}
				speed_sq = vel.i * vel.i + vel.j * vel.j + vel.k * vel.k;
				ang_sq = body.angular_velocity.i * body.angular_velocity.i + body.angular_velocity.j * body.angular_velocity.j + body.angular_velocity.k * body.angular_velocity.k;
			}
			/* Rotate non-vehicle props around world center of mass so non-zero COM offsets never sweep the origin through the ground.
			 * Vehicles already rotated around COM before hull/belly resolution above. */
			if (!veh_rot_integrated)
			{
				real_matrix3x3 const &R_pre = body.transform.matrix3x3;
				float old_com_ox = R_pre.forward.i * body.center_of_mass.i + R_pre.left.i * body.center_of_mass.j + R_pre.up.i * body.center_of_mass.k;
				float old_com_oy = R_pre.forward.j * body.center_of_mass.i + R_pre.left.j * body.center_of_mass.j + R_pre.up.j * body.center_of_mass.k;
				float old_com_oz = R_pre.forward.k * body.center_of_mass.i + R_pre.left.k * body.center_of_mass.j + R_pre.up.k * body.center_of_mass.k;
				integrate_rotation_rodrigues(body.transform.matrix3x3, body.angular_velocity, dt);
				real_matrix3x3 const &R_post = body.transform.matrix3x3;
				float new_com_ox = R_post.forward.i * body.center_of_mass.i + R_post.left.i * body.center_of_mass.j + R_post.up.i * body.center_of_mass.k;
				float new_com_oy = R_post.forward.j * body.center_of_mass.i + R_post.left.j * body.center_of_mass.j + R_post.up.j * body.center_of_mass.k;
				float new_com_oz = R_post.forward.k * body.center_of_mass.i + R_post.left.k * body.center_of_mass.j + R_post.up.k * body.center_of_mass.k;
				new_pos.x += (old_com_ox - new_com_ox);
				new_pos.y += (old_com_oy - new_com_oy);
				new_pos.z += (old_com_oz - new_com_oz);
			}
			float sleep_thr_sq = (body.is_vehicle && !veh_has_suspension) ? (0.10f * 0.10f) : (0.04f * 0.04f);
			if (hit_ground && !veh_airborne && !veh_occupied && veh_driver_power <= 0.05f && veh_aligned_with_ground && !veh_unstable_pose && speed_sq < sleep_thr_sq && ang_sq < sleep_thr_sq)
			{
				vel.i = vel.j = vel.k = 0.0f;
				body.angular_velocity.i = body.angular_velocity.j = body.angular_velocity.k = 0.0f;
				body.active = false;
				object_set_at_rest(body.object_index, true);
			}
		}
		else
		{
			/* Character horizontal swept slide + knee-only stair step-up + 5-point foot support + ceiling check.
			 * Cancels Halo 2's ground adhesion vector (-0.234 * ground_plane) along the supporting surface normal
			 * so idle bipeds never drift downhill on sloped floors or ramps. */
			clamp_vector_len(vel, 25.0f);
			e_object_type otype = (e_object_type)object_get_type(body.object_index);
			bool char_is_dead = obj->object.damage_flags.test(_object_dead_bit);
			bool no_throttle = false;
			bool in_user_anim = false;
			float crouch_t = 0.0f;
			bool is_player_phys = false;
			if (otype == _object_type_biped)
			{
				biped_datum const *bip = (biped_datum const *)obj;
				if (bip->biped.physics.get_mode() == c_character_physics_component::_mode_dead)
					char_is_dead = true;
				biped_definition const *bdef = (biped_definition const *)tag_get(OBJECT_DEFINITION_TAG, obj->definition_index);
				is_player_phys = (bdef && bdef->biped.physics.flags.test(s_character_physics_definition::_use_player_physics_bit));
				c_animation_manager const *am = (c_animation_manager const *)OBJECT_HEADER_BLOCK_GET(body.object_index, obj, &obj->object.animation_manager);
				in_user_anim = (am && am->valid() && am->get_state_name() == _string_id_user_animation);
				float t2 = bip->unit.throttle.i * bip->unit.throttle.i + bip->unit.throttle.j * bip->unit.throttle.j;
				no_throttle = !in_user_anim && (t2 < 0.0025f);
				crouch_t = std::min<float>(1.0f, std::max<float>(0.0f, bip->unit.crouch));
			}

			if (char_is_dead)
			{
				/* Dead bipeds rely on Havok to integrate gravity (character_physics_mode_dead.cpp never does). */
				if (!body.ignores_gravity)
				{
					vel.k -= gravity * dt;
				}
				clamp_vector_len(vel, 25.0f);
			}
			else if (body.on_ground)
			{
				/* Only strip downward adhesion velocity without creating an artificial uphill jump impulse. */
				if (vel.k < 0.0f)
				{
					float vn = vel.i * body.ground_normal.i + vel.j * body.ground_normal.j + vel.k * body.ground_normal.k;
					if (vn < 0.0f)
					{
						vel.i -= vn * body.ground_normal.i;
						vel.j -= vn * body.ground_normal.j;
						vel.k -= vn * body.ground_normal.k;
					}
					if (vel.k > 0.0f && actual_pre_vel.k <= 0.65f) vel.k = 0.0f;
				}
				bool in_local_phys = obj->object.physics_flags.test(_object_in_local_physics_bit) ||
					obj->object.physics_flags.test(_object_was_in_local_physics_bit);
				if (no_throttle && !in_local_phys && !in_user_anim)
				{
					float hspd = sqrtf(vel.i * vel.i + vel.j * vel.j);
					if (hspd < 0.55f)
					{
						float coulomb = 8.0f * dt;
						float idle_deadband = is_player_phys ? 0.16f : 0.16f;
						if (hspd <= coulomb || hspd < idle_deadband)
						{
							vel.i = 0.0f;
							vel.j = 0.0f;
						}
						else
						{
							float sc = (hspd - coulomb) / hspd;
							vel.i *= sc;
							vel.j *= sc;
						}
					}
				}
			}

			/* Separate static triangle-mesh character sweeps from living biped collision so walking
			 * bipeds never snag on protruding limbs/weapons or step onto another biped's foot. */
			unsigned long const char_flags = char_is_dead
				? k_native_dynamic_body_collision_flags
				: k_native_character_static_flags;
			float r = body.radius;
			if (!is_finite_f(r) || r < 0.18f) r = 0.25f;
			if (r > 0.45f) r = 0.45f;
			float h_stand = (is_finite_f(body.height_standing) && body.height_standing > 0.30f) ? body.height_standing : 0.70f;
			float h_crouch = (is_finite_f(body.height_crouching) && body.height_crouching > 0.25f) ? body.height_crouching : 0.50f;
			float h = h_stand + (h_crouch - h_stand) * crouch_t;
			float const step_h = char_is_dead ? 0.0f : 0.18f;
			float const knee_z = 0.16f;
			float const waist_z = h * 0.50f;
			float const shin_z = std::min<float>(waist_z - 0.04f, step_h + 0.09f);
			float const head_z = std::max<float>(waist_z + 0.05f, h - 0.08f);

			real_point3d cur_pos = pos;
			float rem_x = vel.i * dt;
			float rem_y = vel.j * dt;

			/* Classic Halo 2 superbounce crouch-load latch under low ceilings/wedges (--xbox-authentic or opt-in) */
			port_config const *sb_cfg = port_get_config();
			bool const superbounce_on = (sb_cfg && (sb_cfg->classic_superbounce || sb_cfg->xbox_authentic));
			if (!superbounce_on)
			{
				body.crouch_loaded = false;
			}
			else if (is_player_phys && !char_is_dead && body.on_ground && crouch_t > 0.75f && !body.crouch_loaded)
			{
				real_vector3d const ceil_probes[5] = {
					{ 0.0f, 0.0f, (h_stand + 0.05f) - waist_z },
					{ r * 0.45f, 0.0f, (h_stand + 0.05f) - waist_z },
					{ -r * 0.45f, 0.0f, (h_stand + 0.05f) - waist_z },
					{ 0.0f, r * 0.45f, (h_stand + 0.05f) - waist_z },
					{ 0.0f, -r * 0.45f, (h_stand + 0.05f) - waist_z }
				};
				real_point3d ceil_start = { cur_pos.x, cur_pos.y, cur_pos.z + waist_z };
				for (int ci = 0; ci < 5; ci++)
				{
					collision_result ccol;
					if (collision_test_vector(char_flags, &ceil_start, &ceil_probes[ci], body.object_index, NONE, &ccol) &&
						is_finite_p3(ccol.point) && is_finite_v3(ccol.plane.n) && ccol.plane.n.k < -0.15f)
					{
						body.crouch_loaded = true;
						port_log("[SUPERBOUNCE] crouch-loaded under ceiling/wedge (obj=%ld, nk=%.2f)", body.object_index, ccol.plane.n.k);
						break;
					}
				}
			}

			/* Exact collision_test_point flags used by unit_calculate_is_in_illegal_position (units.cpp:3958) */
			unsigned long const illegal_test_flags =
				FLAG(_collision_test_structure_bit) |
				FLAG(_collision_test_instanced_geometry_bit) |
				FLAG(_collision_test_front_facing_surfaces_bit) |
				FLAG(_collision_test_ignore_invisible_surfaces_bit) |
				FLAG(_collision_test_allow_early_out_bit);
			real_point3d old_waist = { pos.x, pos.y, pos.z + waist_z };
			bool old_in_solid = collision_test_point(illegal_test_flags, &old_waist, body.object_index, body.object_index);
			struct s_pending_wall_contact { collision_result col; float dv; };
			s_pending_wall_contact pending_walls[3];
			int pending_wall_count = 0;

			for (int iter = 0; iter < 3; iter++)
			{
				float rem_len = sqrtf(rem_x * rem_x + rem_y * rem_y);
				if (rem_len < 1e-5f) break;
				float dx = rem_x / rem_len;
				float dy = rem_y / rem_len;
				float px = -dy;
				float py = dx;
				float cast_len = rem_len + r;
				real_vector3d hray = { dx * cast_len, dy * cast_len, 0.0f };
				float const lane_offs[3] = { 0.0f, r * 0.50f, -r * 0.50f };

				auto cast_lanes = [&](float z_off, collision_result &out_col) -> bool
				{
					bool hit = false;
					float best_t = 2.0f;
					for (int li = 0; li < 3; li++)
					{
						real_point3d s = { cur_pos.x + px * lane_offs[li], cur_pos.y + py * lane_offs[li], cur_pos.z + z_off };
						collision_result c;
						if (collision_test_vector(char_flags, &s, &hray, body.object_index, NONE, &c) &&
							is_finite_p3(c.point) && is_finite_v3(c.plane.n) && c.plane.n.k <= 0.65f)
						{
							if (!hit || c.t < best_t)
							{
								hit = true;
								best_t = c.t;
								out_col = c;
							}
						}
					}
					return hit;
				};

				collision_result kcol = {}, scol_shin = {}, wcol = {}, hcol = {};
				bool knee_hit = cast_lanes(knee_z, kcol);
				bool shin_hit = cast_lanes(shin_z, scol_shin);
				bool waist_hit = cast_lanes(waist_z, wcol);
				bool head_hit = cast_lanes(head_z, hcol);

				/* Allow smooth stair/curb step-up ONLY when knee hits while shin, waist, head, and step height are all clear.
				 * Low tables/carts (e.g. equipment_cart height ~0.312) trigger shin_hit and stay solid. */
				if (knee_hit && !shin_hit && !waist_hit && !head_hit && body.on_ground && !char_is_dead)
				{
					collision_result step_col = {};
					bool step_hit = cast_lanes(step_h + 0.08f, step_col);
					if (!step_hit || step_col.t > kcol.t + 0.08f)
					{
						knee_hit = false;
					}
				}

				bool blocked = false;
				float best_d = cast_len + 1.0f;
				collision_result best_col = {};
				auto consider = [&](bool hflag, collision_result const &c) {
					if (!hflag) return;
					float d = c.t * cast_len;
					if (d < best_d) { best_d = d; best_col = c; blocked = true; }
				};
				consider(knee_hit, kcol);
				consider(shin_hit, scol_shin);
				consider(waist_hit, wcol);
				consider(head_hit, hcol);

				if (!blocked)
				{
					cur_pos.x += rem_x;
					cur_pos.y += rem_y;
					break;
				}

				g_phys_collision_hits++;
				float move_d = std::max<float>(0.0f, best_d - r - 0.01f);
				cur_pos.x += dx * move_d;
				cur_pos.y += dy * move_d;
				float w_dv = std::max<float>(0.0f, -(actual_pre_vel.i * best_col.plane.n.i + actual_pre_vel.j * best_col.plane.n.j + actual_pre_vel.k * best_col.plane.n.k));
				if (pending_wall_count < 3)
				{
					pending_walls[pending_wall_count].col = best_col;
					pending_walls[pending_wall_count].dv = (w_dv < 0.5f) ? 0.0f : w_dv;
					pending_wall_count++;
				}

				float left_x = rem_x - dx * move_d;
				float left_y = rem_y - dy * move_d;
				float nx = best_col.plane.n.i;
				float ny = best_col.plane.n.j;
				float nlen = sqrtf(nx * nx + ny * ny);
				if (nlen > 0.001f)
				{
					nx /= nlen;
					ny /= nlen;
					float rdot = left_x * nx + left_y * ny;
					if (rdot < 0.0f)
					{
						left_x -= rdot * nx;
						left_y -= rdot * ny;
					}
					float vdot = vel.i * nx + vel.j * ny;
					if (vdot < 0.0f)
					{
						vel.i -= vdot * nx;
						vel.j -= vdot * ny;
					}
				}
				else
				{
					left_x = left_y = 0.0f;
				}
				rem_x = left_x;
				rem_y = left_y;
			}

			/* Analytic living biped-vs-biped vertical capsule slide, safe separation, and bump tracking.
			 * Replaces jagged biped mesh raycasts so AI bipeds glide past allies cleanly without stuttering. */
			long bumped_biped_index = NONE;
			real_vector3d bumped_biped_normal = { 1.0f, 0.0f, 0.0f };
			float best_biped_push = -1.0f;
			if (!char_is_dead && otype == _object_type_biped && obj->object.parent_object_index == NONE)
			{
				biped_datum const *self_bip = (biped_datum const *)obj;
				bool self_passthrough = self_bip->biped.flags.test(_biped_movement_passes_through_bipeds_bit);
				if (!self_passthrough)
				{
					for (long oj = 0; oj < c_havok_component::k_maximum_havok_component_count; oj++)
					{
						s_native_havok_body const &other = g_native_bodies[oj];
						if (!other.in_use || !other.is_character || other.object_index == NONE || other.object_index == body.object_index)
							continue;
						object_datum *other_obj = object_try_and_get(other.object_index);
						if (!other_obj || object_get_type(other.object_index) != _object_type_biped)
							continue;
						if (other_obj->object.parent_object_index != NONE ||
							other_obj->object.flags.test(_object_hidden_bit) ||
							other_obj->object.damage_flags.test(_object_dead_bit))
							continue;
						biped_datum const *other_bip = (biped_datum const *)other_obj;
						if (other_bip->biped.physics.get_mode() == c_character_physics_component::_mode_dead ||
							other_bip->biped.flags.test(_biped_movement_passes_through_bipeds_bit))
							continue;

						real_point3d other_pos;
						object_get_origin(other.object_index, &other_pos);
						if (!is_finite_p3(other_pos)) continue;

						float other_r = other.radius;
						if (!is_finite_f(other_r) || other_r < 0.18f) other_r = 0.25f;
						if (other_r > 0.45f) other_r = 0.45f;
						float other_h = (is_finite_f(other.height_standing) && other.height_standing > 0.30f) ? other.height_standing : 0.70f;
						float other_hc = (is_finite_f(other.height_crouching) && other.height_crouching > 0.25f) ? other.height_crouching : 0.50f;
						float other_ct = std::min<float>(1.0f, std::max<float>(0.0f, other_bip->unit.crouch));
						other_h = other_h + (other_hc - other_h) * other_ct;

						float bnx = 0.0f, bny = 0.0f, bpush = 0.0f;
						if (oh2_biped_capsule_slide(
							cur_pos.x, cur_pos.y, cur_pos.z, h, r,
							other_pos.x, other_pos.y, other_pos.z, other_h, other_r,
							&vel.i, &vel.j, &bnx, &bny, &bpush))
						{
							if (bpush > 0.001f)
							{
								real_point3d cand = { cur_pos.x + bnx * bpush, cur_pos.y + bny * bpush, cur_pos.z };
								real_point3d cand_w = { cand.x, cand.y, cand.z + waist_z };
								if (!collision_test_point(illegal_test_flags, &cand_w, body.object_index, body.object_index))
								{
									cur_pos.x = cand.x;
									cur_pos.y = cand.y;
								}
							}
							if (bpush > best_biped_push)
							{
								best_biped_push = bpush;
								bumped_biped_index = other.object_index;
								bumped_biped_normal.i = bnx;
								bumped_biped_normal.j = bny;
								bumped_biped_normal.k = 0.0f;
							}
						}
					}
				}
			}

			/* Vertical sweep & 9-point radial foot support probe (center + 4 cardinal + 4 diagonal).
			 * Airborne landing probe uses tighter radius (< k_maximum_airborne_contact_point_distance = 0.10f)
			 * so bipeds hanging off a ledge never snag with vel.k=0 while staying in falling animation. */
			float foot_off = r * 0.65f;
			float diag_off = foot_off * 0.70710678f;
			float const foot_dx[9] = { 0.0f, foot_off, -foot_off, 0.0f, 0.0f, diag_off, -diag_off, diag_off, -diag_off };
			float const foot_dy[9] = { 0.0f, 0.0f, 0.0f, foot_off, -foot_off, diag_off, diag_off, -diag_off, -diag_off };
			float air_off = std::min<float>(r * 0.35f, 0.085f);
			float air_diag = air_off * 0.70710678f;
			float const air_dx[9] = { 0.0f, air_off, -air_off, 0.0f, 0.0f, air_diag, -air_diag, air_diag, -air_diag };
			float const air_dy[9] = { 0.0f, 0.0f, 0.0f, air_off, -air_off, air_diag, air_diag, -air_diag, -air_diag };
			bool pushed_ground_contact = false;

			auto push_centered_ground = [&](collision_result const &gcol, float g_dv)
			{
				collision_result g_push = gcol;
				g_push.point = cur_pos;
				push_contact_point(hc, &body, &g_push, 0.0f, g_dv);
				pushed_ground_contact = true;
				real_vector3d cvel = {};
				c_havok_component::e_conveyor_belt_state cstate = c_havok_component::_conveyor_belt_state_none;
				if (resolve_conveyor_from_collision(gcol, &cvel, &cstate))
				{
					body.rigid_body_slot.m_conveyor_belt_state = (char)cstate;
					float _cv4[4] = { cvel.i, cvel.j, cvel.k, 0.0f }; memcpy(&body.rigid_body_slot.m_conveyor_belt_velocity, _cv4, sizeof(_cv4));
				}
			};

			if (char_is_dead)
			{
				if (vel.k > 0.05f)
				{
					real_point3d ceil_start = { cur_pos.x, cur_pos.y, cur_pos.z + waist_z };
					float up_len = vel.k * dt + (h - waist_z);
					real_vector3d up_vec = { 0.0f, 0.0f, up_len };
					collision_result ucol;
					if (collision_test_vector(char_flags, &ceil_start, &up_vec, body.object_index, NONE, &ucol) &&
						is_finite_p3(ucol.point) && is_finite_v3(ucol.plane.n) && ucol.plane.n.k < -0.3f)
					{
						float max_z = ucol.point.z - h - 0.01f;
						cur_pos.z = std::min<float>(cur_pos.z + vel.k * dt, std::max<float>(cur_pos.z, max_z));
						vel.k = 0.0f;
					}
					else
					{
						cur_pos.z += vel.k * dt;
					}
					hit_ground = false;
					body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;
					body.active = true;
				}
				else
				{
					/* Center-only probe against static/solid geometry (no bipeds) and never snap upward > 0.02f. */
					float fall_d = fabsf(vel.k * dt);
					real_point3d probe_start = { cur_pos.x, cur_pos.y, cur_pos.z + 0.12f };
					real_vector3d probe_vec = { 0.0f, 0.0f, -(0.12f + fall_d + 0.06f) };
					collision_result gcol;
					if (collision_test_vector(char_flags, &probe_start, &probe_vec, body.object_index, NONE, &gcol) &&
						is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) &&
						gcol.plane.n.k > 0.55f &&
						gcol.point.z <= cur_pos.z + 0.02f &&
						((cur_pos.z + vel.k * dt <= gcol.point.z + 0.02f) ||
						(body.on_ground && gcol.point.z >= cur_pos.z - 0.12f)))
					{
						cur_pos.z = gcol.point.z;
						if (vel.k < 0.0f) vel.k = 0.0f;
						if (vel.i * vel.i + vel.j * vel.j < 0.04f * 0.04f)
						{
							vel.i = 0.0f;
							vel.j = 0.0f;
						}
						else
						{
							float df = expf(-3.83f * dt);
							vel.i *= df;
							vel.j *= df;
						}
						hit_ground = true;
						body.ground_normal = gcol.plane.n;
						float g_dv = std::max<float>(0.0f, -(actual_pre_vel.i * gcol.plane.n.i + actual_pre_vel.j * gcol.plane.n.j + actual_pre_vel.k * gcol.plane.n.k));
						push_centered_ground(gcol, (g_dv < 0.5f) ? 0.0f : g_dv);
					}
					else
					{
						cur_pos.z += vel.k * dt;
						hit_ground = false;
						body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;
						body.active = true;
					}
				}
			}
			else if (vel.k > 0.65f || (!body.on_ground && vel.k > 0.05f))
			{
				real_point3d ceil_start = { cur_pos.x, cur_pos.y, cur_pos.z + waist_z };
				float up_len = vel.k * dt + (h - waist_z);
				real_vector3d up_vec = { 0.0f, 0.0f, up_len };
				collision_result ucol;
				if (collision_test_vector(char_flags, &ceil_start, &up_vec, body.object_index, NONE, &ucol) &&
					is_finite_p3(ucol.point) && is_finite_v3(ucol.plane.n) && ucol.plane.n.k < -0.3f)
				{
					float max_z = ucol.point.z - h - 0.01f;
					cur_pos.z = std::min<float>(cur_pos.z + vel.k * dt, std::max<float>(cur_pos.z, max_z));
					vel.k = 0.0f;
				}
				else
				{
					cur_pos.z += vel.k * dt;
				}
				hit_ground = false;
				body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;
			}
			else if (body.on_ground)
			{
				real_vector3d probe_vec = { 0.0f, 0.0f, -(step_h + 0.28f) };
				bool found = false;
				collision_result best_gcol = {};
				bool center_found = false;
				collision_result center_gcol = {};
				float horiz_speed_sq = vel.i * vel.i + vel.j * vel.j;
				{
					real_point3d probe_start = { cur_pos.x, cur_pos.y, cur_pos.z + step_h + 0.10f };
					collision_result gcol;
					if (collision_test_vector(char_flags, &probe_start, &probe_vec, body.object_index, NONE, &gcol) &&
						is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) &&
						gcol.plane.n.k > 0.55f && gcol.point.z <= cur_pos.z + step_h + 0.05f)
					{
						center_found = true;
						center_gcol = gcol;
						found = true;
						best_gcol = gcol;
					}
				}
				if (center_found)
				{
					if (oh2_biped_should_use_radial_foot_probe(true, center_gcol.plane.n.k, horiz_speed_sq))
					{
						for (int fi = 1; fi < 9; fi++)
						{
							real_point3d probe_start = { cur_pos.x + foot_dx[fi], cur_pos.y + foot_dy[fi], cur_pos.z + step_h + 0.10f };
							collision_result gcol;
							if (collision_test_vector(char_flags, &probe_start, &probe_vec, body.object_index, NONE, &gcol) &&
								is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) &&
								gcol.plane.n.k > 0.80f &&
								gcol.point.z <= cur_pos.z + step_h &&
								gcol.point.z <= center_gcol.point.z + 0.09f &&
								gcol.point.z > best_gcol.point.z)
							{
								best_gcol = gcol;
							}
						}
					}
				}
				else
				{
					for (int fi = 1; fi < 9; fi++)
					{
						real_point3d probe_start = { cur_pos.x + foot_dx[fi], cur_pos.y + foot_dy[fi], cur_pos.z + step_h + 0.10f };
						collision_result gcol;
						if (collision_test_vector(char_flags, &probe_start, &probe_vec, body.object_index, NONE, &gcol) &&
							is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) &&
							gcol.plane.n.k > 0.55f && gcol.point.z <= cur_pos.z + step_h + 0.02f)
						{
							if (!found || gcol.point.z > best_gcol.point.z)
							{
								found = true;
								best_gcol = gcol;
							}
						}
					}
				}
				if (found)
				{
					cur_pos.z = best_gcol.point.z;
					if (vel.k < 0.0f) vel.k = 0.0f;
					hit_ground = true;
					body.ground_normal = best_gcol.plane.n;
					float g_dv = std::max<float>(0.0f, -(actual_pre_vel.i * best_gcol.plane.n.i + actual_pre_vel.j * best_gcol.plane.n.j + actual_pre_vel.k * best_gcol.plane.n.k));
					push_centered_ground(best_gcol, (g_dv < 0.5f) ? 0.0f : g_dv);
				}
				else
				{
					cur_pos.z += vel.k * dt;
					hit_ground = false;
					body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;
				}
			}
			else
			{
				float fall_d = fabsf(vel.k * dt);
				real_vector3d probe_vec = { 0.0f, 0.0f, -(waist_z + fall_d + 0.06f) };
				bool found = false;
				collision_result best_gcol = {};
				float max_land_z = cur_pos.z + 0.12f;
				{
					real_point3d probe_start = { cur_pos.x, cur_pos.y, cur_pos.z + waist_z };
					collision_result gcol;
					if (collision_test_vector(char_flags, &probe_start, &probe_vec, body.object_index, NONE, &gcol) &&
						is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) &&
						gcol.plane.n.k > 0.55f &&
						gcol.point.z <= max_land_z &&
						cur_pos.z + vel.k * dt <= gcol.point.z + 0.02f)
					{
						found = true;
						best_gcol = gcol;
					}
				}
				if (!found)
				{
					for (int fi = 1; fi < 9; fi++)
					{
						real_point3d probe_start = { cur_pos.x + air_dx[fi], cur_pos.y + air_dy[fi], cur_pos.z + waist_z };
						collision_result gcol;
						if (collision_test_vector(char_flags, &probe_start, &probe_vec, body.object_index, NONE, &gcol) &&
							is_finite_p3(gcol.point) && is_finite_v3(gcol.plane.n) &&
							gcol.plane.n.k > 0.55f &&
							gcol.point.z <= max_land_z &&
							cur_pos.z + vel.k * dt <= gcol.point.z + 0.02f)
						{
							if (!found || gcol.point.z > best_gcol.point.z)
							{
								found = true;
								best_gcol = gcol;
							}
						}
					}
				}
				if (found)
				{
					bool triggered_superbounce = false;
					if (superbounce_on && is_player_phys && !char_is_dead && body.crouch_loaded && vel.k <= -2.4f)
					{
						bool seam_detected = false;
						static float const k_diag = 0.049497f; /* 0.07f / sqrt(2) */
						static float const seam_offsets[8][2] = {
							{  0.07f,  0.0f   }, { -0.07f,  0.0f   },
							{  0.0f,   0.07f  }, {  0.0f,  -0.07f  },
							{  k_diag, k_diag }, { -k_diag, k_diag },
							{  k_diag,-k_diag }, { -k_diag,-k_diag }
						};
						real_vector3d seam_vec = { 0.0f, 0.0f, -0.40f };
						for (int si = 0; si < 8; si++)
						{
							real_point3d sp_start = { best_gcol.point.x + seam_offsets[si][0], best_gcol.point.y + seam_offsets[si][1], best_gcol.point.z + 0.20f };
							collision_result scol;
							if (collision_test_vector(char_flags, &sp_start, &seam_vec, body.object_index, NONE, &scol) &&
								is_finite_p3(scol.point) && is_finite_v3(scol.plane.n))
							{
								float dz = fabsf(scol.point.z - best_gcol.point.z);
								float ndot = scol.plane.n.i * best_gcol.plane.n.i +
									scol.plane.n.j * best_gcol.plane.n.j +
									scol.plane.n.k * best_gcol.plane.n.k;
								if (scol.surface_index != best_gcol.surface_index ||
									(dz >= 0.002f && dz <= 0.06f) ||
									ndot < 0.9995f)
								{
									seam_detected = true;
									break;
								}
							}
						}
						float launch_vz = 0.0f;
						if (oh2_superbounce_evaluate(true, body.crouch_loaded, vel.k, seam_detected, &launch_vz))
						{
							float old_vz = vel.k;
							cur_pos.z = best_gcol.point.z + 0.04f;
							vel.k = launch_vz;
							hit_ground = false;
							body.crouch_loaded = false;
							body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;
							triggered_superbounce = true;
							port_log("[SUPERBOUNCE] crouch-load seam launch (vz=%.2f -> %.2f)", old_vz, launch_vz);
						}
					}
					if (!triggered_superbounce)
					{
						body.crouch_loaded = false;
						cur_pos.z = best_gcol.point.z;
						if (vel.k < 0.0f) vel.k = 0.0f;
						hit_ground = true;
						body.ground_normal = best_gcol.plane.n;
						float g_dv = std::max<float>(0.0f, -(actual_pre_vel.i * best_gcol.plane.n.i + actual_pre_vel.j * best_gcol.plane.n.j + actual_pre_vel.k * best_gcol.plane.n.k));
						push_centered_ground(best_gcol, g_dv);
					}
				}
				else
				{
					cur_pos.z += vel.k * dt;
					body.ground_normal.i = 0.0f; body.ground_normal.j = 0.0f; body.ground_normal.k = 1.0f;
				}
			}
			/* Prevent horizontal wall/corner steps from ever pushing a biped's waist COM inside solid geometry */
			if (!old_in_solid)
			{
				real_point3d new_waist = { cur_pos.x, cur_pos.y, cur_pos.z + waist_z };
				if (collision_test_point(illegal_test_flags, &new_waist, body.object_index, body.object_index))
				{
					real_point3d horiz_revert_waist = { pos.x, pos.y, cur_pos.z + waist_z };
					if (!collision_test_point(illegal_test_flags, &horiz_revert_waist, body.object_index, body.object_index))
					{
						cur_pos.x = pos.x;
						cur_pos.y = pos.y;
						vel.i = 0.0f;
						vel.j = 0.0f;
					}
					else
					{
						cur_pos = pos;
						vel.i = 0.0f;
						vel.j = 0.0f;
						if (!hit_ground)
						{
							real_point3d pstart = { pos.x, pos.y, pos.z + 0.08f };
							real_vector3d pvec = { 0.0f, 0.0f, -0.23f };
							collision_result rcol;
							if (collision_test_vector(char_flags, &pstart, &pvec, body.object_index, NONE, &rcol) &&
								is_finite_p3(rcol.point) && is_finite_v3(rcol.plane.n) && rcol.plane.n.k > 0.55f)
							{
								cur_pos.z = rcol.point.z;
								vel.k = 0.0f;
								hit_ground = true;
								body.ground_normal = rcol.plane.n;
								push_centered_ground(rcol, 0.0f);
							}
							else if (pending_wall_count > 0)
							{
								real_vector3d const &wn = pending_walls[0].col.plane.n;
								float wlen = sqrtf(wn.i * wn.i + wn.j * wn.j);
								if (wlen > 0.001f)
								{
									real_point3d nudged = { pos.x + (wn.i / wlen) * 0.03f, pos.y + (wn.j / wlen) * 0.03f, pos.z };
									real_point3d nudged_w = { nudged.x, nudged.y, nudged.z + waist_z };
									if (!collision_test_point(illegal_test_flags, &nudged_w, body.object_index, body.object_index))
									{
										cur_pos = nudged;
									}
								}
								if (vel.k > -0.25f) vel.k = -0.25f;
							}
							else
							{
								if (vel.k > -0.25f) vel.k = -0.25f;
							}
						}
						else
						{
							vel.k = 0.0f;
						}
					}
				}
			}
			/* Push wall contacts AFTER ground contact so low-speed ledge/turret brushes cannot override
			 * the floor normal inside character_physics_mode_ground build_composite_ground_plane(). */
			for (int wi = 0; wi < pending_wall_count; wi++)
			{
				if (!hit_ground || !pushed_ground_contact || pending_walls[wi].dv >= 1.5f)
				{
					push_contact_point(hc, &body, &pending_walls[wi].col, 0.0f, pending_walls[wi].dv);
				}
			}
			/* Push living biped bump contact strictly above contact_point_within_range()'s foot sphere
			 * so Halo 2 runs biped_bumped_object() -> ai_handle_bump() without ever tilting ground_plane. */
			if (bumped_biped_index != NONE)
			{
				collision_result bcol = {};
				bcol.object_index = bumped_biped_index;
				bcol.plane.n = bumped_biped_normal;
				bcol.point.x = cur_pos.x - bumped_biped_normal.i * r;
				bcol.point.y = cur_pos.y - bumped_biped_normal.j * r;
				bcol.point.z = oh2_biped_bump_contact_z(cur_pos.z, waist_z, r);
				push_contact_point(hc, &body, &bcol, 0.0f, 0.0f);
			}
			new_pos = cur_pos;
		}

		body.on_ground = hit_ground;
		body.transform.position = new_pos;
		body.linear_velocity = vel;
		obj->object.translational_velocity = vel;
		obj->object.angular_velocity = body.angular_velocity;
		bool pos_moved = (fabsf(new_pos.x - pos.x) > 1e-5f || fabsf(new_pos.y - pos.y) > 1e-5f || fabsf(new_pos.z - pos.z) > 1e-5f);
		bool has_rot = !body.is_character && (rot_changed || (body.angular_velocity.i * body.angular_velocity.i + body.angular_velocity.j * body.angular_velocity.j + body.angular_velocity.k * body.angular_velocity.k) > 1e-6f);
		if (pos_moved || has_rot)
		{
			if (!body.is_character && (body.is_vehicle || has_rot))
			{
				object_set_position(body.object_index, &new_pos, &body.transform.matrix3x3.forward, &body.transform.matrix3x3.up, NULL);
			}
			else
			{
				object_set_position(body.object_index, &new_pos, NULL, NULL, NULL);
			}
		}
	}

	/* Step 4: Unified 96-slot Dynamic Rigid-Body Island Pass (3D OBB SAT + 6-iter PGS solver for props & vehicles) */
	{
		enum { k_max_island_bodies = 96, k_max_island_contacts = 256 };
		struct s_island_contact
		{
			int a;
			int b;
			oh2_obb_contact hit;
			float eff_inv_ma;
			float eff_inv_mb;
			float friction_mu;
			float restitution;
		};
		long dyn_slots[k_max_island_bodies];
		oh2_hk_obb dyn_obbs[k_max_island_bodies];
		float dyn_broad_r[k_max_island_bodies];
		int dyn_cnt = 0;

		auto build_body_obb = [](s_native_havok_body const &b, oh2_hk_obb &obb, float &out_broad_r)
		{
			obb.axes[0] = { b.transform.matrix3x3.forward.i, b.transform.matrix3x3.forward.j, b.transform.matrix3x3.forward.k };
			obb.axes[1] = { b.transform.matrix3x3.left.i,    b.transform.matrix3x3.left.j,    b.transform.matrix3x3.left.k };
			obb.axes[2] = { b.transform.matrix3x3.up.i,      b.transform.matrix3x3.up.j,      b.transform.matrix3x3.up.k };
			for (int k = 0; k < 3; k++)
			{
				float l = sqrtf(obb.axes[k].x * obb.axes[k].x + obb.axes[k].y * obb.axes[k].y + obb.axes[k].z * obb.axes[k].z);
				if (l > 1e-4f) { obb.axes[k].x /= l; obb.axes[k].y /= l; obb.axes[k].z /= l; }
				else { obb.axes[k] = { (k == 0) ? 1.0f : 0.0f, (k == 1) ? 1.0f : 0.0f, (k == 2) ? 1.0f : 0.0f }; }
			}
			oh2_hk_vec3 lc = { 0.0f, 0.0f, 0.0f };
			if (b.has_local_aabb &&
				b.local_aabb_half_extents.i > 0.02f &&
				b.local_aabb_half_extents.j > 0.02f &&
				b.local_aabb_half_extents.k > 0.02f)
			{
				lc = { b.local_aabb_center.i, b.local_aabb_center.j, b.local_aabb_center.k };
				obb.half_extents = { b.local_aabb_half_extents.i, b.local_aabb_half_extents.j, b.local_aabb_half_extents.k };
			}
			else
			{
				float s = std::max<float>(0.08f, b.radius * 0.65f);
				obb.half_extents = { s, s, s };
			}
			obb.center.x = b.transform.position.x + obb.axes[0].x * lc.x + obb.axes[1].x * lc.y + obb.axes[2].x * lc.z;
			obb.center.y = b.transform.position.y + obb.axes[0].y * lc.x + obb.axes[1].y * lc.y + obb.axes[2].y * lc.z;
			obb.center.z = b.transform.position.z + obb.axes[0].z * lc.x + obb.axes[1].z * lc.y + obb.axes[2].z * lc.z;
			out_broad_r = sqrtf(
				obb.half_extents.x * obb.half_extents.x +
				obb.half_extents.y * obb.half_extents.y +
				obb.half_extents.z * obb.half_extents.z);
		};

		for (long i = 0; i < c_havok_component::k_maximum_havok_component_count && dyn_cnt < k_max_island_bodies; i++)
		{
			s_native_havok_body &b = g_native_bodies[i];
			if (!b.in_use || !b.connected || b.is_fixed || b.is_keyframed || b.is_character || b.ragdoll_index >= 0)
				continue;
			/* Include active props & vehicles, plus sleeping parked vehicles so ramming can wake them */
			if (!b.active && !b.is_vehicle)
				continue;
			object_datum *o = object_try_and_get(b.object_index);
			if (!o || o->object.parent_object_index != NONE || b.radius <= 0.05f)
				continue;
			if (!is_finite_p3(b.transform.position))
				continue;
			dyn_slots[dyn_cnt] = i;
			build_body_obb(b, dyn_obbs[dyn_cnt], dyn_broad_r[dyn_cnt]);
			dyn_cnt++;
		}

		s_island_contact contacts[k_max_island_contacts];
		int contact_cnt = 0;
		for (int a = 0; a < dyn_cnt && contact_cnt < k_max_island_contacts; a++)
		{
			s_native_havok_body &ba = g_native_bodies[dyn_slots[a]];
			for (int b = a + 1; b < dyn_cnt && contact_cnt < k_max_island_contacts; b++)
			{
				s_native_havok_body &bb = g_native_bodies[dyn_slots[b]];
				if (!ba.active && !bb.active) continue;
				float dx = dyn_obbs[a].center.x - dyn_obbs[b].center.x;
				float dy = dyn_obbs[a].center.y - dyn_obbs[b].center.y;
				float dz = dyn_obbs[a].center.z - dyn_obbs[b].center.z;
				float br = dyn_broad_r[a] + dyn_broad_r[b];
				if (dx * dx + dy * dy + dz * dz >= br * br) continue;

				oh2_obb_contact hit;
				if (!oh2_geom_obb_vs_obb(dyn_obbs[a], dyn_obbs[b], &hit) || !hit.hit) continue;

				/* Wake sleeping parked vehicle on impact */
				if (ba.is_vehicle && !ba.active) { ba.active = true; object_set_at_rest(ba.object_index, false); }
				if (bb.is_vehicle && !bb.active) { bb.active = true; object_set_at_rest(bb.object_index, false); }

				float inv_ma = (ba.mass > 0.05f) ? (1.0f / ba.mass) : 0.01f;
				float inv_mb = (bb.mass > 0.05f) ? (1.0f / bb.mass) : 0.01f;
				float eff_inv_ma = (!ba.is_vehicle && !bb.is_vehicle && ba.on_ground && !bb.on_ground && hit.normal.z < -0.5f) ? 0.0f : inv_ma;
				float eff_inv_mb = (!ba.is_vehicle && !bb.is_vehicle && bb.on_ground && !ba.on_ground && hit.normal.z > 0.5f) ? 0.0f : inv_mb;
				if (eff_inv_ma + eff_inv_mb < 1e-9f) { eff_inv_ma = inv_ma; eff_inv_mb = inv_mb; }

				s_island_contact &ic = contacts[contact_cnt++];
				ic.a = a;
				ic.b = b;
				ic.hit = hit;
				ic.eff_inv_ma = eff_inv_ma;
				ic.eff_inv_mb = eff_inv_mb;
				ic.friction_mu = (ba.is_vehicle || bb.is_vehicle) ? 0.35f : 0.50f;
				ic.restitution = (ba.is_vehicle || bb.is_vehicle) ? 0.22f : 0.14f;

				/* Emit contact callbacks for vehicle crashes (audio, sparks, collision damage) */
				if (ba.is_vehicle || bb.is_vehicle)
				{
					collision_result cr;
					memset(&cr, 0, sizeof(cr));
					cr.point = { hit.contact_point.x, hit.contact_point.y, hit.contact_point.z };
					cr.plane.n = { hit.normal.x, hit.normal.y, hit.normal.z };
					cr.surface_index = NONE;
					cr.object_index = bb.object_index;
					float rel_vn = fabsf(
						(ba.linear_velocity.i - bb.linear_velocity.i) * hit.normal.x +
						(ba.linear_velocity.j - bb.linear_velocity.j) * hit.normal.y +
						(ba.linear_velocity.k - bb.linear_velocity.k) * hit.normal.z);
					if (ba.is_vehicle && ba.havok_component_index != NONE)
						push_contact_point(havok_component_get(ba.havok_component_index), &ba, &cr, -hit.penetration, rel_vn);
					if (bb.is_vehicle && bb.havok_component_index != NONE)
					{
						cr.plane.n = { -hit.normal.x, -hit.normal.y, -hit.normal.z };
						cr.object_index = ba.object_index;
						push_contact_point(havok_component_get(bb.havok_component_index), &bb, &cr, -hit.penetration, rel_vn);
					}
				}
				g_phys_collision_hits++;
			}
		}

		/* 6 Sequential Impulse (PGS) iterations */
		bool touched[k_max_island_bodies] = {};
		for (int iter = 0; iter < 6 && contact_cnt > 0; iter++)
		{
			for (int ci = 0; ci < contact_cnt; ci++)
			{
				s_island_contact const &ic = contacts[ci];
				s_native_havok_body &ba = g_native_bodies[dyn_slots[ic.a]];
				s_native_havok_body &bb = g_native_bodies[dyn_slots[ic.b]];
				oh2_hk_vec3 ra = {
					ic.hit.contact_point.x - dyn_obbs[ic.a].center.x,
					ic.hit.contact_point.y - dyn_obbs[ic.a].center.y,
					ic.hit.contact_point.z - dyn_obbs[ic.a].center.z
				};
				oh2_hk_vec3 rb = {
					ic.hit.contact_point.x - dyn_obbs[ic.b].center.x,
					ic.hit.contact_point.y - dyn_obbs[ic.b].center.y,
					ic.hit.contact_point.z - dyn_obbs[ic.b].center.z
				};
				oh2_hk_vec3 inv_ia = {
					std::max<float>(0.01f, ba.local_inv_inertia.forward.i),
					std::max<float>(0.01f, ba.local_inv_inertia.left.j),
					std::max<float>(0.01f, ba.local_inv_inertia.up.k)
				};
				oh2_hk_vec3 inv_ib = {
					std::max<float>(0.01f, bb.local_inv_inertia.forward.i),
					std::max<float>(0.01f, bb.local_inv_inertia.left.j),
					std::max<float>(0.01f, bb.local_inv_inertia.up.k)
				};
				if (ic.eff_inv_ma <= 0.0f) inv_ia = { 0.0f, 0.0f, 0.0f };
				if (ic.eff_inv_mb <= 0.0f) inv_ib = { 0.0f, 0.0f, 0.0f };

				oh2_pair_impulse_result res;
				oh2_solve_pair_impulse_3d(
					{ ba.linear_velocity.i, ba.linear_velocity.j, ba.linear_velocity.k },
					{ ba.angular_velocity.i, ba.angular_velocity.j, ba.angular_velocity.k },
					ra, ic.eff_inv_ma, inv_ia,
					{ bb.linear_velocity.i, bb.linear_velocity.j, bb.linear_velocity.k },
					{ bb.angular_velocity.i, bb.angular_velocity.j, bb.angular_velocity.k },
					rb, ic.eff_inv_mb, inv_ib,
					ic.hit.normal, ic.hit.penetration, dt,
					(iter == 0) ? ic.restitution : 0.0f,
					ic.friction_mu,
					(iter == 0),
					&res);
				ba.linear_velocity = { res.vel_a.x, res.vel_a.y, res.vel_a.z };
				ba.angular_velocity = { res.omega_a.x, res.omega_a.y, res.omega_a.z };
				bb.linear_velocity = { res.vel_b.x, res.vel_b.y, res.vel_b.z };
				bb.angular_velocity = { res.omega_b.x, res.omega_b.y, res.omega_b.z };
				clamp_vector_len(ba.linear_velocity, 30.0f);
				clamp_vector_len(bb.linear_velocity, 30.0f);
				clamp_vector_len(ba.angular_velocity, 14.0f);
				clamp_vector_len(bb.angular_velocity, 14.0f);
				touched[ic.a] = true;
				touched[ic.b] = true;
			}
		}

		/* Positional projection (with Baumgarte stabilization safety clamp) & object sync */
		for (int ci = 0; ci < contact_cnt; ci++)
		{
			s_island_contact const &ic = contacts[ci];
			s_native_havok_body &ba = g_native_bodies[dyn_slots[ic.a]];
			s_native_havok_body &bb = g_native_bodies[dyn_slots[ic.b]];
			float wsum = ic.eff_inv_ma + ic.eff_inv_mb;
			if (wsum < 1e-9f) continue;
			float pen = std::min<float>(0.35f, std::max<float>(0.0f, ic.hit.penetration - 0.002f));
			if (pen <= 0.0f) continue;
			float wa = (ic.eff_inv_ma / wsum) * 0.80f;
			float wb = (ic.eff_inv_mb / wsum) * 0.80f;
			ba.transform.position.x += ic.hit.normal.x * (pen * wa);
			ba.transform.position.y += ic.hit.normal.y * (pen * wa);
			ba.transform.position.z += ic.hit.normal.z * (pen * wa);
			bb.transform.position.x -= ic.hit.normal.x * (pen * wb);
			bb.transform.position.y -= ic.hit.normal.y * (pen * wb);
			bb.transform.position.z -= ic.hit.normal.z * (pen * wb);
		}
		for (int i = 0; i < dyn_cnt; i++)
		{
			if (!touched[i]) continue;
			s_native_havok_body &b = g_native_bodies[dyn_slots[i]];
			orthonormalize_mat3x3(b.transform.matrix3x3);
			if (object_datum *o = object_try_and_get(b.object_index))
			{
				o->object.translational_velocity = b.linear_velocity;
				o->object.angular_velocity = b.angular_velocity;
				object_set_position(b.object_index, &b.transform.position, &b.transform.matrix3x3.forward, &b.transform.matrix3x3.up, NULL);
			}
		}
	}

	g_in_havok_update = false;

	{
		std::chrono::steady_clock::time_point qpc_t1 = std::chrono::steady_clock::now();
		double step_ms = std::chrono::duration<double, std::milli>(qpc_t1 - qpc_t0).count();
		phys_audit_record_tick(dt, gravity, step_ms);
	}

	port_config const *pcfg = port_get_config();
	if (pcfg && pcfg->test_walk)
	{
		static long s_last_walk_log_frame = -1;
		long f = pcfg->frames_presented;
		if ((f == 85 || f == 120 || f == 145 || f == 170 || f == 185 || f == 195 || f == 198 || f == 210) && f != s_last_walk_log_frame)
		{
			s_last_walk_log_frame = f;
			long user = players_first_active_user();
			if (user != NONE)
			{
				long pi = player_index_from_user_index(user);
				long unit = (pi != NONE) ? player_get(pi)->unit_index : NONE;
				object_datum *uobj = (unit != NONE) ? object_try_and_get(unit) : NULL;
				if (uobj)
				{
					s_native_havok_body *ubody = get_native_body_by_hc_index(uobj->object.havok_component_index);
					real_matrix4x3 wm = {};
					object_get_world_matrix(unit, &wm);
					port_log("test_walk: f=%ld gt=%ld pos=(%.3f,%.3f,%.3f) vel=(%.3f,%.3f,%.3f) ground=%d",
						f, game_time_get(),
						wm.position.x, wm.position.y, wm.position.z,
						uobj->object.translational_velocity.i, uobj->object.translational_velocity.j, uobj->object.translational_velocity.k,
						ubody ? (int)ubody->on_ground : -1);
				}
			}
		}
	}
	if (pcfg && pcfg->test_grenade)
	{
		static long s_last_gren_log_frame = -1;
		static long s_prev_proj_cnt = 0;
		static bool s_logged_detonate = false;
		long f = pcfg->frames_presented;
		long cur_proj_cnt = 0;
		{
			c_object_iterator<object_datum> piter_chk;
			piter_chk.begin(_object_mask_projectile, 0);
			while (piter_chk.next()) cur_proj_cnt++;
		}
		if (s_prev_proj_cnt > 0 && cur_proj_cnt == 0 && !s_logged_detonate)
		{
			s_logged_detonate = true;
			port_log("test_grenade: DETONATED at f=%ld gt=%ld", f, game_time_get());
		}
		s_prev_proj_cnt = cur_proj_cnt;
		if ((f == 30 || f == 60 || f == 90 || f == 120 || f == 125 || f == 130 || f == 135 ||
			f == 140 || f == 150 || f == 160 || f == 170 || f == 180 || f == 190 || f == 200 ||
			f == 210 || f == 220 || f == 230 || f == 240 || f == 250 || f == 260 ||
			f == 270 || f == 280 || f == 290 || f == 300 || f == 310 || f == 320) && f != s_last_gren_log_frame)
		{
			s_last_gren_log_frame = f;
			long user = players_first_active_user();
			long proj_cnt = 0;
			real_point3d first_proj_pos = { 0, 0, 0 };
			real_vector3d first_proj_vel = { 0, 0, 0 };
			c_object_iterator<object_datum> piter;
			piter.begin(_object_mask_projectile, 0);
			while (piter.next())
			{
				object_datum *po = piter.get_datum();
				if (proj_cnt == 0 && po)
				{
					real_matrix4x3 pwm = {};
					object_get_world_matrix(piter.get_index(), &pwm);
					first_proj_pos = pwm.position;
					first_proj_vel = po->object.translational_velocity;
				}
				proj_cnt++;
			}
			long eff_cnt = 0;
			if (effect_data && effect_data->valid)
			{
				eff_cnt = effect_data->count;
			}
			if (user != NONE)
			{
				long pi = player_index_from_user_index(user);
				long unit = (pi != NONE) ? player_get(pi)->unit_index : NONE;
				object_datum *uobj = (unit != NONE) ? object_try_and_get(unit) : NULL;
				if (uobj)
				{
					s_native_havok_body *ubody = get_native_body_by_hc_index(uobj->object.havok_component_index);
					real_matrix4x3 wm = {};
					object_get_world_matrix(unit, &wm);
					bool dead = uobj->object.damage_flags.test(_object_dead_bit);
					port_log("test_grenade: f=%ld gt=%ld pos=(%.3f,%.3f,%.3f) vel=(%.3f,%.3f,%.3f) gnd=%d dead=%d proj=%ld p0=(%.2f,%.2f,%.2f) v0=(%.2f,%.2f,%.2f) eff=%ld",
						f, game_time_get(),
						wm.position.x, wm.position.y, wm.position.z,
						uobj->object.translational_velocity.i, uobj->object.translational_velocity.j, uobj->object.translational_velocity.k,
						ubody ? (int)ubody->on_ground : -1, (int)dead,
						proj_cnt, first_proj_pos.x, first_proj_pos.y, first_proj_pos.z,
						first_proj_vel.i, first_proj_vel.j, first_proj_vel.k,
						eff_cnt);
				}
			}
		}
	}
}

/* ---------- c_havok_contact_point accessors */

real c_havok_contact_point::get_distance() const { return m_distance; }
real c_havok_contact_point::get_instantaneous_acceleration_applied() const { return m_instantaneous_acceleration_applied; }
real_point3d const *c_havok_contact_point::get_position() const { return &m_position; }
real_vector3d const *c_havok_contact_point::get_normal() const { return &m_normal; }
bool c_havok_contact_point::is_surface_climbable() const { return TEST_BIT(m_surface_flags, _collision_surface_climbable_bit) != 0; }
bool c_havok_contact_point::is_physics_only_surface() const { return false; }
bool c_havok_contact_point::is_breakable_surface() const { return false; }
long c_havok_contact_point::get_contact_point_object_index() const { return m_contact_point_object_index; }
long c_havok_contact_point::get_contact_havok_component_index() const { return m_contact_havok_component_index; }
long c_havok_contact_point::get_contact_surfce_index() const { return m_surface_index; }

/* ---------- c_havok_component methods */

static void compute_native_body_world_com(s_native_havok_body const *body, real_point3d *out_com)
{
	if (!out_com) return;
	if (!body || !body->in_use)
	{
		memset(out_com, 0, sizeof(*out_com));
		return;
	}

	if (body->is_character)
	{
		/* Biped transform.position sits at the soles of the feet (z = floor_z).
		 * On Xbox Havok, the capsule center of mass sits at position + up * (height * 0.5f)
		 * so unit_calculate_is_in_illegal_position() (units.cpp:3957) tests mid-torso air, not the floor plane. */
		float crouch_t = 0.0f;
		if (body->object_index != NONE && object_get_type(body->object_index) == _object_type_biped)
		{
			biped_datum const *bip = (biped_datum const *)object_try_and_get(body->object_index);
			if (bip)
			{
				crouch_t = std::min<float>(1.0f, std::max<float>(0.0f, bip->unit.crouch));
			}
		}
		float h_stand = (is_finite_f(body->height_standing) && body->height_standing > 0.30f) ? body->height_standing : 0.70f;
		float h_crouch = (is_finite_f(body->height_crouching) && body->height_crouching > 0.25f) ? body->height_crouching : 0.50f;
		float half_h = 0.5f * (h_stand + (h_crouch - h_stand) * crouch_t);

		real_vector3d up = body->transform.matrix3x3.up;
		float ulen2 = up.i * up.i + up.j * up.j + up.k * up.k;
		if (!is_finite_v3(up) || ulen2 < 1e-6f)
		{
			up = *global_up3d;
		}
		else
		{
			float inv = 1.0f / sqrtf(ulen2);
			up.i *= inv; up.j *= inv; up.k *= inv;
		}
		out_com->x = body->transform.position.x + up.i * half_h;
		out_com->y = body->transform.position.y + up.j * half_h;
		out_com->z = body->transform.position.z + up.k * half_h;
	}
	else if (is_finite_v3(body->center_of_mass))
	{
		real_point3d local_com = { body->center_of_mass.i, body->center_of_mass.j, body->center_of_mass.k };
		matrix4x3_transform_point(&body->transform, &local_com, out_com);
	}
	else
	{
		*out_com = body->transform.position;
	}

	if (!is_finite_p3(*out_com))
	{
		*out_com = body->transform.position;
	}
}

void c_havok_component::get_rigid_body_position(long rb_idx, real_point3d *position)
{
	if (!position) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		*position = rb->transform.position;
		return;
	}
	if (body)
	{
		*position = body->transform.position;
	}
	else if (m_object_index != NONE && object_try_and_get(m_object_index) != NULL)
	{
		real_matrix4x3 fallback_m;
		object_get_world_matrix(m_object_index, &fallback_m);
		*position = fallback_m.position;
	}
	else
	{
		memset(position, 0, sizeof(*position));
	}
}

void c_havok_component::get_rigid_body_center_of_mass(long rb_idx, real_point3d *center_of_mass)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		if (center_of_mass)
		{
			real_point3d lcom = { rb->local_com.i, rb->local_com.j, rb->local_com.k };
			matrix4x3_transform_point(&rb->transform, &lcom, center_of_mass);
			if (!is_finite_p3(*center_of_mass)) *center_of_mass = rb->transform.position;
		}
		return;
	}
	compute_native_body_world_com(body, center_of_mass);
}

void c_havok_component::get_rigid_body_world_center_of_mass(long rb_idx, real_point3d *center_of_mass)
{
	get_rigid_body_center_of_mass(rb_idx, center_of_mass);
}

void c_havok_component::get_rigid_body_transform(long rb_idx, real_matrix4x3 *matrix)
{
	if (!matrix) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		*matrix = rb->transform;
		return;
	}
	if (body)
	{
		*matrix = body->transform;
	}
	else if (m_object_index != NONE && object_try_and_get(m_object_index) != NULL)
	{
		object_get_world_matrix(m_object_index, matrix);
	}
	else
	{
		*matrix = *global_identity4x3;
	}
}

void c_havok_component::get_rigid_body_linear_velocity(long rb_idx, real_vector3d *linear_velocity)
{
	if (!linear_velocity) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		*linear_velocity = rb->linear_velocity;
		return;
	}
	if (body) *linear_velocity = body->linear_velocity;
	else memset(linear_velocity, 0, sizeof(*linear_velocity));
}

void c_havok_component::get_rigid_body_linear_velocity_at_point(long, real_vector3d *linear_velocity, real_point3d const *world_point)
{
	if (!linear_velocity) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body) { memset(linear_velocity, 0, sizeof(*linear_velocity)); return; }
	*linear_velocity = body->linear_velocity;
	if (world_point && is_finite_p3(*world_point))
	{
		real_point3d com;
		compute_native_body_world_com(body, &com);
		real_vector3d r = { world_point->x - com.x, world_point->y - com.y, world_point->z - com.z };
		real_vector3d const &w = body->angular_velocity;
		linear_velocity->i += (w.j * r.k - w.k * r.j);
		linear_velocity->j += (w.k * r.i - w.i * r.k);
		linear_velocity->k += (w.i * r.j - w.j * r.i);
	}
}

void c_havok_component::get_rigid_body_angular_velocity(long rb_idx, real_vector3d *angular_velocity)
{
	if (!angular_velocity) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		*angular_velocity = rb->angular_velocity;
		return;
	}
	if (body) *angular_velocity = body->angular_velocity;
	else memset(angular_velocity, 0, sizeof(*angular_velocity));
}

real_vector3d const *c_havok_component::get_rigid_body_pre_simulation_linear_velocity(long)
{
	static real_vector3d const k_zero = { 0.0f, 0.0f, 0.0f };
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? &body->rigid_body_slot.m_pre_simulation_linear_velocity : &k_zero;
}

real c_havok_component::get_rigid_body_mass(long rb_idx)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx)) return rb->mass;
	return body ? body->mass : 100.0f;
}

real c_havok_component::rigid_body_calculate_radius(long rb_idx)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx)) return rb->radius;
	return body ? body->radius : 0.4f;
}

bool c_havok_component::get_rigid_body_is_fixed(long)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? body->is_fixed : true;
}

bool c_havok_component::get_rigid_body_is_keyframed(long)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? body->is_keyframed : false;
}

void c_havok_component::set_rigid_body_transform(long rb_idx, real_matrix4x3 const *matrix)
{
	if (!matrix) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		rb->transform = *matrix;
		rb->prev_pos = matrix->position;
		return;
	}
	if (body) body->transform = *matrix;
}

void c_havok_component::set_rigid_body_linear_velocity(long rb_idx, real_vector3d const *linear_velocity)
{
	if (!linear_velocity || !is_finite_v3(*linear_velocity)) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		rb->linear_velocity = *linear_velocity;
		body->active = true;
		return;
	}
	if (body)
	{
		body->linear_velocity = *linear_velocity;
		if (!body->active) object_set_at_rest(body->object_index, false);
		body->active = true;
	}
}

void c_havok_component::set_rigid_body_angular_velocity(long rb_idx, real_vector3d const *angular_velocity)
{
	if (!angular_velocity || !is_finite_v3(*angular_velocity)) return;
	if (has_infinite_inertia_tensor()) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		rb->angular_velocity = *angular_velocity;
		body->active = true;
		return;
	}
	if (body) body->angular_velocity = *angular_velocity;
}

void c_havok_component::rigid_body_apply_hard_keyframe(long, real_matrix4x3 const *matrix)
{
	if (!matrix) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body) return;

	real_point3d old_com = {};
	compute_native_body_world_com(body, &old_com);
	real_matrix3x3 old_R = body->transform.matrix3x3;
	body->pre_sim_position = body->transform.position;
	body->pre_sim_linear_velocity = body->linear_velocity;
	body->pre_sim_angular_velocity = body->angular_velocity;
	body->rigid_body_slot.set_pre_simulation_state(&body->pre_sim_position, &body->pre_sim_linear_velocity, &body->pre_sim_angular_velocity);

	body->transform = *matrix;

	real_point3d new_com = {};
	compute_native_body_world_com(body, &new_com);
	float dt = game_tick_length();
	float inv_dt = (is_finite_f(dt) && dt > 1e-4f) ? (1.0f / dt) : 30.0f;

	real_vector3d lin_vel = {
		(new_com.x - old_com.x) * inv_dt,
		(new_com.y - old_com.y) * inv_dt,
		(new_com.z - old_com.z) * inv_dt
	};
	if (is_finite_v3(lin_vel))
	{
		clamp_vector_len(lin_vel, 100.0f);
		body->linear_velocity = lin_vel;
	}
	else
	{
		body->linear_velocity.i = body->linear_velocity.j = body->linear_velocity.k = 0.0f;
	}

	/* Compute R_rel = new_R * transpose(old_R) with columns (forward, left, up). */
	real_matrix3x3 const &nR = body->transform.matrix3x3;
	auto m_entry = [](real_matrix3x3 const &a, real_matrix3x3 const &b, int row, int col) -> float {
		float const *a0 = &a.forward.i;
		float const *a1 = &a.left.i;
		float const *a2 = &a.up.i;
		float const *b0 = &b.forward.i;
		float const *b1 = &b.left.i;
		float const *b2 = &b.up.i;
		return a0[row] * b0[col] + a1[row] * b1[col] + a2[row] * b2[col];
	};
	float r00 = m_entry(nR, old_R, 0, 0), r01 = m_entry(nR, old_R, 0, 1), r02 = m_entry(nR, old_R, 0, 2);
	float r10 = m_entry(nR, old_R, 1, 0), r11 = m_entry(nR, old_R, 1, 1), r12 = m_entry(nR, old_R, 1, 2);
	float r20 = m_entry(nR, old_R, 2, 0), r21 = m_entry(nR, old_R, 2, 1), r22 = m_entry(nR, old_R, 2, 2);
	float sx = r21 - r12;
	float sy = r02 - r20;
	float sz = r10 - r01;
	float slen = sqrtf(sx * sx + sy * sy + sz * sz);
	real_vector3d ang_vel = { 0.0f, 0.0f, 0.0f };
	if (is_finite_f(slen) && slen > 1e-5f)
	{
		float cos_theta = std::max<float>(-1.0f, std::min<float>(1.0f, 0.5f * ((r00 + r11 + r22) - 1.0f)));
		float theta = atan2f(0.5f * slen, cos_theta);
		float scale = (theta * inv_dt) / slen;
		ang_vel.i = sx * scale;
		ang_vel.j = sy * scale;
		ang_vel.k = sz * scale;
		if (is_finite_v3(ang_vel)) clamp_vector_len(ang_vel, 20.0f);
		else ang_vel.i = ang_vel.j = ang_vel.k = 0.0f;
	}
	body->angular_velocity = ang_vel;

	if (body->object_index != NONE)
	{
		object_datum *obj = object_try_and_get(body->object_index);
		if (obj)
		{
			obj->object.translational_velocity = body->linear_velocity;
			obj->object.angular_velocity = body->angular_velocity;
		}
	}
}

void c_havok_component::rigid_body_apply_acceleration(long rb_idx, real_vector3d const *accel)
{
	if (!accel || !is_finite_v3(*accel)) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (s_native_ragdoll_body *rb = get_ragdoll_body(body, rb_idx))
	{
		rb->linear_velocity.i += accel->i;
		rb->linear_velocity.j += accel->j;
		rb->linear_velocity.k += accel->k;
		clamp_vector_len(rb->linear_velocity, 20.0f);
		body->active = true;
		return;
	}
	if (body && !body->is_fixed)
	{
		body->linear_velocity.i += accel->i;
		body->linear_velocity.j += accel->j;
		body->linear_velocity.k += accel->k;
		clamp_vector_len(body->linear_velocity, 40.0f);
		if (body->object_index != NONE)
		{
			object_datum *obj = object_try_and_get(body->object_index);
			if (obj) obj->object.translational_velocity = body->linear_velocity;
			if (!body->active) object_set_at_rest(body->object_index, false);
		}
		body->active = true;
	}
}

static void rotate_diag_tensor_to_world(real_matrix3x3 const &R, real_matrix3x3 const &D, real_matrix3x3 *out);

void c_havok_component::rigid_body_apply_acceleration_at_point(long idx, real_point3d const *world_point, real_vector3d const *accel)
{
	rigid_body_apply_acceleration(idx, accel);
	if (has_infinite_inertia_tensor()) return;
	if (!world_point || !accel || !is_finite_p3(*world_point) || !is_finite_v3(*accel)) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body || body->is_fixed || body->mass <= 0.05f) return;

	real_point3d com;
	compute_native_body_world_com(body, &com);
	real_vector3d r = { world_point->x - com.x, world_point->y - com.y, world_point->z - com.z };
	real_vector3d J = { accel->i * body->mass, accel->j * body->mass, accel->k * body->mass };
	real_vector3d L = { r.j * J.k - r.k * J.j, r.k * J.i - r.i * J.k, r.i * J.j - r.j * J.i };
	real_matrix3x3 invI;
	rotate_diag_tensor_to_world(body->transform.matrix3x3, body->local_inv_inertia, &invI);
	real_vector3d dw = {
		invI.forward.i * L.i + invI.left.i * L.j + invI.up.i * L.k,
		invI.forward.j * L.i + invI.left.j * L.j + invI.up.j * L.k,
		invI.forward.k * L.i + invI.left.k * L.j + invI.up.k * L.k
	};
	if (is_finite_v3(dw))
	{
		body->angular_velocity.i += dw.i;
		body->angular_velocity.j += dw.j;
		body->angular_velocity.k += dw.k;
		clamp_vector_len(body->angular_velocity, 12.0f);
		if (body->object_index != NONE)
		{
			object_datum *obj = object_try_and_get(body->object_index);
			if (obj) obj->object.angular_velocity = body->angular_velocity;
			if (!body->active) object_set_at_rest(body->object_index, false);
		}
		body->active = true;
	}
}

void c_havok_component::calculate_object_transform(real_matrix4x3 *object_transform)
{
	get_rigid_body_transform(0, object_transform);
}

bool c_havok_component::calculate_object_bounding_sphere(real_point3d *center, real *radius)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body) return false;
	if (center) *center = body->transform.position;
	if (radius) *radius = body->radius;
	return true;
}

bool c_havok_component::is_active()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? body->active : false;
}

bool c_havok_component::is_connected_to_world()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? body->connected : false;
}

bool c_havok_component::has_dynamic_rigid_bodies()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? (!body->is_fixed && !body->is_keyframed) : false;
}

bool c_havok_component::has_dynamic_object_position_controlling_rigid_body()
{
	return has_dynamic_rigid_bodies();
}

void c_havok_component::connect_to_havok_world()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body) body->connected = true;
	SET_BIT(m_flags, _connected_to_world_bit, true);
}

void c_havok_component::disconnect_from_havok_world()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body) body->connected = false;
	SET_BIT(m_flags, _connected_to_world_bit, false);
}

void c_havok_component::force_activate()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body && !body->is_fixed) body->active = true;
}

void c_havok_component::save_rigid_body_state(s_havok_component_rigid_body_state *state)
{
	if (!state) return;
	state->m_valid_bitvector.clear();
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body)
	{
		state->m_valid_bitvector.set(0, true);
		state->initial_rigid_body_transforms[0] = body->transform;
		state->initial_rigid_body_linear_velocities[0] = body->linear_velocity;
		state->initial_rigid_body_angular_velocities[0] = body->angular_velocity;
	}
}

void c_havok_component::restore_rigid_body_state(s_havok_component_rigid_body_state const *state)
{
	if (!state || !state->m_valid_bitvector.test(0)) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body)
	{
		body->transform = state->initial_rigid_body_transforms[0];
		body->linear_velocity = state->initial_rigid_body_linear_velocities[0];
		body->angular_velocity = state->initial_rigid_body_angular_velocities[0];
	}
}

bool c_havok_component::rigid_body_calculate_fixed_position(
	long, e_havok_group, real_point3d const *new_position, real_vector3d const *,
	real_point3d *final_position, location *loc, real, real, bool,
	real_point3d const *, long)
{
	if (final_position && new_position) *final_position = *new_position;
	if (loc && new_position) scenario_location_from_point(loc, new_position);
	return new_position != NULL;
}

bool c_havok_component::rigid_body_calculate_fixed_position_along_z(long, e_havok_group, hkShape const *, real, long, long *ending_iter)
{
	if (ending_iter) *ending_iter = 0;
	return true;
}

void c_havok_component::pre_simulation_update()
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body)
	{
		body->pre_sim_position = body->transform.position;
		body->pre_sim_linear_velocity = body->linear_velocity;
		body->pre_sim_angular_velocity = body->angular_velocity;
	}
}

void c_havok_component::clear_rigid_bodies()
{
	m_havok_rigid_bodies.m_size = 0;
}

void havok_notify_environment_changed_shape_in_rectangle(real_rectangle3d const *rect)
{
	if (!rect) return;
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		s_native_havok_body &b = g_native_bodies[i];
		if (!b.in_use || b.is_fixed) continue;
		float pad = b.radius + 0.1f;
		real_point3d const &p = b.transform.position;
		if (p.x >= rect->x0 - pad && p.x <= rect->x1 + pad &&
			p.y >= rect->y0 - pad && p.y <= rect->y1 + pad &&
			p.z >= rect->z0 - pad && p.z <= rect->z1 + pad)
		{
			b.active = true;
			b.on_ground = false;
		}
	}
}

real_vector3d const *c_havok_component::get_rigid_body_pre_simulation_angular_velocity(long)
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body) return &body->pre_sim_angular_velocity;
	return global_zero_vector3d;
}

e_rigid_body_size c_havok_component::get_maximum_rigid_body_size() const
{
	s_native_havok_body *body = get_native_body_for_component(this);
	if (!body) return _rigid_body_size_small;
	if (body->mass >= 1500.0f) return _rigid_body_size_huge;
	if (body->mass >= 350.0f) return _rigid_body_size_large;
	if (body->mass >= 75.0f) return _rigid_body_size_medium;
	return _rigid_body_size_small;
}

bool c_havok_component::is_last_velocity_clipping_active() const
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? body->last_velocity_clipped : false;
}

real c_havok_component::get_last_velocity_clipped_change_in_speed() const
{
	s_native_havok_body *body = get_native_body_for_component(this);
	return body ? body->last_velocity_clipped_dv : 0.0f;
}

long c_havok_component::find_impact_which_includes_contact(c_impact::s_contact_description const *contact_description, bool spatial_check)
{
	if (!contact_description || !g_impact_data || !g_impact_data->valid) return NONE;
	long count = get_impact_count();
	for (long i = 0; i < count; i++)
	{
		long idx = get_impact_datum_index(i);
		if (idx == NONE) continue;
		c_impact *imp = impact_get(idx);
		if (imp && imp->includes_point(contact_description, spatial_check))
		{
			return idx;
		}
	}
	return NONE;
}

bool c_havok_component::make_space_for_new_impact(real score, long)
{
	if (!g_impact_data || !g_impact_data->valid || !g_impact_array_data || !g_impact_array_data->valid)
		return false;

	long count = get_impact_count();
	if (count >= k_maximum_impacts_per_havok_component)
	{
		long worst_idx = NONE;
		real worst_score = score;
		for (long i = 0; i < count; i++)
		{
			long idx = get_impact_datum_index(i);
			if (idx == NONE) continue;
			c_impact *imp = impact_get(idx);
			if (imp && imp->get_score() > worst_score)
			{
				worst_score = imp->get_score();
				worst_idx = idx;
			}
		}
		if (worst_idx != NONE)
		{
			impact_delete(worst_idx);
		}
	}
	else if (g_impact_data->actual_count >= c_impact::k_maximum_impact_count)
	{
		long datum_index_to_delete = impacts_get_highest_score_datum_index();
		if (datum_index_to_delete != NONE)
		{
			c_impact *imp = impact_get(datum_index_to_delete);
			if (imp && imp->get_score() > score)
			{
				impact_delete(datum_index_to_delete);
				impacts_pop_highest_score_datum_index();
			}
		}
	}

	return g_impact_data->actual_count < c_impact::k_maximum_impact_count &&
		get_impact_count() < k_maximum_impacts_per_havok_component;
}

s_physics_model_constraint_bodies *physics_model_constraint_reference_get_constraint_bodies(
	s_physics_model_definition *physics_model_definition,
	s_physics_model_constraint_reference const *reference)
{
	if (!physics_model_definition || !reference || reference->constraint_type_index < 0)
		return NULL;

	tag_block *block = NULL;
	long elem_size = 0;
	switch (reference->constraint_type)
	{
	case _physics_model_constraint_type_hinge:
		block = &physics_model_definition->hinge_constraints;
		elem_size = sizeof(s_physics_model_hinge_constraint);
		break;
	case _physics_model_constraint_type_limited_hinge:
		block = &physics_model_definition->limited_hinge_constraints;
		elem_size = sizeof(s_physics_model_limited_hinge_constraint);
		break;
	case _physics_model_constraint_type_ragdoll:
		block = &physics_model_definition->ragdoll_constraints;
		elem_size = sizeof(s_physics_model_ragdoll_constraint);
		break;
	case _physics_model_constraint_type_stiff_spring:
		block = &physics_model_definition->stiff_spring_constraints;
		elem_size = sizeof(s_physics_model_stiff_spring_constraint);
		break;
	case _physics_model_constraint_type_ball_and_socket:
		block = &physics_model_definition->ball_and_socket_constraints;
		elem_size = sizeof(s_physics_model_ball_and_socket_constraint);
		break;
	case _physics_model_constraint_type_prismatic:
		block = &physics_model_definition->prismatic_constraints;
		elem_size = sizeof(s_physics_model_prismatic_constraint);
		break;
	default:
		return NULL;
	}

	if (!block || !block->address || reference->constraint_type_index >= block->count)
		return NULL;

	return (s_physics_model_constraint_bodies *)tag_block_get_element_with_size(
		block, reference->constraint_type_index, elem_size);
}

/* ---------- Havok utility queries */

bool havok_ray_cast_in_aabb_phantom(long hc_idx, s_havok_ray_test *ray_test)
{
	if (!ray_test) return false;
	s_native_havok_body *body = get_native_body_by_hc_index(hc_idx);
	long ignore_obj = body ? body->object_index : NONE;
	long turret_idx = (body && body->object_index != NONE) ? find_vehicle_child_turret(object_try_and_get(body->object_index)) : NONE;
	unsigned long const flags = _collision_test_for_vehicles_flags | FLAG(_collision_test_front_facing_surfaces_bit);
	collision_result col;
	if (collision_test_vector(flags, &ray_test->start_point, &ray_test->vector, ignore_obj, turret_idx, &col) &&
		(col.object_index == NONE || ignore_obj == NONE || object_get_ultimate_parent(col.object_index) != ignore_obj))
	{
		ray_test->t = col.t;
		ray_test->collision_normal = col.plane.n;
		return true;
	}
	/* Rescue buried downward antigrav rays (e.g. Ghost marker slightly below sand plane) */
	if (ray_test->vector.k < -0.05f)
	{
		real_point3d start_up = { ray_test->start_point.x, ray_test->start_point.y, ray_test->start_point.z + 0.35f };
		real_vector3d v_down = { 0.0f, 0.0f, -0.45f };
		if (collision_test_vector(flags, &start_up, &v_down, ignore_obj, turret_idx, &col) &&
			(col.object_index == NONE || ignore_obj == NONE || object_get_ultimate_parent(col.object_index) != ignore_obj) &&
			is_finite_p3(col.point) && is_finite_v3(col.plane.n) &&
			col.plane.n.k > 0.40f && col.point.z >= ray_test->start_point.z - 0.02f)
		{
			ray_test->t = 0.0f;
			ray_test->collision_normal = col.plane.n;
			return true;
		}
	}
	return false;
}

bool calculate_closest_points_between_havok_components(
	long hc_a, long hc_b, real_point3d *point_in_a, real_point3d *point_in_b, real *distance)
{
	s_native_havok_body *a = get_native_body_by_hc_index(hc_a);
	s_native_havok_body *b = get_native_body_by_hc_index(hc_b);
	if (!a || !b) return false;
	if (point_in_a) *point_in_a = a->transform.position;
	if (point_in_b) *point_in_b = b->transform.position;
	if (distance)
	{
		float dx = b->transform.position.x - a->transform.position.x;
		float dy = b->transform.position.y - a->transform.position.y;
		float dz = b->transform.position.z - a->transform.position.z;
		float d = sqrtf(dx * dx + dy * dy + dz * dz) - (a->radius + b->radius);
		*distance = d > 0.0f ? d : 0.0f;
	}
	return true;
}

bool calculate_closest_point_and_normal_on_havok_component(
	long hc_idx, real_point3d const *origin, real_point3d *closest_point, real_vector3d *closest_normal)
{
	s_native_havok_body *b = get_native_body_by_hc_index(hc_idx);
	if (!b || !origin) return false;
	real_vector3d v = {
		origin->x - b->transform.position.x,
		origin->y - b->transform.position.y,
		origin->z - b->transform.position.z
	};
	float len = sqrtf(v.i * v.i + v.j * v.j + v.k * v.k);
	if (len > 1e-4f)
	{
		v.i /= len; v.j /= len; v.k /= len;
	}
	else
	{
		v.i = 0.0f; v.j = 0.0f; v.k = 1.0f;
	}
	if (closest_normal) *closest_normal = v;
	if (closest_point)
	{
		closest_point->x = b->transform.position.x + v.i * b->radius;
		closest_point->y = b->transform.position.y + v.j * b->radius;
		closest_point->z = b->transform.position.z + v.k * b->radius;
	}
	return true;
}

static void integrate_rotation_rodrigues(real_matrix3x3 &m, real_vector3d const &omega, float dt)
{
	float wx = omega.i * dt, wy = omega.j * dt, wz = omega.k * dt;
	float theta = sqrtf(wx * wx + wy * wy + wz * wz);
	if (theta < 1e-6f || !is_finite_f(theta)) return;
	float kx = wx / theta, ky = wy / theta, kz = wz / theta;
	float c = cosf(theta), s = sinf(theta), omc = 1.0f - c;

	auto rot_vec = [&](real_vector3d &v) {
		float vx = v.i, vy = v.j, vz = v.k;
		float kdotv = kx * vx + ky * vy + kz * vz;
		float cx = ky * vz - kz * vy;
		float cy = kz * vx - kx * vz;
		float cz = kx * vy - ky * vx;
		v.i = vx * c + cx * s + kx * kdotv * omc;
		v.j = vy * c + cy * s + ky * kdotv * omc;
		v.k = vz * c + cz * s + kz * kdotv * omc;
	};
	rot_vec(m.forward);
	rot_vec(m.left);
	rot_vec(m.up);

	/* Gram-Schmidt orthonormalization */
	float fl = sqrtf(m.forward.i * m.forward.i + m.forward.j * m.forward.j + m.forward.k * m.forward.k);
	if (fl > 1e-5f) { m.forward.i /= fl; m.forward.j /= fl; m.forward.k /= fl; }
	else { m.forward.i = 1.0f; m.forward.j = 0.0f; m.forward.k = 0.0f; }

	float ud = m.up.i * m.forward.i + m.up.j * m.forward.j + m.up.k * m.forward.k;
	m.up.i -= ud * m.forward.i; m.up.j -= ud * m.forward.j; m.up.k -= ud * m.forward.k;
	float ul = sqrtf(m.up.i * m.up.i + m.up.j * m.up.j + m.up.k * m.up.k);
	if (ul > 1e-5f) { m.up.i /= ul; m.up.j /= ul; m.up.k /= ul; }
	else { m.up.i = 0.0f; m.up.j = 0.0f; m.up.k = 1.0f; }

	m.left.i = m.up.j * m.forward.k - m.up.k * m.forward.j;
	m.left.j = m.up.k * m.forward.i - m.up.i * m.forward.k;
	m.left.k = m.up.i * m.forward.j - m.up.j * m.forward.i;
}

static void rotate_diag_tensor_to_world(real_matrix3x3 const &R, real_matrix3x3 const &D, real_matrix3x3 *out)
{
	if (!out) return;
	float d0 = D.forward.i, d1 = D.left.j, d2 = D.up.k;
	float r00 = R.forward.i, r10 = R.forward.j, r20 = R.forward.k;
	float r01 = R.left.i,    r11 = R.left.j,    r21 = R.left.k;
	float r02 = R.up.i,      r12 = R.up.j,      r22 = R.up.k;
	out->forward.i = r00 * d0 * r00 + r01 * d1 * r01 + r02 * d2 * r02;
	out->forward.j = r10 * d0 * r00 + r11 * d1 * r01 + r12 * d2 * r02;
	out->forward.k = r20 * d0 * r00 + r21 * d1 * r01 + r22 * d2 * r02;
	out->left.i    = r00 * d0 * r10 + r01 * d1 * r11 + r02 * d2 * r12;
	out->left.j    = r10 * d0 * r10 + r11 * d1 * r11 + r12 * d2 * r12;
	out->left.k    = r20 * d0 * r10 + r21 * d1 * r11 + r22 * d2 * r12;
	out->up.i      = r00 * d0 * r20 + r01 * d1 * r21 + r02 * d2 * r22;
	out->up.j      = r10 * d0 * r20 + r11 * d1 * r21 + r12 * d2 * r22;
	out->up.k      = r20 * d0 * r20 + r21 * d1 * r21 + r22 * d2 * r22;
}

void c_havok_component::get_rigid_body_inertia_tensor(long, real_matrix3x3 *inertia_tensor)
{
	if (!inertia_tensor) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	/* Match Xbox havok_component.cpp:1061-1074 (getInertiaLocal): callers rotate to world space. */
	if (body) *inertia_tensor = body->local_inertia;
	else
	{
		memset(inertia_tensor, 0, sizeof(*inertia_tensor));
		inertia_tensor->forward.i = inertia_tensor->left.j = inertia_tensor->up.k = 1.0f;
	}
}

void c_havok_component::get_rigid_body_inverse_inertia_tensor(long, real_matrix3x3 *inv_inertia_tensor)
{
	if (!inv_inertia_tensor) return;
	s_native_havok_body *body = get_native_body_for_component(this);
	/* Match Xbox havok_component.cpp:1061-1074 (getInertiaInvLocal): callers rotate to world space. */
	if (body) *inv_inertia_tensor = body->local_inv_inertia;
	else
	{
		memset(inv_inertia_tensor, 0, sizeof(*inv_inertia_tensor));
		inv_inertia_tensor->forward.i = inv_inertia_tensor->left.j = inv_inertia_tensor->up.k = 1.0f;
	}
}

bool calculate_localized_physics_space_linear_velocity(
	long localized_hc_index,
	long,
	real_point3d const *world_position,
	real_matrix4x3 const *last_support_matrix,
	real_matrix4x3 *next_support_matrix,
	real_vector3d *last_localized_velocity,
	real_vector3d *linear_velocity,
	real_vector3d *space_acceleration,
	real_matrix3x3 *rotation)
{
	s_native_havok_body *b = get_native_body_by_hc_index(localized_hc_index);
	if (!b || !world_position) return false;
	if (next_support_matrix) *next_support_matrix = b->transform;

	real_vector3d r = {
		world_position->x - b->transform.position.x,
		world_position->y - b->transform.position.y,
		world_position->z - b->transform.position.z
	};
	real_vector3d v = {
		b->linear_velocity.i + (b->angular_velocity.j * r.k - b->angular_velocity.k * r.j),
		b->linear_velocity.j + (b->angular_velocity.k * r.i - b->angular_velocity.i * r.k),
		b->linear_velocity.k + (b->angular_velocity.i * r.j - b->angular_velocity.j * r.i)
	};
	float dt = game_tick_length();
	if (dt <= 0.0f) dt = 1.0f / 30.0f;
	if (space_acceleration)
	{
		if (last_localized_velocity)
		{
			space_acceleration->i = (v.i - last_localized_velocity->i) / dt;
			space_acceleration->j = (v.j - last_localized_velocity->j) / dt;
			space_acceleration->k = (v.k - last_localized_velocity->k) / dt;
		}
		else
		{
			space_acceleration->i = space_acceleration->j = space_acceleration->k = 0.0f;
		}
	}
	if (last_localized_velocity) *last_localized_velocity = v;
	if (linear_velocity) *linear_velocity = v;
	if (rotation && last_support_matrix)
	{
		*rotation = b->transform.matrix3x3;
	}
	return true;
}

void havok_calculate_features_in_simple_shape_phantom(long hc_idx, real minimum_k, s_havok_sphere_test *tests, long count)
{
	if (!tests || count <= 0) return;
	for (long i = 0; i < count; i++)
	{
		tests[i].hit = false;
		tests[i].distance = k_real_max;
		tests[i].havok_component_index = NONE;
		tests[i].rigid_body_index = NONE;
		tests[i].global_material_type = k_global_material_type_default;
		tests[i].is_moving_surface = false;
		tests[i].moving_surface_velocity.i = 0.0f;
		tests[i].moving_surface_velocity.j = 0.0f;
		tests[i].moving_surface_velocity.k = 0.0f;
		tests[i].collision_point.x = tests[i].collision_point.y = tests[i].collision_point.z = 0.0f;
		tests[i].collision_normal.i = 0.0f;
		tests[i].collision_normal.j = 0.0f;
		tests[i].collision_normal.k = 1.0f;
	}

	s_native_havok_body *body = get_native_body_by_hc_index(hc_idx);
	if (!body || body->object_index == NONE) return;
	object_datum *obj = object_try_and_get(body->object_index);
	if (!obj || object_get_type(body->object_index) != _object_type_vehicle) return;
	vehicle_definition const *vdef = (vehicle_definition const *)tag_get(VEHICLE_DEFINITION_TAG, obj->definition_index);
	if (!vdef) return;

	s_havok_vehicle_physics_definition const &vphys = vdef->vehicle.physics;
	bool use_antigrav_fallback = (vphys.friction_points.count <= 0 && vphys.anti_gravity_points.count > 0 && vphys.anti_gravity_points.address != NULL);
	long fp_count = use_antigrav_fallback
		? std::min<long>(count, vphys.anti_gravity_points.count)
		: std::min<long>(count, vphys.friction_points.count);
	if (fp_count <= 0 || (!use_antigrav_fallback && !vphys.friction_points.address)) return;

	unsigned long const flags = _collision_test_for_vehicles_flags | FLAG(_collision_test_front_facing_surfaces_bit);
	real_vector3d cast_up = body->transform.matrix3x3.up;
	if (!is_finite_v3(cast_up) || cast_up.k < 0.25f)
	{
		cast_up = *global_up3d;
	}
	else
	{
		normalize3d(&cast_up);
	}
	real_vector3d cast_down = { -cast_up.i, -cast_up.j, -cast_up.k };
	real_vector3d veh_fwd = body->transform.matrix3x3.forward;
	if (!is_finite_v3(veh_fwd) || normalize3d(&veh_fwd) <= 1e-4f) veh_fwd = *global_forward3d;
	real_vector3d veh_left = body->transform.matrix3x3.left;
	if (!is_finite_v3(veh_left) || normalize3d(&veh_left) <= 1e-4f) veh_left = *global_left3d;
	float const up_shift = 0.40f;
	long const turret_idx = find_vehicle_child_turret(obj);

	for (long i = 0; i < fp_count; i++)
	{
		string_id m_name = (string_id)0;
		float rad = 0.35f;
		if (use_antigrav_fallback)
		{
			s_anti_gravity_point_definition const *ap = TAG_BLOCK_GET_ELEMENT(&vphys.anti_gravity_points, i, s_anti_gravity_point_definition const);
			if (!ap) continue;
			m_name = ap->marker_name;
			rad = (is_finite_f(ap->antigrav_height) && ap->antigrav_height > 0.05f)
				? ap->antigrav_height
				: ((is_finite_f(ap->radius) && ap->radius > 0.05f) ? ap->radius : 0.45f);
		}
		else
		{
			s_friction_point_definition const *fp = TAG_BLOCK_GET_ELEMENT(&vphys.friction_points, i, s_friction_point_definition const);
			if (!fp) continue;
			m_name = fp->marker_name;
			rad = (is_finite_f(fp->radius) && fp->radius > 0.02f) ? fp->radius : 0.35f;
		}
		object_marker marker;
		short mcnt = object_get_markers_by_string_id(body->object_index, m_name, &marker, 1);
		if (mcnt <= 0 || !is_finite_p3(marker.matrix.position)) continue;

		if (use_antigrav_fallback)
		{
			float ray_len = up_shift + rad + 0.05f;
			real_point3d start = {
				marker.matrix.position.x + cast_up.i * up_shift,
				marker.matrix.position.y + cast_up.j * up_shift,
				marker.matrix.position.z + cast_up.k * up_shift
			};
			real_vector3d ray = { cast_down.i * ray_len, cast_down.j * ray_len, cast_down.k * ray_len };
			collision_result col;
			if (collision_test_vector(flags, &start, &ray, body->object_index, turret_idx, &col) &&
				(col.object_index == NONE || object_get_ultimate_parent(col.object_index) != body->object_index) &&
				is_finite_p3(col.point) && is_finite_v3(col.plane.n) && col.plane.n.k >= minimum_k)
			{
				float perp_dist = 0.0f;
				if (oh2_vehicle_sphere_probe_distance(
					marker.matrix.position.x, marker.matrix.position.y, marker.matrix.position.z,
					col.point.x, col.point.y, col.point.z,
					col.plane.n.i, col.plane.n.j, col.plane.n.k,
					rad, true, &perp_dist))
				{
					tests[i].hit = true;
					tests[i].distance = perp_dist;
					tests[i].collision_point = col.point;
					tests[i].collision_normal = col.plane.n;
					tests[i].global_material_type = col.global_material_type;
					real_vector3d cvel = {};
					c_havok_component::e_conveyor_belt_state cstate = c_havok_component::_conveyor_belt_state_none;
					if (resolve_conveyor_from_collision(col, &cvel, &cstate) && cstate == c_havok_component::_conveyor_belt_state_moving)
					{
						tests[i].is_moving_surface = true;
						tests[i].moving_surface_velocity = cvel;
					}
					if (col.object_index != NONE)
					{
						object_datum *hit_obj = object_try_and_get(col.object_index);
						if (hit_obj && hit_obj->object.havok_component_index != NONE)
						{
							tests[i].havok_component_index = hit_obj->object.havok_component_index;
							tests[i].rigid_body_index = 0;
						}
					}
				}
			}
		}
		else
		{
			/* 5-point wheel sphere patch: center + 4 horizontal perimeter probes along chassis forward/left
			 * so tires detect curbs, rocks, and ledges before the axle reaches them. */
			float const offs[5][2] = {
				{ 0.0f, 0.0f },
				{ 0.50f * rad, 0.0f },
				{ -0.50f * rad, 0.0f },
				{ 0.0f, 0.50f * rad },
				{ 0.0f, -0.50f * rad }
			};
			bool found_best = false;
			float best_dist = k_real_max;
			collision_result best_col = {};
			for (int pi = 0; pi < 5; pi++)
			{
				bool const is_center = (pi == 0);
				float ray_len = up_shift + (is_center ? rad : (0.90f * rad)) + 0.05f;
				real_point3d start = {
					marker.matrix.position.x + veh_fwd.i * offs[pi][0] + veh_left.i * offs[pi][1] + cast_up.i * up_shift,
					marker.matrix.position.y + veh_fwd.j * offs[pi][0] + veh_left.j * offs[pi][1] + cast_up.j * up_shift,
					marker.matrix.position.z + veh_fwd.k * offs[pi][0] + veh_left.k * offs[pi][1] + cast_up.k * up_shift
				};
				real_vector3d ray = { cast_down.i * ray_len, cast_down.j * ray_len, cast_down.k * ray_len };
				collision_result col;
				if (collision_test_vector(flags, &start, &ray, body->object_index, turret_idx, &col) &&
					(col.object_index == NONE || object_get_ultimate_parent(col.object_index) != body->object_index) &&
					is_finite_p3(col.point) && is_finite_v3(col.plane.n) && col.plane.n.k >= minimum_k)
				{
					float dist = 0.0f;
					if (oh2_vehicle_sphere_probe_distance(
						marker.matrix.position.x, marker.matrix.position.y, marker.matrix.position.z,
						col.point.x, col.point.y, col.point.z,
						col.plane.n.i, col.plane.n.j, col.plane.n.k,
						rad, is_center, &dist) &&
						(!found_best || dist < best_dist))
					{
						found_best = true;
						best_dist = dist;
						best_col = col;
					}
				}
			}
			if (found_best)
			{
				tests[i].hit = true;
				tests[i].distance = best_dist;
				tests[i].collision_point = best_col.point;
				tests[i].collision_normal = best_col.plane.n;
				tests[i].global_material_type = best_col.global_material_type;
				real_vector3d cvel = {};
				c_havok_component::e_conveyor_belt_state cstate = c_havok_component::_conveyor_belt_state_none;
				if (resolve_conveyor_from_collision(best_col, &cvel, &cstate) && cstate == c_havok_component::_conveyor_belt_state_moving)
				{
					tests[i].is_moving_surface = true;
					tests[i].moving_surface_velocity = cvel;
				}
				if (best_col.object_index != NONE)
				{
					object_datum *hit_obj = object_try_and_get(best_col.object_index);
					if (hit_obj && hit_obj->object.havok_component_index != NONE)
					{
						tests[i].havok_component_index = hit_obj->object.havok_component_index;
						tests[i].rigid_body_index = 0;
					}
				}
			}
		}
	}
}

/* ---------- c_character_physics_component (delegates to compiled Halo 2 mode datums) */

void c_character_physics_component::initialize(long object_index)
{
	m_mode = _mode_none;
	m_collision_damage_immunity_counter = 0;
	m_object_index = object_index;
	m_localized_physics_object_index = NONE;
	m_localized_physics_object_in_use_index = NONE;
	memset(m_character_physics_mode_datum_buffer, 0, sizeof(m_character_physics_mode_datum_buffer));
}

void c_character_physics_component::set_mode(e_mode mode)
{
	e_mode old_mode = (e_mode)m_mode;
	if (old_mode == mode) return;

	if (old_mode != _mode_none)
	{
		switch (old_mode)
		{
		case _mode_ground:
			get_mode_ground()->dispose();
			break;
		case _mode_flying:
			get_mode_flying()->dispose();
			break;
		case _mode_dead:
			get_mode_dead()->dispose();
			break;
		case _mode_melee:
			get_mode_melee()->dispose();
			break;
		case _mode_posture:
		case _mode_climbing:
			get_mode_sentinel()->dispose(m_object_index);
			break;
		default:
			break;
		}
	}

	m_mode = (byte)mode;
	memset(m_character_physics_mode_datum_buffer, 0, sizeof(m_character_physics_mode_datum_buffer));
	switch (mode)
	{
	case _mode_ground:
		get_mode_ground()->initialize();
		break;
	case _mode_flying:
		get_mode_flying()->initialize();
		break;
	case _mode_dead:
		get_mode_dead()->initialize();
		break;
	case _mode_melee:
		get_mode_melee()->initialize();
		break;
	case _mode_posture:
	case _mode_climbing:
		{
			real_point3d pos = { 0.0f, 0.0f, 0.0f };
			if (m_object_index != NONE) object_get_origin(m_object_index, &pos);
			get_mode_sentinel()->initialize(mode == _mode_climbing, &pos);
		}
		break;
	default:
		break;
	}

	if (m_object_index != NONE &&
		(old_mode == _mode_dead || mode == _mode_dead ||
		old_mode == _mode_posture || old_mode == _mode_climbing ||
		mode == _mode_posture || mode == _mode_climbing))
	{
		havok_object_rebuild(m_object_index);
	}
}

c_character_physics_component::e_mode c_character_physics_component::get_mode() const
{
	return (e_mode)m_mode;
}

bool c_character_physics_component::is_sentinel_mode() const
{
	return m_mode == _mode_posture || m_mode == _mode_climbing;
}

long c_character_physics_component::get_localized_physics_object_index() const
{
	return m_localized_physics_object_index;
}

long c_character_physics_component::get_localized_physics_object_in_use_index() const
{
	return m_localized_physics_object_in_use_index;
}

void c_character_physics_component::copy_localized_physics(c_character_physics_component const *src)
{
	if (!src) return;
	m_localized_physics_object_index = src->m_localized_physics_object_index;
	m_localized_physics_object_in_use_index = src->m_localized_physics_object_in_use_index;
}

bool c_character_physics_component::is_immune_to_collision_damage() const
{
	return m_collision_damage_immunity_counter > 0;
}

c_character_physics_mode_ground_datum *c_character_physics_component::get_mode_ground()
{
	return reinterpret_cast<c_character_physics_mode_ground_datum *>(m_character_physics_mode_datum_buffer);
}

c_character_physics_mode_flying_datum *c_character_physics_component::get_mode_flying()
{
	return reinterpret_cast<c_character_physics_mode_flying_datum *>(m_character_physics_mode_datum_buffer);
}

c_character_physics_mode_dead_datum *c_character_physics_component::get_mode_dead()
{
	return reinterpret_cast<c_character_physics_mode_dead_datum *>(m_character_physics_mode_datum_buffer);
}

c_character_physics_mode_sentinel_datum *c_character_physics_component::get_mode_sentinel()
{
	return reinterpret_cast<c_character_physics_mode_sentinel_datum *>(m_character_physics_mode_datum_buffer);
}

c_character_physics_mode_melee_datum *c_character_physics_component::get_mode_melee()
{
	return reinterpret_cast<c_character_physics_mode_melee_datum *>(m_character_physics_mode_datum_buffer);
}

static void ensure_valid_ortho_vectors(real_vector3d *forward, real_vector3d *up)
{
	if (!forward || !up) return;
	if (!is_finite_v3(*forward) || magnitude_squared3d(forward) < 1e-6f)
	{
		*forward = *global_forward3d;
	}
	else
	{
		normalize3d(forward);
	}
	if (!is_finite_v3(*up) || magnitude_squared3d(up) < 1e-6f)
	{
		*up = *global_up3d;
	}
	else
	{
		normalize3d(up);
	}
	real_vector3d left;
	cross_product3d(up, forward, &left);
	if (magnitude_squared3d(&left) < 1e-6f)
	{
		*up = *global_up3d;
		cross_product3d(up, forward, &left);
		if (magnitude_squared3d(&left) < 1e-6f)
		{
			*forward = *global_forward3d;
			cross_product3d(up, forward, &left);
		}
	}
	normalize3d(&left);
	cross_product3d(forward, &left, up);
	normalize3d(up);
}

void c_character_physics_component::snap_facing(real_vector3d *forward, real_vector3d *up, s_character_physics_update_input_datum const *in)
{
	if (forward && up && in && in->havok_component_index != NONE && in->character_physics_definition)
	{
		switch (m_mode)
		{
		case _mode_ground: get_mode_ground()->snap_facing(forward, up, in); break;
		case _mode_flying: get_mode_flying()->snap_facing(forward, up, in); break;
		case _mode_dead: get_mode_dead()->snap_facing(forward, up, in); break;
		case _mode_melee: get_mode_melee()->snap_facing(forward, up, in); break;
		case _mode_posture:
		case _mode_climbing: get_mode_sentinel()->snap_facing(forward, up, in); break;
		default: break;
		}
	}
	ensure_valid_ortho_vectors(forward, up);
}

void c_character_physics_component::ping_collision_damage_immunity_counter()
{
	real const k_collision_damage_immunity_duration = 0.3f;
	m_collision_damage_immunity_counter = (byte)game_seconds_to_ticks_round(k_collision_damage_immunity_duration);
}

void c_character_physics_component::update_animation(s_character_physics_update_output_datum *physics_output, s_character_physics_update_input_datum const *physics_input)
{
	if (!physics_output || !physics_input) return;
	if (TEST_BIT(physics_input->flags, s_character_physics_update_input_datum::_urgent_transition_to_idle_state_bit))
	{
		physics_output->animation_state = s_character_physics_update_output_datum::_state_idle;
		physics_output->animation_state_urgent = true;
	}
	else
	{
		switch (get_mode())
		{
		case _mode_ground:
			get_mode_ground()->update_animation(physics_output, physics_input);
			break;
		case _mode_flying:
			get_mode_flying()->update_animation(physics_output, physics_input);
			break;
		case _mode_dead:
			get_mode_dead()->update_animation(physics_output, physics_input);
			break;
		case _mode_melee:
			get_mode_melee()->update_animation(physics_output, physics_input);
			break;
		case _mode_posture:
		case _mode_climbing:
			get_mode_sentinel()->update_animation(physics_output, physics_input);
			break;
		default:
			break;
		}
	}
}

void c_character_physics_component::update(s_character_physics_update_output_datum *out, s_character_physics_update_input_datum const *in)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	out->local_space_rotation = global_identity4x3->matrix3x3;
	out->animation_state = s_character_physics_update_output_datum::_state_none;
	out->animation_state_urgent = false;
	out->new_velocity = *global_zero_vector3d;
	SET_BIT(out->flags, s_character_physics_update_output_datum::_can_swap_shape_bit, true);

	if (m_collision_damage_immunity_counter > 0) m_collision_damage_immunity_counter--;

	if (in)
	{
		out->forward = in->forward;
		out->up = in->up;

		if (in->havok_component_index != NONE && in->character_physics_definition)
		{
			switch (m_mode)
			{
			case _mode_ground:
				get_mode_ground()->update(out, in);
				break;
			case _mode_flying:
				get_mode_flying()->update(out, in);
				break;
			case _mode_dead:
				get_mode_dead()->update(out, in);
				break;
			case _mode_melee:
				ping_collision_damage_immunity_counter();
				get_mode_melee()->update(out, in);
				break;
			case _mode_posture:
			case _mode_climbing:
				get_mode_sentinel()->update(out, in);
				break;
			default:
				break;
			}
			update_animation(out, in);
		}
	}

	ensure_valid_ortho_vectors(&out->forward, &out->up);

	if (in && in->character_physics_definition &&
		in->character_physics_definition->flags.test(s_character_physics_definition::_not_physical_bit) &&
		m_object_index != NONE)
	{
		real_point3d new_position;
		object_set_velocities(m_object_index, &out->new_velocity, NULL);
		point_from_line3d(&in->position, &out->new_velocity, game_tick_length(), &new_position);
		object_move_position(m_object_index, &new_position, NULL, NULL, NULL);
	}
}

void c_character_physics_component::move(s_character_physics_move_output_datum *out, s_character_physics_move_input_datum const *in)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	out->localized_physics_in_use_object_index = NONE;
	out->ground.ground_contact_point_index = NONE;
	out->ground.bumped_object_index = NONE;
	SET_BIT(out->flags, s_character_physics_move_output_datum::_no_contact_with_ground_bit, true);

	if (!in || in->havok_component_index == NONE || !in->character_physics_definition) return;

	switch (m_mode)
	{
	case _mode_ground: get_mode_ground()->move(out, in); break;
	case _mode_flying: get_mode_flying()->move(out, in); break;
	case _mode_dead: get_mode_dead()->move(out, in); break;
	case _mode_melee: get_mode_melee()->move(out, in); break;
	case _mode_posture:
	case _mode_climbing: get_mode_sentinel()->move(out, in); break;
	default: break;
	}

	if (out->localized_physics_in_use_object_index == get_localized_physics_object_index())
	{
		m_localized_physics_object_in_use_index = out->localized_physics_in_use_object_index;
	}
	else if (m_localized_physics_object_index == NONE)
	{
		m_localized_physics_object_in_use_index = NONE;
	}
}

/* ---------- character_physics_*_input_datum_initialize* */

void character_physics_update_input_datum_initialize(
	long object_index,
	s_character_physics_update_input_datum *in,
	c_character_physics_component *comp,
	s_character_physics_definition const *def,
	long havok_component_index,
	c_animation_manager const *animation_manager,
	real movement_scale,
	e_havok_group havok_group,
	bool connected_to_physics,
	bool playing_turning_animation,
	bool animation_control_exact_facing,
	bool ignore_animation_translation,
	bool at_rest,
	bool airborne,
	bool slipping,
	bool stunned,
	real gravity,
	real boost_power,
	real_vector3d const *throttle,
	real_point3d const *position,
	real_vector3d const *forward,
	real_vector3d const *up,
	real_vector3d const *desired_facing_vector,
	real_vector3d const *aiming,
	real_vector3d const *velocity,
	hkShape const *shape_switch_request)
{
	if (!in) return;
	memset(in, 0, sizeof(*in));
	in->mode = comp ? comp->get_mode() : c_character_physics_component::_mode_ground;
	in->sub_initialized = false;
	in->character_physics_definition = def;
	in->localized_physics_object_index = comp ? comp->get_localized_physics_object_index() : NONE;
	in->localized_physics_in_use_object_index = comp ? comp->get_localized_physics_object_in_use_index() : NONE;
	SET_BIT(in->flags, s_character_physics_update_input_datum::_connected_to_physics_bit, connected_to_physics);
	SET_BIT(in->flags, s_character_physics_update_input_datum::_at_rest_bit, at_rest);
	SET_BIT(in->flags, s_character_physics_update_input_datum::_airborne_bit, airborne);
	SET_BIT(in->flags, s_character_physics_update_input_datum::_slipping_bit, slipping);
	SET_BIT(in->flags, s_character_physics_update_input_datum::_stunned_bit, stunned);
	in->havok_component_index = havok_component_index;
	in->animation_manager = animation_manager;
	in->movement_scale = movement_scale;
	in->havok_group = havok_group;
	in->gravity = gravity;
	in->boost_power = boost_power;
	in->acceleration_maximum = 12.0f;
	in->airborne_acceleration_maximum = 2.0f;
	in->shape_switch_request = shape_switch_request;
	if (throttle) in->throttle = *throttle;
	if (position) in->position = *position;
	if (forward) in->forward = *forward;
	if (up) in->up = *up;
	if (desired_facing_vector) in->desired_facing_vector = *desired_facing_vector;
	if (aiming) in->aiming = *aiming;
	if (velocity) in->velocity = *velocity;
	in->desired_movement_speed.i = 0.0f;
	in->desired_movement_speed.j = 0.0f;
	in->desired_movement_speed.k = 0.0f;
	in->acceleration_maximum = 4.8f;
	in->airborne_acceleration_maximum = 0.0f;
	/* Mirror character_physics.cpp:446-491: drive AI/scripted bipeds from animation root motion & yaw delta FIRST */
	if (animation_manager && animation_manager->valid() && !ignore_animation_translation)
	{
		real_vector3d anim_vel = { 0.0f, 0.0f, 0.0f };
		real anim_yaw_rate = 0.0f;
		animation_manager->read_state_motion_data(object_index, &anim_vel, &anim_yaw_rate);
		if (is_finite_v3(anim_vel))
		{
			scale_vector3d(&anim_vel, movement_scale, &in->desired_movement_speed);
		}
		if (is_finite_f(anim_yaw_rate) && fabsf(anim_yaw_rate) > 1e-4f)
		{
			real_vector3d new_fwd = in->forward;
			real apply_yaw = game_tick_length() * anim_yaw_rate;
			rotate_vector_about_axis(&new_fwd, &in->up, sine(apply_yaw), cosine(apply_yaw));
			if (animation_control_exact_facing && playing_turning_animation && desired_facing_vector)
			{
				real fdot = dot_product3d(desired_facing_vector, &in->forward);
				if (fdot > 0.5f)
				{
					real_vector3d prev_c, cur_c;
					cross_product3d(desired_facing_vector, &in->forward, &prev_c);
					cross_product3d(desired_facing_vector, &new_fwd, &cur_c);
					bool turned_away = (fdot > 0.99f && dot_product3d(desired_facing_vector, &new_fwd) < fdot);
					if (dot_product3d(&prev_c, &in->up) * dot_product3d(&cur_c, &in->up) <= 0.0f || turned_away)
					{
						new_fwd = *desired_facing_vector;
						SET_BIT(in->flags, s_character_physics_update_input_datum::_urgent_transition_to_idle_state_bit, true);
					}
				}
			}
			in->forward = new_fwd;
		}
	}
	in->ground.last_support_havok_component_index = NONE;
	in->ground.last_support_havok_component_matrix = *global_identity4x3;
	in->ground.ground_plane = *global_up3d;
	in->ground.movement_forward = in->forward;
	ensure_valid_ortho_vectors(&in->ground.movement_forward, &in->up);
}

void character_physics_update_input_datum_initialize_ground(
	s_character_physics_update_input_datum *in,
	c_character_physics_component *comp,
	bool disable_player_physics,
	bool walking,
	bool effected_by_phantom,
	real stun_fraction,
	real crouch)
{
	if (!in) return;
	in->sub_initialized = true;
	in->ground.stun_fraction = stun_fraction;
	in->ground.effected_by_phantom_this_tick = effected_by_phantom;
	in->ground.movement_forward = in->forward;

	if (TEST_BIT(in->flags, s_character_physics_update_input_datum::_airborne_bit))
	{
		crouch = 0.0f;
	}
	crouch = std::min<float>(1.0f, std::max<float>(0.0f, crouch));

	if (comp)
	{
		c_character_physics_mode_ground_datum *g = comp->get_mode_ground();
		in->ground.last_support_havok_component_index = g->get_support_havok_component_index();
		if (g->get_support_havok_component_matrix())
			in->ground.last_support_havok_component_matrix = *g->get_support_havok_component_matrix();
		if (g->has_ground_plane())
			in->ground.ground_plane = *g->get_ground_plane();
	}

	/* Exact Xbox character_physics.cpp:515-545 player vs AI ground velocity & acceleration */
	if (in->character_physics_definition &&
		in->character_physics_definition->flags.test(s_character_physics_definition::_use_player_physics_bit) &&
		!disable_player_physics)
	{
		s_game_globals *globals = scenario_get_game_globals();
		if (globals && globals->player_information.count > 0 && globals->player_information.address)
		{
			s_game_globals_player_information const *pi = TAG_BLOCK_GET_ELEMENT(&globals->player_information, 0, s_game_globals_player_information);
			if (pi)
			{
				real_vector3d throttle = in->throttle;
				float t2 = throttle.i * throttle.i + throttle.j * throttle.j + throttle.k * throttle.k;
				if (t2 > 1.0f)
				{
					float inv = 1.0f / sqrtf(t2);
					throttle.i *= inv; throttle.j *= inv; throttle.k *= inv;
				}
				float fwd_spd = (throttle.i > 0.0f)
					? ((1.0f - crouch) * pi->run_forward_speed + crouch * pi->sneak_forward_speed)
					: ((1.0f - crouch) * pi->run_backward_speed + crouch * pi->sneak_backward_speed);
				float side_spd = (1.0f - crouch) * pi->run_sideways_speed + crouch * pi->sneak_sideways_speed;
				in->acceleration_maximum = (1.0f - crouch) * pi->run_acceleration + crouch * pi->sneak_acceleration;
				in->airborne_acceleration_maximum = pi->airborne_acceleration;
				if (walking)
				{
					fwd_spd = (throttle.i > 0.0f) ? pi->walking_speed : 0.0f;
					side_spd = 0.0f;
				}
				in->desired_movement_speed.i = throttle.i * fwd_spd * in->boost_power;
				in->desired_movement_speed.j = throttle.j * side_spd * in->boost_power;
				in->desired_movement_speed.k = 0.0f;

				real_vector3d mf = in->desired_facing_vector;
				float mflen2 = mf.i * mf.i + mf.j * mf.j + mf.k * mf.k;
				if (mflen2 < 1e-4f) mf = in->aiming;
				float up_dot = mf.i * in->up.i + mf.j * in->up.j + mf.k * in->up.k;
				mf.i -= up_dot * in->up.i;
				mf.j -= up_dot * in->up.j;
				mf.k -= up_dot * in->up.k;
				float mlen = sqrtf(mf.i * mf.i + mf.j * mf.j + mf.k * mf.k);
				if (mlen > 0.001f)
				{
					mf.i /= mlen; mf.j /= mlen; mf.k /= mlen;
					in->ground.movement_forward = mf;
				}
				ensure_valid_ortho_vectors(&in->ground.movement_forward, &in->up);
			}
		}
	}
	else if (!TEST_BIT(in->flags, s_character_physics_update_input_datum::_slipping_bit) &&
		!TEST_BIT(in->flags, s_character_physics_update_input_datum::_airborne_bit))
	{
		in->acceleration_maximum = k_real_max;
	}
}

void character_physics_update_input_datum_initialize_flying(
	long, s_character_physics_update_input_datum *in, c_character_physics_component *, real bank, real)
{
	if (!in) return;
	in->sub_initialized = true;
	in->flying.bank = bank;
}

void character_physics_update_input_datum_initialize_dead(
	s_character_physics_update_input_datum *in, c_character_physics_component *comp, bool update_size, bool in_relaxation)
{
	if (!in) return;
	in->sub_initialized = true;
	in->dead.update_size = update_size;
	in->dead.in_relaxation_state = in_relaxation;
	if (comp)
		in->dead.resting_surface_normal = *comp->get_mode_dead()->get_resting_surface_normal();
	else
		in->dead.resting_surface_normal = *global_up3d;
}

void character_physics_update_input_datum_initialize_sentinel(
	s_character_physics_update_input_datum *in, c_character_physics_component *,
	c_animation_id anim_id, real_point3d const *pos, real_point3d const *anim_pos, real_vector3d const *desired_vel)
{
	if (!in) return;
	in->sub_initialized = true;
	in->sentinel.animation_id = anim_id;
	if (pos) in->sentinel.position = *pos;
	if (anim_pos) in->sentinel.animation_position = *anim_pos;
	if (desired_vel) in->sentinel.desired_velocity = *desired_vel;
}

void character_physics_update_input_datum_initialize_melee(
	s_character_physics_update_input_datum *in, c_character_physics_component *,
	bool has_target, real_point3d const *target_pos, real_vector3d const *target_vel, real target_dist)
{
	if (!in) return;
	in->sub_initialized = true;
	in->melee.has_target = has_target;
	in->melee.target_distance = target_dist;
	if (target_pos) in->melee.target_position = *target_pos;
	if (target_vel) in->melee.target_velocity = *target_vel;
}

void character_physics_move_input_datum_initialize(
	s_character_physics_move_input_datum *in,
	c_character_physics_component *comp,
	s_character_physics_definition const *def,
	long havok_component_index,
	long local_physics_space_object_index,
	bool at_rest,
	bool airborne,
	bool running_custom_anim,
	bool recovering_from_jump,
	bool jumped,
	real_point3d const *position,
	real_vector3d const *aiming,
	real_vector3d const *throttle)
{
	if (!in) return;
	memset(in, 0, sizeof(*in));
	in->character_physics_definition = def;
	in->localized_physics_object_index = comp ? comp->get_localized_physics_object_index() : NONE;
	in->localized_physics_in_use_object_index = comp ? comp->get_localized_physics_object_in_use_index() : NONE;
	in->local_physics_space_object_index = local_physics_space_object_index;
	in->mode = comp ? comp->get_mode() : c_character_physics_component::_mode_ground;
	in->sub_initialized = false;
	SET_BIT(in->flags, s_character_physics_move_input_datum::_at_rest_bit, at_rest);
	SET_BIT(in->flags, s_character_physics_move_input_datum::_airborne_bit, airborne);
	SET_BIT(in->flags, s_character_physics_move_input_datum::_running_custom_animation_with_no_translation_bit, running_custom_anim);
	SET_BIT(in->flags, s_character_physics_move_input_datum::_recovering_from_jump_bit, recovering_from_jump);
	SET_BIT(in->flags, s_character_physics_move_input_datum::_jumped_bit, jumped);
	in->havok_component_index = havok_component_index;
	if (position) in->position = *position;
	if (aiming) in->aiming = *aiming;
	if (throttle) in->throttle = *throttle;
	in->ground.last_support_havok_component_index = NONE;
}

void character_physics_move_input_datum_initialize_ground(s_character_physics_move_input_datum *in, c_character_physics_component *comp)
{
	if (!in) return;
	in->sub_initialized = true;
	if (comp)
		in->ground.last_support_havok_component_index = comp->get_mode_ground()->get_support_havok_component_index();
}

void character_physics_move_input_datum_initialize_flying(s_character_physics_move_input_datum *in, c_character_physics_component *)
{
	if (!in) return;
	in->sub_initialized = true;
}

void character_physics_move_input_datum_initialize_dead(s_character_physics_move_input_datum *in, c_character_physics_component *, bool in_relaxation)
{
	if (!in) return;
	in->sub_initialized = true;
	in->dead.in_relaxation_state = in_relaxation;
}

void character_physics_move_input_datum_initialize_sentinel(s_character_physics_move_input_datum *in, c_character_physics_component *, real_point3d const *pos)
{
	if (!in) return;
	in->sub_initialized = true;
	if (pos) in->sentinel.sentinel_physics_position = *pos;
}

void character_physics_move_input_datum_initialize_melee(s_character_physics_move_input_datum *in, c_character_physics_component *)
{
	if (!in) return;
	in->sub_initialized = true;
}

/* ---------- Tier 1 native physics / Havok non-shape implementations */

static real const k_native_velocity_clipping_time = 0.35f;

static void fill_hk_transform_from_matrix4x3(hkTransform *out, real_matrix4x3 const *src)
{
	if (!out || !src) return;
	out->m_rotation.m_col0.set(src->matrix3x3.forward.i, src->matrix3x3.forward.j, src->matrix3x3.forward.k, 0.0f);
	out->m_rotation.m_col1.set(src->matrix3x3.left.i, src->matrix3x3.left.j, src->matrix3x3.left.k, 0.0f);
	out->m_rotation.m_col2.set(src->matrix3x3.up.i, src->matrix3x3.up.j, src->matrix3x3.up.k, 0.0f);
	out->m_translation.set(src->position.x, src->position.y, src->position.z, 0.0f);
}

bool c_havok_component::compute_function_value(string_id function, real *value, bool *active)
{
	if (!value) return false;
	bool result = true;
	switch (function)
	{
	case _string_id_phantom_power:
		*value = (real)m_phantom_power_scale / 255.0f;
		break;
	case _string_id_phantom_speed:
		*value = (real)m_phantom_speed_scale / 255.0f;
		break;
	case _string_id_phantom_on:
		*value = TEST_BIT(m_flags, _phantoms_powered_bit) ? 1.0f : 0.0f;
		break;
	default:
		result = false;
		break;
	}
	if (result && active != NULL)
	{
		*active = (*value > 0.0f);
	}
	return result;
}

void c_havok_component::expire_next_update_last_clipping_velocity()
{
	long clip_ticks = game_seconds_to_ticks_round(k_native_velocity_clipping_time);
	if (is_last_velocity_clipping_active())
	{
		m_last_velocity_clipped_tick = game_time_get() - clip_ticks + 1;
	}
	s_native_havok_body *body = get_native_body_for_component(this);
	if (body)
	{
		body->last_velocity_clipped = false;
	}
}

void c_havok_component::notify_matrices_clean()
{
	SET_BIT(m_flags, _matrices_dirty_bit, false);
}

static real native_phantom_accel_mag(
	real distance,
	real base_acceleration,
	real current_velocity,
	real maximum_velocity,
	real stop_distance,
	real falloff_exponent,
	bool ignore_distance)
{
	real dt = game_tick_length();
	real accel = (falloff_exponent > 1e-4f) ? powf(fabsf(distance), falloff_exponent) * base_acceleration : base_acceleration;
	real dv = accel * dt;
	real max_change = fabsf(dv);
	real target_v = current_velocity;
	real rem_dist = distance - stop_distance;
	if (dv > 1e-4f)
	{
		real stopping_dist = 0.5f * (current_velocity / dv + 1.0f) * (current_velocity * dt);
		if (ignore_distance || (rem_dist > stopping_dist && dv < rem_dist))
			target_v = current_velocity + dv;
		else if (rem_dist < 0.0f)
			target_v = current_velocity;
		else
			target_v = sqrtf(std::max<float>(0.0f, 2.0f * rem_dist * dv));
		target_v = std::min<float>(target_v, maximum_velocity);
	}
	else
	{
		target_v = std::max<float>(current_velocity + dv, -maximum_velocity);
	}
	return std::max<float>(-max_change, std::min<float>(max_change, target_v - current_velocity));
}

static bool point_in_phantom_primitive(
	s_physics_model_definition const *pdef,
	real_point3d const &lp,
	s_physics_model_phantom_type const **out_pt)
{
	auto resolve_pt = [&](s_physics_model_primitive const *prim) -> s_physics_model_phantom_type const *
	{
		if (!prim) return NULL;
		bool is_ph = (prim->phantom_block_index >= 0);
		long pt_idx = NONE;
		if (prim->material_index >= 0 && prim->material_index < pdef->materials.count && pdef->materials.address)
		{
			s_physics_model_material const *mat = TAG_BLOCK_GET_ELEMENT(&pdef->materials, prim->material_index, s_physics_model_material);
			if (mat && mat->phantom_type_block_index >= 0 && mat->phantom_type_block_index < pdef->phantom_types.count)
			{
				pt_idx = mat->phantom_type_block_index;
				is_ph = true;
			}
		}
		if (!is_ph || pdef->phantom_types.count <= 0 || !pdef->phantom_types.address) return NULL;
		if (pt_idx == NONE) pt_idx = 0;
		return TAG_BLOCK_GET_ELEMENT(&pdef->phantom_types, pt_idx, s_physics_model_phantom_type);
	};

	const float pad = 0.20f;
	if (pdef->pills.count > 0 && pdef->pills.address)
	{
		for (long i = 0; i < pdef->pills.count; i++)
		{
			s_physics_model_pill const *pl = TAG_BLOCK_GET_ELEMENT(&pdef->pills, i, s_physics_model_pill);
			s_physics_model_phantom_type const *pt = resolve_pt(pl);
			if (!pt) continue;
			float r = fabsf(pl->pill_shape.getRadius()) + pad;
			hkVector4 const &va = pl->pill_shape.getVertex(0);
			hkVector4 const &vb = pl->pill_shape.getVertex(1);
			float abx = vb(0) - va(0), aby = vb(1) - va(1), abz = vb(2) - va(2);
			float ab2 = abx * abx + aby * aby + abz * abz;
			float t = (ab2 > 1e-6f) ? ((lp.x - va(0)) * abx + (lp.y - va(1)) * aby + (lp.z - va(2)) * abz) / ab2 : 0.0f;
			t = std::max<float>(0.0f, std::min<float>(1.0f, t));
			float dx = lp.x - (va(0) + abx * t);
			float dy = lp.y - (va(1) + aby * t);
			float dz = lp.z - (va(2) + abz * t);
			if (dx * dx + dy * dy + dz * dz <= r * r)
			{
				if (out_pt) *out_pt = pt;
				return true;
			}
		}
	}
	if (pdef->boxes.count > 0 && pdef->boxes.address)
	{
		for (long i = 0; i < pdef->boxes.count; i++)
		{
			s_physics_model_box const *bx = TAG_BLOCK_GET_ELEMENT(&pdef->boxes, i, s_physics_model_box);
			s_physics_model_phantom_type const *pt = resolve_pt(bx);
			if (!pt) continue;
			hkTransform const &tf = bx->transform_shape.getTransform();
			float rx = lp.x - tf.getTranslation()(0);
			float ry = lp.y - tf.getTranslation()(1);
			float rz = lp.z - tf.getTranslation()(2);
			float lx = rx * tf.getRotation().m_col0(0) + ry * tf.getRotation().m_col0(1) + rz * tf.getRotation().m_col0(2);
			float ly = rx * tf.getRotation().m_col1(0) + ry * tf.getRotation().m_col1(1) + rz * tf.getRotation().m_col1(2);
			float lz = rx * tf.getRotation().m_col2(0) + ry * tf.getRotation().m_col2(1) + rz * tf.getRotation().m_col2(2);
			if (fabsf(lx) <= fabsf(bx->box_shape.m_halfExtents(0)) + pad &&
				fabsf(ly) <= fabsf(bx->box_shape.m_halfExtents(1)) + pad &&
				fabsf(lz) <= fabsf(bx->box_shape.m_halfExtents(2)) + pad)
			{
				if (out_pt) *out_pt = pt;
				return true;
			}
		}
	}
	if (pdef->spheres.count > 0 && pdef->spheres.address)
	{
		for (long i = 0; i < pdef->spheres.count; i++)
		{
			s_physics_model_sphere const *sp = TAG_BLOCK_GET_ELEMENT(&pdef->spheres, i, s_physics_model_sphere);
			s_physics_model_phantom_type const *pt = resolve_pt(sp);
			if (!pt) continue;
			float r = fabsf(sp->sphere_shape.getRadius()) + pad;
			float dx = lp.x - sp->transform_shape.getTransform().getTranslation()(0);
			float dy = lp.y - sp->transform_shape.getTransform().getTranslation()(1);
			float dz = lp.z - sp->transform_shape.getTransform().getTranslation()(2);
			if (dx * dx + dy * dy + dz * dz <= r * r)
			{
				if (out_pt) *out_pt = pt;
				return true;
			}
		}
	}
	if (pdef->polyhedra.count > 0 && pdef->polyhedra.address)
	{
		uint64_t planes_index = 0;
		uint64_t total_planes = (pdef->polyhedron_planes.count > 0) ? (uint64_t)pdef->polyhedron_planes.count : 0ULL;
		for (long i = 0; i < pdef->polyhedra.count; i++)
		{
			s_physics_model_polyhedron const *py = TAG_BLOCK_GET_ELEMENT(&pdef->polyhedra, i, s_physics_model_polyhedron);
			int np = (py != NULL) ? py->polyhedron_shape.m_planeEquations.getSize() : 0;
			if (np < 0 || np > 4096) np = 0;
			uint64_t cur_plane_base = planes_index;
			if ((uint64_t)np > total_planes || cur_plane_base > total_planes - (uint64_t)np)
			{
				break;
			}
			planes_index += (uint64_t)np;
			s_physics_model_phantom_type const *pt = resolve_pt(py);
			if (!pt) continue;
			/* physics_model_fixup() is a no-op natively, so read planes from the rebased pdef->polyhedron_planes block. */
			if (np > 0 && pdef->polyhedron_planes.address != NULL)
			{
				bool inside = true;
				for (int pi = 0; pi < np; pi++)
				{
					hkVector4 const *pe = TAG_BLOCK_GET_ELEMENT(&pdef->polyhedron_planes, (long)(cur_plane_base + (uint64_t)pi), hkVector4);
					if (!pe) { inside = false; break; }
					if ((*pe)(0) * lp.x + (*pe)(1) * lp.y + (*pe)(2) * lp.z + (*pe)(3) > pad)
					{
						inside = false;
						break;
					}
				}
				if (inside)
				{
					if (out_pt) *out_pt = pt;
					return true;
				}
			}
			else
			{
				float cx = py->polyhedron_shape.m_aabbCenter(0);
				float cy = py->polyhedron_shape.m_aabbCenter(1);
				float cz = py->polyhedron_shape.m_aabbCenter(2);
				float hx = fabsf(py->polyhedron_shape.m_aabbHalfExtents(0)) + pad;
				float hy = fabsf(py->polyhedron_shape.m_aabbHalfExtents(1)) + pad;
				float hz = fabsf(py->polyhedron_shape.m_aabbHalfExtents(2)) + pad;
				if (fabsf(lp.x - cx) <= hx && fabsf(lp.y - cy) <= hy && fabsf(lp.z - cz) <= hz)
				{
					if (out_pt) *out_pt = pt;
					return true;
				}
			}
		}
	}
	return false;
}

void c_havok_component::update_phantoms(real power)
{
	if (!is_finite_f(power)) power = 0.0f;
	if (power < 0.0f) power = 0.0f;
	if (power > 1.0f) power = 1.0f;
	m_phantom_power_scale = (byte)(power * 255.0f + 0.5f);
	SET_BIT(m_flags, _phantoms_powered_bit, power > 0.0f);
	if (power <= 1e-4f)
	{
		m_phantom_speed_scale = 0;
		return;
	}

	long owner_idx = get_object_index();
	if (owner_idx == NONE) return;
	object_datum const *owner_obj = object_try_and_get(owner_idx);
	if (!owner_obj) return;
	object_definition const *odef = (object_definition const *)tag_get(OBJECT_DEFINITION_TAG, owner_obj->definition_index);
	if (!odef || odef->object.model.index == NONE) return;
	s_model_definition const *mdef = model_definition_get(odef->object.model.index);
	if (!mdef || mdef->physics_model.index == NONE) return;
	s_physics_model_definition const *pdef = physics_model_definition_get(mdef->physics_model.index);
	if (!pdef || pdef->phantom_types.count <= 0 || !pdef->phantom_types.address) return;

	real_matrix4x3 owner_mat;
	object_get_world_matrix(owner_idx, &owner_mat);
	real_matrix4x3 inv_owner_mat;
	matrix4x3_inverse(&owner_mat, &inv_owner_mat);

	float dt = game_tick_length();
	float grav = global_gravity_get();
	float max_speed_scale = 0.0f;

	for (long bi = 0; bi < c_havok_component::k_maximum_havok_component_count; bi++)
	{
		s_native_havok_body &tb = g_native_bodies[bi];
		if (!tb.in_use || !tb.connected || tb.is_fixed || tb.is_keyframed || tb.object_index == owner_idx || tb.object_index == NONE)
			continue;
		object_datum *tobj = object_try_and_get(tb.object_index);
		if (!tobj) continue;
		e_object_type ttype = (e_object_type)object_get_type(tb.object_index);
		real_point3d wpt = tb.transform.position;
		if (tb.is_character) wpt.z += tb.height_standing * 0.5f;
		real_point3d lpt;
		matrix4x3_transform_point(&inv_owner_mat, &wpt, &lpt);

		s_physics_model_phantom_type const *pt = NULL;
		if (!point_in_phantom_primitive(pdef, lpt, &pt) || !pt) continue;

		bool is_player = (FLAG(ttype) & _object_mask_unit) && ((unit_datum const *)tobj)->unit.player_index != NONE;
		bool is_dead_biped = (ttype == _object_type_biped) && tobj->object.damage_flags.test(_object_dead_bit);
		if (is_player && TEST_BIT(pt->flags, _physics_model_phantom_flag_ignores_players_bit)) continue;
		if (!is_player && TEST_BIT(pt->flags, _physics_model_phantom_flag_ignores_nonplayers_bit)) continue;
		if (is_dead_biped && TEST_BIT(pt->flags, _physics_model_phantom_flag_ignores_dead_bipeds_bit)) continue;
		if (TEST_BIT(pt->flags, _physics_model_phantom_flag_ignores_first_object_type_bit + ttype)) continue;

		object_marker marker;
		real_matrix4x3 *pmat = &marker.matrix;
		if (object_get_markers_by_string_id(owner_idx, pt->marker_name, &marker, 1) == 0)
		{
			pmat = &owner_mat;
		}
		bool disable_lin_damp = TEST_BIT(pt->flags, _physics_model_phantom_flag_disable_linear_damping_bit);
		bool neg_grav = TEST_BIT(pt->flags, _physics_model_phantom_flag_negates_gravity_bit);
		real_vector3d dv_total = { 0.0f, 0.0f, 0.0f };
		real_vector3d lv = tb.linear_velocity;

		if (pt->acceleration_towards_center != 0.0f && pt->maximum_velocity_towards_center != 0.0f)
		{
			real_vector3d to_c = { pmat->position.x - wpt.x, pmat->position.y - wpt.y, pmat->position.z - wpt.z };
			real dist = normalize3d(&to_c);
			if (dist == 0.0f) to_c = *global_up3d;
			real vc = dot_product3d(&to_c, &lv);
			real mag = native_phantom_accel_mag(dist, pt->acceleration_towards_center * power, vc, pt->maximum_velocity_towards_center, pt->linear_acceleration_dead_radius, pt->hookes_law_e, disable_lin_damp);
			dv_total.i += to_c.i * mag; dv_total.j += to_c.j * mag; dv_total.k += to_c.k * mag;
			if (fabsf(pt->maximum_velocity_towards_center) > 1e-4f)
				max_speed_scale = std::max<float>(max_speed_scale, fabsf(vc / pt->maximum_velocity_towards_center));
		}
		if (pt->acceleration_towards_axis != 0.0f && pt->maximum_velocity_towards_axis != 0.0f)
		{
			real_vector3d to_c = { pmat->position.x - wpt.x, pmat->position.y - wpt.y, pmat->position.z - wpt.z };
			real d_ax = dot_product3d(&pmat->forward, &to_c);
			real_vector3d perp = { to_c.i - pmat->forward.i * d_ax, to_c.j - pmat->forward.j * d_ax, to_c.k - pmat->forward.k * d_ax };
			real dist = normalize3d(&perp);
			if (dist > 1e-4f)
			{
				real va = dot_product3d(&perp, &lv);
				real mag = native_phantom_accel_mag(dist, pt->acceleration_towards_axis * power, va, pt->maximum_velocity_towards_axis, pt->linear_acceleration_dead_radius, pt->hookes_law_e, disable_lin_damp);
				dv_total.i += perp.i * mag; dv_total.j += perp.j * mag; dv_total.k += perp.k * mag;
				if (fabsf(pt->maximum_velocity_towards_axis) > 1e-4f)
					max_speed_scale = std::max<float>(max_speed_scale, fabsf(va / pt->maximum_velocity_towards_axis));
			}
		}
		if (pt->acceleration_towards_direction != 0.0f && pt->maximum_velocity_towards_direction != 0.0f)
		{
			real vd = dot_product3d(&pmat->forward, &lv);
			real mag = native_phantom_accel_mag(10000.0f, pt->acceleration_towards_direction * power, vd, pt->maximum_velocity_towards_direction, pt->linear_acceleration_dead_radius, pt->hookes_law_e, disable_lin_damp);
			dv_total.i += pmat->forward.i * mag; dv_total.j += pmat->forward.j * mag; dv_total.k += pmat->forward.k * mag;
			if (fabsf(pt->maximum_velocity_towards_direction) > 1e-4f)
				max_speed_scale = std::max<float>(max_speed_scale, fabsf(vd / pt->maximum_velocity_towards_direction));
		}
		if (neg_grav)
		{
			dv_total.k += grav * dt * power;
		}
		tb.linear_velocity.i += dv_total.i;
		tb.linear_velocity.j += dv_total.j;
		tb.linear_velocity.k += dv_total.k;
		clamp_vector_len(tb.linear_velocity, 30.0f);
		tb.active = true;
		tb.on_ground = false;
		tobj->object.translational_velocity = tb.linear_velocity;
		if (ttype == _object_type_biped)
		{
			biped_effected_by_shape_phantom_this_tick(tb.object_index);
		}
		else if (ttype == _object_type_creature)
		{
			creature_effected_by_shape_phantom_this_tick(tb.object_index);
		}
	}
	m_phantom_speed_scale = (byte)(std::min<float>(1.0f, std::max<float>(0.0f, max_speed_scale)) * 255.0f + 0.5f);
}

void c_havok_component::update_phantom_physics_version()
{
	if (TEST_BIT(m_flags, _has_rigid_body_with_no_phantom_power_version_bit))
	{
		SET_BIT(m_flags, _using_rigid_body_no_phantom_power_version_bit, !TEST_BIT(m_flags, _phantoms_powered_bit));
	}
}

void c_havok_component::move_aabb_phantom(real_matrix4x3 const *matrix, real_rectangle3d const *)
{
	if (matrix)
	{
		fill_hk_transform_from_matrix4x3(&m_phantom_transform, matrix);
		SET_BIT(m_flags, _has_phantom_transform_bit, true);
	}
}

void c_havok_component::move_simple_shape_phantom(real_matrix4x3 const *matrix)
{
	if (matrix)
	{
		fill_hk_transform_from_matrix4x3(&m_phantom_transform, matrix);
		SET_BIT(m_flags, _has_phantom_transform_bit, true);
	}
}

void c_havok_component::render_debug(bool, bool, bool, bool, bool)
{
}

long c_environment_surface_shape::get_object_array_index(long array_index)
{
	return oh2_havok_get_mopp_object_index(array_index);
}

void oh2_havok_set_body_active(long havok_component_index, bool active)
{
	s_native_havok_body *body = get_native_body_by_hc_index(havok_component_index);
	if (body)
	{
		body->active = active;
	}
}

void oh2_havok_wake_all_dynamic_bodies(void)
{
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; ++i)
	{
		if (g_native_bodies[i].in_use && !g_native_bodies[i].is_fixed && !g_native_bodies[i].is_keyframed)
		{
			g_native_bodies[i].active = true;
		}
	}
}

void oh2_havok_wake_object_body(long object_index)
{
	if (object_index == NONE) return;
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; ++i)
	{
		if (g_native_bodies[i].in_use && g_native_bodies[i].object_index == object_index)
		{
			if (!g_native_bodies[i].active) object_set_at_rest(object_index, false);
			g_native_bodies[i].active = true;
		}
	}
}

bool oh2_havok_cull_native_bodies(long reclaim_level, bool active_rigid_bodies, long ignore_hc_index)
{
	bool culled = false;
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; ++i)
	{
		s_native_havok_body &b = g_native_bodies[i];
		if (!b.in_use || b.is_character || b.is_vehicle || b.is_fixed) continue;
		if (ignore_hc_index != NONE && b.havok_component_index == ignore_hc_index) continue;
		if (!active_rigid_bodies && b.active) continue;

		object_datum *obj = object_try_and_get(b.object_index);
		if (!obj) continue;
		e_object_type otype = object_get_type(b.object_index);
		bool eligible = false;
		if (reclaim_level >= _havok_reclaim_memory_level_garbage && otype == _object_type_garbage)
		{
			eligible = true;
		}
		else if (reclaim_level >= _havok_reclaim_memory_level_crates && otype == _object_type_crate)
		{
			eligible = true;
		}
		else if (reclaim_level >= _havok_reclaim_memory_level_units && otype == _object_type_biped)
		{
			eligible = false; /* never cull live bipeds */
		}
		if (eligible)
		{
			b.active = false;
			culled = true;
		}
	}
	return culled;
}

void oh2_havok_get_native_body_counts(long *active_bodies, long *total_bodies, long *active_ragdolls)
{
	long active = 0, total = 0, rags = 0;
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; ++i)
	{
		if (g_native_bodies[i].in_use)
		{
			total++;
			if (g_native_bodies[i].active) active++;
		}
	}
	for (long i = 0; i < k_max_native_ragdolls; ++i)
	{
		if (g_native_ragdolls[i].in_use) rags++;
	}
	if (active_bodies) *active_bodies = active;
	if (total_bodies) *total_bodies = total;
	if (active_ragdolls) *active_ragdolls = rags;
}

void collision_bsp_physics_fixup(s_collision_bsp_physics_definition *definition, collision_bsp const *bsp)
{
	if (definition && bsp && bsp->surfaces.count > 0)
	{
		definition->collision_geometry_shape.m_bsp = bsp;
		definition->convex_welder_shape.m_bvTreeShape = &definition->mopp_bv_tree_shape;
	}
}

void physics_model_fixup(long, bool)
{
	/* physics_native.cpp reads retail physics_model tag blocks directly without
	 * requiring Havok vtable fixup or shape pointer decoding. */
}

void havok_profile_display(char *buffer, long buffer_size)
{
	if (!buffer || buffer_size <= 0) return;
	long active_bodies = 0;
	long total_bodies = 0;
	for (long i = 0; i < c_havok_component::k_maximum_havok_component_count; i++)
	{
		if (g_native_bodies[i].in_use)
		{
			total_bodies++;
			if (g_native_bodies[i].active) active_bodies++;
		}
	}
	long active_ragdolls = 0;
	for (long i = 0; i < k_max_native_ragdolls; i++)
	{
		if (g_native_ragdolls[i].in_use) active_ragdolls++;
	}
	csnzappendf(buffer, buffer_size, "%d/%d native physics bodies (%d ragdolls)|n",
		active_bodies, total_bodies, active_ragdolls);
}

void render_debug_physics_model(s_physics_model_instance const *, real_argb_color const *)
{
}

/* port: headless 30 Hz Coagulation vehicle, grenade & camera benchmark for xemu oracle parity */
namespace
{
	struct s_bench_sample
	{
		float t;
		real_point3d pos;
		real_vector3d fwd;
		real_vector3d up;
		real_vector3d vel;
		real_vector3d ang;
	};

	struct s_bench_veh_result
	{
		char const *label;
		char tag_name[128];
		bool found;
		bool boarded;
		bool exited;
		float rest_z_mean;
		float rest_dz_pp;
		float rest_max_vel;
		float straight_v_0p5;
		float straight_v_1p0;
		float straight_v_2p0;
		float straight_v_end;
		float straight_v_max_2d;
		float straight_v_max_3d;
		float straight_dz_max;
		float straight_dz_min;
		float straight_dist_2d;
		float coast_v_start;
		float coast_v_end;
		float coast_decel_0p5s;
		float coast_stop_time_s;
		float turn_total_yaw_rad;
		float turn_avg_yaw_rate_rad_s;
		float turn_yaw_rate_stddev;
		float turn_avg_speed_2d;
		float turn_max_roll_deg;
		float boost_v_max_2d;
		float boost_v_max_3d;
		float boost_v_end;
		float boost_dz_max;
		float boost_dz_min;
		float post_exit_max_vel;
		float post_exit_dz_pp;
		float post_exit_max_angvel;
		float post_exit_end_vel;
	};

	struct s_bench_state
	{
		bool active;
		bool finished;
		long last_gt;
		int stage;
		int stage_ticks;
		/* Inputs exposed to input_native.cpp */
		short in_lx, in_ly, in_rx, in_ry;
		bool in_ltrig, in_rtrig, in_a;
		/* Biped turn */
		int biped_turn_count;
		float biped_turn_dyaw[64];
		bool has_prev_yaw;
		float prev_yaw;
		float biped_total_yaw;
		float biped_avg_yaw_rate;
		float biped_yaw_stddev;
		float biped_min_step;
		float biped_max_step;
		/* Frag grenade */
		long gren_obj;
		bool gren_seen;
		bool gren_released;
		long gren_spawn_tick;
		long gren_fuse_ticks;
		float gren_v0_3d;
		float gren_v0_2d;
		float gren_v0_z;
		real_point3d gren_p0;
		real_point3d gren_plast;
		float gren_peak_z;
		float gren_dist_2d;
		bool gren_has_prev_vz;
		float gren_prev_vz;
		int gren_bounce_tick;
		float gren_bounce_ratio;
		/* Vehicles */
		int veh_idx_cur;
		long veh_obj;
		long veh_handles[3];
		s_bench_veh_result veh[3];
		int sample_n;
		s_bench_sample samples[128];
	};

	static s_bench_state g_bench = {};

	static float bench_v2d(real_vector3d const &v) { return sqrtf(v.i * v.i + v.j * v.j); }
	static float bench_v3d(real_vector3d const &v) { return sqrtf(v.i * v.i + v.j * v.j + v.k * v.k); }
	static float bench_yaw(real_vector3d const &f) { return atan2f(f.j, f.i); }

	static float bench_unwrap(float a, float b)
	{
		float d = b - a;
		while (d > 3.14159265f) d -= 6.28318530f;
		while (d < -3.14159265f) d += 6.28318530f;
		return d;
	}

	static void bench_clear_input()
	{
		g_bench.in_lx = g_bench.in_ly = g_bench.in_rx = g_bench.in_ry = 0;
		g_bench.in_ltrig = g_bench.in_rtrig = g_bench.in_a = false;
	}

	static long bench_get_player_unit()
	{
		long user = players_first_active_user();
		if (user == NONE) return NONE;
		long pi = player_index_from_user_index(user);
		if (pi == NONE) return NONE;
		return player_get(pi)->unit_index;
	}

	static bool bench_sample_object(long obj_idx, float t_s, s_bench_sample *out)
	{
		if (obj_idx == NONE || !out) return false;
		object_datum *o = object_try_and_get(obj_idx);
		if (!o) return false;
		real_matrix4x3 wm = {};
		object_get_world_matrix(obj_idx, &wm);
		out->t = t_s;
		out->pos = wm.position;
		out->fwd = wm.matrix3x3.forward;
		out->up = wm.matrix3x3.up;
		out->vel = o->object.translational_velocity;
		out->ang = o->object.angular_velocity;
		return true;
	}

	static void bench_push_sample(long obj_idx, int tick_idx)
	{
		if (g_bench.sample_n < (int)(sizeof(g_bench.samples) / sizeof(g_bench.samples[0])))
		{
			if (bench_sample_object(obj_idx, (float)tick_idx / 30.0f, &g_bench.samples[g_bench.sample_n]))
			{
				g_bench.sample_n++;
			}
		}
	}

	static long bench_find_vehicle(char const *needle)
	{
		c_object_iterator<object_datum> it;
		it.begin(_object_mask_vehicle, 0);
		while (it.next())
		{
			object_datum *o = it.get_datum();
			if (!o || o->definition_index == NONE) continue;
			char const *name = tag_get_name(o->definition_index);
			if (!name) continue;
			if (strstr(name, "turret") != NULL) continue;
			if (strstr(name, needle) != NULL)
			{
				return it.get_index();
			}
		}
		return NONE;
	}

	static void bench_write_json(char const *out_path)
	{
		port_ensure_parent_dirs(out_path);
		FILE *fp = NULL;
		if (fopen_s(&fp, out_path, "wb") != 0 || !fp)
		{
			port_log("[BENCH_VEHICLES] ERROR failed to open '%s'", out_path);
			return;
		}
		fprintf(fp, "{\n");
		fprintf(fp, "  \"source\": \"faberh2\",\n");
		fprintf(fp, "  \"version\": \"%s\",\n", OPENH2_VERSION_STRING);
		fprintf(fp, "  \"map\": \"%s\",\n", port_get_config()->current_map);
		fprintf(fp, "  \"tick_hz\": 30,\n");
		fprintf(fp, "  \"biped_turn\": {\n");
		fprintf(fp, "    \"total_yaw_rad\": %.4f,\n", g_bench.biped_total_yaw);
		fprintf(fp, "    \"avg_yaw_rate_rad_s\": %.4f,\n", g_bench.biped_avg_yaw_rate);
		fprintf(fp, "    \"yaw_rate_stddev_rad_s\": %.4f,\n", g_bench.biped_yaw_stddev);
		fprintf(fp, "    \"min_step_rad\": %.5f,\n", g_bench.biped_min_step);
		fprintf(fp, "    \"max_step_rad\": %.5f,\n", g_bench.biped_max_step);
		fprintf(fp, "    \"n_steps\": %d\n", g_bench.biped_turn_count);
		fprintf(fp, "  },\n");
		fprintf(fp, "  \"frag_grenade\": {\n");
		fprintf(fp, "    \"seen\": %s,\n", g_bench.gren_seen ? "true" : "false");
		fprintf(fp, "    \"v0_3d\": %.4f,\n", g_bench.gren_v0_3d);
		fprintf(fp, "    \"v0_2d\": %.4f,\n", g_bench.gren_v0_2d);
		fprintf(fp, "    \"v0_z\": %.4f,\n", g_bench.gren_v0_z);
		fprintf(fp, "    \"first_bounce_tick\": %d,\n", g_bench.gren_bounce_tick);
		fprintf(fp, "    \"bounce_rebound_ratio\": %.4f,\n", g_bench.gren_bounce_ratio);
		fprintf(fp, "    \"fuse_ticks\": %ld,\n", g_bench.gren_fuse_ticks);
		fprintf(fp, "    \"dist_2d\": %.4f,\n", g_bench.gren_dist_2d);
		fprintf(fp, "    \"peak_dz\": %.4f\n", g_bench.gren_seen ? (g_bench.gren_peak_z - g_bench.gren_p0.z) : 0.0f);
		fprintf(fp, "  },\n");
		fprintf(fp, "  \"vehicles\": {\n");
		for (int v = 0; v < 3; v++)
		{
			s_bench_veh_result const &r = g_bench.veh[v];
			char esc_tag[256] = {};
			size_t ei = 0;
			for (size_t ti = 0; r.tag_name[ti] != '\0' && ei + 2 < sizeof(esc_tag); ti++)
			{
				if (r.tag_name[ti] == '\\' || r.tag_name[ti] == '"') esc_tag[ei++] = '\\';
				esc_tag[ei++] = r.tag_name[ti];
			}
			esc_tag[ei] = '\0';
			fprintf(fp, "    \"%s\": {\n", r.label);
			fprintf(fp, "      \"found\": %s,\n", r.found ? "true" : "false");
			fprintf(fp, "      \"boarded\": %s,\n", r.boarded ? "true" : "false");
			fprintf(fp, "      \"exited\": %s,\n", r.exited ? "true" : "false");
			fprintf(fp, "      \"tag_name\": \"%s\",\n", esc_tag);
			fprintf(fp, "      \"rest\": { \"z_mean\": %.4f, \"dz_pp\": %.5f, \"max_vel\": %.4f },\n",
				r.rest_z_mean, r.rest_dz_pp, r.rest_max_vel);
			fprintf(fp, "      \"straight\": { \"v_0p5\": %.4f, \"v_1p0\": %.4f, \"v_2p0\": %.4f, \"v_end\": %.4f, \"v_max_2d\": %.4f, \"v_max_3d\": %.4f, \"dz_max\": %.4f, \"dz_min\": %.4f, \"dist_2d\": %.4f },\n",
				r.straight_v_0p5, r.straight_v_1p0, r.straight_v_2p0, r.straight_v_end,
				r.straight_v_max_2d, r.straight_v_max_3d, r.straight_dz_max, r.straight_dz_min, r.straight_dist_2d);
			fprintf(fp, "      \"coast\": { \"v_start\": %.4f, \"v_end\": %.4f, \"decel_0p5s\": %.4f, \"stop_time_s\": %.3f },\n",
				r.coast_v_start, r.coast_v_end, r.coast_decel_0p5s, r.coast_stop_time_s);
			fprintf(fp, "      \"turn\": { \"total_yaw_rad\": %.4f, \"avg_yaw_rate_rad_s\": %.4f, \"yaw_rate_stddev_rad_s\": %.4f, \"avg_speed_2d\": %.4f, \"max_roll_deg\": %.3f },\n",
				r.turn_total_yaw_rad, r.turn_avg_yaw_rate_rad_s, r.turn_yaw_rate_stddev, r.turn_avg_speed_2d, r.turn_max_roll_deg);
			fprintf(fp, "      \"boost\": { \"v_max_2d\": %.4f, \"v_max_3d\": %.4f, \"v_end\": %.4f, \"dz_max\": %.4f, \"dz_min\": %.4f },\n",
				r.boost_v_max_2d, r.boost_v_max_3d, r.boost_v_end, r.boost_dz_max, r.boost_dz_min);
			fprintf(fp, "      \"post_exit\": { \"max_vel\": %.4f, \"dz_pp\": %.5f, \"max_angvel\": %.4f, \"end_vel\": %.4f }\n",
				r.post_exit_max_vel, r.post_exit_dz_pp, r.post_exit_max_angvel, r.post_exit_end_vel);
			fprintf(fp, "    }%s\n", (v < 2) ? "," : "");
		}
		fprintf(fp, "  }\n");
		fprintf(fp, "}\n");
		fclose(fp);
		port_log("[BENCH_VEHICLES] wrote %s", out_path);
	}
}

bool oh2_bench_vehicles_get_input(short *lx, short *ly, short *rx, short *ry, bool *ltrig, bool *rtrig, bool *a_btn)
{
	port_config const *pcfg = port_get_config();
	if (!pcfg || pcfg->bench_vehicles_path[0] == '\0' || !g_bench.active || g_bench.finished) return false;
	if (lx) *lx = g_bench.in_lx;
	if (ly) *ly = g_bench.in_ly;
	if (rx) *rx = g_bench.in_rx;
	if (ry) *ry = g_bench.in_ry;
	if (ltrig) *ltrig = g_bench.in_ltrig;
	if (rtrig) *rtrig = g_bench.in_rtrig;
	if (a_btn) *a_btn = g_bench.in_a;
	return true;
}

void oh2_bench_vehicles_on_tick(void)
{
	port_config *pcfg = port_get_config();
	if (!pcfg || pcfg->bench_vehicles_path[0] == '\0' || g_bench.finished) return;
	if (!main_game_loaded_map()) return;

	long gt = game_time_get();
	if (gt == g_bench.last_gt) return;
	g_bench.last_gt = gt;

	enum
	{
		ST_WAIT = 0,
		ST_BIPED_TURN,
		ST_GRENADE_THROW,
		ST_GRENADE_TRACK,
		ST_VEH_FIND,
		ST_VEH_REST,
		ST_VEH_BOARD,
		ST_VEH_SETTLE,
		ST_VEH_STRAIGHT,
		ST_VEH_COAST,
		ST_VEH_TURN,
		ST_VEH_BOOST,
		ST_VEH_EXIT,
		ST_VEH_POST_EXIT,
		ST_DONE
	};

	static char const *k_veh_labels[3] = { "warthog", "ghost", "banshee" };

	if (!g_bench.active)
	{
		g_bench.active = true;
		g_bench.stage = ST_WAIT;
		g_bench.stage_ticks = 0;
		g_bench.gren_obj = NONE;
		g_bench.gren_bounce_tick = -1;
		for (int i = 0; i < 3; i++)
		{
			g_bench.veh[i].label = k_veh_labels[i];
			g_bench.veh[i].coast_stop_time_s = -1.0f;
			g_bench.veh_handles[i] = NONE;
		}
		bench_clear_input();
		port_log("[BENCH_VEHICLES] initialized on map '%s'", pcfg->current_map);
	}

	long punit = bench_get_player_unit();
	if (g_bench.stage == ST_WAIT)
	{
		bench_clear_input();
		if (gt >= 45 && punit != NONE)
		{
			g_bench.stage = ST_BIPED_TURN;
			g_bench.stage_ticks = 0;
			g_bench.has_prev_yaw = false;
			g_bench.biped_turn_count = 0;
			g_bench.biped_total_yaw = 0.0f;
			g_bench.biped_min_step = 999.0f;
			g_bench.biped_max_step = -999.0f;
		}
		return;
	}

	if (g_bench.stage == ST_BIPED_TURN)
	{
		bench_clear_input();
		g_bench.in_rx = 32767;
		if (punit != NONE)
		{
			s_bench_sample s;
			if (bench_sample_object(punit, 0.0f, &s))
			{
				float y = bench_yaw(s.fwd);
				if (g_bench.has_prev_yaw && g_bench.biped_turn_count < 64)
				{
					float dy = bench_unwrap(g_bench.prev_yaw, y);
					g_bench.biped_turn_dyaw[g_bench.biped_turn_count++] = dy;
					g_bench.biped_total_yaw += dy;
					if (dy < g_bench.biped_min_step) g_bench.biped_min_step = dy;
					if (dy > g_bench.biped_max_step) g_bench.biped_max_step = dy;
				}
				g_bench.prev_yaw = y;
				g_bench.has_prev_yaw = true;
			}
		}
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 45)
		{
			if (g_bench.biped_turn_count > 0)
			{
				float mean = g_bench.biped_total_yaw / (float)g_bench.biped_turn_count;
				float var = 0.0f;
				for (int i = 0; i < g_bench.biped_turn_count; i++)
				{
					float d = g_bench.biped_turn_dyaw[i] - mean;
					var += d * d;
				}
				var /= (float)g_bench.biped_turn_count;
				g_bench.biped_avg_yaw_rate = mean * 30.0f;
				g_bench.biped_yaw_stddev = sqrtf(var) * 30.0f;
			}
			else
			{
				g_bench.biped_min_step = 0.0f;
				g_bench.biped_max_step = 0.0f;
			}
			port_log("[BENCH_VEHICLES] biped_turn total=%.3frad avg=%.3frad/s std=%.4f",
				g_bench.biped_total_yaw, g_bench.biped_avg_yaw_rate, g_bench.biped_yaw_stddev);
			bench_clear_input();
			g_bench.stage = ST_GRENADE_THROW;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_GRENADE_THROW)
	{
		if (g_bench.stage_ticks == 0 && punit != NONE)
		{
			s_bench_sample ps;
			if (bench_sample_object(punit, 0.0f, &ps))
			{
				port_log("[BENCH_VEHICLES] frag_throw player pos=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f,%.2f)",
					ps.pos.x, ps.pos.y, ps.pos.z, ps.fwd.i, ps.fwd.j, ps.fwd.k);
			}
		}
		bench_clear_input();
		g_bench.in_ltrig = (g_bench.stage_ticks < 4);
		/* Check for projectile spawn immediately */
		if (!g_bench.gren_seen)
		{
			c_object_iterator<object_datum> it;
			it.begin(_object_mask_projectile, 0);
			while (it.next())
			{
				g_bench.gren_obj = it.get_index();
				g_bench.gren_seen = true;
				g_bench.gren_released = false;
				g_bench.gren_spawn_tick = gt;
				s_bench_sample s;
				if (bench_sample_object(g_bench.gren_obj, 0.0f, &s))
				{
					g_bench.gren_p0 = s.pos;
					g_bench.gren_plast = s.pos;
					g_bench.gren_peak_z = s.pos.z;
					if (bench_v3d(s.vel) > 1.0f)
					{
						g_bench.gren_released = true;
						g_bench.gren_v0_3d = bench_v3d(s.vel);
						g_bench.gren_v0_2d = bench_v2d(s.vel);
						g_bench.gren_v0_z = s.vel.k;
					}
					g_bench.gren_prev_vz = s.vel.k;
					g_bench.gren_has_prev_vz = true;
				}
				break;
			}
		}
		g_bench.stage_ticks++;
		if (g_bench.gren_seen || g_bench.stage_ticks >= 20)
		{
			g_bench.stage = ST_GRENADE_TRACK;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_GRENADE_TRACK)
	{
		bench_clear_input();
		if (g_bench.gren_seen && g_bench.gren_obj != NONE)
		{
			s_bench_sample s;
			if (bench_sample_object(g_bench.gren_obj, 0.0f, &s))
			{
				if (!g_bench.gren_released && bench_v3d(s.vel) > 1.0f)
				{
					g_bench.gren_released = true;
					g_bench.gren_spawn_tick = gt;
					g_bench.gren_p0 = s.pos;
					g_bench.gren_peak_z = s.pos.z;
					g_bench.gren_v0_3d = bench_v3d(s.vel);
					g_bench.gren_v0_2d = bench_v2d(s.vel);
					g_bench.gren_v0_z = s.vel.k;
				}
				g_bench.gren_plast = s.pos;
				if (g_bench.gren_released && s.pos.z > g_bench.gren_peak_z) g_bench.gren_peak_z = s.pos.z;
				if (g_bench.gren_released && g_bench.gren_has_prev_vz && g_bench.gren_bounce_tick < 0 &&
					g_bench.gren_prev_vz < -0.8f && s.vel.k > 0.2f)
				{
					g_bench.gren_bounce_tick = (int)(gt - g_bench.gren_spawn_tick);
					g_bench.gren_bounce_ratio = s.vel.k / (-g_bench.gren_prev_vz);
				}
				g_bench.gren_prev_vz = s.vel.k;
				g_bench.gren_has_prev_vz = true;
			}
			else
			{
				g_bench.gren_fuse_ticks = gt - g_bench.gren_spawn_tick;
				float dx = g_bench.gren_plast.x - g_bench.gren_p0.x;
				float dy = g_bench.gren_plast.y - g_bench.gren_p0.y;
				g_bench.gren_dist_2d = sqrtf(dx * dx + dy * dy);
				port_log("[BENCH_VEHICLES] frag_grenade v0=%.3f bounce=%.3f@%dt fuse=%ldt dist=%.2f",
					g_bench.gren_v0_3d, g_bench.gren_bounce_ratio, g_bench.gren_bounce_tick,
					g_bench.gren_fuse_ticks, g_bench.gren_dist_2d);
				g_bench.gren_obj = NONE;
				g_bench.veh_idx_cur = 0;
				g_bench.stage = ST_VEH_FIND;
				g_bench.stage_ticks = 0;
				return;
			}
		}
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 120)
		{
			if (g_bench.gren_seen && g_bench.gren_fuse_ticks == 0)
			{
				g_bench.gren_fuse_ticks = gt - g_bench.gren_spawn_tick;
				float dx = g_bench.gren_plast.x - g_bench.gren_p0.x;
				float dy = g_bench.gren_plast.y - g_bench.gren_p0.y;
				g_bench.gren_dist_2d = sqrtf(dx * dx + dy * dy);
			}
			g_bench.veh_idx_cur = 0;
			g_bench.stage = ST_VEH_FIND;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_FIND)
	{
		bench_clear_input();
		if (g_bench.veh_idx_cur >= 3)
		{
			g_bench.stage = ST_DONE;
			return;
		}
		s_bench_veh_result &r = g_bench.veh[g_bench.veh_idx_cur];
		long vidx = bench_find_vehicle(r.label);
		if (vidx == NONE)
		{
			port_log("[BENCH_VEHICLES] vehicle '%s' not found on map", r.label);
			g_bench.veh_idx_cur++;
			return;
		}
		object_datum *vo = object_try_and_get(vidx);
		char const *tname = (vo && vo->definition_index != NONE) ? tag_get_name(vo->definition_index) : "";
		_snprintf_s(r.tag_name, sizeof(r.tag_name), _TRUNCATE, "%s", tname ? tname : "");
		r.found = true;
		g_bench.veh_obj = vidx;
		g_bench.veh_handles[g_bench.veh_idx_cur] = vidx;
		g_bench.sample_n = 0;
		g_bench.stage = ST_VEH_REST;
		g_bench.stage_ticks = 0;
		port_log("[BENCH_VEHICLES] testing %s (idx=%#lx tag=%s)", r.label, vidx, r.tag_name);
		return;
	}

	s_bench_veh_result &vr = g_bench.veh[g_bench.veh_idx_cur];
	if (g_bench.stage == ST_VEH_REST)
	{
		bench_clear_input();
		bench_push_sample(g_bench.veh_obj, g_bench.stage_ticks);
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 15)
		{
			if (g_bench.sample_n > 0)
			{
				float zmin = g_bench.samples[0].pos.z, zmax = zmin, zsum = 0.0f, vmax = 0.0f;
				for (int i = 0; i < g_bench.sample_n; i++)
				{
					float z = g_bench.samples[i].pos.z;
					zsum += z;
					if (z < zmin) zmin = z;
					if (z > zmax) zmax = z;
					float vm = bench_v3d(g_bench.samples[i].vel);
					if (vm > vmax) vmax = vm;
				}
				vr.rest_z_mean = zsum / (float)g_bench.sample_n;
				vr.rest_dz_pp = zmax - zmin;
				vr.rest_max_vel = vmax;
			}
			g_bench.stage = ST_VEH_BOARD;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_BOARD)
	{
		bench_clear_input();
		if (punit != NONE && g_bench.veh_obj != NONE)
		{
			object_datum *po = object_try_and_get(punit);
			if (po && po->object.parent_object_index != NONE)
			{
				unit_action_submit(punit, _unit_action_vehicle_exit_immediate);
			}
			unit_action_request req;
			memset(&req, 0, sizeof(req));
			req.type = _unit_action_vehicle_enter;
			req.vehicle_enter.vehicle_index = g_bench.veh_obj;
			req.vehicle_enter.seat_index = 0;
			req.vehicle_enter.immediate = true;
			req.vehicle_enter.force_entry = true;
			unit_action_submit(punit, &req);
		}
		g_bench.stage = ST_VEH_SETTLE;
		g_bench.stage_ticks = 0;
		return;
	}

	if (g_bench.stage == ST_VEH_SETTLE)
	{
		bench_clear_input();
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 15)
		{
			object_datum *po = (punit != NONE) ? object_try_and_get(punit) : NULL;
			vr.boarded = (po && po->object.parent_object_index == g_bench.veh_obj);
			port_log("[BENCH_VEHICLES] %s boarded=%d", vr.label, (int)vr.boarded);
			g_bench.sample_n = 0;
			g_bench.stage = ST_VEH_STRAIGHT;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_STRAIGHT)
	{
		bench_clear_input();
		g_bench.in_ly = 32767;
		bench_push_sample(g_bench.veh_obj, g_bench.stage_ticks);
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 75)
		{
			if (g_bench.sample_n > 0)
			{
				float z0 = g_bench.samples[0].pos.z;
				float dzmax = 0.0f, dzmin = 0.0f, mv2 = 0.0f, mv3 = 0.0f;
				for (int i = 0; i < g_bench.sample_n; i++)
				{
					float v2 = bench_v2d(g_bench.samples[i].vel);
					float v3 = bench_v3d(g_bench.samples[i].vel);
					float dz = g_bench.samples[i].pos.z - z0;
					if (v2 > mv2) mv2 = v2;
					if (v3 > mv3) mv3 = v3;
					if (dz > dzmax) dzmax = dz;
					if (dz < dzmin) dzmin = dz;
				}
				int i05 = (g_bench.sample_n > 15) ? 15 : g_bench.sample_n - 1;
				int i10 = (g_bench.sample_n > 30) ? 30 : g_bench.sample_n - 1;
				int i20 = (g_bench.sample_n > 60) ? 60 : g_bench.sample_n - 1;
				vr.straight_v_0p5 = bench_v2d(g_bench.samples[i05].vel);
				vr.straight_v_1p0 = bench_v2d(g_bench.samples[i10].vel);
				vr.straight_v_2p0 = bench_v2d(g_bench.samples[i20].vel);
				vr.straight_v_end = bench_v2d(g_bench.samples[g_bench.sample_n - 1].vel);
				vr.straight_v_max_2d = mv2;
				vr.straight_v_max_3d = mv3;
				vr.straight_dz_max = dzmax;
				vr.straight_dz_min = dzmin;
				float dx = g_bench.samples[g_bench.sample_n - 1].pos.x - g_bench.samples[0].pos.x;
				float dy = g_bench.samples[g_bench.sample_n - 1].pos.y - g_bench.samples[0].pos.y;
				vr.straight_dist_2d = sqrtf(dx * dx + dy * dy);
			}
			g_bench.sample_n = 0;
			g_bench.stage = ST_VEH_COAST;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_COAST)
	{
		bench_clear_input();
		bench_push_sample(g_bench.veh_obj, g_bench.stage_ticks);
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 60)
		{
			if (g_bench.sample_n >= 2)
			{
				float v0 = bench_v2d(g_bench.samples[0].vel);
				vr.coast_v_start = v0;
				vr.coast_v_end = bench_v2d(g_bench.samples[g_bench.sample_n - 1].vel);
				int iref = (g_bench.sample_n > 15) ? 15 : g_bench.sample_n - 1;
				float dt_ref = g_bench.samples[iref].t - g_bench.samples[0].t;
				if (dt_ref < 1e-3f) dt_ref = 1e-3f;
				vr.coast_decel_0p5s = (bench_v2d(g_bench.samples[iref].vel) - v0) / dt_ref;
				vr.coast_stop_time_s = -1.0f;
				for (int i = 0; i < g_bench.sample_n; i++)
				{
					if (bench_v2d(g_bench.samples[i].vel) < 0.08f)
					{
						vr.coast_stop_time_s = g_bench.samples[i].t;
						break;
					}
				}
			}
			g_bench.sample_n = 0;
			g_bench.stage = ST_VEH_TURN;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_TURN)
	{
		bench_clear_input();
		g_bench.in_ly = 32767;
		g_bench.in_rx = 32767;
		bench_push_sample(g_bench.veh_obj, g_bench.stage_ticks);
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 54)
		{
			if (g_bench.sample_n >= 3)
			{
				float total_yaw = 0.0f;
				float dyaws[128];
				int ndy = 0;
				float max_roll = 0.0f;
				float spd_sum = 0.0f;
				for (int i = 1; i < g_bench.sample_n; i++)
				{
					float dy = bench_unwrap(bench_yaw(g_bench.samples[i - 1].fwd), bench_yaw(g_bench.samples[i].fwd));
					total_yaw += dy;
					dyaws[ndy++] = dy;
				}
				for (int i = 0; i < g_bench.sample_n; i++)
				{
					float uz = g_bench.samples[i].up.k;
					if (uz > 1.0f) uz = 1.0f;
					if (uz < -1.0f) uz = -1.0f;
					float roll = acosf(uz) * (180.0f / 3.14159265f);
					if (roll > max_roll) max_roll = roll;
					spd_sum += bench_v2d(g_bench.samples[i].vel);
				}
				float mean = total_yaw / (float)ndy;
				float var = 0.0f;
				for (int i = 0; i < ndy; i++)
				{
					float d = dyaws[i] - mean;
					var += d * d;
				}
				var /= (float)ndy;
				vr.turn_total_yaw_rad = total_yaw;
				vr.turn_avg_yaw_rate_rad_s = mean * 30.0f;
				vr.turn_yaw_rate_stddev = sqrtf(var) * 30.0f;
				vr.turn_avg_speed_2d = spd_sum / (float)g_bench.sample_n;
				vr.turn_max_roll_deg = max_roll;
			}
			g_bench.sample_n = 0;
			g_bench.stage = ST_VEH_BOOST;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_BOOST)
	{
		bench_clear_input();
		g_bench.in_ly = 32767;
		g_bench.in_ltrig = true;
		bench_push_sample(g_bench.veh_obj, g_bench.stage_ticks);
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 45)
		{
			if (g_bench.sample_n > 0)
			{
				float z0 = g_bench.samples[0].pos.z;
				float mv2 = 0.0f, mv3 = 0.0f, dzmax = 0.0f, dzmin = 0.0f;
				for (int i = 0; i < g_bench.sample_n; i++)
				{
					float v2 = bench_v2d(g_bench.samples[i].vel);
					float v3 = bench_v3d(g_bench.samples[i].vel);
					float dz = g_bench.samples[i].pos.z - z0;
					if (v2 > mv2) mv2 = v2;
					if (v3 > mv3) mv3 = v3;
					if (dz > dzmax) dzmax = dz;
					if (dz < dzmin) dzmin = dz;
				}
				vr.boost_v_max_2d = mv2;
				vr.boost_v_max_3d = mv3;
				vr.boost_v_end = bench_v2d(g_bench.samples[g_bench.sample_n - 1].vel);
				vr.boost_dz_max = dzmax;
				vr.boost_dz_min = dzmin;
			}
			g_bench.stage = ST_VEH_EXIT;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_VEH_EXIT)
	{
		bench_clear_input();
		if (punit != NONE)
		{
			unit_action_submit(punit, _unit_action_vehicle_exit_immediate);
		}
		g_bench.sample_n = 0;
		g_bench.stage = ST_VEH_POST_EXIT;
		g_bench.stage_ticks = 0;
		return;
	}

	if (g_bench.stage == ST_VEH_POST_EXIT)
	{
		bench_clear_input();
		bench_push_sample(g_bench.veh_obj, g_bench.stage_ticks);
		g_bench.stage_ticks++;
		if (g_bench.stage_ticks >= 30)
		{
			object_datum *po = (punit != NONE) ? object_try_and_get(punit) : NULL;
			vr.exited = (!po || po->object.parent_object_index == NONE);
			if (g_bench.sample_n > 0)
			{
				float zmin = g_bench.samples[0].pos.z, zmax = zmin, mv = 0.0f, ma = 0.0f;
				for (int i = 0; i < g_bench.sample_n; i++)
				{
					float z = g_bench.samples[i].pos.z;
					if (z < zmin) zmin = z;
					if (z > zmax) zmax = z;
					float v = bench_v3d(g_bench.samples[i].vel);
					float a = bench_v3d(g_bench.samples[i].ang);
					if (v > mv) mv = v;
					if (a > ma) ma = a;
				}
				vr.post_exit_max_vel = mv;
				vr.post_exit_dz_pp = zmax - zmin;
				vr.post_exit_max_angvel = ma;
				vr.post_exit_end_vel = bench_v3d(g_bench.samples[g_bench.sample_n - 1].vel);
			}
			port_log("[BENCH_VEHICLES] %s DONE rest_dz=%.4f vmax=%.2f turn=%.2frad/s boost=%.2f exit_mv=%.2f",
				vr.label, vr.rest_dz_pp, vr.straight_v_max_2d, vr.turn_avg_yaw_rate_rad_s,
				vr.boost_v_max_2d, vr.post_exit_max_vel);
			g_bench.veh_idx_cur++;
			g_bench.stage = (g_bench.veh_idx_cur < 3) ? ST_VEH_FIND : ST_DONE;
			g_bench.stage_ticks = 0;
		}
		return;
	}

	if (g_bench.stage == ST_DONE)
	{
		bench_clear_input();
		g_bench.finished = true;
		bench_write_json(pcfg->bench_vehicles_path);
		port_request_exit();
		main_exit_game();
	}
}
