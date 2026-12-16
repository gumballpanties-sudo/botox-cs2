#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace MovementInternal
{
	// No Ladder Regrab: the move keys are out of the jump off a ladder, and in the flight after it out only on a cmd the game
	// trial says catches the ladder again; "ignore held keys": only the keys still held from the ladder, keys pressed in the air regrab
	void LadderRegrab(CUserCmd* pCommand, const PreState& pre)
	{
		constexpr uint32_t REGRAB_TICKS = 8;
		static uint32_t jumpCommand = 0;
		static uint64_t heldAtJump = 0;
		static uint32_t decidedCommand = 0; // later passes see the pawn mid-tick: they reuse pass 1's drop
		static uint64_t decidedDrop = 0;
		static float lastVz = 0.f;
		static bool haveVz = false;

		if (!GET_VARIABLE(g_variables.m_mv_no_ladder_regrab, bool))
		{
			jumpCommand = 0;
			heldAtJump = 0;
			decidedCommand = 0;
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
			if (jumpCommand && command > jumpCommand + 1)
			{
				static ULONGLONG lastMiss = 0;
				if (LogEvery(lastMiss, 500))
					MESSAGE_INFO("[ladder] no regrab: cmd %u on the ladder again %u after the jump (keys 0x%llx, held at the jump 0x%llx)", command,
						command - jumpCommand, static_cast<unsigned long long>(keys), static_cast<unsigned long long>(heldAtJump));
				jumpCommand = 0;
			}

			// the edge jump's jump at the top: a real one on the lip, your keys walk onto it
			if (EdgeJumpCommand == command)
				return;

			const bool ours = LadderJumpCommand == command;
			float pressedAt = 0.f;
			const bool wheel = !ours && ((pCommand->ButtonState.ValueScroll & IN_JUMP) != 0 || GameJumpPress(pCommand, pressedAt));
			if (!heldPress && !wheel && !ours)
				return;

			jumpCommand = command;
			heldAtJump = keys;
			decidedCommand = 0;
			haveVz = false;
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

		if (command == decidedCommand)
		{
			if (decidedDrop)
			{
				KeepMoveKeys(pCommand, pre, keys & ~decidedDrop);
				NoRegrabCommand = command;
			}
			return;
		}
		decidedCommand = command;
		decidedDrop = 0;

		// a bhop lands and jumps inside one tick: never on the ground at a cmd start, vz goes up instead (log 12-13: A held at
		// the jump stayed out 65 cmds, through the hops)
		const bool hopped = haveVz && pre.Velocity.z > lastVz + 1.f;
		lastVz = pre.Velocity.z;
		haveVz = true;
		if (pre.OnGround || hopped || command > jumpCommand + 128)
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

		// ponytail: trial has your keys only, the strafer's wish is not tried (PlanStrafe skips the cmds this drops)
		TrialPlayer start, after;
		const bool tried = TrialTick(pCommand, start, after);
		if (tried && after.MoveType != MOVETYPE_LADDER)
			return;

		KeepMoveKeys(pCommand, pre, keys & ~drop);
		decidedDrop = drop;
		NoRegrabCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[ladder] no regrab: cmd %u (%u after the jump) %s -> keys 0x%llx out", command, command - jumpCommand,
				tried ? "would catch the ladder" : "no trial", static_cast<unsigned long long>(drop));
	}
}
