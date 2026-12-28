/* Clean-room native implementations of all 55 Tier 2 Havok shape virtuals.
 * IMPORTANT: physics/havok_tag_shapes.h MUST be included before any other Havok
 * header so class layouts, vtable slots, and MSVC x86 mangled names match the
 * compiled sep27 objects byte-for-byte.
 */
#include "physics/havok_tag_shapes.h"

#include "cseries/cseries.h"
#include "physics/physics_model_definitions.h"
#include "havok_geom_native.h"

#include <hkbase/reflection/hkClass.h>
#include <hkcollide2/shape/hkCdBody.h>
#include <hkcollide2/shape/hkRayHitCollector.h>
#include <hkcollide2/shape/hkShapeRayCastInput.h>
#include <hkcollide2/shape/hkShapeRayCastOutput.h>
#include <hkmath2/basetypes/hkAabb.h>

#include <math.h>
#include <new>

/* ---------- Retail Halo 2 Xbox 32-bit binary layout verification */

static_assert(sizeof(s_physics_model_primitive) == 32, "s_physics_model_primitive size mismatch");
static_assert(sizeof(hkSphereShape) == 16, "hkSphereShape size mismatch");
static_assert(sizeof(hkTransformShape) == 80, "hkTransformShape size mismatch");
static_assert(sizeof(s_physics_model_sphere) == 128, "s_physics_model_sphere size mismatch");
static_assert(sizeof(hkCapsuleShape) == 48, "hkCapsuleShape size mismatch");
static_assert(sizeof(s_physics_model_pill) == 80, "s_physics_model_pill size mismatch");
static_assert(sizeof(hkMultiSphereShape) == 144, "hkMultiSphereShape size mismatch");
static_assert(sizeof(s_physics_model_multi_sphere) == 176, "s_physics_model_multi_sphere size mismatch");
static_assert(sizeof(hkBoxShape) == 32, "hkBoxShape size mismatch");
static_assert(sizeof(s_physics_model_box) == 144, "s_physics_model_box size mismatch");
static_assert(sizeof(hkListShape::ChildInfo) == 8, "hkListShape::ChildInfo size mismatch");
static_assert(sizeof(hkListShape) == 56, "hkListShape size mismatch");
static_assert(sizeof(s_physics_model_list) == 56, "s_physics_model_list size mismatch");
static_assert(sizeof(hkMoppBvTreeShape) == 20, "hkMoppBvTreeShape size mismatch");
static_assert(sizeof(s_physics_model_phantom) == 32, "s_physics_model_phantom size mismatch");

/* ---------- clean-room helper conversions */

