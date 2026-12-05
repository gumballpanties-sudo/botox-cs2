// interium STRAFING key pieces: Snap Tap, Null Strafes, Legit Auto Strafer (check mouse / check buttons)
#include "velocity_movement.h"
#include "../../config/variables.h"

namespace
{
	using MovementInternal::PreState;

	// the key whose direction (relative to the view) is nearest a world yaw
	uint64_t KeyToward(float worldYaw, float viewYaw)
	{
		const float relative = MovementInternal::NormalizeYaw(worldYaw - viewYaw);
		if (std::fabsf(relative) <= 45.f)
			return IN_FORWARD;
		if (std::fabsf(relative) >= 135.f)
			return IN_BACK;
		return relative > 0.f ? IN_MOVELEFT : IN_MOVERIGHT;
	}

	uint64_t Opposite(uint64_t key)
	{
		switch (key)
		{
		case IN_FORWARD: return IN_BACK;
		case IN_BACK: return IN_FORWARD;
		case IN_MOVELEFT: return IN_MOVERIGHT;
		default: return IN_MOVELEFT;
		}
	}

	bool SurfOwnsTick()
	{
		return MovementInternal::RideOwnsTick(MovementInternal::Record.Command);
	}
}

namespace MovementInternal
{
	void KeepMoveKeys(CUserCmd* pCommand, const PreState& pre, uint64_t keep)
	{
		const float forwardSize = std::fabsf(pre.BaseForward) > 0.001f ? std::fabsf(pre.BaseForward) : 1.f;
		const float leftSize = std::fabsf(pre.BaseLeft) > 0.001f ? std::fabsf(pre.BaseLeft) : 1.f;
		const float forward = ((keep & IN_FORWARD) ? forwardSize : 0.f) - ((keep & IN_BACK) ? forwardSize : 0.f);
		const float left = ((keep & IN_MOVELEFT) ? leftSize : 0.f) - ((keep & IN_MOVERIGHT) ? leftSize : 0.f);

		VelocityMove(pCommand, forward, left, true);
		DropRecorded(pCommand, MOVE_KEYS & ~keep, false);
	}

	float MouseTurn(uint32_t command, float yaw)
	{
		static uint32_t lastCommand = 0;
		static float lastYaw = 0.f;
		static float turn = 0.f;
		if (command == lastCommand)
			return turn;

		turn = (lastCommand && command == lastCommand + 1) ? NormalizeYaw(yaw - lastYaw) : 0.f;
		lastCommand = command;
		lastYaw = yaw;
		return turn;
	}

