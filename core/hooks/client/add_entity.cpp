#include "../hooks.h"

// add more entities to our cache

void AddEntity::hkAddEntity(EntitySystem* entitySystem, C_BaseEntity* baseEntity, C_BaseHandle handle)
{
	oAddEntity(entitySystem, baseEntity, handle);

	static CCSPlayerController* pController = nullptr;

	if (baseEntity->IsEntityPlayerController()) {
		pController = (CCSPlayerController*)baseEntity;
	}

	const char* const className = baseEntity->GetSchemaClassBinding()->szName;
	const int index = entitySystem->GetEntityIndex(baseEntity);
	MESSAGE_INFO("added entity %s with index %d", className, index);

	Cache::PushToCache(baseEntity, handle, pController, index, className);
}
