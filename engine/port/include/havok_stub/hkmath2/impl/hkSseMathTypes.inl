#ifndef HK_SSE_MATH_TYPES_INL
#define HK_SSE_MATH_TYPES_INL
#pragma once

#include <math.h>
#include <xmmintrin.h>

class hkSimdReal
{
public:
	hkSimdReal() {}
	hkSimdReal(hkReal f) : m_quad(_mm_set_ss(f)) {}
	hkSimdReal(hkQuadReal q) : m_quad(q) {}
	operator hkReal() const { float r; _mm_store_ss(&r, m_quad); return r; }
	hkQuadReal getQuad() const { return m_quad; }
	hkQuadReal broadcast() const { return _mm_shuffle_ps(m_quad, m_quad, 0); }
	hkQuadReal m_quad;
};

namespace hkMath
{
	inline hkReal sqrt(hkReal x) { return ::sqrtf(x); }
	inline hkReal fabs(hkReal x) { return ::fabsf(x); }
}

#endif
