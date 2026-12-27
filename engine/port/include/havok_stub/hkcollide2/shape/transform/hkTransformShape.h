#ifndef HK_COLLIDE2_TRANSFORM_SHAPE_H
#define HK_COLLIDE2_TRANSFORM_SHAPE_H
#pragma once
#include <hkcollide2/shape/hkShape.h>
class hkTransformShape : public hkShape
{
public:
	hkTransformShape() : m_childShape(0) {}
	hkTransformShape(bool f) : hkShape(f, 0), m_childShape(0) {}
	hkTransformShape(bool f, void *ud, hkShape *child) : hkShape(f, ud), m_childShape(child) {}
	virtual hkShapeType getType() const { return HK_SHAPE_TRANSFORM; }
	hkShape const *getChildShape() const { return m_childShape; }
	hkTransform const &getTransform() const { return m_transform; }
	void setTransform(hkTransform const &t) { m_transform = t; }
	hkShape const *m_childShape;
	hkTransform m_transform;
};
#endif
