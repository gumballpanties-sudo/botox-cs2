#include "jump_common.h"

namespace
{
	using namespace MovementInternal;

	bool Ducked(const PreState& pre)
	{
		return (pre.Buttons & IN_DUCK) || pre.DuckAmount > 0.5f;
	}

	// server 0x180ad9630: damage = sv_falldamage_scale * (fall speed - 580) / 4.2. drop = how much further the hull falls without the bug
	constexpr bool FallHurts(float vz, float gravity, float drop, float scale)
	{
		return scale > 0.f && vz < 0.f && vz * vz + 2.f * gravity * drop > 580.f * 580.f;
	}

	static_assert(!FallHurts(-302.f, 800.f, 0.f, 1.f) && !FallHurts(-580.f, 800.f, 0.f, 1.f) && FallHurts(-581.f, 800.f, 0.f, 1.f));
	static_assert(FallHurts(-570.f, 800.f, 9.f, 1.f) && !FallHurts(-560.f, 800.f, 9.f, 1.f));
	static_assert(!FallHurts(-900.f, 800.f, 0.f, 0.f) && !FallHurts(900.f, 800.f, 0.f, 1.f));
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

		const float gravity = pre.Gravity * pre.GravityScale;
		const float landVz = pre.Velocity.z - gravity * landing.Fraction * TICK_INTERVAL;
		if (GET_VARIABLE(g_variables.m_mv_crouch_bug_fall_damage, bool))
		{
			// staying ducked lands this much lower, so a bit faster
			const float drop = ducked ? std::fmaxf(STANDING_HEIGHT - pre.Maxs.z, 0.f) * 0.5f : 0.f;
			if (!FallHurts(landVz, gravity, drop, ConVarFloat("sv_falldamage_scale", 1.f)))
			{
				static ULONGLONG lastSkip = 0;
				if (LogEvery(lastSkip, 500))
					MESSAGE_INFO("[jump] crouch bug: cmd %u skipped, lands at vz %.1f = no fall damage", pCommand->CommandNumber, landVz);
				return;
			}
		}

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
			MESSAGE_INFO("[jump] crouch bug: cmd %u %s, lands at %.4f vz %.1f (normal z %.3f) -> %s unduck at %.4f", pCommand->CommandNumber,
				ducked ? "crouching" : "standing", landing.Fraction, landVz, landing.Normal.z, ducked ? "" : "duck 0,", when);
	}
}
