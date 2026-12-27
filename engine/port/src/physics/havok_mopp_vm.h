#ifndef __OPENH2_HAVOK_MOPP_VM_H__
#define __OPENH2_HAVOK_MOPP_VM_H__
#pragma once

#include <stdint.h>

/* Standalone clean-room MOPP AABB bytecode virtual machine for Halo 2
 * visibility & collision queries (zero engine header dependencies so
 * openh2_tests.exe compiles and tests it directly).
 */

struct oh2_mopp_vec4
{
	float x, y, z, w;
};

struct oh2_mopp_code_view
{
	oh2_mopp_vec4 offset_and_scale; /* xyz = world origin, w = 254*256*256 / max_extent */
	uint8_t const *bytes;
	int byte_count;
};

/* Outward-normal frustum convention matching Halo 2 visibility_test.cpp:
 *   render_section_visibility.cpp stores plane = (n.i, n.j, n.k, -plane.d).
 *   Signed distance of point p is dot(n, p) + plane.w.
 *   A point is INSIDE when distance <= 0 for all planes; OUTSIDE when > 0.
 */
void oh2_mopp_query_planes(
	oh2_mopp_code_view const &code,
	oh2_mopp_vec4 const *planes,
	int num_planes,
	bool optimized_ranges,
	uint32_t *partial_hits,
	int *partial_count,
	int partial_cap,
	uint32_t *hits,
	int *hits_count,
	int hits_cap);

void oh2_mopp_query_sphere(
	oh2_mopp_code_view const &code,
	oh2_mopp_vec4 const &center_and_radius,
	bool optimized_ranges,
	uint32_t *partial_hits,
	int *partial_count,
	int partial_cap,
	uint32_t *hits,
	int *hits_count,
	int hits_cap);

#endif // __OPENH2_HAVOK_MOPP_VM_H__
