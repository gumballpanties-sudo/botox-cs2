#include "trick_common.h"
#include "../air_stuck/air_stuck.h"
#include "../../../../ext/minhook/minhook.h"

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

	PlayerTraceFn OriginalTrace = nullptr;

	// the game's calls of its player trace (TrickCore::GameSweeps)
	void __fastcall RecordTrace(void* pContext, CGameTrace* pTrace, const Vector3D* pStart, const Vector3D* pEnd, const Vector3D* pBounds, void* pFilter)
	{
		OriginalTrace(pContext, pTrace, pStart, pEnd, pBounds, pFilter);
		TrickCore::GameSweepLog* log = TrickCore::GameSweeps;
		if (!log || log->Thread != GetCurrentThreadId() || log->Count >= TrickCore::GameSweepLog::MAX || !pTrace || !pStart || !pEnd || !pBounds)
			return;
		TrickCore::GameSweep& s = log->S[log->Count++];
		s.From = *pStart;
		s.To = *pEnd;
		s.Mins = pBounds[0];
		s.Maxs = pBounds[1];
		s.Normal = pTrace->Normal;
		s.Fraction = pTrace->Fraction;
		s.Solid = reinterpret_cast<const uint8_t*>(pTrace)[0xbb] != 0;
	}

	// client TryPlayerMove 0x1808e88f0 (services, move data, first dest, first trace, out): pointer args only
	using TryMoveFn = uint64_t(__fastcall*)(void* pServices, uint8_t* pMove, void* pFirstDest, void* pFirstTrace, void* pOut);
	TryMoveFn OriginalTryMove = nullptr;

	// its entry into TrickCore::GameSweeps: move data +0xc8 origin, +0x38 the velocity the piece moves at
	uint64_t __fastcall RecordTryMove(void* pServices, uint8_t* pMove, void* pFirstDest, void* pFirstTrace, void* pOut)
	{
		TrickCore::GameSweepLog* log = TrickCore::GameSweeps;
		if (log && pMove && log->Thread == GetCurrentThreadId() && log->Count < TrickCore::GameSweepLog::MAX)
		{
			TrickCore::GameSweep& s = log->S[log->Count++];
			s.Kind = 'M';
			s.From = *reinterpret_cast<const Vector3D*>(pMove + 0xc8);
			s.V = *reinterpret_cast<const Vector3D*>(pMove + 0x38);
		}
		return OriginalTryMove(pServices, pMove, pFirstDest, pFirstTrace, pOut);
	}

	TraceApi& GetTraceApi()
	{
		static TraceApi api;
		if (api.Resolved)
			return api;

		api.Resolved = true;
		if (void* tryMove = Utils::Memory::SignatureScan("client.dll",
				"48 8B C4 4C 89 48 20 4C 89 40 18 48 89 50 10 48 89 48 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 A8 FD FF FF 48 81"))
		{
			if (MH_CreateHook(tryMove, reinterpret_cast<void*>(&RecordTryMove), reinterpret_cast<void**>(&OriginalTryMove)) == MH_OK)
				MH_EnableHook(tryMove);
		}
		api.Trace = reinterpret_cast<PlayerTraceFn>(Utils::Memory::SignatureScan("client.dll",
			"48 89 74 24 18 55 57 41 54 41 55 41 56 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 00 4C 8B B5 F0 00 00 00"));
		// the recorder sits on the game's calls; ours go straight to the original
		if (api.Trace && MH_CreateHook(reinterpret_cast<void*>(api.Trace), reinterpret_cast<void*>(&RecordTrace), reinterpret_cast<void**>(&OriginalTrace)) == MH_OK &&
			MH_EnableHook(reinterpret_cast<void*>(api.Trace)) == MH_OK)
			api.Trace = OriginalTrace;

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
		uint32_t Number = 0;
		uint64_t Mask = 0;
		alignas(16) uint8_t Filter[0x80] = {};
	};

	TraceContext Context;
	TrickCore::TraceMemo Memo;                 // of Context: cleared when that is rebuilt
}

namespace TrickCore
{
	void* GameTrace()
	{
		return reinterpret_cast<void*>(GetTraceApi().Trace);
	}

	uint32_t Field(const char* className, const char* fieldName)
	{
		static std::unordered_map<uint64_t, uint32_t> cache;
		const uint64_t key = reinterpret_cast<uintptr_t>(className) * 0x9E3779B97F4A7C15ull ^ reinterpret_cast<uintptr_t>(fieldName);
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

	void NewCommand()
	{
		Context.Valid = false;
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
		if (!Context.Valid || Context.Pawn != pawn || Context.Services != services || Context.Command != command || Context.Number != Record.Command)
		{
			Memo.Clear();
			Context = TraceContext{};
			Context.Pawn = pawn;
			Context.Services = services;
			Context.Command = command;
			Context.Number = Record.Command;

			// the pawn's m_Collision.m_collisionAttribute.m_nInteractsWith (pawn + 0xd50)
			const uint32_t collision = Field("C_BaseModelEntity", "m_Collision");
			const uint32_t attribute = Field("CCollisionProperty", "m_collisionAttribute");
			const uint32_t interactsWith = Field("VPhysicsCollisionAttribute_t", "m_nInteractsWith");
			Context.Mask = (collision && attribute && interactsWith) ? Ref<uint64_t>(pawn, collision + attribute + interactsWith) : 0x20;
			// TryPlayerMove 0x1808e8ab4: m_fFlags bit 4 adds layer 0x20 to the pawn's mask
			if (Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0) & 0x10)
				Context.Mask |= 0x20;

			api.Filter(Context.Filter, pPawn, Context.Mask, COLLISION_GROUP_PLAYER_MOVEMENT_ID);
			Context.Valid = true;
		}

		bool known = false;
		CGameTrace& result = Memo.At(start, end, mins, maxs, known);
		if (!known)
		{
			Vector3D bounds[2] = { mins, maxs };
			result = CGameTrace{};
			api.Trace(reinterpret_cast<void*>(services + api.ContextOffset), &result, &start, &end, bounds, Context.Filter);
		}
		trace = result;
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
