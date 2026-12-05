#include "movement_internal.h"

namespace
{
	constexpr float MAX_WALK_WATER_LEVEL = 0.4f;
	constexpr float WALKABLE_NORMAL_Z = 0.7f;
	// a trace slower than this gets reported
	constexpr double SLOW_TRACE_MS = 1.0;

	struct Offsets
	{
		uint32_t Flags = 0, MoveType = 0, WaterLevel = 0, Velocity = 0;

		bool Valid() const { return Flags && MoveType && WaterLevel && Velocity; }
	};

	const Offsets& GetOffsets()
	{
		static Offsets offsets;
		static bool resolved = false;

		if (!resolved)
		{
			offsets.Flags = SchemaManager::GetOffset("C_BaseEntity", "m_fFlags");
			offsets.MoveType = SchemaManager::GetOffset("C_BaseEntity", "m_MoveType");
			offsets.WaterLevel = SchemaManager::GetOffset("C_BaseEntity", "m_flWaterLevel");
			offsets.Velocity = SchemaManager::GetOffset("C_BaseEntity", "m_vecAbsVelocity");
			resolved = true;

			if (!offsets.Valid())
				MESSAGE_ERROR("movement disabled: missing schema offsets (m_fFlags=%u m_MoveType=%u m_flWaterLevel=%u m_vecAbsVelocity=%u)", offsets.Flags, offsets.MoveType, offsets.WaterLevel, offsets.Velocity);
		}

		return offsets;
	}

	float GetGravity()
	{
		if (Interfaces::pConVar)
		{
			if (CConVar* convar = Interfaces::pConVar->GetConVar("sv_gravity"))
			{
				const float gravity = convar->value.fl;
				if (gravity > 0.f && gravity < 5000.f)
					return gravity;
			}
		}

		return 800.f;
	}
}

namespace MovementInternal
{
	bool BuildState(MoveState& state)
	{
		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		if (!pPawn || !pPawn->IsEntityAlive())
			return false;

		const Offsets& offsets = GetOffsets();
		if (!offsets.Valid())
			return false;

		CGameSceneNode* pSceneNode = pPawn->GetSceneNode();
		if (!pSceneNode)
			return false;

		const uintptr_t pawnBase = reinterpret_cast<uintptr_t>(pPawn);

		const uint8_t moveType = *reinterpret_cast<uint8_t*>(pawnBase + offsets.MoveType);
		const float waterLevel = *reinterpret_cast<float*>(pawnBase + offsets.WaterLevel);

		// noclip and swimming use the movement keys for their own logic; ladders only run the ladder pieces (Run)
		state.OnLadder = moveType == MOVETYPE_LADDER;
		if ((moveType != MOVETYPE_WALK && !state.OnLadder) || waterLevel > MAX_WALK_WATER_LEVEL)
			return false;

		state.Pawn = pPawn;
		state.Flags = *reinterpret_cast<uint32_t*>(pawnBase + offsets.Flags);
		state.OnGround = (state.Flags & FL_ONGROUND) != 0;
		state.Origin = pSceneNode->GetAbsOrigin();
		state.Velocity = *reinterpret_cast<Vector3D*>(pawnBase + offsets.Velocity);
		state.Gravity = GetGravity();
		state.TickBase = Globals::LocalPlayerController ? Globals::LocalPlayerController->GetTickBase() : 0;

		if (CCollisionProperty* pCollision = pPawn->GetCollisionProperty())
		{
			state.Mins = pCollision->GetMins();
			state.Maxs = pCollision->GetMaxs();
		}
		else
		{
			state.Mins = Vector3D(-16.f, -16.f, 0.f);
			state.Maxs = Vector3D(16.f, 16.f, 72.f);
		}

		return true;
	}

	// logs at most a few times per second so a held key does not flood the console
	bool ShouldLog()
	{
		static ULONGLONG lastLog = 0;

		const ULONGLONG now = GetTickCount64();
		if (now - lastLog < 250)
			return false;

		lastLog = now;
		return true;
	}

