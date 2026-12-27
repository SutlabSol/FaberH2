#ifndef HK_DYNAMICS2_WORLD_DELETION_LISTENER_H
#define HK_DYNAMICS2_WORLD_DELETION_LISTENER_H
#pragma once
class hkWorld;
class hkWorldDeletionListener
{
public:
	virtual ~hkWorldDeletionListener() {}
	virtual void worldDeletedCallback(hkWorld *) {}
};
#endif
