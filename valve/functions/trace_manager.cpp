#include "trace_manager.h"

#include <optional>

CTraceFilter::CTraceFilter(C_CSPlayerPawn* pPawn, std::uint64_t mask, int num, uint16_t unk)
{
	typedef CTraceFilter* (__fastcall* oCGameTraceConstructor)(void*, C_CSPlayerPawn*, std::uint64_t, int, uint16_t);
	// client 0x180353620
	static oCGameTraceConstructor GameTraceConstructor = (oCGameTraceConstructor)(Utils::Memory::SignatureScan("client.dll", "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 0F B6 41 ? 33 FF 24"));

	if (!GameTraceConstructor)
		return;

	GameTraceConstructor(this, pPawn, mask, num, unk);
}

// client 0x180a19830, physics world global = rcx at its call site 0x180b7def8
bool TraceManager::TraceShape(Vector3D startPosition, Vector3D endPosition, CRay* pRay, CTraceFilter* pTraceFilter, CGameTrace* pTrace)
{
	typedef bool(__fastcall* oTraceShape)(void*, CRay*, Vector3D, Vector3D, CTraceFilter*, CGameTrace*);
	static oTraceShape TraceShape = (oTraceShape)(Utils::Memory::SignatureScan("client.dll", "48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 ? ? ? ? B8"));
	// solace: the address of the global never changes, only the world it points to does (per map), so read it every call
	static void** pCVPhys2WorldGlobal = (void**)(Utils::Memory::RelativeAddress(Utils::Memory::SignatureScan("client.dll", "48 8B 0D ? ? ? ? 48 8D 94 24 ? ? ? ? 4C 8B CF"), 3, 7));

	if (!TraceShape || !pCVPhys2WorldGlobal || !*pCVPhys2WorldGlobal)
		return false;

	return TraceShape(*pCVPhys2WorldGlobal, pRay, startPosition, endPosition, pTraceFilter, pTrace);
}

namespace
{
	// building a filter calls into the engine, so each mask keeps one around instead of making one per
	// trace; they are rebuilt now and then so a respawned pawn never leaves a stale one behind
	struct CachedTraceFilter
	{
		std::optional<CTraceFilter> Filter;
		C_CSPlayerPawn* Pawn = nullptr;
		ULONGLONG BuiltAt = 0;

		CTraceFilter* Get(std::uint64_t mask)
		{
			const ULONGLONG now = GetTickCount64();

			if (!Filter || Pawn != Globals::LocalPlayerPawn || now - BuiltAt > 2000)
			{
				Filter.emplace(Globals::LocalPlayerPawn, mask, 3, static_cast<uint16_t>(15));
				Pawn = Globals::LocalPlayerPawn;
				BuiltAt = now;
			}

			return &*Filter;
		}
	};
}

bool TraceManager::TraceHull(Vector3D startPosition, Vector3D endPosition, Vector3D mins, Vector3D maxs, CGameTrace* pTrace)
{
	if (!pTrace || !Globals::LocalPlayerPawn)
		return false;

	const bool isLine = mins.x == 0.f && mins.y == 0.f && mins.z == 0.f && maxs.x == 0.f && maxs.y == 0.f && maxs.z == 0.f;

	CHullRay ray{};
	if (!isLine)
	{
		ray.Mins = mins;
		ray.Maxs = maxs;
		ray.Type = 2; // hull
	}

	static CachedTraceFilter movementFilter;

	*pTrace = CGameTrace{};

	return TraceShape(startPosition, endPosition, reinterpret_cast<CRay*>(&ray), movementFilter.Get(MASK_PLAYERSOLID_BRUSHONLY), pTrace);
}
