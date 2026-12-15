#pragma once

// Shared by the risebug, head surf and no land: the local player at the start of a command, its player hull, its
// movement trace and the convars the tricks read (sv_gravity, sv_standable_normal).

#include "../movement_internal.h"
#include "../../prediction/run_command_trial.h"

#include <cstring>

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

	// the first pass of a cmd begins: the next trace builds its context anew, what the last cmd's traces gave is gone
	void NewCommand();

	// the player's trace context: the hull swept from start to end against what blocks the player
	bool TraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace);

	// the traces of one cmd by their exact input bits: the searches ask for 33-40 % of theirs again (lab 12-15), nothing moves meanwhile
	class TraceMemo
	{
	public:
		void Clear() { ++Epoch; }

		// the place of this trace's result; hit false: the caller traces into it now
		CGameTrace& At(const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, bool& hit)
		{
			const float input[12] = { start.x, start.y, start.z, end.x, end.y, end.z, mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z };
			uint64_t key[6], hash = 0;
			std::memcpy(key, input, sizeof(key));
			for (const uint64_t k : key)
			{
				hash = (hash ^ k) * 0x9E3779B97F4A7C15ull;
				hash ^= hash >> 32;
			}

			Entry& e = Entries[hash % SIZE];
			hit = e.Epoch == Epoch && !std::memcmp(e.Key, key, sizeof(key));
			if (!hit)
			{
				e.Epoch = Epoch;
				std::memcpy(e.Key, key, sizeof(key));
			}
			return e.Trace;
		}

	private:
		static constexpr size_t SIZE = 1024;   // 320 KB, in the L2 cache; 4096 saves 1.5 % more traces (lab 12-15)
		struct Entry
		{
			uint64_t Key[6];
			uint32_t Epoch;
			alignas(16) CGameTrace Trace;      // the game's trace writes it
		};
		Entry Entries[SIZE];
		uint32_t Epoch;                        // all zero at load (.bss): Clear() before the first At()
	};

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

	// a field of the pawn / services by schema name, cached by the names' addresses: string literals only (0 when this build has none)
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
