#include "jump_common.h"

namespace
{
	using namespace MovementInternal;

	// a jump tapped at `when`: pressed and let go at the same moment, the jump is not left held
	void TapJump(CUserCmd* pCommand, float when)
	{
		TakeOver(pCommand, IN_JUMP, false);
		ReleaseButton(pCommand, IN_JUMP);
		Record.StripJump = true;
		AddButtonStep(pCommand, IN_JUMP, true, when);
		AddButtonStep(pCommand, IN_JUMP, false, when);
		DropRecorded(pCommand, IN_JUMP, true);
	}
}

namespace MovementInternal
{
	using namespace Jump;

	uint32_t DelayHopCommand = 0;

	// on the ground the jump waits `ticks` ticks after the landing, then jumps (its key held)
	void DelayHop(CUserCmd* pCommand, const PreState& pre)
	{
		static uint32_t lastAir = 0;
		const uint32_t command = pCommand->CommandNumber;

		if (!pre.OnGround)
			lastAir = command;

		if (!GET_VARIABLE(g_variables.m_mv_delay_hop, bool) || !BindActive(g_variables.m_mv_delay_hop_key) || OtherOwnsTick())
			return;

		const uint8_t moveType = MoveTypeNow();
		if (moveType == MOVETYPE_LADDER || moveType == MOVETYPE_NOCLIP)
			return;

		DelayHopCommand = command;
		const int wait = std::clamp(GET_VARIABLE(g_variables.m_mv_delay_hop_ticks, int), 1, 8);

		if (!pre.OnGround)
		{
			lastAir = command;
			TakeOver(pCommand, IN_JUMP, false);
			ReleaseButton(pCommand, IN_JUMP);
			Record.StripJump = true;
			return;
		}

		if (command > lastAir + static_cast<uint32_t>(wait) || command < lastAir)
		{
			const float when = SpamFree(command);
			if (when >= 1.f)
				return;

			TapJump(pCommand, when);
			Hop.PressCommand = command;
			Hop.PressWhen = when;
			NoteJumpPress(command, when);
			lastAir = command;

			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 500))
				MESSAGE_INFO("[jump] delay hop: cmd %u jumps at %.4f after %d ground ticks", command, when, wait);
			return;
		}

		// still waiting: a held jump must not go early
		TakeOver(pCommand, IN_JUMP, false);
		ReleaseButton(pCommand, IN_JUMP);
		Record.StripJump = true;
	}
}