	// the last pressed key wins on each axis; let it go and the other held one works again
	void SnapTap(CUserCmd* pCommand, const PreState& pre)
	{
		static uint64_t lastKeys = 0;
		static uint64_t lastForwardAxis = 0;
		static uint64_t lastSideAxis = 0;

		const uint64_t keys = pre.Buttons & MOVE_KEYS;
		const uint64_t pressed = keys & ~lastKeys;
		lastKeys = keys;
		if (pressed & IN_FORWARD) lastForwardAxis = IN_FORWARD;
		if (pressed & IN_BACK) lastForwardAxis = IN_BACK;
		if (pressed & IN_MOVELEFT) lastSideAxis = IN_MOVELEFT;
		if (pressed & IN_MOVERIGHT) lastSideAxis = IN_MOVERIGHT;

		if (!GET_VARIABLE(g_variables.m_mv_snap_tap, bool) || SurfOwnsTick())
			return;

		uint64_t keep = keys;
		if ((keys & IN_FORWARD) && (keys & IN_BACK))
			keep &= ~(lastForwardAxis == IN_BACK ? IN_FORWARD : IN_BACK);
		if ((keys & IN_MOVELEFT) && (keys & IN_MOVERIGHT))
			keep &= ~(lastSideAxis == IN_MOVERIGHT ? IN_MOVELEFT : IN_MOVERIGHT);

		if (keep == keys)
			return;

		KeepMoveKeys(pCommand, pre, keep);
		SnapTapCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] snap tap: cmd %u keys 0x%llx -> 0x%llx", pCommand->CommandNumber, static_cast<unsigned long long>(keys), static_cast<unsigned long long>(keep));
	}

	// in the air: a side key against the way the mouse turns goes out, A + D with a still mouse both
	void NullStrafes(CUserCmd* pCommand, const PreState& pre)
	{
		const float turn = MouseTurn(pCommand->CommandNumber, pre.ViewAngles.y);
		if (!GET_VARIABLE(g_variables.m_mv_null_strafes, bool) || pre.OnGround || SurfOwnsTick() || MoveTypeNow() != MOVETYPE_WALK)
			return;

		// what snap tap left
		const uint64_t keys = pCommand->ButtonState.Value & pre.Buttons & MOVE_KEYS;
		uint64_t keep = keys;
		if (turn > 0.01f)
			keep &= ~IN_MOVERIGHT;
		else if (turn < -0.01f)
			keep &= ~IN_MOVELEFT;
		else if ((keys & IN_MOVELEFT) && (keys & IN_MOVERIGHT))
			keep &= ~(IN_MOVELEFT | IN_MOVERIGHT);

		if (keep == keys)
			return;

		KeepMoveKeys(pCommand, pre, keep);
		NullStrafeCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] null strafes: cmd %u mouse %.2f deg, keys 0x%llx -> 0x%llx", pCommand->CommandNumber, turn, static_cast<unsigned long long>(keys),
				static_cast<unsigned long long>(keep));
	}

	// interium Legit Auto Strafer: one key at a time, the push square to the flight on the side it turns to.
	// check mouse: only while the mouse turns, to its side; off: toward the nearest view side (forward / sideways / back).
	// check buttons: only while the key of the flight's direction is held, a key against the flight pauses it.
	void LegitStrafe(CUserCmd* pCommand, const PreState& pre)
	{
		const float turn = MouseTurn(pCommand->CommandNumber, pre.ViewAngles.y);
		if (!GET_VARIABLE(g_variables.m_mv_legit_strafe, bool) || !VelocityKey(g_variables.m_mv_legit_strafe_key) || pre.OnGround || SurfOwnsTick())
			return;

		// the rage strafer has the air
		if (GET_VARIABLE(g_variables.m_mv_air_strafe, bool) && VelocityKey(g_variables.m_mv_air_strafe_key))
			return;

		if (MoveTypeNow() != MOVETYPE_WALK || Speed2D(pre.Velocity) < 30.f)
			return;

		const float viewYaw = pre.ViewAngles.y;
		const float flightYaw = std::atan2f(pre.Velocity.y, pre.Velocity.x) * RAD_TO_DEG;
		const uint64_t keys = pre.Buttons & MOVE_KEYS;

		if (GET_VARIABLE(g_variables.m_mv_legit_strafe_check_buttons, bool))
		{
			const uint64_t along = KeyToward(flightYaw, viewYaw);
			if (!(keys & along) || (keys & Opposite(along)))
				return;
		}

		float side = 0.f;
		if (std::fabsf(turn) > 0.01f)
			side = turn > 0.f ? 1.f : -1.f;
		else if (!GET_VARIABLE(g_variables.m_mv_legit_strafe_check_mouse, bool))
		{
			const float nearest = viewYaw + std::round(NormalizeYaw(flightYaw - viewYaw) / 90.f) * 90.f;
			const float off = NormalizeYaw(nearest - flightYaw);
			if (std::fabsf(off) < 1.f)
				return;
			side = off > 0.f ? 1.f : -1.f;
		}

		if (side == 0.f)
			return;

		const uint64_t key = KeyToward(flightYaw + 90.f * side, viewYaw);
		KeepMoveKeys(pCommand, pre, key);
		HoldRecorded(pCommand, key, !(pre.HeldBefore & key));
		LegitStrafeCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] legit strafer: cmd %u mouse %.2f deg, flight %.0f view %.0f -> key 0x%llx", pCommand->CommandNumber, turn, flightYaw, viewYaw,
				static_cast<unsigned long long>(key));
	}
}
