#pragma once

// Shared by the solace ports (risebug, head surf, no land): what solace keeps about the local player at the start of
// a command (its block 0x180e90c20, filled by 0x18074b050), its player hull (0x180513fc0), its movement trace
// (0x1805135f0 + 0x180793a00) and the convars it reads (0x18045ec10 sv_gravity, 0x18045f160 sv_standable_normal).

#include "movement_internal.h"
#include "../prediction/run_command_trial.h"

namespace SolacePort
{
	// FL_ONGROUND (1), MOVETYPE_NOCLIP (7, solace compares with 7: 0x18045d240, 0x1804c0c90, 0x18048a310), MOVETYPE_LADDER (9):
	// botox's global EFlags / EMoveType, same values (a copy here made every use ambiguous)

	// the player at the start of the command's tick
	struct Start
	{
		bool Valid = false;
		C_CSPlayerPawn* Pawn = nullptr;
		CCSPlayerController* Controller = nullptr;
		uintptr_t Services = 0;
		uintptr_t SceneNode = 0;

		uint32_t Flags = 0;          // [0]
		Vector3D Velocity;           // [1..3] m_vecAbsVelocity
		Vector3D Origin;             // [0x19..0x1b] the predicted origin (0x180747260)
		uint32_t GroundEntity = 0;   // [0xe]
		Vector3D GroundNormal;       // [0xf..0x11]
		float DuckAmount = 0.f;      // [0x1f]
		float FallVelocity = 0.f;    // [0x13]
		float SurfaceFriction = 1.f; // [0x20]
		float Stamina = 0.f;         // [0x21]
		Vector3D CmdMove;            // [0x1c..0x1e] m_flCmdForwardMove / LeftMove / UpMove
		bool Ducked = false;         // m_bDucked
		uint8_t MoveType = 0;        // m_nActualMoveType
		float GravityScale = 1.f;

		Vector3D Mins;               // the player hull (0x180513fc0)
		Vector3D Maxs;
	};

	// solace's buttons the player holds (0x180e90040): the cmd's buttons as the game built them
	uint64_t HeldButtons();

	bool BuildStart(CUserCmd* pCommand, Start& out);

	// 0x180513fc0: m_Collision when it is the engine's hull for the duck state, else the engine's (+-16, 0 .. 72 / 54)
	void PlayerHull(uintptr_t pawn, uintptr_t services, Vector3D& mins, Vector3D& maxs);

	// 0x18045ec10 / 0x18045f160: the convars' values
	float Gravity();
	float StandableNormal();

	// 0x180793a00 with the player's trace context: the hull swept from start to end against what blocks the player
	bool TraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace);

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

	// the sub-tick step count of the cmd and putting it back (solace: *(base + 0x10) = saved)
	int StepCount(CUserCmd* pCommand);
	void SetStepCount(CUserCmd* pCommand, int count);

	// once per `interval` ms
	bool Every(ULONGLONG& last, ULONGLONG interval);
}