	bool TimedTraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace* pTrace)
	{
		static LARGE_INTEGER frequency = []() { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();

		LARGE_INTEGER before, after;
		QueryPerformanceCounter(&before);

		const bool success = TraceManager::TraceHull(start, end, mins, maxs, pTrace);

		QueryPerformanceCounter(&after);

		const double milliseconds = static_cast<double>(after.QuadPart - before.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
		if (milliseconds > SLOW_TRACE_MS && ShouldLog())
			MESSAGE_INFO("slow trace in %s: %.2f ms", caller, milliseconds);

		return success;
	}

	const PortOffsets& GetPortOffsets()
	{
		static const PortOffsets offsets = []()
		{
			PortOffsets o;
			o.MovementServices = SchemaManager::GetOffset("C_BasePlayerPawn", "m_pMovementServices");
			o.NetworkedVelocity = SchemaManager::GetOffset("C_BaseEntity", "m_vecVelocity");
			o.GravityScale = SchemaManager::GetOffset("C_BaseEntity", "m_flGravityScale");
			o.MaxSpeed = SchemaManager::GetOffset("CPlayer_MovementServices", "m_flMaxspeed");
			o.CmdForward = SchemaManager::GetOffset("CPlayer_MovementServices", "m_flCmdForwardMove");
			o.CmdLeft = SchemaManager::GetOffset("CPlayer_MovementServices", "m_flCmdLeftMove");
			o.SurfaceFriction = SchemaManager::GetOffset("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction");
			o.Stamina = SchemaManager::GetOffset("CCSPlayer_MovementServices", "m_flStamina");
			o.DuckAmount = SchemaManager::GetOffset("CCSPlayer_MovementServices", "m_flDuckAmount");
			o.Buttons = SchemaManager::GetOffset("CPlayer_MovementServices", "m_nButtons");

			MESSAGE_INFO("movement: movement services +0x%X, velocity +0x%X, gravity scale +0x%X, max speed +0x%X, last move +0x%X/+0x%X, friction +0x%X, stamina +0x%X, duck +0x%X",
				o.MovementServices, o.NetworkedVelocity, o.GravityScale, o.MaxSpeed, o.CmdForward, o.CmdLeft, o.SurfaceFriction, o.Stamina, o.DuckAmount);

			return o;
		}();

		return offsets;
	}

	float ConVarFloat(const char* name, float fallback)
	{
		if (Interfaces::pConVar)
		{
			if (CConVar* convar = Interfaces::pConVar->GetConVar(name))
				return convar->value.fl;
		}

		return fallback;
	}

	bool ConVarBool(const char* name)
	{
		if (Interfaces::pConVar)
		{
			if (CConVar* convar = Interfaces::pConVar->GetConVar(name))
				return convar->value.i1;
		}

		return false;
	}

	TickStartState TickStart;

	void CaptureTickStart(CUserCmd* pCommand)
	{
		if (TickStart.Valid && TickStart.Command == pCommand->CommandNumber)
			return;

		const PortOffsets& o = GetPortOffsets();
		const uintptr_t services = ReadField<uintptr_t>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn), o.MovementServices, 0);
		if (!services)
			return;

		TickStart.Valid = true;
		TickStart.Command = pCommand->CommandNumber;
		TickStart.Forward = ReadField<float>(services, o.CmdForward, 0.f);
		TickStart.Left = ReadField<float>(services, o.CmdLeft, 0.f);
		TickStart.Held = o.Buttons ? ReadField<uint64_t>(services, o.Buttons + 8, 0) : 0;
	}

	bool BuildPreState(const MoveState& state, PreState& pre)
	{
		const PortOffsets& o = GetPortOffsets();

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(state.Pawn);
		const uintptr_t services = ReadField<uintptr_t>(pawn, o.MovementServices, 0);
		if (!services || !o.CmdForward || !o.CmdLeft)
			return false;

		pre.Flags = state.Flags;
		pre.OnGround = state.OnGround;
		pre.Origin = state.Origin;
		pre.Velocity = ReadField<Vector3D>(pawn, o.NetworkedVelocity, state.Velocity);
		pre.Mins = state.Mins;
		pre.Maxs = state.Maxs;
		pre.LastForward = ReadField<float>(services, o.CmdForward, 0.f);
		pre.LastLeft = ReadField<float>(services, o.CmdLeft, 0.f);
		pre.SurfaceFriction = ReadField<float>(services, o.SurfaceFriction, 1.f);
		pre.Stamina = ReadField<float>(services, o.Stamina, 0.f);
		pre.DuckAmount = ReadField<float>(services, o.DuckAmount, 0.f);
		pre.MaxSpeed = ReadField<float>(services, o.MaxSpeed, 250.f);
		pre.GravityScale = ReadField<float>(pawn, o.GravityScale, 1.f);
		pre.Gravity = state.Gravity;
		pre.TickBase = state.TickBase;
		// CInButtonState: vtable, then the held buttons
		pre.HeldBefore = o.Buttons ? ReadField<uint64_t>(services, o.Buttons + 8, 0) : 0;

		if (!(pre.MaxSpeed > 1.f))
			pre.MaxSpeed = 250.f;

		if (!(pre.GravityScale > 0.f))
			pre.GravityScale = 1.f;

		return true;
	}
	// what velocity calls angle_vectors_2d: forward, and the direction 90 degrees to the left of it
	void AngleVectors2D(float yaw, Vector3D& forward, Vector3D& left)
	{
		const float radians = yaw * DEG_TO_RAD;
		const float s = sinf(radians);
		const float c = cosf(radians);

		forward = Vector3D(c, s, 0.f);
		left = Vector3D(-s, c, 0.f);
	}

	float NormalizeYaw(float angle)
	{
		while (angle > 180.f)
			angle -= 360.f;

		while (angle < -180.f)
			angle += 360.f;

		return angle;
	}

	float Dot2D(const Vector3D& a, const Vector3D& b)
	{
		return a.x * b.x + a.y * b.y;
	}

	// at most once per interval (ms)
	bool LogEvery(ULONGLONG& last, ULONGLONG interval)
	{
		const ULONGLONG now = GetTickCount64();
		if (now - last < interval)
			return false;

		last = now;
		return true;
	}

	float Speed2D(const Vector3D& v)
	{
		return sqrtf(v.x * v.x + v.y * v.y);
	}
}
