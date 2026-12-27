#ifndef HK_COLLIDE2_BOX_SHAPE_H
#define HK_COLLIDE2_BOX_SHAPE_H
#pragma once
#include <hkcollide2/shape/convex/hkConvexShape.h>
class hkBoxShape : public hkConvexShape
{
public:
	hkBoxShape() {}
	hkBoxShape(bool f) : hkConvexShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_BOX; }
	hkVector4 m_halfExtents;
};
#endif
