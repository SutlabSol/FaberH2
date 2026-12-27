#ifndef HK_COLLIDE2_MOPP_CODE_H
#define HK_COLLIDE2_MOPP_CODE_H
#pragma once

#include <hkbase/hkBase.h>
#include <hkmath2/hkMath.h>

/* Serialized retail Halo 2 Xbox hkMoppCode header (48 bytes / 0x30).
 * Verified directly against retail 01b_spacestation.map phmo mopp_codes:
 *   +0x00: CodeInfo m_info (hkVector4 m_offset = { ox, oy, oz, scale })
 *   +0x10: hkUint32 m_flags / padding (0x000000FF ...)
 *   +0x20: hkInt32  m_size (total serialized block size incl. 48-byte header)
 *   +0x24: hkInt32  m_referenceCount
 *   +0x28: hkUint32 m_pad[2]
 *   +0x30: inline MOPP bytecode (length = m_size - 48)
 */
class hkMoppCode
{
public:
	enum
	{
		k_header_size = 48
	};

	struct CodeInfo
	{
		hkVector4 m_offset;
	};

	CodeInfo m_info;
	hkUint32 m_pad0[4];
	hkInt32 m_size;
	mutable hkInt32 m_referenceCount;
	hkUint32 m_pad1[2];

	hkMoppCode() :
		m_size(k_header_size),
		m_referenceCount(1)
	{
		m_info.m_offset.setZero4();
		m_pad0[0] = 0xFFu; m_pad0[1] = 0; m_pad0[2] = 0; m_pad0[3] = 0;
		m_pad1[0] = 0; m_pad1[1] = 0;
	}

	int getSize() const
	{
		return (m_size >= k_header_size) ? m_size : k_header_size;
	}

	int getDataSize() const
	{
		return (m_size > k_header_size) ? (m_size - k_header_size) : 0;
	}

	hkUint8 const *getData() const
	{
		return (m_size > k_header_size)
			? (reinterpret_cast<hkUint8 const *>(this) + k_header_size)
			: 0;
	}

	int getReferenceCount() const { return m_referenceCount; }
	void addReference() const { ++m_referenceCount; }
	void removeReference() const
	{
		if (m_referenceCount > 1)
		{
			--m_referenceCount;
		}
	}
};

static_assert(sizeof(hkMoppCode) == 48, "hkMoppCode header must match retail 48-byte serialized layout");

#endif