namespace {

static hkShapeKey const k_invalid_shape_key = 0xFFFFFFFFu;
static int const k_max_collection_iter = 65536;

static inline oh2_hk_vec3 to_vec3(hkVector4 const &v)
{
	return { v(0), v(1), v(2) };
}

static inline void from_vec3(hkVector4 &out, oh2_hk_vec3 const &v, float w = 0.0f)
{
	out.set(v.x, v.y, v.z, w);
}

static inline oh2_hk_xform to_xform(hkTransform const &t)
{
	oh2_hk_xform xf;
	xf.col0 = to_vec3(t.getRotation().m_col0);
	xf.col1 = to_vec3(t.getRotation().m_col1);
	xf.col2 = to_vec3(t.getRotation().m_col2);
	xf.pos = to_vec3(t.getTranslation());
	return xf;
}

static inline hkTransform compose_xform(hkTransform const &outer, hkTransform const &inner)
{
	oh2_hk_xform o = to_xform(outer);
	oh2_hk_xform i = to_xform(inner);
	oh2_hk_vec3 c0 = oh2_geom_xform_dir(o, i.col0);
	oh2_hk_vec3 c1 = oh2_geom_xform_dir(o, i.col1);
	oh2_hk_vec3 c2 = oh2_geom_xform_dir(o, i.col2);
	oh2_hk_vec3 p = oh2_geom_xform_point(o, i.pos);

	hkTransform res;
	res.m_rotation.m_col0.set(c0.x, c0.y, c0.z, 0.0f);
	res.m_rotation.m_col1.set(c1.x, c1.y, c1.z, 0.0f);
	res.m_rotation.m_col2.set(c2.x, c2.y, c2.z, 0.0f);
	res.m_translation.set(p.x, p.y, p.z, 0.0f);
	return res;
}

static inline void write_aabb(hkAabb &dst, oh2_hk_aabb const &src)
{
	dst.m_min.set(src.min_pt.x, src.min_pt.y, src.min_pt.z, 0.0f);
	dst.m_max.set(src.max_pt.x, src.max_pt.y, src.max_pt.z, 0.0f);
}

static inline oh2_hk_aabb read_aabb(hkAabb const &src)
{
	oh2_hk_aabb out;
	out.min_pt = to_vec3(src.m_min);
	out.max_pt = to_vec3(src.m_max);
	return out;
}

static inline void write_degenerate_aabb(hkAabb &dst, hkTransform const &localToWorld, hkReal tolerance)
{
	oh2_hk_aabb box;
	oh2_geom_sphere_aabb(to_vec3(localToWorld.getTranslation()), 0.0f, tolerance, &box);
	write_aabb(dst, box);
}

static inline int clamp_sphere_count(int n)
{
	if (n < 0) return 0;
	if (n > hkMultiSphereShape::MAX_SPHERES) return hkMultiSphereShape::MAX_SPHERES;
	return n;
}

class c_transform_ray_collector : public hkRayHitCollector
{
public:
	c_transform_ray_collector(hkRayHitCollector &target, oh2_hk_xform const &local_to_parent) :
		m_target(target),
		m_xf(local_to_parent)
	{
		m_earlyOutHitFraction = target.m_earlyOutHitFraction;
	}

	virtual void addRayHit(hkCdBody const &cdBody, hkShapeRayCastOutput const &hitInfo)
	{
		hkShapeRayCastOutput transformed = hitInfo;
		oh2_hk_vec3 n = oh2_geom_xform_dir(m_xf, to_vec3(hitInfo.m_normal));
		float l2 = n.x * n.x + n.y * n.y + n.z * n.z;
		if (l2 > 1.0e-12f)
		{
			float inv = 1.0f / sqrtf(l2);
			n.x *= inv; n.y *= inv; n.z *= inv;
		}
		transformed.m_normal.set(n.x, n.y, n.z, 0.0f);
		m_target.addRayHit(cdBody, transformed);
		m_earlyOutHitFraction = m_target.m_earlyOutHitFraction;
	}

private:
	hkRayHitCollector &m_target;
	oh2_hk_xform const &m_xf;
};

class c_collection_ray_collector : public hkRayHitCollector
{
public:
	c_collection_ray_collector(hkRayHitCollector &target, hkShapeKey key) :
		m_target(target),
		m_key(key)
	{
		m_earlyOutHitFraction = target.m_earlyOutHitFraction;
	}

