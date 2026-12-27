#ifndef HK_BASE_BOOL_H
#define HK_BASE_BOOL_H
#pragma once

class hkBool
{
public:
	hkBool() {}
	hkBool(bool b) : m_bool(b ? 1 : 0) {}
	operator bool() const { return m_bool != 0; }
	hkBool &operator=(bool b) { m_bool = b ? 1 : 0; return *this; }
private:
	char m_bool;
};

#endif
