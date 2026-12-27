#ifndef HK_COLLIDE2_LIST_SHAPE_H
#define HK_COLLIDE2_LIST_SHAPE_H
#pragma once
#include <hkcollide2/shape/collection/hkShapeCollection.h>
class hkListShape : public hkShapeCollection
{
public:
	hkListShape() {}
	hkListShape(bool f) : hkShapeCollection(f) {}
	hkListShape(bool f, void *ud) : hkShapeCollection(f, ud) {}
	virtual hkShapeType getType() const { return HK_SHAPE_LIST; }
	virtual hkShapeKey getFirstKey() const { return 0; }
	virtual hkShapeKey getNextKey(hkShapeKey) const { return 0xFFFFFFFF; }
	virtual hkShape const *getChildShape(hkShapeKey, AllocBuffer &) const { return 0; }
	struct ChildInfo { hkShape *m_shape; hkUint32 m_collisionFilterInfo; };
	hkInplaceArray<ChildInfo, 4> m_childInfo;
};
#endif
