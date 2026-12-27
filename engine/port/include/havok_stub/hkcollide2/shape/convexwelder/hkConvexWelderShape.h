#ifndef HK_COLLIDE2_CONVEX_WELDER_SHAPE_H
#define HK_COLLIDE2_CONVEX_WELDER_SHAPE_H
#pragma once
#include <hkcollide2/shape/mopp/hkMoppBvTreeShape.h>
class hkConvexWelderShape : public hkShapeCollection
{
public:
	hkConvexWelderShape() {}
	hkConvexWelderShape(bool f) : hkShapeCollection(f) {}
	hkConvexWelderShape(bool f, hkBvTreeShape const *) : hkShapeCollection(f) {}
	virtual hkShapeKey getFirstKey() const { return 0; }
	virtual hkShapeKey getNextKey(hkShapeKey) const { return 0xFFFFFFFF; }
	virtual hkShape const *getChildShape(hkShapeKey, AllocBuffer &) const { return 0; }
	hkBvTreeShape const *m_bvTreeShape;
};
#endif
