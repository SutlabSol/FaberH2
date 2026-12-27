#ifndef HK_BASE_OBJECT_H
#define HK_BASE_OBJECT_H
#pragma once

#include <hkbase/types/hkBaseTypes.h>

class hkBaseObject
{
public:
	virtual ~hkBaseObject() {}
	virtual void calcContentStatistics(void *) const {}
	mutable hkInt32 m_referenceCount;
};

#endif
