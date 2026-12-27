#ifndef HK_MATH2_BASETYPES_HKAABB_H
#define HK_MATH2_BASETYPES_HKAABB_H
#pragma once

#include <hkmath2/linear/hkVector4.h>

class hkAabb
{
public:
	hkVector4 m_min;
	hkVector4 m_max;
};

#endif