	virtual void addRayHit(hkCdBody const &cdBody, hkShapeRayCastOutput const &hitInfo)
	{
		hkShapeRayCastOutput stamped = hitInfo;
		if (stamped.m_shapeKeyIndex >= 0 && stamped.m_shapeKeyIndex < hkShapeRayCastOutput::MAX_HIERARCHY_DEPTH)
		{
			stamped.m_shapeKeys[stamped.m_shapeKeyIndex] = m_key;
		}
		m_target.addRayHit(cdBody, stamped);
		m_earlyOutHitFraction = m_target.m_earlyOutHitFraction;
	}

private:
	hkRayHitCollector &m_target;
	hkShapeKey m_key;
};

/* ---------- static hkClass descriptors */

static hkClass const s_class_sphere_rep_shape = { "hkSphereRepShape", sizeof(hkSphereRepShape) };
static hkClass const s_class_convex_shape = { "hkConvexShape", sizeof(hkConvexShape) };
static hkClass const s_class_sphere_shape = { "hkSphereShape", sizeof(hkSphereShape) };
static hkClass const s_class_capsule_shape = { "hkCapsuleShape", sizeof(hkCapsuleShape) };
static hkClass const s_class_multi_sphere_shape = { "hkMultiSphereShape", sizeof(hkMultiSphereShape) };
static hkClass const s_class_transform_shape = { "hkTransformShape", sizeof(hkTransformShape) };
static hkClass const s_class_shape_collection = { "hkShapeCollection", sizeof(hkShapeCollection) };
static hkClass const s_class_list_shape = { "hkListShape", sizeof(hkListShape) };

} // anonymous namespace

/* ---------- custom class allocators (2) */

void hkShape::operator delete(void *p)
{
	if (!p) return;
	if (!halo_managed_memory_address(reinterpret_cast<hkReferencedObject const *>(p)))
	{
		::operator delete(p);
	}
}

void hkTransformShape::operator delete(void *p)
{
	if (!p) return;
	if (!halo_managed_memory_address(reinterpret_cast<hkReferencedObject const *>(p)))
	{
		::operator delete(p);
	}
}

/* ---------- hkSphereRepShape (1) */

hkClass const *hkSphereRepShape::getClass() const
{
	return &s_class_sphere_rep_shape;
}

/* ---------- hkConvexShape (4) */

hkShapeType hkConvexShape::getType() const
{
	return HK_SHAPE_INVALID;
}

hkReal hkConvexShape::getMaximumProjection(hkVector4 const &direction) const
{
	hkCdVertex v;
	v.setZero4();
	getSupportingVertex(direction, v);
	oh2_hk_vec3 d = to_vec3(direction);
	float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
	return v(0) * d.x + v(1) * d.y + v(2) * d.z + m_radius * len;
}

void hkConvexShape::castRayWithCollector(hkShapeRayCastInput const &input, hkCdBody const &cdBody, hkRayHitCollector &collector) const
{
	hkShapeRayCastOutput out;
	out.m_hitFraction = collector.m_earlyOutHitFraction;
	if (castRay(input, out) && out.m_hitFraction < collector.m_earlyOutHitFraction)
	{
		collector.addRayHit(cdBody, out);
	}
}

hkClass const *hkConvexShape::getClass() const
{
	return &s_class_convex_shape;
}

/* ---------- hkSphereShape (9) */

void hkSphereShape::getSupportingVertex(hkVector4 const &, hkCdVertex &supportingVertex) const
{
	supportingVertex.set(0.0f, 0.0f, 0.0f, 0.0f);
	supportingVertex.setId(0);
}

void hkSphereShape::convertVertexIdsToVertices(hkVertexId const *ids, int numIds, hkCdVertex *verticesOut) const
{
	if (!verticesOut) return;
	for (int i = 0; i < numIds; ++i)
	{
		verticesOut[i].set(0.0f, 0.0f, 0.0f, 0.0f);
		verticesOut[i].setId(ids ? static_cast<int>(ids[i]) : i);
	}
}

void hkSphereShape::getFirstVertex(hkVector4 &v) const
{
	v.setZero4();
}

int hkSphereShape::getNumVertices() const
{
	return 1;
}

void hkSphereShape::getCollisionSpheresInfo(hkCollisionSpheresInfo &infoOut) const
{
	infoOut.m_numSpheres = 1;
	infoOut.m_useBuffer = true;
	infoOut.m_sphereStriding = static_cast<int>(sizeof(hkSphere));
}

hkSphere const *hkSphereShape::getCollisionSpheres(hkSphere *sphereBuffer) const
{
	if (!sphereBuffer) return NULL;
	hkVector4 origin(0.0f, 0.0f, 0.0f, m_radius);
	sphereBuffer[0].setPositionAndRadius(origin);
	return sphereBuffer;
}

