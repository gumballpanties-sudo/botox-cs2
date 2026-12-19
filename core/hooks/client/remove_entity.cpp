#include "../hooks.h"

void RemoveEntity::hkRemoveEntity(EntitySystem* entitySystem, C_BaseEntity* baseEntity, C_BaseHandle handle)
{
	Cache::RemoveFromCache(baseEntity);

	// round restart frees these between two CreateMoves: frames drawn until the next one must not see them
	void* const removed = baseEntity;
	if (Globals::ActiveWeapon == removed)
		Globals::ActiveWeapon = nullptr;
	if (Globals::LocalPlayerPawn == removed)
		Globals::LocalPlayerPawn = nullptr;
	if (Globals::LocalPlayerController == removed)
		Globals::LocalPlayerController = nullptr;

	MESSAGE_INFO("removed entity %s with index %d", baseEntity->GetSchemaClassBinding()->szName, entitySystem->GetEntityIndex(baseEntity));

	oRemoveEntity(entitySystem, baseEntity, handle);
}
