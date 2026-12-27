#ifndef HK_DYNAMICS2_WORLD_PAIRWISE_BACKSTEP_FILTER_H
#define HK_DYNAMICS2_WORLD_PAIRWISE_BACKSTEP_FILTER_H
#pragma once
#include <hkbase/types/hkBool.h>
class hkCollidable;
class hkWorldPairwiseBackstepFilter
{
public:
	virtual ~hkWorldPairwiseBackstepFilter() {}
	virtual hkBool shouldBackstep(hkCollidable const &, hkCollidable const &) const { return false; }
};
#endif
