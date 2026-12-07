#include "strafe_common.h"

namespace
{
	using MovementInternal::StrafeCommon::SurfOwnsTick;
}

namespace MovementInternal
{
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

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] snap tap: cmd %u keys 0x%llx -> 0x%llx", pCommand->CommandNumber, static_cast<unsigned long long>(keys), static_cast<unsigned long long>(keep));
	}
}
