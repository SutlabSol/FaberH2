#ifndef HK_COLLIDE2_MULTI_SPHERE_SHAPE_H
#define HK_COLLIDE2_MULTI_SPHERE_SHAPE_H
#pragma once
#include <hkcollide2/shape/convex/hkConvexShape.h>
class hkMultiSphereShape : public hkSphereRepShape
{
public:
	hkMultiSphereShape() {}
	hkMultiSphereShape(bool f) : hkSphereRepShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_MULTI_SPHERE; }
	int m_numSpheres;
	hkVector4 m_spheres[8];
};
#endif
