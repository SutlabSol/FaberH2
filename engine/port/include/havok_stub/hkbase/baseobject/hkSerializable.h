#ifndef HK_BASE_SERIALIZABLE_H
#define HK_BASE_SERIALIZABLE_H
#pragma once

#include <hkbase/baseobject/hkBaseObject.h>
#include "physics/havok_referenced_object.h"

class hkFinishLoadedObjectFlag;

class hkSerializable : public hkReferencedObject
{
public:
	hkSerializable() : hkReferencedObject() {}
	hkSerializable(hkFinishLoadedObjectFlag &) : hkReferencedObject() {}
	virtual hkClass const *getClass() const { return 0; }
};

#endif
