#include "trick_common.h"
#include "../air_stuck/air_stuck.h"

namespace
{
	// client.dll: the player bbox trace the movement uses ("48897424185557415441554156488DAC2460FFFFFF..."),
	// called with the movement services' trace context at +0x7b0, and the movement trace filter's constructor (the call
	// after "000041B800010000")
	using PlayerTraceFn = void(__fastcall*)(void* pContext, CGameTrace* pTrace, const Vector3D* pStart, const Vector3D* pEnd, const Vector3D* pBounds, void* pFilter);
	using MovementFilterFn = void* (__fastcall*)(void* pFilter, C_CSPlayerPawn* pPawn, uint64_t mask, int collisionGroup);

	constexpr int COLLISION_GROUP_PLAYER_MOVEMENT_ID = 11;

	struct TraceApi
	{
		bool Resolved = false;
		PlayerTraceFn Trace = nullptr;
		MovementFilterFn Filter = nullptr;
		uint32_t ContextOffset = 0; // 0x7b0 in the build of 2026-11-20
	};

	TraceApi& GetTraceApi()
	{
		static TraceApi api;
		if (api.Resolved)
			return api;

		api.Resolved = true;
		api.Trace = reinterpret_cast<PlayerTraceFn>(Utils::Memory::SignatureScan("client.dll",
			"48 89 74 24 18 55 57 41 54 41 55 41 56 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 00 4C 8B B5 F0 00 00 00"));

		if (uint8_t* call = Utils::Memory::SignatureScan("client.dll", "00 00 41 B8 00 01 00 00 E8 ? ? ? ? 4C 39 7F 38"))
			api.Filter = reinterpret_cast<MovementFilterFn>(Utils::Memory::RelativeAddress(call + 8, 1, 5));

		// the game's own call: lea rcx, [rbx + 0x7b0] right before it fills the trace's arguments
		if (uint8_t* lea = Utils::Memory::SignatureScan("client.dll", "48 8D 8B ? ? ? ? 48 89 44 24 28 48 8D 45 80 F3 0F 11 44 24 68 F3 0F 58 05"))
			api.ContextOffset = *reinterpret_cast<uint32_t*>(lea + 3);

		if (!api.Trace || !api.Filter || !api.ContextOffset || api.ContextOffset > 0x2000)
			MESSAGE_ERROR("[movement] the player trace is missing (trace %p, filter %p, context +0x%X): the tricks use the SDK's hull trace",
				reinterpret_cast<void*>(api.Trace), reinterpret_cast<void*>(api.Filter), api.ContextOffset);

		return api;
	}

	// the trace context: built for the pawn / services, its hull, mask and filter
	struct TraceContext
	{
		bool Valid = false;
		uintptr_t Pawn = 0;
		uintptr_t Services = 0;
		uint32_t Command = 0;
		uint64_t Mask = 0;
		alignas(16) uint8_t Filter[0x80] = {};
	};

	TraceContext Context;
}

namespace TrickCore
{
	uint32_t Field(const char* className, const char* fieldName)
	{
		static std::unordered_map<std::string, uint32_t> cache;
		std::string key = std::string(className) + "::" + fieldName;
		auto it = cache.find(key);
		if (it == cache.end())
			it = cache.emplace(key, SchemaManager::FindOffsetIn(className, fieldName)).first;
		return it->second;
	}

	uint64_t HeldButtons()
	{
		return Pre.Buttons;
	}

	float Gravity()
	{
		return ConVarFloat("sv_gravity", 800.f);
	}

	float StandableNormal()
	{
		return ConVarFloat("sv_standable_normal", 0.7f);
	}

	float WeaponMaxSpeed(uintptr_t pawn, float servicesMax)
	{
		const uint32_t subclass = Field("C_BaseEntity", "m_nSubclassID"), modeOffset = Field("C_CSWeaponBase", "m_weaponMode");
		const uint32_t speeds = Field("CCSWeaponBaseVData", "m_flMaxSpeed");
		const uintptr_t services = pawn ? Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pWeaponServices"), 0) : 0;
		if (!services || !subclass || !modeOffset || !speeds)
			return servicesMax;

		C_BaseEntity* pWeapon = EntitySystem::GetEntityByHandle(C_BaseHandle(Read<uint32_t>(services, Field("CPlayer_WeaponServices", "m_hActiveWeapon"), 0xFFFFFFFFu)));
		if (!pWeapon)
			return servicesMax;

		const uintptr_t weapon = reinterpret_cast<uintptr_t>(pWeapon);
		const uintptr_t data = Read<uintptr_t>(weapon + subclass, 8, 0);
		const int mode = Read<int>(weapon, modeOffset, -1);
		const float speed = data && (mode == 0 || mode == 1) ? Read<float>(data, speeds + 4 * static_cast<uint32_t>(mode), 0.f) : 0.f;
		return speed > 1.f && speed < servicesMax ? speed : servicesMax;
	}

