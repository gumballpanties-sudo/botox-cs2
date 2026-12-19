#pragma once

#include "../../core/utils/utils.h"

#include "../classes/classes.h"

class EntitySystem 
{
public:
	static inline EntitySystem* pEntitySystem = nullptr; // global pointer to the entity system instance

	static C_BaseEntity* GetEntityByIndex(int index);
	static C_BaseEntity* GetEntityByHandle(C_BaseHandle handle);
	static int GetHighestEntityIndex();
	// used slot above index, -1 = none. walks: for (int i = NextEntityIndex(64); i >= 0; i = NextEntityIndex(i))
	static int NextEntityIndex(int index);
	static int GetEntityIndex(C_BaseEntity* entity);
};