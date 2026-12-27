#ifndef HK_MATH2_TRANSFORM_H
#define HK_MATH2_TRANSFORM_H
#pragma once
class hkTransform
{
public:
	hkRotation const &getRotation() const { return m_rotation; }
	hkRotation &getRotation() { return m_rotation; }
	hkVector4 const &getTranslation() const { return m_translation; }
	hkVector4 &getTranslation() { return m_translation; }
	void setTranslation(hkVector4 const &t) { m_translation = t; }
	void setRotation(hkRotation const &r) { m_rotation = r; }
	hkRotation m_rotation;
	hkVector4 m_translation;
};
#endif
