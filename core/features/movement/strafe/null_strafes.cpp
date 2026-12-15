#include "strafe_common.h"
#include "null_side.h"

namespace
{
	using MovementInternal::StrafeCommon::SurfOwnsTick;
}

namespace MovementInternal
{
	// in the air: a side key that turns flight against the mouse goes out (backward too), A + D with a still mouse both
	void NullStrafes(CUserCmd* pCommand, const PreState& pre)
	{
		const float turn = MouseTurn(pCommand->CommandNumber, pre.ViewAngles.y);
		if (!GET_VARIABLE(g_variables.m_mv_null_strafes, bool) || pre.OnGround || SurfOwnsTick() || MoveTypeNow() != MOVETYPE_WALK)
			return;

		// what snap tap left
		const uint64_t keys = pCommand->ButtonState.Value & pre.Buttons & MOVE_KEYS;
		uint64_t keep = keys;
		const float side = StrafeCommon::MouseSide(turn, pre.ViewAngles.y, pre.Velocity.x, pre.Velocity.y);
		if (side > 0.f)
			keep &= ~IN_MOVERIGHT;
		else if (side < 0.f)
			keep &= ~IN_MOVELEFT;
		else if ((keys & IN_MOVELEFT) && (keys & IN_MOVERIGHT))
			keep &= ~(IN_MOVELEFT | IN_MOVERIGHT);

		if (keep == keys)
			return;

		KeepMoveKeys(pCommand, pre, keep);

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] null strafes: cmd %u mouse %.2f deg, keys 0x%llx -> 0x%llx", pCommand->CommandNumber, turn, static_cast<unsigned long long>(keys),
				static_cast<unsigned long long>(keep));
	}
}
