#ifndef HK_COLLIDE2_CD_VERTEX_H
#define HK_COLLIDE2_CD_VERTEX_H
#pragma once
#include <hkmath2/hkMath.h>
class hkCdVertex : public hkVector4
{
public:
	int getId() const { return reinterpret_cast<int const *>(&m_quad)[3]; }
	void setId(int id) { reinterpret_cast<int *>(&m_quad)[3] = id; }
};
#endif
