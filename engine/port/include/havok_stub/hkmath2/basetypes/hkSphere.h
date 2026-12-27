#ifndef HK_MATH2_SPHERE_H
#define HK_MATH2_SPHERE_H
#pragma once
#include <hkmath2/hkMath.h>
class hkSphere
{
public:
	hkSphere() {}
	hkSphere(hkVector4 const &pos, hkReal r) : m_pos(pos) { m_pos(3) = r; }
	hkVector4 const &getPositionAndRadius() const { return m_pos; }
	void setPositionAndRadius(hkVector4 const &p) { m_pos = p; }
	void setPosition(hkVector4 const &p) { hkReal r = m_pos(3); m_pos = p; m_pos(3) = r; }
	hkReal getRadius() const { return m_pos(3); }
	void setRadius(hkReal r) { m_pos(3) = r; }
	hkVector4 m_pos;
};
#endif