	void PlayerHull(uintptr_t pawn, uintptr_t services, Vector3D& mins, Vector3D& maxs)
	{
		const uint32_t collision = Field("C_BaseModelEntity", "m_Collision");
		const uint32_t collisionMins = Field("CCollisionProperty", "m_vecMins");
		const uint32_t collisionMaxs = Field("CCollisionProperty", "m_vecMaxs");

		mins = Vector3D(-16.f, -16.f, 0.f);
		maxs = Vector3D(16.f, 16.f, 72.f);

		if (pawn && collision && collisionMins && collisionMaxs)
		{
			mins = Ref<Vector3D>(pawn, collision + collisionMins);
			maxs = Ref<Vector3D>(pawn, collision + collisionMaxs);
		}

		if (!services)
			return;

		const bool ducked = Read<bool>(services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);
		const Vector3D engineMins(-16.f, -16.f, 0.f);
		const Vector3D engineMaxs(16.f, 16.f, ducked ? 54.f : 72.f);

		// the collision box is used while it is the engine's hull (within a hundredth), else the engine's
		auto same = [](const Vector3D& a, const Vector3D& b)
			{
				return std::fabs(a.x - b.x) <= 0.01f && std::fabs(a.y - b.y) <= 0.01f && std::fabs(a.z - b.z) <= 0.01f;
			};

		if (!same(mins, engineMins) || !same(maxs, engineMaxs))
		{
			static ULONGLONG lastLog = 0;
			if (Every(lastLog, 5000))
				MESSAGE_INFO("[movement] m_Collision (%.1f %.1f %.1f)-(%.1f %.1f %.1f) is not the %s hull - traces use the engine hull",
					mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z, ducked ? "ducked" : "standing");
			mins = engineMins;
			maxs = engineMaxs;
		}
	}

	bool TraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace)
	{
		if (!AirStuckCore::TakeTrace())
		{
			trace = CGameTrace{};
			trace.Fraction = 0.f;
			reinterpret_cast<uint8_t*>(&trace)[0xbb] = 1;
			return false;
		}

		TraceApi& api = GetTraceApi();
		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t services = pawn ? Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;

		if (!api.Trace || !api.Filter || !api.ContextOffset || !pawn || !services)
		{
			trace = CGameTrace{};
			const bool hit = TimedTraceHull(caller, start, end, mins, maxs, &trace);
			if (!hit)
				trace.Fraction = 1.f;
			return true;
		}

		// rebuilt for every command
		const uint32_t command = Pre.TickBase;
		if (!Context.Valid || Context.Pawn != pawn || Context.Services != services || Context.Command != command)
		{
			Context = TraceContext{};
			Context.Pawn = pawn;
			Context.Services = services;
			Context.Command = command;

			// the pawn's m_Collision.m_collisionAttribute.m_nInteractsWith (pawn + 0xd50)
			const uint32_t collision = Field("C_BaseModelEntity", "m_Collision");
			const uint32_t attribute = Field("CCollisionProperty", "m_collisionAttribute");
			const uint32_t interactsWith = Field("VPhysicsCollisionAttribute_t", "m_nInteractsWith");
			Context.Mask = (collision && attribute && interactsWith) ? Ref<uint64_t>(pawn, collision + attribute + interactsWith) : 0x20;

			api.Filter(Context.Filter, pPawn, Context.Mask, COLLISION_GROUP_PLAYER_MOVEMENT_ID);
			Context.Valid = true;
		}

		Vector3D bounds[2] = { mins, maxs };
		trace = CGameTrace{};

		api.Trace(reinterpret_cast<void*>(services + api.ContextOffset), &trace, &start, &end, bounds, Context.Filter);
		return true;
	}

	int StepCount(CUserCmd* pCommand)
	{
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		return pBase ? pBase->SubtickMoves.nCurrentSize : 0;
	}

	void SetStepCount(CUserCmd* pCommand, int count)
	{
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (pBase && count >= 0 && count <= pBase->SubtickMoves.nCurrentSize)
			pBase->SubtickMoves.nCurrentSize = count;
	}

	bool Every(ULONGLONG& last, ULONGLONG interval)
	{
		const ULONGLONG now = GetTickCount64();
		if (now - last <= interval)
			return false;
		last = now;
		return true;
	}
}
