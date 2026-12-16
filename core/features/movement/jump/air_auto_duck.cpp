#include "jump_common.h"

namespace MovementInternal
{
	using namespace Jump;

	uint32_t AirDuckCommand = 0;
	uint32_t AutoDuckCommand = 0;

	// crouch held while airborne
	void AirDuck(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_air_duck, bool) || !BindActive(g_variables.m_mv_air_duck_key) || pre.OnGround)
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (LadderTopCommand == command)
			return;

		if (OtherOwnsTick())
		{
			if (AirDuckCommand + 1 == command && RideKeepsDuck(command))
			{
				HoldRecorded(pCommand, IN_DUCK, false);
				AirDuckCommand = command;
			}
			return;
		}

		if ((pre.Buttons & IN_DUCK) || CrouchBugCommand == command || MoveTypeNow() == MOVETYPE_LADDER)
			return;

		TakeOver(pCommand, IN_DUCK, false);
		const bool fresh = !(pre.HeldBefore & IN_DUCK);
		if (fresh)
			AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		HoldRecorded(pCommand, IN_DUCK, fresh);
		AirDuckCommand = command;

		static ULONGLONG lastLog = 0;
		if (fresh && LogEvery(lastLog, 1000))
			MESSAGE_INFO("[jump] air duck: cmd %u ducks in the air (vz %.1f)", command, pre.Velocity.z);
	}

	// on the game's movement: the ducked fall lands within `ticks` and the standing one misses or lands over 1u lower -> duck.
	// Land results latch till the ground so the duck holds through the catch.
	void AutoDuck(CUserCmd* pCommand, const PreState& pre)
	{
		struct Latch
		{
			bool DuckLanded = false, StandLanded = false, Ducking = false;
			float DuckZ = 0.f, StandZ = 0.f;
		};
		static Latch d;
		if (pre.OnGround || !GET_VARIABLE(g_variables.m_mv_auto_duck, bool) || !BindActive(g_variables.m_mv_auto_duck_key))
		{
			d = {};
			return;
		}

		const uint32_t command = pCommand->CommandNumber;
		if (LadderTopCommand == command)
			return;

		if (OtherOwnsTick())
		{
			if (d.Ducking && AutoDuckCommand + 1 == command && RideKeepsDuck(command))
			{
				HoldRecorded(pCommand, IN_DUCK, false);
				AutoDuckCommand = command;
			}
			else
				d = {};
			return;
		}

		if ((pre.Buttons & IN_DUCK) || CrouchBugCommand == command || AirDuckCommand == command || MoveTypeNow() != MOVETYPE_WALK)
			return;

		const int ticks = std::clamp(GET_VARIABLE(g_variables.m_mv_auto_duck_ticks, int), 1, 32);
		const bool held = (pre.HeldBefore & IN_DUCK) != 0;
		bool landed = false;
		float z = 0.f;
		if (!TrialFall(pCommand, true, held, ticks, landed, z))
		{
			static ULONGLONG lastNo = 0;
			if (LogEvery(lastNo, 2000))
				MESSAGE_INFO("[jump] auto duck: cmd %u no trial (prediction not ready)", command);
			return;
		}
		if (landed)
		{
			d.DuckLanded = true;
			d.DuckZ = z;
		}
		if (d.DuckLanded && TrialFall(pCommand, false, held, ticks, landed, z) && landed)
		{
			d.StandLanded = true;
			d.StandZ = z;
		}

		// strict >: the same floor lands differ by trace epsilon, 1u keeps flat landings standing
		const bool duck = d.DuckLanded && (!d.StandLanded || d.DuckZ > d.StandZ + 1.f);
		if (duck != d.Ducking)
		{
			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 300))
				MESSAGE_INFO("[jump] auto duck: cmd %u duck=%d (ducked lands %d z %.1f, standing lands %d z %.1f, %d ticks, vz %.1f)", command, duck ? 1 : 0,
					d.DuckLanded ? 1 : 0, d.DuckZ, d.StandLanded ? 1 : 0, d.StandZ, ticks, pre.Velocity.z);
		}
		d.Ducking = duck;
		if (!duck)
			return;

		TakeOver(pCommand, IN_DUCK, false);
		const bool fresh = !(pre.HeldBefore & IN_DUCK);
		if (fresh)
			AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		HoldRecorded(pCommand, IN_DUCK, fresh);
		AutoDuckCommand = command;
	}
}
