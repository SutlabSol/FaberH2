#ifndef HK_COLLIDE2_TRIANGLE_SHAPE_H
#define HK_COLLIDE2_TRIANGLE_SHAPE_H
#pragma once
#include <hkcollide2/shape/convex/hkConvexShape.h>
class hkTriangleShape : public hkConvexShape
{
public:
	hkTriangleShape() {}
	hkTriangleShape(bool f) : hkConvexShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_TRIANGLE; }
	hkVector4 m_vertexA;
	hkVector4 m_vertexB;
	hkVector4 m_vertexC;
};
#endif
