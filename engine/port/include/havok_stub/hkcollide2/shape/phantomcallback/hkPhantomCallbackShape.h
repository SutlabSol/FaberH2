#ifndef HK_COLLIDE2_PHANTOM_SHAPE_H
#define HK_COLLIDE2_PHANTOM_SHAPE_H
#pragma once
#include <hkcollide2/shape/hkShape.h>
class hkPhantomCallbackShape : public hkShape
{
public:
	hkPhantomCallbackShape() {}
	hkPhantomCallbackShape(bool f) : hkShape(f, 0) {}
	virtual hkShapeType getType() const { return HK_SHAPE_PHANTOM_CALLBACK; }
};
#endif
