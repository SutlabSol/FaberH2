#ifndef HK_COLLIDE2_SHAPE_RAY_HIT_COLLECTOR_H
#define HK_COLLIDE2_SHAPE_RAY_HIT_COLLECTOR_H
#pragma once

#include <hkbase/types/hkBaseTypes.h>

class hkCdBody;
struct hkShapeRayCastOutput;

class hkRayHitCollector
{
public:
	hkReal m_earlyOutHitFraction;

	hkRayHitCollector() :
		m_earlyOutHitFraction(1.0f)
	{
	}

	virtual ~hkRayHitCollector() {}
	virtual void addRayHit(hkCdBody const &cdBody, hkShapeRayCastOutput const &hitInfo) = 0;
};

#endif
