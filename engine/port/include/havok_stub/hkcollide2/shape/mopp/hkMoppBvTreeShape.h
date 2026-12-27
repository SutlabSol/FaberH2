#ifndef HK_COLLIDE2_MOPP_BV_TREE_SHAPE_H
#define HK_COLLIDE2_MOPP_BV_TREE_SHAPE_H
#pragma once
#include <hkcollide2/shape/hkShape.h>
#include <hkcollide2/shape/collection/hkShapeCollection.h>
#include <hkcollide2/algorithms/mopp/code/hkMoppCode.h>
#include <hkmath2/basetypes/hkSphere.h>

class hkMoppCode;

class hkBvTreeShape : public hkShape
{
public:
	hkBvTreeShape() {}
	hkBvTreeShape(bool) : hkShape() {}
	hkBvTreeShape(bool f, void *ud) : hkShape(f, ud) {}
	virtual hkShapeType getType() const { return HK_SHAPE_BV_TREE; }
	virtual hkShapeCollection const *getShapeCollection() const { return m_shapeCollection; }
	hkShapeCollection const *m_shapeCollection;
};

class hkMoppBvTreeShape : public hkBvTreeShape
{
public:
	hkMoppBvTreeShape() {}
	hkMoppBvTreeShape(bool f) : hkBvTreeShape(f) {}
	virtual hkShapeType getType() const { return HK_SHAPE_MOPP; }
	void querySphere(hkSphere const &sphere, hkArray<hkShapeKey> &hits) const;
	hkMoppCode const *m_code;
};
#endif