void hkSphereShape::getAabb(hkTransform const &localToWorld, hkReal tolerance, hkAabb &out) const
{
	oh2_hk_aabb box;
	oh2_geom_sphere_aabb(to_vec3(localToWorld.getTranslation()), m_radius, tolerance, &box);
	write_aabb(out, box);
}

hkBool hkSphereShape::castRay(hkShapeRayCastInput const &input, hkShapeRayCastOutput &results) const
{
	oh2_hk_ray_hit hit;
	oh2_hk_vec3 origin = { 0.0f, 0.0f, 0.0f };
	if (oh2_geom_ray_sphere(to_vec3(input.m_from), to_vec3(input.m_to), origin, m_radius, &hit) &&
		hit.fraction < results.m_hitFraction)
	{
		results.m_hitFraction = hit.fraction;
		from_vec3(results.m_normal, hit.normal, 0.0f);
		return true;
	}
	return false;
}

hkClass const *hkSphereShape::getClass() const
{
	return &s_class_sphere_shape;
}

/* ---------- hkCapsuleShape (9) */

void hkCapsuleShape::getSupportingVertex(hkVector4 const &direction, hkCdVertex &supportingVertex) const
{
	oh2_hk_vec3 va = to_vec3(m_vertexA.getPositionAndRadius());
	oh2_hk_vec3 vb = to_vec3(m_vertexB.getPositionAndRadius());
	oh2_hk_vec3 d = to_vec3(direction);
	float da = va.x * d.x + va.y * d.y + va.z * d.z;
	float db = vb.x * d.x + vb.y * d.y + vb.z * d.z;
	if (db >= da)
	{
		supportingVertex.set(vb.x, vb.y, vb.z, 0.0f);
		supportingVertex.setId(1);
	}
	else
	{
		supportingVertex.set(va.x, va.y, va.z, 0.0f);
		supportingVertex.setId(0);
	}
}

void hkCapsuleShape::convertVertexIdsToVertices(hkVertexId const *ids, int numIds, hkCdVertex *verticesOut) const
{
	if (!verticesOut || !ids) return;
	oh2_hk_vec3 va = to_vec3(m_vertexA.getPositionAndRadius());
	oh2_hk_vec3 vb = to_vec3(m_vertexB.getPositionAndRadius());
	for (int i = 0; i < numIds; ++i)
	{
		oh2_hk_vec3 const &p = (ids[i] == 0) ? va : vb;
		verticesOut[i].set(p.x, p.y, p.z, 0.0f);
		verticesOut[i].setId(static_cast<int>(ids[i]));
	}
}

void hkCapsuleShape::getFirstVertex(hkVector4 &v) const
{
	oh2_hk_vec3 va = to_vec3(m_vertexA.getPositionAndRadius());
	v.set(va.x, va.y, va.z, 0.0f);
}

int hkCapsuleShape::getNumVertices() const
{
	return 2;
}

void hkCapsuleShape::getCollisionSpheresInfo(hkCollisionSpheresInfo &infoOut) const
{
	infoOut.m_numSpheres = 2;
	infoOut.m_useBuffer = true;
	infoOut.m_sphereStriding = static_cast<int>(sizeof(hkSphere));
}

hkSphere const *hkCapsuleShape::getCollisionSpheres(hkSphere *sphereBuffer) const
{
	if (!sphereBuffer) return NULL;
	oh2_hk_vec3 va = to_vec3(m_vertexA.getPositionAndRadius());
	oh2_hk_vec3 vb = to_vec3(m_vertexB.getPositionAndRadius());
	sphereBuffer[0].setPositionAndRadius(hkVector4(va.x, va.y, va.z, m_radius));
	sphereBuffer[1].setPositionAndRadius(hkVector4(vb.x, vb.y, vb.z, m_radius));
	return sphereBuffer;
}

