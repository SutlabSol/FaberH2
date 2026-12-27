#ifndef HK_MATH2_ROTATION_H
#define HK_MATH2_ROTATION_H
#pragma once
class hkRotation : public hkMatrix3
{
public:
	void setIdentity()
	{
		m_col0.set(1.0f, 0.0f, 0.0f, 0.0f);
		m_col1.set(0.0f, 1.0f, 0.0f, 0.0f);
		m_col2.set(0.0f, 0.0f, 1.0f, 0.0f);
	}
};
#endif
