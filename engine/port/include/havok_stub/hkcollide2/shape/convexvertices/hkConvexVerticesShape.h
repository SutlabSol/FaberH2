#ifndef HK_COLLIDE2_CONVEX_VERTICES_SHAPE_H
#define HK_COLLIDE2_CONVEX_VERTICES_SHAPE_H
#pragma once
#include <hkcollide2/shape/convex/hkConvexShape.h>
class hkConvexVerticesShape : public hkConvexShape
{
public:
	struct FourVectors { hkVector4 m_x, m_y, m_z; };
	hkConvexVerticesShape() {}
	hkConvexVerticesShape(bool f) : hkConvexShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_CONVEX_VERTICES; }
	hkVector4 m_aabbHalfExtents;
	hkVector4 m_aabbCenter;
	hkInplaceArray<FourVectors, 3> m_rotatedVertices;
	hkInt32 m_numVertices;
	hkArray<hkVector4> m_planeEquations;
};
#endif
