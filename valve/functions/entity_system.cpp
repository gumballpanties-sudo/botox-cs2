#include "entity_system.h"
#include "entity_slots.h"

C_BaseEntity* EntitySystem::GetEntityByIndex(int index)
{
	// "'%s' : '%s' (entindex %d) \n", "Found no entity at %d.\n", "Format: ent_find_index <index>\n"

	//   v4 = sub_AA47A0(v3);

	/*
		__int64 __fastcall sub_AA47A0(unsigned int a1)
		{
			return sub_9ABE10(qword_2391528, a1);
		}
	*/

	typedef C_BaseEntity* (__fastcall* fnGetBaseEntity)(EntitySystem*, int);
	// client 0x1809f6210: identity chunks [rcx+0x10 + (i>>9)*8], 0x70 each
	static auto fnGetEntityByIndex = (fnGetBaseEntity)(Utils::Memory::SignatureScan("client.dll", "4C 8D 49 ? 81 FA"));
	return fnGetEntityByIndex(EntitySystem::pEntitySystem, index);
}

C_BaseEntity* EntitySystem::GetEntityByHandle(C_BaseHandle handle)
{
	if (!handle.IsValid())
		return nullptr;

	C_BaseEntity* entity = GetEntityByIndex(handle.GetEntryIndex());

	if (!entity)
		return nullptr;

	// CEntityIdentity +0x10 = the slot's whole handle: a reused slot has a new serial, an old handle must not get its new entity
	static const uint32_t identityOffset = SchemaManager::FindOffsetIn("CEntityInstance", "m_pEntity");
	if (!identityOffset)
		return entity;
	const uintptr_t identity = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(entity) + identityOffset);
	return identity && *reinterpret_cast<const uint32_t*>(identity + 0x10) == handle.GetRaw() ? entity : nullptr;
}

int EntitySystem::GetHighestEntityIndex()
{
	int highestIndex = -1;

	for (int block = 63; block >= 0; --block) // 64 chunks of 512 (client GetEntityByIndex: idx >> 9 <= 0x3f)
	{
		uintptr_t pointerToEnts = *(uintptr_t*)((uintptr_t)EntitySystem::pEntitySystem + 0x10 + (static_cast<unsigned long long>(block) * 0x8));
		if (!pointerToEnts)
			continue;

		for (int i = 511; i >= 0; --i)
		{
			if (*(uintptr_t*)(pointerToEnts + 0x70 * static_cast<unsigned long long>(i)))
			{
				highestIndex = (block * 512) + i;
				return highestIndex;
			}
		}
	}

	return highestIndex;
}

int EntitySystem::NextEntityIndex(int index)
{
	return EntitySystem::pEntitySystem ? EntitySlots::Next(reinterpret_cast<const uintptr_t*>((uintptr_t)EntitySystem::pEntitySystem + 0x10), index) : -1;
}

int EntitySystem::GetEntityIndex(C_BaseEntity* entity)
{
	/*
	> cl_showents
	[Console] Ent     0: class CWorld name ""
	[Console] Ent     1: class CCSPlayerController name ""
	[Console] Ent     2: class CCSPlayerController name ""
	[Console] Ent     3: class CCSPlayerController name ""
	[Console] Ent     4: class CCSPlayerController name ""
	[Console] Ent     5: class CCSPlayerController name ""
	*/

	/*
	  sub_150F540(v13, &v24);
      ConMsg("Ent %5d: class %s name \"%s\"\n", v24, v15, v14);
	*/

	int index = -1;

	typedef int(__fastcall* fnGetEntityIndex)(void*, int&);
	static fnGetEntityIndex GetEntityIndexFn = (fnGetEntityIndex)(Utils::Memory::SignatureScan("client.dll", "48 83 EC ? 4C 8B 0D ? ? ? ? 4C 8B DA"));

	if (!GetEntityIndexFn)
		return -1;

	GetEntityIndexFn(entity, index);

	return index;
}
