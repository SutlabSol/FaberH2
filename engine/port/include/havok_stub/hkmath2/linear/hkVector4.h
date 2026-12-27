#ifndef HK_MATH2_VECTOR4_H
#define HK_MATH2_VECTOR4_H
#pragma once

class hkVector4
{
public:
	hkVector4() {}
	hkVector4(hkReal x, hkReal y, hkReal z, hkReal w = 0.0f) { m_quad = _mm_set_ps(w, z, y, x); }
	hkVector4(hkQuadReal q) : m_quad(q) {}
	void set(hkReal x, hkReal y, hkReal z, hkReal w = 0.0f) { m_quad = _mm_set_ps(w, z, y, x); }
	void setZero4() { m_quad = _mm_setzero_ps(); }
	hkReal operator()(int i) const { return ((float const *)&m_quad)[i]; }
	hkReal &operator()(int i) { return ((float *)&m_quad)[i]; }
	hkSimdReal dot3(hkVector4 const &b) const {
		float const *a = (float const *)&m_quad;
		float const *c = (float const *)&b.m_quad;
		return hkSimdReal(a[0]*c[0] + a[1]*c[1] + a[2]*c[2]);
	}
	hkSimdReal dot4(hkVector4 const &b) const {
		float const *a = (float const *)&m_quad;
		float const *c = (float const *)&b.m_quad;
		return hkSimdReal(a[0]*c[0] + a[1]*c[1] + a[2]*c[2] + a[3]*c[3]);
	}
	void setSub4(hkVector4 const &a, hkVector4 const &b) { m_quad = _mm_sub_ps(a.m_quad, b.m_quad); }
	void setAdd4(hkVector4 const &a, hkVector4 const &b) { m_quad = _mm_add_ps(a.m_quad, b.m_quad); }
	void add4(hkVector4 const &a) { m_quad = _mm_add_ps(m_quad, a.m_quad); }
	void setMul4(hkSimdReal r, hkVector4 const &a) { m_quad = _mm_mul_ps(r.broadcast(), a.m_quad); }
	void setMul4(hkVector4 const &a, hkVector4 const &b) { m_quad = _mm_mul_ps(a.m_quad, b.m_quad); }
	hkQuadReal getQuad() const { return m_quad; }
	hkSimdReal lengthInverse3();
	hkSimdReal lengthInverse4();
	void normalize3();
	void normalize4();
	hkQuadReal m_quad;
};

#endif
