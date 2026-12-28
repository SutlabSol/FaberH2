#ifndef __OPENH2_HAVOK_NATIVE_BRIDGE_H__
#define __OPENH2_HAVOK_NATIVE_BRIDGE_H__
#pragma once

/* Internal bridge between port/src/physics/havok_stub.cpp and
 * port/src/physics/physics_native.cpp for world state, wake/sleep,
 * culling, and static scenery MOPP object lookup.
 */

long oh2_havok_get_mopp_object_index(long array_index);
void oh2_havok_set_body_active(long havok_component_index, bool active);
void oh2_havok_wake_all_dynamic_bodies(void);
void oh2_havok_wake_object_body(long object_index);
bool oh2_havok_cull_native_bodies(long reclaim_level, bool active_rigid_bodies, long ignore_hc_index);
void oh2_havok_get_native_body_counts(long *active_bodies, long *total_bodies, long *active_ragdolls);

struct oh2_physics_audit_summary
{
	long ticks;
	double total_step_ms;
	double max_step_ms;
	long max_active_bodies;
	long max_active_vehicles;
	long max_active_props;
	long max_active_ragdolls;
	long nan_or_runaway_events;
	long tunnel_snap_events;
	long parked_veh_creep_events;
	long biped_ground_flicker_events;
	long biped_slope_creep_events;
	long prop_overlap_events;
	long ragdoll_stretch_events;
	long ragdoll_midair_freeze_events;
	long total_collision_hits;
};

void oh2_havok_trace_configure(char const *path);
void oh2_havok_trace_flush_and_close(void);
void oh2_havok_get_audit_summary(oh2_physics_audit_summary *out);

#endif // __OPENH2_HAVOK_NATIVE_BRIDGE_H__
