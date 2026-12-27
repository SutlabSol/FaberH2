#ifndef HK_BASE_HKBASE_H
#define HK_BASE_HKBASE_H
#pragma once

#include <hkbase/types/hkBaseTypes.h>
#include <hkbase/types/hkBool.h>
#include <hkbase/types/hkEnum.h>
#include <hkbase/memoryclasses/hkMemoryClassDefinitions.h>
#include <hkbase/memory/hkMemory.h>
#include <hkbase/baseobject/hkBaseObject.h>
#include <hkbase/baseobject/hkSerializable.h>

#ifndef HKBASE_HKARRAY_H
#define HKBASE_HKARRAY_H
template <typename T>
class hkArray
{
public:
	hkArray() : m_data(0), m_size(0), m_capacityAndDeallocateFlag(0x80000000) {}
	hkArray(bool) {}
	hkArray(bool, T *data) : m_data(data) {}
	hkArray(T *data, int size, int capacity) : m_data(data), m_size(size), m_capacityAndDeallocateFlag(capacity | 0x80000000) {}
	~hkArray() {}
	T &operator[](int i) { return m_data[i]; }
	T const &operator[](int i) const { return m_data[i]; }
	int getSize() const { return m_size; }
	int getCapacity() const { return m_capacityAndDeallocateFlag & 0x7FFFFFFF; }
	void setSize(int n) { m_size = n; }
	void pushBack(T const &v) { if (m_data && m_size < getCapacity()) m_data[m_size++] = v; }
	void clear() { m_size = 0; }
	T *begin() { return m_data; }
	T const *begin() const { return m_data; }
	T *m_data;
	int m_size;
	int m_capacityAndDeallocateFlag;
};

template <typename T, unsigned N>
class hkInplaceArray : public hkArray<T>
{
public:
	hkInplaceArray() : hkArray<T>(m_storage, 0, static_cast<int>(N)) {}
	explicit hkInplaceArray(int size) : hkArray<T>(m_storage, (size >= 0 && static_cast<unsigned>(size) <= N) ? size : 0, static_cast<int>(N)) {}
	hkInplaceArray(bool f) : hkArray<T>(f) {}
	hkInplaceArray(bool f, T *d) : hkArray<T>(f, d) {}
	hkInplaceArray(T *d, int s, int c) : hkArray<T>(d, s, c) {}
	~hkInplaceArray() {}
	static bool useInternalStorage(int size) { return N >= static_cast<unsigned>(size); }
	bool usesInternalStorage() { return useInternalStorage(this->getCapacity()); }
	T *getInternalStorage() { return m_storage; }
protected:
	T m_storage[N];
};
class hkCollidable;
class hkCollisionInput;
#endif

class hkCollidable;
class hkCollisionInput;
#endif
