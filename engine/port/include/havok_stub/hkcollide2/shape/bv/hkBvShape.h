#ifndef HK_COLLIDE2_BV_SHAPE_H
#define HK_COLLIDE2_BV_SHAPE_H
#pragma once
#include <hkcollide2/shape/hkShape.h>
class hkBvShape : public hkShape
{
public:
	hkBvShape() {}
	hkBvShape(bool f) : hkShape(f, 0) {}
	virtual hkShapeType getType() const { return HK_SHAPE_BV; }
	hkShape const *m_boundingVolumeShape;
	hkShape const *m_childShape;
};
#endif
