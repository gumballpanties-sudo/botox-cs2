#include "cache.h"

void Cache::PushToCache(C_BaseEntity* pEntity, C_BaseHandle baseHandle, CCSPlayerController* pController, int entityIndex, const char* className)
{
	std::unique_lock lock(sharedMutex);

	EntityMap[pEntity] = { pEntity,baseHandle,pController,entityIndex,className ? className : "" };
	Dirty = true;
}

void Cache::RemoveFromCache(C_BaseEntity* pEntity)
{
	std::unique_lock lock(sharedMutex);
	EntityMap.erase(pEntity);
	Dirty = true;
}

void Cache::Cleanup()
{
	std::unique_lock lock(sharedMutex);
	EntityMap.clear();
	Snapshot.clear();
	Dirty = false;
}

// every frame from several features: copy of a flat list, the map walk only after an add / remove
std::vector<Cache::Entities> Cache::GetEntitiesFromCache()
{
	{
		std::shared_lock lock(sharedMutex);
		if (!Dirty)
			return Snapshot;
	}

	std::unique_lock lock(sharedMutex);
	if (Dirty)
	{
		Snapshot.clear();
		Snapshot.reserve(EntityMap.size());
		for (auto& [key, info] : EntityMap)
			Snapshot.push_back(info);
		Dirty = false;
	}
	return Snapshot;
}