void hkCapsuleShape::getAabb(hkTransform const &localToWorld, hkReal tolerance, hkAabb &out) const
{
	oh2_hk_xform xf = to_xform(localToWorld);
	oh2_hk_vec3 wa = oh2_geom_xform_point(xf, to_vec3(m_vertexA.getPositionAndRadius()));
	oh2_hk_vec3 wb = oh2_geom_xform_point(xf, to_vec3(m_vertexB.getPositionAndRadius()));
	oh2_hk_aabb box;
	oh2_geom_capsule_aabb(wa, wb, m_radius, tolerance, &box);
	write_aabb(out, box);
}

hkBool hkCapsuleShape::castRay(hkShapeRayCastInput const &input, hkShapeRayCastOutput &results) const
{
	oh2_hk_ray_hit hit;
	oh2_hk_vec3 a = to_vec3(m_vertexA.getPositionAndRadius());
	oh2_hk_vec3 b = to_vec3(m_vertexB.getPositionAndRadius());
	if (oh2_geom_ray_capsule(to_vec3(input.m_from), to_vec3(input.m_to), a, b, m_radius, &hit) &&
		hit.fraction < results.m_hitFraction)
	{
		results.m_hitFraction = hit.fraction;
		from_vec3(results.m_normal, hit.normal, 0.0f);
		return true;
	}
	return false;
}

hkClass const *hkCapsuleShape::getClass() const
{
	return &s_class_capsule_shape;
}

/* ---------- hkMultiSphereShape (7) */

hkShapeType hkMultiSphereShape::getType() const
{
	return HK_SHAPE_MULTI_SPHERE;
}

void hkMultiSphereShape::getCollisionSpheresInfo(hkCollisionSpheresInfo &infoOut) const
{
	infoOut.m_numSpheres = clamp_sphere_count(m_numSpheres);
	infoOut.m_useBuffer = false;
	infoOut.m_sphereStriding = static_cast<int>(sizeof(hkVector4));
}

hkSphere const *hkMultiSphereShape::getCollisionSpheres(hkSphere *) const
{
	return reinterpret_cast<hkSphere const *>(m_spheres);
}

void hkMultiSphereShape::getAabb(hkTransform const &localToWorld, hkReal tolerance, hkAabb &out) const
{
	int count = clamp_sphere_count(m_numSpheres);
	if (count <= 0)
	{
		write_degenerate_aabb(out, localToWorld, tolerance);
		return;
	}
	oh2_hk_xform xf = to_xform(localToWorld);
	oh2_hk_aabb accum;
	oh2_geom_sphere_aabb(oh2_geom_xform_point(xf, to_vec3(m_spheres[0])), m_spheres[0](3), tolerance, &accum);
	for (int i = 1; i < count; ++i)
	{
		oh2_hk_aabb cur;
		oh2_geom_sphere_aabb(oh2_geom_xform_point(xf, to_vec3(m_spheres[i])), m_spheres[i](3), tolerance, &cur);
		oh2_geom_aabb_merge(accum, cur, &accum);
	}
	write_aabb(out, accum);
}

hkBool hkMultiSphereShape::castRay(hkShapeRayCastInput const &input, hkShapeRayCastOutput &results) const
{
	int count = clamp_sphere_count(m_numSpheres);
	oh2_hk_sphere spheres[MAX_SPHERES];
	for (int i = 0; i < count; ++i)
	{
		spheres[i].center = to_vec3(m_spheres[i]);
		spheres[i].radius = m_spheres[i](3);
	}
	oh2_hk_ray_hit hit;
	if (oh2_geom_ray_multi_sphere(to_vec3(input.m_from), to_vec3(input.m_to), spheres, count, results.m_hitFraction, &hit, NULL))
	{
		results.m_hitFraction = hit.fraction;
		from_vec3(results.m_normal, hit.normal, 0.0f);
		return true;
	}
	return false;
}

