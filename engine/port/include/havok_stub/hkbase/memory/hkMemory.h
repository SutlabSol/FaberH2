#ifndef HK_BASE_MEMORY_H
#define HK_BASE_MEMORY_H
#pragma once

#include <hkbase/types/hkBaseTypes.h>
#include <hkbase/memoryclasses/hkMemoryClassDefinitions.h>

struct hkMemoryStatistics
{
	int m_allocated;
	int m_inUse;
	int m_peakInUse;
};

#ifndef __HAVOK_MEMORY_POOL_H__
class hkMemory
{
public:
	virtual ~hkMemory() {}
};
#endif

template<typename T> inline T *hkAllocate(int count, HK_MEMORY_CLASS) { return 0; }
template<typename T> inline void hkDeallocate(T *) {}
template<typename T> inline T *hkAlignedAllocate(int, int, HK_MEMORY_CLASS) { return 0; }
template<typename T> inline void hkAlignedDeallocate(T *) {}
template<typename T> inline T *hkAllocateChunk(int, HK_MEMORY_CLASS) { return 0; }
template<typename T> inline void hkDeallocateChunk(T *, int, HK_MEMORY_CLASS) {}
template<typename T> inline T *hkAllocateStack(int) { return 0; }
template<typename T> inline void hkDeallocateStack(T *, int) {}

#endif
