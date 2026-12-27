#ifndef HK_BASE_TYPES_H
#define HK_BASE_TYPES_H
#pragma once

#include <stddef.h>
#include <xmmintrin.h>

#define HK_CALL __cdecl
#define HK_FORCE_INLINE __forceinline
#define HK_ALIGN16(x) __declspec(align(16)) x
#define HK_ALIGNED_VARIABLE(name, align) name
#define HK_COMPILE_TIME_ASSERT(expr) static_assert(expr, #expr)
#define HK_DECLARE_CLASS_ALLOCATOR(cls) void *operator new(size_t sz); void operator delete(void *p); void *operator new(size_t, void *p) { return p; } void operator delete(void *, void *) {}
#define HK_DECLARE_NONVIRTUAL_CLASS_ALLOCATOR(cls, type) void *operator new(size_t sz); void operator delete(void *p); void *operator new(size_t, void *p) { return p; } void operator delete(void *, void *) {}
#define hkSizeOf(x) (static_cast<int>(sizeof(x)))
#define HK_NULL 0

typedef signed char hkInt8;
typedef unsigned char hkUint8;
typedef signed short hkInt16;
typedef unsigned short hkUint16;
typedef signed int hkInt32;
typedef unsigned int hkUint32;
typedef __int64 hkInt64;
typedef unsigned __int64 hkUint64;
typedef float hkReal;
typedef hkUint32 hkShapeKey;
typedef hkUint16 hkVertexId;
typedef __m128 hkQuadReal;
typedef hkUint32 hkObjectKey;

class hkClass;
class hkOstream;
class hkMemory;

#endif