void hkMultiSphereShape::castRayWithCollector(hkShapeRayCastInput const &input, hkCdBody const &cdBody, hkRayHitCollector &collector) const
{
	int count = clamp_sphere_count(m_numSpheres);
	oh2_hk_vec3 from = to_vec3(input.m_from);
	oh2_hk_vec3 to = to_vec3(input.m_to);
	for (int i = 0; i < count; ++i)
	{
		oh2_hk_ray_hit hit;
		if (oh2_geom_ray_sphere(from, to, to_vec3(m_spheres[i]), m_spheres[i](3), &hit) &&
			hit.fraction < collector.m_earlyOutHitFraction)
		{
			hkShapeRayCastOutput out;
			out.m_hitFraction = hit.fraction;
			from_vec3(out.m_normal, hit.normal, 0.0f);
			out.m_extraInfo = i;
			collector.addRayHit(cdBody, out);
		}
	}
}

hkClass const *hkMultiSphereShape::getClass() const
{
	return &s_class_multi_sphere_shape;
}

/* ---------- hkTransformShape (5) */

void hkTransformShape::getAabb(hkTransform const &localToWorld, hkReal tolerance, hkAabb &out) const
{
	if (!m_childShape)
	{
		write_degenerate_aabb(out, localToWorld, tolerance);
		return;
	}
	hkTransform combined = compose_xform(localToWorld, m_transform);
	m_childShape->getAabb(combined, tolerance, out);
}

hkReal hkTransformShape::getMaximumProjection(hkVector4 const &direction) const
{
	if (!m_childShape) return 0.0f;
	oh2_hk_xform xf = to_xform(m_transform);
	oh2_hk_vec3 dir = to_vec3(direction);
	oh2_hk_vec3 local_dir_v = oh2_geom_xform_inv_dir(xf, dir);
	hkVector4 local_dir(local_dir_v.x, local_dir_v.y, local_dir_v.z, 0.0f);
	float child_proj = m_childShape->getMaximumProjection(local_dir);
	float trans_proj = dir.x * xf.pos.x + dir.y * xf.pos.y + dir.z * xf.pos.z;
	return child_proj + trans_proj;
}

hkBool hkTransformShape::castRay(hkShapeRayCastInput const &input, hkShapeRayCastOutput &results) const
{
	if (!m_childShape) return false;
	oh2_hk_xform xf = to_xform(m_transform);
	hkShapeRayCastInput local_in;
	from_vec3(local_in.m_from, oh2_geom_xform_inv_point(xf, to_vec3(input.m_from)), 0.0f);
	from_vec3(local_in.m_to, oh2_geom_xform_inv_point(xf, to_vec3(input.m_to)), 0.0f);

	if (m_childShape->castRay(local_in, results))
	{
		oh2_hk_vec3 n = oh2_geom_xform_dir(xf, to_vec3(results.m_normal));
		float l2 = n.x * n.x + n.y * n.y + n.z * n.z;
		if (l2 > 1.0e-12f)
		{
			float inv = 1.0f / sqrtf(l2);
			n.x *= inv; n.y *= inv; n.z *= inv;
		}
		from_vec3(results.m_normal, n, 0.0f);
		return true;
	}
	return false;
}

void hkTransformShape::castRayWithCollector(hkShapeRayCastInput const &input, hkCdBody const &cdBody, hkRayHitCollector &collector) const
{
	if (!m_childShape) return;
	oh2_hk_xform xf = to_xform(m_transform);
	hkShapeRayCastInput local_in;
	from_vec3(local_in.m_from, oh2_geom_xform_inv_point(xf, to_vec3(input.m_from)), 0.0f);
	from_vec3(local_in.m_to, oh2_geom_xform_inv_point(xf, to_vec3(input.m_to)), 0.0f);

	hkCdBody child_body;
	child_body.m_shape = m_childShape;
	child_body.m_shapeKey = cdBody.m_shapeKey;
	child_body.m_motion = cdBody.m_motion;
	child_body.m_parent = &cdBody;

	c_transform_ray_collector adapter(collector, xf);
	m_childShape->castRayWithCollector(local_in, child_body, adapter);
}

