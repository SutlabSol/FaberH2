#ifndef HK_COLLIDE2_MOPP_MACHINE_H
#define HK_COLLIDE2_MOPP_MACHINE_H
#pragma once
#include <hkbase/hkBase.h>
#include <hkmath2/hkMath.h>
#include <hkmath2/basetypes/hkSphere.h>
#include <hkcollide2/algorithms/mopp/code/hkMoppCode.h>

struct hkMoppPlanesQueryInput
{
	hkVector4 const *m_planes;
	int m_numPlanes;
};

void hkMoppUsingFloatAabbVirtualMachine_queryPlanes(hkMoppCode const *code, hkMoppPlanesQueryInput const &input, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits);
void hkMoppUsingFloatAabbVirtualMachine_queryPlanesOptimized(hkMoppCode const *code, hkMoppPlanesQueryInput const &input, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits);
void hkMoppUsingFloatAabbVirtualMachine_querySphere(hkMoppCode const *code, hkSphere const &sphere, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits);
void hkMoppUsingFloatAabbVirtualMachine_querySphereOptimized(hkMoppCode const *code, hkSphere const &sphere, hkArray<hkShapeKey> *partialHits, hkArray<hkShapeKey> *hits);
#endif
