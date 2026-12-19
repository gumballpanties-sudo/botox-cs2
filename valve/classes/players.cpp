#include "classes.h"

#include "../functions/entity_system.h"
#include "../structs/c_csgo_input.h"

#include <atomic>

// demo: your own pawn is only the camera (C_CSObserverPawn, health 0); its observer services say who is on screen.
// a pov demo has the recorder as the local pawn: nothing to swap while he lives
static C_CSPlayerPawn* WatchedInDemo(C_CSPlayerPawn* own, int& mode)
{
	mode = 0;
	if (!own || !Interfaces::pEngineClient || !EntitySystem::pEntitySystem || !Interfaces::pEngineClient->IsPlayingDemo())
		return nullptr;
	if (own->IsEntityAlive() && own->IsEntityPlayer())
		return nullptr;

	static const uint32_t servicesOffset = SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pObserverServices");
	static const uint32_t modeOffset = SchemaManager::FindOffsetIn("CPlayer_ObserverServices", "m_iObserverMode");
	static const uint32_t targetOffset = SchemaManager::FindOffsetIn("CPlayer_ObserverServices", "m_hObserverTarget");
	const uintptr_t services = servicesOffset && modeOffset && targetOffset ? *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(own) + servicesOffset) : 0;
	if (!services)
		return nullptr;

	const uint8_t observerMode = *reinterpret_cast<const uint8_t*>(services + modeOffset);
	const uint32_t handle = *reinterpret_cast<const uint32_t*>(services + targetOffset);
	static std::atomic<uint64_t> logged{ ~0ull };
	const uint64_t state = static_cast<uint64_t>(observerMode) << 32 | handle;
	if (logged.exchange(state) != state)
		MESSAGE_INFO("[demo] observer mode %u target %08x", observerMode, handle);

	if (observerMode != 2 && observerMode != 3)
		return nullptr;
	C_BaseEntity* const target = EntitySystem::GetEntityByHandle(C_BaseHandle(handle));
	if (!target || !target->IsEntityPlayer())
		return nullptr;
	mode = observerMode;
	return static_cast<C_CSPlayerPawn*>(target);
}

static C_CSPlayerPawn* OwnPawn()
{
	// "GetLocalPlayerPawn"
	typedef C_CSPlayerPawn* (__fastcall* fnGetLocalPlayer)(int);
	static fnGetLocalPlayer GetLocalPawnFn = (fnGetLocalPlayer)(Utils::Memory::SignatureScan("client.dll", "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? 48 8B 01 FF 90 ? ? ? ? 8B 08 48 63 C1 4C 8D 05"));
	return GetLocalPawnFn ? GetLocalPawnFn(-1) : nullptr;
}

uint32_t CCSPlayerController::SetTickBase(uint32_t tickBase)
{
	return SchemaManager::GetOffset("CBasePlayerController", "m_nTickBase") ? *reinterpret_cast<uint32_t*>(reinterpret_cast<uintptr_t>(this) + SchemaManager::GetOffset("CBasePlayerController", "m_nTickBase")) = tickBase : 0;
}

CCSPlayerController* CCSPlayerController::GetLocalPlayer()
{
	// "GetLocalPlayerController" 
	typedef CCSPlayerController* (__fastcall* fnGetLocalPlayer)(int);
	static fnGetLocalPlayer GetLocalPlayerFn = (fnGetLocalPlayer)(Utils::Memory::SignatureScan("client.dll", "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? 48 8B 01 FF 90 ? ? ? ? 8B 08 48 63 C1 48 8D 0D ? ? ? ? 48 8B 04 C1 48 83 C4 ? C3 CC CC CC CC CC CC CC CC CC CC CC CC CC 48 83 EC ? 83 F9"));
	int mode = 0;
	if (C_CSPlayerPawn* const watched = WatchedInDemo(OwnPawn(), mode))
	{
		static const uint32_t offset = SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_hController");
		if (offset)
			if (C_BaseEntity* const controller = EntitySystem::GetEntityByHandle(C_BaseHandle(*reinterpret_cast<const uint32_t*>(reinterpret_cast<uintptr_t>(watched) + offset))))
				return reinterpret_cast<CCSPlayerController*>(controller);
	}
	return GetLocalPlayerFn ? GetLocalPlayerFn(-1) : nullptr;
}

C_CSPlayerPawn* C_CSPlayerPawn::GetLocalPlayer()
{
	C_CSPlayerPawn* const own = OwnPawn();
	int mode = 0;
	C_CSPlayerPawn* const watched = WatchedInDemo(own, mode);
	return watched ? watched : own;
}

int C_CSPlayerPawn::DemoWatchMode()
{
	int mode = 0;
	WatchedInDemo(OwnPawn(), mode);
	return mode;
}

const Vector3D* C_CSPlayerPawn::ViewAngles()
{
	if (Interfaces::pEngineClient && Interfaces::pEngineClient->IsPlayingDemo() && this->IsEntityPlayer())
	{
		static const uint32_t offset = SchemaManager::FindOffsetIn("C_CSPlayerPawn", "m_angEyeAngles");
		if (offset)
			return reinterpret_cast<const Vector3D*>(reinterpret_cast<uintptr_t>(this) + offset);
	}
	return Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles() : nullptr;
}
