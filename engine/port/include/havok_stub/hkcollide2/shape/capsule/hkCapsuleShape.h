#ifndef HK_COLLIDE2_LINE_SEGMENT_SHAPE_H
#define HK_COLLIDE2_LINE_SEGMENT_SHAPE_H
#pragma once
#include <hkcollide2/shape/convex/hkConvexShape.h>
class hkCapsuleShape : public hkConvexShape
{
public:
	hkCapsuleShape() {}
	hkCapsuleShape(hkVector4 const &a, hkVector4 const &b, hkReal r) : m_vertexA(a), m_vertexB(b) { m_radius = r; }
	hkCapsuleShape(bool f) : hkConvexShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_CAPSULE; }
	hkVector4 const &getVertex(int i) const { return i == 0 ? m_vertexA : m_vertexB; }
	template <int I> hkVector4 const &getVertex() const { return I == 0 ? m_vertexA : m_vertexB; }
	hkVector4 m_vertexA;
	hkVector4 m_vertexB;
};
#endif