hkClass const *hkTransformShape::getClass() const
{
	return &s_class_transform_shape;
}

/* ---------- hkShapeCollection (7) */

int hkShapeCollection::getNumChildShapes() const
{
	int count = 0;
	for (hkShapeKey k = getFirstKey(); k != k_invalid_shape_key && count < k_max_collection_iter; k = getNextKey(k))
	{
		++count;
	}
	return count;
}

hkBool hkShapeCollection::castRay(hkShapeRayCastInput const &input, hkShapeRayCastOutput &results) const
{
	bool any_hit = false;
	AllocBuffer buf;
	int iter = 0;
	for (hkShapeKey k = getFirstKey(); k != k_invalid_shape_key && iter < k_max_collection_iter; k = getNextKey(k), ++iter)
	{
		hkShape const *child = getChildShape(k, buf);
		if (!child) continue;
		int prev_idx = results.m_shapeKeyIndex;
		float prev_frac = results.m_hitFraction;
		if (prev_idx + 1 < hkShapeRayCastOutput::MAX_HIERARCHY_DEPTH)
		{
			results.m_shapeKeyIndex = prev_idx + 1;
		}
		bool hit = child->castRay(input, results);
		results.m_shapeKeyIndex = prev_idx;
		if (hit && results.m_hitFraction < prev_frac)
		{
			if (prev_idx >= 0 && prev_idx < hkShapeRayCastOutput::MAX_HIERARCHY_DEPTH)
			{
				results.m_shapeKeys[prev_idx] = k;
			}
			any_hit = true;
		}
	}
	return any_hit;
}

void hkShapeCollection::castRayWithCollector(hkShapeRayCastInput const &input, hkCdBody const &cdBody, hkRayHitCollector &collector) const
{
	AllocBuffer buf;
	int iter = 0;
	for (hkShapeKey k = getFirstKey(); k != k_invalid_shape_key && iter < k_max_collection_iter; k = getNextKey(k), ++iter)
	{
		hkShape const *child = getChildShape(k, buf);
		if (!child) continue;
		hkCdBody child_body;
		child_body.m_shape = child;
		child_body.m_shapeKey = k;
		child_body.m_motion = cdBody.m_motion;
		child_body.m_parent = &cdBody;

		c_collection_ray_collector adapter(collector, k);
		child->castRayWithCollector(input, child_body, adapter);
	}
}

void hkShapeCollection::getAabb(hkTransform const &localToWorld, hkReal tolerance, hkAabb &out) const
{
	AllocBuffer buf;
	bool has_any = false;
	oh2_hk_aabb accum = { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } };
	int iter = 0;
	for (hkShapeKey k = getFirstKey(); k != k_invalid_shape_key && iter < k_max_collection_iter; k = getNextKey(k), ++iter)
	{
		hkShape const *child = getChildShape(k, buf);
		if (!child) continue;
		hkAabb child_box;
		child->getAabb(localToWorld, tolerance, child_box);
		oh2_hk_aabb c = read_aabb(child_box);
		if (!has_any)
		{
			accum = c;
			has_any = true;
		}
		else
		{
			oh2_geom_aabb_merge(accum, c, &accum);
		}
	}
	if (!has_any)
	{
		write_degenerate_aabb(out, localToWorld, tolerance);
		return;
	}
	write_aabb(out, accum);
}

