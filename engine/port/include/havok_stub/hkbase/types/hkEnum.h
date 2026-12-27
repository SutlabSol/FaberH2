#ifndef HK_BASE_ENUM_H
#define HK_BASE_ENUM_H
#pragma once

template <typename ENUM, typename STORAGE>
class hkEnum
{
public:
	hkEnum() {}
	hkEnum(ENUM e) : m_storage(static_cast<STORAGE>(e)) {}
	operator ENUM() const { return static_cast<ENUM>(m_storage); }
	hkEnum &operator=(ENUM e) { m_storage = static_cast<STORAGE>(e); return *this; }
	bool operator==(ENUM e) const { return m_storage == static_cast<STORAGE>(e); }
	bool operator!=(ENUM e) const { return m_storage != static_cast<STORAGE>(e); }
private:
	STORAGE m_storage;
};

#endif
