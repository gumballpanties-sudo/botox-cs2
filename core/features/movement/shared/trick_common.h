#pragma once

// Shared by the risebug, head surf and no land: the local player at the start of a command, its player hull, its
// movement trace and the convars the tricks read (sv_gravity, sv_standable_normal).

#include "../movement_internal.h"
#include "../../prediction/run_command_trial.h"

namespace TrickCore
{
	// FL_ONGROUND (1), MOVETYPE_NOCLIP (7), MOVETYPE_LADDER (9):
	// botox's global EFlags / EMoveType, same values (a copy here made every use ambiguous)

	// the buttons the player holds: the cmd's buttons as the game built them
	uint64_t HeldButtons();

	// m_Collision when it is the engine's hull for the duck state, else the engine's (+-16, 0 .. 72 / 54)
	void PlayerHull(uintptr_t pawn, uintptr_t services, Vector3D& mins, Vector3D& maxs);

	// the active weapon's VData m_flMaxSpeed[m_weaponMode], capped by the services' m_flMaxspeed: the wish speed the air move gets
	float WeaponMaxSpeed(uintptr_t pawn, float servicesMax);

	// the convars' values
	float Gravity();
	float StandableNormal();

	// the game's player bbox trace past our recorder hook: its prologue is a jmp now, so never byte-check / sig-scan it elsewhere
	void* GameTrace();

	// the player's trace context: the hull swept from start to end against what blocks the player
	bool TraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace);

	// debug: the game's own player traces (TryPlayerMove, ground checks) while set, only on the setter's thread; TraceHull's own
	// calls are never in it
	struct GameSweep
	{
		char Kind = 't';              // 't' a trace, 'M' TryPlayerMove's entry (From = origin, V = the velocity it moves at)
		Vector3D From, To, Mins, Maxs, Normal, V;
		float Fraction = 0.f;
		bool Solid = false;
	};
	struct GameSweepLog
	{
		static constexpr int MAX = 32;
		unsigned long Thread = 0;
		int Count = 0;
		GameSweep S[MAX];
	};
	inline GameSweepLog* GameSweeps = nullptr;

	// a field of the pawn / services by schema name, cached (0 when this build has none)
	uint32_t Field(const char* className, const char* fieldName);

	template <typename T>
	T Read(uintptr_t base, uint32_t offset, T fallback)
	{
		return (base && offset) ? *reinterpret_cast<T*>(base + offset) : fallback;
	}

	template <typename T>
	T& Ref(uintptr_t base, uint32_t offset)
	{
		return *reinterpret_cast<T*>(base + offset);
	}

	inline bool Finite(float v)
	{
		return std::isfinite(v);
	}

	inline bool Finite(const Vector3D& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	inline float Length2D(const Vector3D& v)
	{
		const float squared = v.x * v.x + v.y * v.y;
		return squared != 0.f ? std::sqrt(squared) : 0.f;
	}

	// the sub-tick step count of the cmd and putting it back (*(base + 0x10) = saved)
	int StepCount(CUserCmd* pCommand);
	void SetStepCount(CUserCmd* pCommand, int count);

	// once per `interval` ms
	bool Every(ULONGLONG& last, ULONGLONG interval);
}
