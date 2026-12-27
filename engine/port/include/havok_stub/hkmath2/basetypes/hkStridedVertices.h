#ifndef HK_MATH2_STRIDED_VERTICES_H
#define HK_MATH2_STRIDED_VERTICES_H
#pragma once
struct hkStridedVertices
{
	float const *m_vertices;
	int m_numVertices;
	int m_striding;
};
#endif
