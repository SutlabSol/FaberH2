#ifndef HK_COLLIDE2_SHAPE_RAYCAST_OUTPUT_H
#define HK_COLLIDE2_SHAPE_RAYCAST_OUTPUT_H
#pragma once

#include <hkbase/types/hkBaseTypes.h>
#include <hkmath2/linear/hkVector4.h>

struct hkShapeRayCastOutput
{
	enum
	{
		MAX_HIERARCHY_DEPTH = 8
	};

	hkVector4 m_normal;
	hkReal m_hitFraction;
	int m_extraInfo;
	hkShapeKey m_shapeKeys[MAX_HIERARCHY_DEPTH];
	int m_shapeKeyIndex;

	hkShapeRayCastOutput() :
		m_hitFraction(1.0f),
		m_extraInfo(-1),
		m_shapeKeyIndex(0)
	{
		m_normal.setZero4();
		for (int i = 0; i < MAX_HIERARCHY_DEPTH; ++i)
		{
			m_shapeKeys[i] = 0xFFFFFFFFu;
		}
	}

	bool hasHit() const { return m_hitFraction < 1.0f; }
};

#endif
