#ifndef HK_DYNAMICS2_ENTITY_ACTIVATION_LISTENER_H
#define HK_DYNAMICS2_ENTITY_ACTIVATION_LISTENER_H
#pragma once
class hkEntity;
class hkEntityActivationListener
{
public:
	virtual ~hkEntityActivationListener() {}
	virtual void entityDeactivatedCallback(hkEntity *) {}
	virtual void entityActivatedCallback(hkEntity *) {}
};
#endif
