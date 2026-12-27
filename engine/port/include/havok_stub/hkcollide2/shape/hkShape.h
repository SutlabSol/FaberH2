#ifndef HK_COLLIDE2_SHAPE_H
#define HK_COLLIDE2_SHAPE_H
#pragma once
#include "physics/havok_math.h"
#include <hkbase/hkBase.h>
#include <hkbase/baseobject/hkSerializable.h>
#include <hkcollide2/shape/hkShapeType.h>
#include <hkcollide2/shape/hkCdVertex.h>
#include <hkmath2/basetypes/hkSphere.h>

class hkAabb;
class hkCdBody;
class hkRayHitCollector;
struct hkShapeRayCastInput;
struct hkShapeRayCastOutput;

class hkShape : public hkSerializable
{
public:
	hkShape() : m_userData(0) {}
	hkShape(bool, void *ud) : m_userData((hkInt32)ud) {}
	virtual hkShapeType getType() const { return HK_SHAPE_INVALID; }
	virtual void getAabb(hkTransform const &, hkReal, hkAabb &) const {}
	virtual hkReal getMaximumProjection(hkVector4 const &) const { return 0.0f; }
	hkInt32 getUserData() const { return m_userData; }
	void setUserData(hkInt32 data) { m_userData = data; }
	virtual hkBool castRay(hkShapeRayCastInput const &, hkShapeRayCastOutput &) const { return false; }
	virtual void castRayWithCollector(hkShapeRayCastInput const &, hkCdBody const &, hkRayHitCollector &) const {}
	virtual hkClass const *getClass() const { return 0; }
protected:
	hkInt32 m_userData;
};

class hkSphereRepShape : public hkShape
{
public:
	struct hkCollisionSpheresInfo { int m_numSpheres; hkBool m_useBuffer; int m_sphereStriding; };
	hkSphereRepShape() : hkShape() {}
	hkSphereRepShape(bool) {}
	hkSphereRepShape(bool f, void *ud) : hkShape(f, ud) {}
	virtual void getCollisionSpheresInfo(hkCollisionSpheresInfo &) const {}
	virtual hkSphere const *getCollisionSpheres(hkSphere *) const { return 0; }
};
#endif
