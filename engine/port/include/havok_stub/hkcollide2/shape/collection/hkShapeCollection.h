#ifndef HK_COLLIDE2_SHAPE_COLLECTION_H
#define HK_COLLIDE2_SHAPE_COLLECTION_H
#pragma once

#include <hkcollide2/shape/hkShape.h>

class hkShapeCollection : public hkShape
{
public:
	enum { HK_GET_SHAPE_BUFFER_SIZE = 256 };
	typedef char AllocBuffer[HK_GET_SHAPE_BUFFER_SIZE];

	hkShapeCollection() : hkShape() {}
	hkShapeCollection(bool) : hkShape() {}
	hkShapeCollection(bool f, void *ud) : hkShape(f, ud) {}
	virtual int getNumChildShapes() const { return 0; }
	virtual hkShapeKey getFirstKey() const = 0;
	virtual hkShapeKey getNextKey(hkShapeKey old_key) const = 0;
	virtual hkShape const *getChildShape(hkShapeKey key, AllocBuffer &buffer) const = 0;
	virtual hkUint32 getCollisionFilterInfo(hkShapeKey) const { return 0; }
};

#endif
