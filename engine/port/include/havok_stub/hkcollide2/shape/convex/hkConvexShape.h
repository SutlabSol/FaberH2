#ifndef HK_COLLIDE2_CONVEX_SHAPE_H
#define HK_COLLIDE2_CONVEX_SHAPE_H
#pragma once
#include <hkcollide2/shape/hkShape.h>
class hkConvexShape : public hkSphereRepShape
{
public:
	hkConvexShape() : hkSphereRepShape(), m_radius(0.0f) {}
	hkConvexShape(bool f) : hkSphereRepShape(f) {}
	hkConvexShape(bool f, void *ud) : hkSphereRepShape(f, ud) {}
	virtual void getSupportingVertex(hkVector4 const &, hkCdVertex &) const {}
	virtual void convertVertexIdsToVertices(hkVertexId const *, int, hkCdVertex *) const {}
	virtual void getFirstVertex(hkVector4 &) const {}
	virtual int getNumVertices() const { return -1; }
	hkReal getRadius() const { return m_radius; }
	void setRadius(hkReal r) { m_radius = r; }
protected:
	hkReal m_radius;
};
#endif
