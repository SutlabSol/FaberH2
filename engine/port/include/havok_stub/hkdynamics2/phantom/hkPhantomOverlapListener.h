#ifndef HK_DYNAMICS2_PHANTOM_OVERLAP_LISTENER_H
#define HK_DYNAMICS2_PHANTOM_OVERLAP_LISTENER_H
#pragma once
struct hkCollidableAddedEvent;
struct hkCollidableRemovedEvent;
class hkPhantomOverlapListener
{
public:
	virtual ~hkPhantomOverlapListener() {}
	virtual void collidableAddedCallback(hkCollidableAddedEvent const &) {}
	virtual void collidableRemovedCallback(hkCollidableRemovedEvent const &) {}
};
#endif
