#include "havok_mopp_vm.h"

#include <float.h>
#include <math.h>
#include <string.h>

/* Clean-room iterative MOPP AABB bytecode virtual machine.
 * Supports Havok 2.x quantized 24-bit bounds [0, 0x00FFFFFF], 3-byte
 * RESCALE1..4 coordinate shifts, all 13 split axes, 8/16-bit splits
 * and bound-tightening nodes, key offsets, jumps, standard hit output,
 * and optimized (first_leaf, last_leaf) DFS pre-order range-pair output.
 */

namespace {

static int const k_mopp_max_stack = 256;
static uint32_t const k_mopp_coord_max = 0x00FFFFFFu;

enum e_mopp_test_result
{
	k_mopp_outside = 0,
	k_mopp_partial = 1,
	k_mopp_inside  = 2
};

struct s_mopp_frame
{
	int pc;
	int32_t min_q[3];
	int32_t max_q[3];
	int32_t origin_q[3];
	int shift;
	uint32_t key_offset;
	uint32_t active_planes;
};

static inline uint32_t read_u16_be(uint8_t const *b)
{
	return ((uint32_t)b[0] << 8) | (uint32_t)b[1];
}

static inline uint32_t read_u24_be(uint8_t const *b)
{
	return ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | (uint32_t)b[2];
}

static inline uint32_t read_u32_be(uint8_t const *b)
{
	return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static inline int32_t clamp_q24(int32_t v)
{
	if (v < 0) return 0;
	if (v > (int32_t)k_mopp_coord_max) return (int32_t)k_mopp_coord_max;
	return v;
}

static inline int32_t local8_lo_to_q24(int32_t origin, int shift, uint8_t v)
{
	return clamp_q24(origin + ((int32_t)v << shift));
}

static inline int32_t local8_hi_to_q24(int32_t origin, int shift, uint8_t v)
{
	int32_t span = (shift > 0) ? ((1 << shift) - 1) : 0;
	return clamp_q24(origin + ((int32_t)v << shift) + span);
}

static inline int32_t local16_lo_to_q24(int32_t origin, int shift, uint32_t v)
{
	int32_t delta = (shift >= 8) ? (int32_t)(v << (shift - 8)) : (int32_t)(v >> (8 - shift));
	return clamp_q24(origin + delta);
}

static inline int32_t local16_hi_to_q24(int32_t origin, int shift, uint32_t v)
{
	int32_t delta = (shift >= 8)
		? ((int32_t)(v << (shift - 8)) + ((1 << (shift - 8)) - 1))
		: (int32_t)((v + 1u) >> (8 - shift));
	return clamp_q24(origin + delta);
}

static inline void q24_to_world_aabb(
	oh2_mopp_vec4 const &offset_scale,
	int32_t const min_q[3],
	int32_t const max_q[3],
	float out_min[3],
	float out_max[3])
{
	float inv_scale = 1.0f / offset_scale.w;
	float ox = offset_scale.x;
	float oy = offset_scale.y;
	float oz = offset_scale.z;
	out_min[0] = ox + (float)min_q[0] * inv_scale;
	out_min[1] = oy + (float)min_q[1] * inv_scale;
	out_min[2] = oz + (float)min_q[2] * inv_scale;
	out_max[0] = ox + (float)max_q[0] * inv_scale;
	out_max[1] = oy + (float)max_q[1] * inv_scale;
	out_max[2] = oz + (float)max_q[2] * inv_scale;
}

/* Outward-normal frustum convention: inside iff dot(n, p) + d <= 0 for all planes. */
static e_mopp_test_result test_aabb_against_planes(
	float const bmin[3],
	float const bmax[3],
	oh2_mopp_vec4 const *planes,
	int num_planes,
	uint32_t in_mask,
	uint32_t *out_mask)
{
	uint32_t active = 0;
	for (int i = 0; i < num_planes && i < 32; ++i)
	{
		if ((in_mask & (1u << i)) == 0) continue;
		float nx = planes[i].x;
		float ny = planes[i].y;
		float nz = planes[i].z;
		float d  = planes[i].w;

		/* Closest vertex to plane (minimum signed distance) */
		float min_x = (nx >= 0.0f) ? bmin[0] : bmax[0];
		float min_y = (ny >= 0.0f) ? bmin[1] : bmax[1];
		float min_z = (nz >= 0.0f) ? bmin[2] : bmax[2];
		float min_dist = nx * min_x + ny * min_y + nz * min_z + d;
		if (min_dist > 0.0f)
		{
			return k_mopp_outside;
		}

		/* Farthest vertex from plane (maximum signed distance) */
		float max_x = (nx >= 0.0f) ? bmax[0] : bmin[0];
		float max_y = (ny >= 0.0f) ? bmax[1] : bmin[1];
		float max_z = (nz >= 0.0f) ? bmax[2] : bmin[2];
		float max_dist = nx * max_x + ny * max_y + nz * max_z + d;
		if (max_dist > 0.0f)
		{
			active |= (1u << i);
		}
	}
	if (out_mask) *out_mask = active;
	return (active == 0) ? k_mopp_inside : k_mopp_partial;
}

static e_mopp_test_result test_aabb_against_sphere(
	float const bmin[3],
	float const bmax[3],
	oh2_mopp_vec4 const &sphere)
{
	float cx = sphere.x;
	float cy = sphere.y;
	float cz = sphere.z;
	float r  = (sphere.w > 0.0f) ? sphere.w : 0.0f;
	float r2 = r * r;

	/* Closest point on AABB to sphere center */
	float px = (cx < bmin[0]) ? bmin[0] : ((cx > bmax[0]) ? bmax[0] : cx);
	float py = (cy < bmin[1]) ? bmin[1] : ((cy > bmax[1]) ? bmax[1] : cy);
	float pz = (cz < bmin[2]) ? bmin[2] : ((cz > bmax[2]) ? bmax[2] : cz);
	float dx = cx - px;
	float dy = cy - py;
	float dz = cz - pz;
	if (dx * dx + dy * dy + dz * dz > r2)
	{
		return k_mopp_outside;
	}

	/* Farthest corner of AABB from sphere center */
	float fx = (fabsf(cx - bmin[0]) >= fabsf(bmax[0] - cx)) ? bmin[0] : bmax[0];
	float fy = (fabsf(cy - bmin[1]) >= fabsf(bmax[1] - cy)) ? bmin[1] : bmax[1];
	float fz = (fabsf(cz - bmin[2]) >= fabsf(bmax[2] - cz)) ? bmin[2] : bmax[2];
	float ex = cx - fx;
	float ey = cy - fy;
	float ez = cz - fz;
	if (ex * ex + ey * ey + ez * ez <= r2)
	{
		return k_mopp_inside;
	}

	return k_mopp_partial;
}

static inline void emit_single(uint32_t *buf, int *count, int cap, uint32_t key)
{
	if (buf && count && *count < cap)
	{
		buf[(*count)++] = key;
	}
}

static inline void emit_range_pair(uint32_t *buf, int *count, int cap, uint32_t min_k, uint32_t max_k)
{
	if (buf && count && *count + 2 <= cap)
	{
		buf[(*count)++] = min_k;
		buf[(*count)++] = max_k;
	}
}

/* Collect terminal keys inside a fully-contained subtree.
 * Optimized mode emits (first_leaf, last_leaf) in left-to-right DFS pre-order
 * to match Halo 2 mopp_reorder_table ordering. */
static void collect_subtree_keys(
	uint8_t const *bytes,
	int byte_count,
	int start_pc,
	uint32_t start_key_offset,
	bool emit_ranges,
	uint32_t *hits,
	int *hits_count,
	int hits_cap,
	int *io_guard)
{
	struct s_mini { int pc; uint32_t key_offset; };
	s_mini stack[k_mopp_max_stack];
	int sp = 0;
	stack[sp++] = { start_pc, start_key_offset };

	bool have_any = false;
	uint32_t first_k = 0u;
	uint32_t last_k = 0u;

	while (sp > 0 && *io_guard < 131072)
	{
		s_mini f = stack[--sp];
		int pc = f.pc;
		uint32_t ko = f.key_offset;

		while (pc >= 0 && pc < byte_count && *io_guard < 131072)
		{
			++(*io_guard);
			uint8_t op = bytes[pc++];
			if (op == 0x00)
			{
				break;
			}
			else if (op >= 0x01 && op <= 0x04)
			{
				/* Havok 2.x RESCALE1..4: all four consume 3 operand bytes (dx, dy, dz). */
				if (pc + 3 > byte_count) break;
				pc += 3;
			}
			else if (op == 0x05)
			{
				if (pc + 1 > byte_count) break;
				pc += bytes[pc] + 1;
			}
			else if (op == 0x06)
			{
				if (pc + 2 > byte_count) break;
				uint32_t jmp = read_u16_be(bytes + pc);
				pc += 2;
				if (jmp > (uint32_t)(byte_count - pc)) break;
				pc += (int)jmp;
			}
			else if (op == 0x07)
			{
				if (pc + 3 > byte_count) break;
				uint32_t jmp = read_u24_be(bytes + pc);
				pc += 3;
				if (jmp > (uint32_t)(byte_count - pc)) break;
				pc += (int)jmp;
			}
			else if (op == 0x08)
			{
				if (pc + 4 > byte_count) break;
				uint32_t jmp = read_u32_be(bytes + pc);
				pc += 4;
				/* Forbid backwards or out-of-bounds 32-bit jumps. */
				if (jmp > (uint32_t)(byte_count - pc)) break;
				pc += (int)jmp;
			}
			else if (op == 0x09)
			{
				if (pc + 1 > byte_count) break;
				ko += bytes[pc++];
			}
			else if (op == 0x0A)
			{
				if (pc + 2 > byte_count) break;
				ko += read_u16_be(bytes + pc);
				pc += 2;
			}
			else if (op == 0x0B)
			{
				if (pc + 4 > byte_count) break;
				ko = read_u32_be(bytes + pc);
				pc += 4;
			}
			else if (op >= 0x10 && op <= 0x1C)
			{
				if (pc + 3 > byte_count) break;
				int skip = bytes[pc + 2];
				int right = pc + 3 + skip;
				if (right < byte_count && sp < k_mopp_max_stack)
				{
					stack[sp++] = { right, ko };
				}
				pc += 3;
			}
			else if (op >= 0x20 && op <= 0x22)
			{
				if (pc + 2 > byte_count) break;
				int skip = bytes[pc + 1];
				int right = pc + 2 + skip;
				if (right < byte_count && sp < k_mopp_max_stack)
				{
					stack[sp++] = { right, ko };
				}
				pc += 2;
			}
			else if (op >= 0x23 && op <= 0x25)
			{
				if (pc + 6 > byte_count) break;
				int off_a = (int)read_u16_be(bytes + pc + 2);
				int off_b = (int)read_u16_be(bytes + pc + 4);
				int base = pc + 6;
				if (base + off_b < byte_count && sp < k_mopp_max_stack)
				{
					stack[sp++] = { base + off_b, ko };
				}
				pc = base + off_a;
			}
			else if (op >= 0x26 && op <= 0x28)
			{
				if (pc + 2 > byte_count) break;
				pc += 2;
			}
			else if (op >= 0x29 && op <= 0x2B)
			{
				if (pc + 4 > byte_count) break;
				pc += 4;
			}
			else if (op >= 0x30 && op <= 0x4F)
			{
				uint32_t key = ko + (uint32_t)(op - 0x30);
				if (emit_ranges)
				{
					if (!have_any) { first_k = key; have_any = true; }
					last_k = key;
				}
				else
				{
					emit_single(hits, hits_count, hits_cap, key);
				}
				break;
			}
			else if (op >= 0x50 && op <= 0x53)
			{
				uint32_t key = ko;
				if (op == 0x50)
				{
					if (pc + 1 > byte_count) break;
					key = ko + bytes[pc++];
				}
				else if (op == 0x51)
				{
					if (pc + 2 > byte_count) break;
					key = ko + read_u16_be(bytes + pc);
					pc += 2;
				}
				else if (op == 0x52)
				{
					if (pc + 3 > byte_count) break;
					key = ko + read_u24_be(bytes + pc);
					pc += 3;
				}
				else
				{
					if (pc + 4 > byte_count) break;
					key = read_u32_be(bytes + pc);
					pc += 4;
				}
				if (emit_ranges)
				{
					if (!have_any) { first_k = key; have_any = true; }
					last_k = key;
				}
				else
				{
					emit_single(hits, hits_count, hits_cap, key);
				}
				break;
			}
			else
			{
				break;
			}
		}
	}

	if (emit_ranges && have_any)
	{
		emit_range_pair(hits, hits_count, hits_cap, first_k, last_k);
	}
}

static bool mopp_view_valid(oh2_mopp_code_view const &code)
{
	if (!code.bytes || code.byte_count <= 0) return false;
	if (!_finite(code.offset_and_scale.x) || !_finite(code.offset_and_scale.y) ||
		!_finite(code.offset_and_scale.z) || !_finite(code.offset_and_scale.w))
	{
		return false;
	}
	if (code.offset_and_scale.w <= 1.0e-8f) return false;
	return true;
}

static void run_mopp_query(
	oh2_mopp_code_view const &code,
	bool use_planes,
	oh2_mopp_vec4 const *planes,
	int num_planes,
	oh2_mopp_vec4 const &sphere,
	bool optimized_ranges,
	uint32_t *partial_hits,
	int *partial_count,
	int partial_cap,
	uint32_t *hits,
	int *hits_count,
	int hits_cap)
{
	if (partial_count) *partial_count = 0;
	if (hits_count) *hits_count = 0;
	if (!mopp_view_valid(code)) return;
	if (use_planes && (!planes || num_planes <= 0)) return;

	s_mopp_frame stack[k_mopp_max_stack];
	int sp = 0;
	s_mopp_frame root;
	root.pc = 0;
	root.min_q[0] = 0; root.min_q[1] = 0; root.min_q[2] = 0;
	root.max_q[0] = (int32_t)k_mopp_coord_max;
	root.max_q[1] = (int32_t)k_mopp_coord_max;
	root.max_q[2] = (int32_t)k_mopp_coord_max;
	root.origin_q[0] = 0; root.origin_q[1] = 0; root.origin_q[2] = 0;
	root.shift = 16;
	root.key_offset = 0;
	root.active_planes = (num_planes >= 32) ? 0xFFFFFFFFu : ((1u << num_planes) - 1u);
	stack[sp++] = root;

	uint8_t const *bytes = code.bytes;
	int byte_count = code.byte_count;
	int guard = 0;

	while (sp > 0 && guard < 131072)
	{
		s_mopp_frame f = stack[--sp];
		int pc = f.pc;
		int32_t bmin_q[3] = { f.min_q[0], f.min_q[1], f.min_q[2] };
		int32_t bmax_q[3] = { f.max_q[0], f.max_q[1], f.max_q[2] };
		int32_t orig_q[3] = { f.origin_q[0], f.origin_q[1], f.origin_q[2] };
		int shift = f.shift;
		uint32_t ko = f.key_offset;
		uint32_t amask = f.active_planes;

		while (pc >= 0 && pc < byte_count && guard < 131072)
		{
			++guard;
			float wmin[3], wmax[3];
			q24_to_world_aabb(code.offset_and_scale, bmin_q, bmax_q, wmin, wmax);

			e_mopp_test_result tr;
			uint32_t next_mask = amask;
			if (use_planes)
			{
				tr = test_aabb_against_planes(wmin, wmax, planes, num_planes, amask, &next_mask);
			}
			else
			{
				tr = test_aabb_against_sphere(wmin, wmax, sphere);
			}
			if (tr == k_mopp_outside)
			{
				break;
			}
			if (tr == k_mopp_inside)
			{
				collect_subtree_keys(bytes, byte_count, pc, ko, optimized_ranges, hits, hits_count, hits_cap, &guard);
				break;
			}
			amask = next_mask;

			uint8_t op = bytes[pc++];
			if (op == 0x00)
			{
				break;
			}
			else if (op >= 0x01 && op <= 0x04)
			{
				/* Havok 2.x RESCALE1..4: all four consume 3 operand bytes (dx, dy, dz) and shift local space. */
				if (pc + 3 > byte_count) break;
				int64_t ox = (int64_t)orig_q[0] + ((int64_t)bytes[pc]     << shift);
				int64_t oy = (int64_t)orig_q[1] + ((int64_t)bytes[pc + 1] << shift);
				int64_t oz = (int64_t)orig_q[2] + ((int64_t)bytes[pc + 2] << shift);
				orig_q[0] = (ox < 0) ? 0 : (ox > (int64_t)k_mopp_coord_max ? (int32_t)k_mopp_coord_max : (int32_t)ox);
				orig_q[1] = (oy < 0) ? 0 : (oy > (int64_t)k_mopp_coord_max ? (int32_t)k_mopp_coord_max : (int32_t)oy);
				orig_q[2] = (oz < 0) ? 0 : (oz > (int64_t)k_mopp_coord_max ? (int32_t)k_mopp_coord_max : (int32_t)oz);
				int k = (int)op;
				shift = (shift > k) ? (shift - k) : 0;
				pc += 3;
			}
			else if (op == 0x05)
			{
				if (pc + 1 > byte_count) break;
				pc += bytes[pc] + 1;
			}
			else if (op == 0x06)
			{
				if (pc + 2 > byte_count) break;
				uint32_t jmp = read_u16_be(bytes + pc);
				pc += 2;
				if (jmp > (uint32_t)(byte_count - pc)) break;
				pc += (int)jmp;
			}
			else if (op == 0x07)
			{
				if (pc + 3 > byte_count) break;
				uint32_t jmp = read_u24_be(bytes + pc);
				pc += 3;
				if (jmp > (uint32_t)(byte_count - pc)) break;
				pc += (int)jmp;
			}
			else if (op == 0x08)
			{
				if (pc + 4 > byte_count) break;
				uint32_t jmp = read_u32_be(bytes + pc);
				pc += 4;
				/* Forbid backwards or out-of-bounds 32-bit jumps. */
				if (jmp > (uint32_t)(byte_count - pc)) break;
				pc += (int)jmp;
			}
			else if (op == 0x09)
			{
				if (pc + 1 > byte_count) break;
				ko += bytes[pc++];
			}
			else if (op == 0x0A)
			{
				if (pc + 2 > byte_count) break;
				ko += read_u16_be(bytes + pc);
				pc += 2;
			}
			else if (op == 0x0B)
			{
				if (pc + 4 > byte_count) break;
				ko = read_u32_be(bytes + pc);
				pc += 4;
			}
			else if (op >= 0x10 && op <= 0x12)
			{
				/* Axis split X/Y/Z 8-bit: [hi_left, lo_right, skip8] */
				if (pc + 3 > byte_count) break;
				int axis = op - 0x10;
				int32_t hi_l = local8_hi_to_q24(orig_q[axis], shift, bytes[pc]);
				int32_t lo_r = local8_lo_to_q24(orig_q[axis], shift, bytes[pc + 1]);
				int skip = bytes[pc + 2];
				int right_pc = pc + 3 + skip;

				if (right_pc < byte_count && sp < k_mopp_max_stack)
				{
					s_mopp_frame rf = {
						right_pc,
						{ bmin_q[0], bmin_q[1], bmin_q[2] },
						{ bmax_q[0], bmax_q[1], bmax_q[2] },
						{ orig_q[0], orig_q[1], orig_q[2] },
						shift,
						ko,
						amask
					};
					if (lo_r > rf.min_q[axis]) rf.min_q[axis] = lo_r;
					if (rf.min_q[axis] > rf.max_q[axis]) rf.min_q[axis] = rf.max_q[axis];
					stack[sp++] = rf;
				}
				if (hi_l < bmax_q[axis]) bmax_q[axis] = hi_l;
				if (bmax_q[axis] < bmin_q[axis]) bmax_q[axis] = bmin_q[axis];
				pc += 3;
			}
			else if (op >= 0x13 && op <= 0x1C)
			{
				/* Diagonal split 8-bit: [lo, hi, skip8] — traverse conservatively with parent AABB */
				if (pc + 3 > byte_count) break;
				int skip = bytes[pc + 2];
				int right_pc = pc + 3 + skip;
				if (right_pc < byte_count && sp < k_mopp_max_stack)
				{
					stack[sp++] = {
						right_pc,
						{ bmin_q[0], bmin_q[1], bmin_q[2] },
						{ bmax_q[0], bmax_q[1], bmax_q[2] },
						{ orig_q[0], orig_q[1], orig_q[2] },
						shift,
						ko,
						amask
					};
				}
				pc += 3;
			}
			else if (op >= 0x20 && op <= 0x22)
			{
				/* Half-split 8-bit: [split_val, skip8] — traverse conservatively without false culling */
				if (pc + 2 > byte_count) break;
				int skip = bytes[pc + 1];
				int right_pc = pc + 2 + skip;
				if (right_pc < byte_count && sp < k_mopp_max_stack)
				{
					stack[sp++] = {
						right_pc,
						{ bmin_q[0], bmin_q[1], bmin_q[2] },
						{ bmax_q[0], bmax_q[1], bmax_q[2] },
						{ orig_q[0], orig_q[1], orig_q[2] },
						shift,
						ko,
						amask
					};
				}
				pc += 2;
			}
			else if (op >= 0x23 && op <= 0x25)
			{
				/* Large axis split X/Y/Z: [hi_left, lo_right, off_left16, off_right16] */
				if (pc + 6 > byte_count) break;
				int axis = op - 0x23;
				int32_t hi_l = local8_hi_to_q24(orig_q[axis], shift, bytes[pc]);
				int32_t lo_r = local8_lo_to_q24(orig_q[axis], shift, bytes[pc + 1]);
				int off_l = (int)read_u16_be(bytes + pc + 2);
				int off_r = (int)read_u16_be(bytes + pc + 4);
				int base = pc + 6;
				if (base + off_r < byte_count && sp < k_mopp_max_stack)
				{
					s_mopp_frame rf = {
						base + off_r,
						{ bmin_q[0], bmin_q[1], bmin_q[2] },
						{ bmax_q[0], bmax_q[1], bmax_q[2] },
						{ orig_q[0], orig_q[1], orig_q[2] },
						shift,
						ko,
						amask
					};
					if (lo_r > rf.min_q[axis]) rf.min_q[axis] = lo_r;
					if (rf.min_q[axis] > rf.max_q[axis]) rf.min_q[axis] = rf.max_q[axis];
					stack[sp++] = rf;
				}
				if (hi_l < bmax_q[axis]) bmax_q[axis] = hi_l;
				if (bmax_q[axis] < bmin_q[axis]) bmax_q[axis] = bmin_q[axis];
				pc = base + off_l;
			}
			else if (op >= 0x26 && op <= 0x28)
			{
				/* Axis bound-tighten 8-bit: [lo, hi] */
				if (pc + 2 > byte_count) break;
				int axis = op - 0x26;
				int32_t lo_q = local8_lo_to_q24(orig_q[axis], shift, bytes[pc]);
				int32_t hi_q = local8_hi_to_q24(orig_q[axis], shift, bytes[pc + 1]);
				if (lo_q > bmin_q[axis]) bmin_q[axis] = lo_q;
				if (hi_q < bmax_q[axis]) bmax_q[axis] = hi_q;
				if (bmin_q[axis] > bmax_q[axis]) bmin_q[axis] = bmax_q[axis];
				pc += 2;
			}
			else if (op >= 0x29 && op <= 0x2B)
			{
				/* Axis bound-tighten 16-bit: [lo16, hi16] */
				if (pc + 4 > byte_count) break;
				int axis = op - 0x29;
				int32_t lo_q = local16_lo_to_q24(orig_q[axis], shift, read_u16_be(bytes + pc));
				int32_t hi_q = local16_hi_to_q24(orig_q[axis], shift, read_u16_be(bytes + pc + 2));
				if (lo_q > bmin_q[axis]) bmin_q[axis] = lo_q;
				if (hi_q < bmax_q[axis]) bmax_q[axis] = hi_q;
				if (bmin_q[axis] > bmax_q[axis]) bmin_q[axis] = bmax_q[axis];
				pc += 4;
			}
			else if (op >= 0x30 && op <= 0x4F)
			{
				emit_single(partial_hits, partial_count, partial_cap, ko + (uint32_t)(op - 0x30));
				break;
			}
			else if (op >= 0x50 && op <= 0x53)
			{
				uint32_t key = ko;
				if (op == 0x50)
				{
					if (pc + 1 > byte_count) break;
					key = ko + bytes[pc++];
				}
				else if (op == 0x51)
				{
					if (pc + 2 > byte_count) break;
					key = ko + read_u16_be(bytes + pc);
					pc += 2;
				}
				else if (op == 0x52)
				{
					if (pc + 3 > byte_count) break;
					key = ko + read_u24_be(bytes + pc);
					pc += 3;
				}
				else
				{
					if (pc + 4 > byte_count) break;
					key = read_u32_be(bytes + pc);
					pc += 4;
				}
				emit_single(partial_hits, partial_count, partial_cap, key);
				break;
			}
			else
			{
				/* Unknown opcode: abort this branch safely without corrupting hits */
				break;
			}
		}
	}
}

} // anonymous namespace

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
	int hits_cap)
{
	oh2_mopp_vec4 unused_sphere = { 0.0f, 0.0f, 0.0f, 0.0f };
	run_mopp_query(code, true, planes, num_planes, unused_sphere, optimized_ranges,
		partial_hits, partial_count, partial_cap, hits, hits_count, hits_cap);
}

void oh2_mopp_query_sphere(
	oh2_mopp_code_view const &code,
	oh2_mopp_vec4 const &center_and_radius,
	bool optimized_ranges,
	uint32_t *partial_hits,
	int *partial_count,
	int partial_cap,
	uint32_t *hits,
	int *hits_count,
	int hits_cap)
{
	run_mopp_query(code, false, NULL, 0, center_and_radius, optimized_ranges,
		partial_hits, partial_count, partial_cap, hits, hits_count, hits_cap);
}
