#ifndef HK_COLLIDE2_SHAPE_CDBODY_H
#define HK_COLLIDE2_SHAPE_CDBODY_H
#pragma once

#include <hkbase/types/hkBaseTypes.h>

class hkShape;
class hkTransform;

class hkCdBody
{
public:
	hkShape const *m_shape;
	hkShapeKey m_shapeKey;
	hkTransform const *m_motion;
	hkCdBody const *m_parent;
};

#endif