hkReal hkShapeCollection::getMaximumProjection(hkVector4 const &direction) const
{
	AllocBuffer buf;
	bool has_any = false;
	hkReal best = 0.0f;
	int iter = 0;
	for (hkShapeKey k = getFirstKey(); k != k_invalid_shape_key && iter < k_max_collection_iter; k = getNextKey(k), ++iter)
	{
		hkShape const *child = getChildShape(k, buf);
		if (!child) continue;
		hkReal p = child->getMaximumProjection(direction);
		if (!has_any || p > best)
		{
			best = p;
			has_any = true;
		}
	}
	return best;
}

hkShapeType hkShapeCollection::getType() const
{
	return HK_SHAPE_COLLECTION;
}

hkClass const *hkShapeCollection::getClass() const
{
	return &s_class_shape_collection;
}

/* ---------- hkListShape (11) */

hkListShape::~hkListShape()
{
	int count = m_childInfo.getSize();
	for (int i = 0; i < count; ++i)
	{
		hkShape *child = m_childInfo[i].m_shape;
		if (child && !halo_managed_memory_address(child))
		{
			child->removeReference();
		}
	}
}

int hkListShape::getNumChildShapes() const
{
	return m_childInfo.getSize();
}

hkShapeKey hkListShape::getFirstKey() const
{
	return (m_childInfo.getSize() > 0) ? 0u : k_invalid_shape_key;
}

hkShapeKey hkListShape::getNextKey(hkShapeKey oldKey) const
{
	int next = static_cast<int>(oldKey + 1u);
	return (next >= 0 && next < m_childInfo.getSize()) ? static_cast<hkShapeKey>(next) : k_invalid_shape_key;
}

hkUint32 hkListShape::getCollisionFilterInfo(hkShapeKey key) const
{
	int idx = static_cast<int>(key);
	if (idx < 0 || idx >= m_childInfo.getSize()) return 0;
	return m_childInfo[idx].m_collisionFilterInfo;
}

hkShape const *hkListShape::getChildShape(hkShapeKey key, AllocBuffer &) const
{
	int idx = static_cast<int>(key);
	if (idx < 0 || idx >= m_childInfo.getSize()) return NULL;
	return m_childInfo[idx].m_shape;
}

hkShape const *hkListShape::acquireChildShape(hkShapeKey key)
{
	int idx = static_cast<int>(key);
	if (idx < 0 || idx >= m_childInfo.getSize()) return NULL;
	hkShape *child = m_childInfo[idx].m_shape;
	if (child) child->addReference();
	return child;
}

void hkListShape::releaseChildShape(hkShapeKey key)
{
	int idx = static_cast<int>(key);
	if (idx < 0 || idx >= m_childInfo.getSize()) return;
	hkShape *child = m_childInfo[idx].m_shape;
	if (child && !halo_managed_memory_address(child))
	{
		child->removeReference();
	}
}

void hkListShape::getAabb(hkTransform const &localToWorld, hkReal tolerance, hkAabb &out) const
{
	static thread_local int s_depth = 0;
	if (s_depth >= 32)
	{
		write_degenerate_aabb(out, localToWorld, tolerance);
		return;
	}
	s_depth++;
	int count = m_childInfo.getSize();
	if (count < 0 || count > 4096) count = 0;
	bool has_any = false;
	oh2_hk_aabb accum = { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } };
	for (int i = 0; i < count; ++i)
	{
		hkShape const *child = m_childInfo[i].m_shape;
		if (!child || child == this) continue;
		hkAabb child_box;
		child->getAabb(localToWorld, tolerance, child_box);
		oh2_hk_aabb c = read_aabb(child_box);
		if (!has_any)
		{
			accum = c;
			has_any = true;
		}
		else
		{
			oh2_geom_aabb_merge(accum, c, &accum);
		}
	}
	s_depth--;
	if (!has_any)
	{
		write_degenerate_aabb(out, localToWorld, tolerance);
		return;
	}
	write_aabb(out, accum);
}

hkShapeType hkListShape::getType() const
{
	return HK_SHAPE_LIST;
}

hkClass const *hkListShape::getClass() const
{
	return &s_class_list_shape;
}
