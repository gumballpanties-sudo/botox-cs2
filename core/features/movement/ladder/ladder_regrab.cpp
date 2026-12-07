#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace MovementInternal
{
	// No Ladder Regrab: the move keys are out of the jump off a ladder and the flight after it; "ignore held keys":
	// the keys still held from the ladder stay out until let go, keys pressed in the air work
	void LadderRegrab(CUserCmd* pCommand, const PreState& pre)
	{
		constexpr uint32_t REGRAB_TICKS = 8;
		static uint32_t jumpCommand = 0;
		static uint64_t heldAtJump = 0;

		if (!GET_VARIABLE(g_variables.m_mv_no_ladder_regrab, bool))
		{
			jumpCommand = 0;
			heldAtJump = 0;
			return;
		}

		const uint32_t command = pCommand->CommandNumber;
		const uint64_t keys = pre.Buttons & MOVE_KEYS;

		// Your jump press in this cmd: a held key's press, or one pressed and let go inside the cmd (wheel: only its sub-tick steps /
		// scroll bits have it). 12-05 log: not one "no regrab" line while ladder jumps happened, the held state alone missed those.
		static uint32_t lastCommand = 0;
		static bool jumpWasHeld = false;
		const bool held = (pre.Buttons & IN_JUMP) != 0;
		const bool heldPress = held && !(lastCommand + 1 == command && jumpWasHeld);
		if (command != lastCommand)
		{
			lastCommand = command;
			jumpWasHeld = held;
		}

		if (MoveTypeNow() == MOVETYPE_LADDER)
		{
			// the ladder edge jump over the top keeps the keys on purpose (its jump is a real one there, keys out = thrown back)
			if (EdgeJumpCommand == command)
				return;

			const bool ours = LadderJumpCommand == command;
			float pressedAt = 0.f;
			const bool wheel = !ours && ((pCommand->ButtonState.ValueScroll & IN_JUMP) != 0 || GameJumpPress(pCommand, pressedAt));
			if (!heldPress && !wheel && !ours)
				return;

			jumpCommand = command;
			heldAtJump = keys;
			if (keys && !ours)
				KeepMoveKeys(pCommand, pre, 0);
			NoRegrabCommand = command;
			static ULONGLONG lastJumpLog = 0;
			if (LogEvery(lastJumpLog, 500))
				MESSAGE_INFO("[ladder] no regrab: cmd %u jumps off the ladder (%s), move keys 0x%llx out", command, ours ? "edge jump" : heldPress ? "pressed" : "wheel / in-cmd press",
					static_cast<unsigned long long>(keys));
			return;
		}

		if (!jumpCommand)
			return;

		if (pre.OnGround || command > jumpCommand + 128)
		{
			jumpCommand = 0;
			heldAtJump = 0;
			return;
		}

		uint64_t drop = 0;
		if (GET_VARIABLE(g_variables.m_mv_no_ladder_regrab_ignore_held, bool))
		{
			heldAtJump &= keys;
			drop = heldAtJump;
		}
		else if (command <= jumpCommand + REGRAB_TICKS)
			drop = keys;

		if (!drop)
			return;

		KeepMoveKeys(pCommand, pre, keys & ~drop);
		NoRegrabCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[ladder] no regrab: cmd %u (%u after the jump) keys 0x%llx kept out", command, command - jumpCommand, static_cast<unsigned long long>(drop));
	}
}
