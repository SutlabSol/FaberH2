#ifndef HK_COLLIDE2_SPHERE_SHAPE_H
#define HK_COLLIDE2_SPHERE_SHAPE_H
#pragma once
#include <hkcollide2/shape/convex/hkConvexShape.h>
class hkSphereShape : public hkConvexShape
{
public:
	hkSphereShape() {}
	hkSphereShape(bool f) : hkConvexShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_SPHERE; }
};
#endif
