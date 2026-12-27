#ifndef HK_DYNAMICS2_COLLISION_LISTENER_H
#define HK_DYNAMICS2_COLLISION_LISTENER_H
#pragma once
struct hkContactPointAddedEvent;
struct hkContactPointRemovedEvent;
struct hkContactProcessEvent;
class hkCollisionListener
{
public:
	virtual ~hkCollisionListener() {}
	virtual void contactPointAddedCallback(hkContactPointAddedEvent &) {}
	virtual void contactPointRemovedCallback(hkContactPointRemovedEvent &) {}
	virtual void contactProcessCallback(hkContactProcessEvent &) {}
};
#endif
