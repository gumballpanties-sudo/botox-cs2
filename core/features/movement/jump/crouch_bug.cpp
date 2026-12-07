#include "jump_common.h"

namespace
{
	using namespace MovementInternal;

	bool Ducked(const PreState& pre)
	{
		return (pre.Buttons & IN_DUCK) || pre.DuckAmount > 0.5f;
	}
}

namespace MovementInternal
{
	using namespace Jump;

	uint32_t CrouchBugCommand = 0;

	// the jumpbug's duck without the jump, once per fall: unducked exactly at the landing
	void CrouchBug(CUserCmd* pCommand, const PreState& pre)
	{
		static bool doneThisFall = false;
		if (pre.OnGround)
		{
			doneThisFall = false;
			return;
		}

		if (!GET_VARIABLE(g_variables.m_mv_crouch_bug, bool) || !BindActive(g_variables.m_mv_crouch_bug_key))
			return;

		if (doneThisFall || pre.Velocity.z > 0.f || OtherOwnsTick() || JumpBugCommand == pCommand->CommandNumber)
			return;

		const bool ducked = Ducked(pre);
		if (ducked ? !GET_VARIABLE(g_variables.m_mv_crouch_bug_crouching, bool) : !GET_VARIABLE(g_variables.m_mv_crouch_bug_standing, bool))
			return;

		Landing landing;
		if (!PredictLanding(pre, ducked, landing))
			return;

		const float when = std::clamp(landing.Fraction, 0.001f, 0.99f);
		TakeOver(pCommand, IN_DUCK, false);
		if (!ducked)
			AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		AddButtonStep(pCommand, IN_DUCK, false, when);
		DropRecorded(pCommand, IN_DUCK, true);

		doneThisFall = true;
		CrouchBugCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[jump] crouch bug: cmd %u %s, lands at %.4f (normal z %.3f) -> %s unduck at %.4f", pCommand->CommandNumber,
				ducked ? "crouching" : "standing", landing.Fraction, landing.Normal.z, ducked ? "" : "duck 0,", when);
	}
}
