// ladder pieces: edge jump "on ladders" (botox csgo lj edge jump, murky 0x18025ceb0) and interium's No Ladder Regrab
#include "velocity_movement.h"
#include "solace_common.h"
#include "../../config/variables.h"

namespace MovementInternal
{
	uint8_t MoveTypeNow()
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		return SolacePort::Read<uint8_t>(pawn, SolacePort::Field("C_BaseEntity", "m_nActualMoveType"), MOVETYPE_WALK);
	}

	Vector3D LadderNormal()
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = SolacePort::Read<uintptr_t>(pawn, SolacePort::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		return services ? SolacePort::Read<Vector3D>(services, SolacePort::Field("CCSPlayer_MovementServices", "m_vecLadderNormal"), Vector3D(0.f, 0.f, 0.f)) : Vector3D(0.f, 0.f, 0.f);
	}

	// the game's movement says this cmd's tick ends off the ladder: jump on it (still on the ladder) with no move keys, and
	// keep the keys out of the tick after (they would pull you back on).
	// Over the top (user 12-05 "only works at the bottom"): a jump on a ladder tick is the ladder's own push (normal * 270, vz 0,
	// Mori RE 0x8D7D20) that throws you back off the lip, and with the keys out the climb stops on the ladder. There the keys stay
	// and the jump goes where it is a real one: this tick when the ladder ends inside it on ground, else at the landing on the top.
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled)
	{
		constexpr uint32_t TOP_WAIT = 24;
		static uint32_t jumpCommand = 0;
		static uint32_t topCommand = 0;
		if (!enabled)
		{
			jumpCommand = topCommand = 0;
			return false;
		}

		const uint32_t command = pCommand->CommandNumber;
		if (jumpCommand && command == jumpCommand + 1)
		{
			KeepMoveKeys(pCommand, pre, 0);
			return true;
		}

		const auto tap = [&](float when)
			{
				TakeOver(pCommand, IN_JUMP, false);
				AddButtonStep(pCommand, IN_JUMP, true, when);
				AddButtonStep(pCommand, IN_JUMP, false, when);
				DropRecorded(pCommand, IN_JUMP, true);
				NoteJumpPress(command, when);
				EdgeJumpCommand = command;
			};

		const bool onLadder = MoveTypeNow() == MOVETYPE_LADDER;

		// the one-tick trial caught 3 top exits in the 12-05 log and missed the rest (user "still doesn't work on tops"): the first
		// cmd off a ladder that was being climbed arms the top jump as well
		static uint32_t lastLadderCommand = 0;
		static float lastLadderVz = 0.f;
		static bool lastLadderJump = false;
		if (!onLadder && !topCommand && lastLadderCommand && command <= lastLadderCommand + 2 && lastLadderVz > 1.f && !lastLadderJump &&
			EdgeJumpCommand != lastLadderCommand && jumpCommand != lastLadderCommand)
		{
			topCommand = lastLadderCommand;
			MESSAGE_INFO("[ladder] edge jump: cmd %u off the ladder climbing (vz on it %.1f, now %.1f, %s), the trial missed it: top jump armed", command, lastLadderVz,
				pre.Velocity.z, pre.OnGround ? "on ground" : "in the air");
		}
		if (onLadder)
		{
			lastLadderCommand = command;
			lastLadderVz = pre.Velocity.z;
			lastLadderJump = (pre.Buttons & IN_JUMP) != 0;
		}
		else if (command > lastLadderCommand + 2)
			lastLadderCommand = 0;

		if (topCommand && !onLadder)
		{
			if (command > topCommand + TOP_WAIT || (pre.Buttons & IN_JUMP))
			{
				topCommand = 0;
				return false;
			}

			float when = 0.f;
			TrialPlayer probe;
			const bool ground = pre.OnGround && TrialJumpAt(pCommand, 0.f, probe);
			if (!ground && !(LandingJumpAt(pCommand, when) && TrialJumpAt(pCommand, when, probe)))
				return false;

			tap(ground ? 0.f : when);
			MESSAGE_INFO("[ladder] edge jump: cmd %u over the top, %u after the ladder: jump %s at %.4f (vz after %.1f)", command, command - topCommand,
				ground ? "on the ground" : "at the landing", ground ? 0.f : when, probe.Velocity.z);
			topCommand = 0;
			return true;
		}

		if (!onLadder || (pre.Buttons & IN_JUMP))
			return false;
		topCommand = 0;

		// the cmd as you made it leaves the ladder this tick: it is the last ladder tick
		TrialPlayer start, after;
		if (!TrialTick(pCommand, start, after) || start.MoveType != MOVETYPE_LADDER || after.MoveType == MOVETYPE_LADDER)
			return false;

		// ponytail: "over the top" = still climbing and not moving off the face; a rising exit off a ladder's side counts too
		// (it then gets the landing jump, not the ladder push)
		const Vector3D normal = LadderNormal();
		if (after.Velocity.z > 1.f && after.Velocity.x * normal.x + after.Velocity.y * normal.y < 1.f)
		{
			TrialPlayer jumped;
			if (TrialJumpAt(pCommand, 0.f, jumped))
			{
				tap(0.f);
				MESSAGE_INFO("[ladder] edge jump: cmd %u over the top, the ladder ends in this tick on ground: jump at 0, keys kept (vz after %.1f)", command, jumped.Velocity.z);
				return true;
			}

			topCommand = command;
			MESSAGE_INFO("[ladder] edge jump: cmd %u climbs over the top (vz after %.1f, normal %.2f %.2f): keys kept, jump at the landing on it", command,
				after.Velocity.z, normal.x, normal.y);
			return false;
		}

		// the cmd as it goes out (no move keys) with the jump at 0 has to take you off as well
		const uint64_t keys = pCommand->ButtonState.Value & MOVE_KEYS;
		KeepMoveKeys(pCommand, pre, 0);
		TrialPlayer jumped;
		const bool lifted = TrialJumpAt(pCommand, 0.f, jumped);
		if (!jumped.Ok || jumped.MoveType == MOVETYPE_LADDER)
		{
			KeepMoveKeys(pCommand, pre, keys);
			HoldRecorded(pCommand, keys, false);

			static ULONGLONG lastNo = 0;
			if (LogEvery(lastNo, 1000))
				MESSAGE_INFO("[ladder] edge jump: cmd %u leaves the ladder, but the jump at 0 without keys %s", command, jumped.Ok ? "keeps you on it" : "could not be tried");
			return false;
		}

		static ULONGLONG lastLift = 0;
		if (!lifted && LogEvery(lastLift, 1000))
			MESSAGE_INFO("[ladder] edge jump: cmd %u the jump takes you off with vz %.1f only", command, jumped.Velocity.z);

		TakeOver(pCommand, IN_JUMP, false);
		AddButtonStep(pCommand, IN_JUMP, true, 0.f);
		AddButtonStep(pCommand, IN_JUMP, false, 0.f);
		DropRecorded(pCommand, IN_JUMP, true);
		NoteJumpPress(command, 0.f);
		LadderJumpCommand = command;
		jumpCommand = command;

		static ULONGLONG lastJump = 0;
		if (LogEvery(lastJump, 500))
			MESSAGE_INFO("[ladder] edge jump: cmd %u is the last ladder tick (move type after %u, vz after %.1f) -> jump at 0, move keys out", command,
				static_cast<unsigned>(after.MoveType), after.Velocity.z);
		return true;
	}

	// interium No Ladder Regrab: the move keys are out of the jump off a ladder and the flight after it; "ignore held keys":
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

		// Your jump in this cmd: held, or pressed inside it. 12-05 log: not one "no regrab" line while ladder jumps happened, the
		// held state alone misses a wheel jump (pressed and let go in one cmd: only its sub-tick steps / scroll bits have it). The
		// game jumps off a ladder on a held jump as well (the ladder's push), so a held one counts too.
		float pressedAt = 0.f;
		const bool pressed = (pCommand->ButtonState.ValueScroll & IN_JUMP) != 0 || GameJumpPress(pCommand, pressedAt);
		const bool held = (pre.Buttons & IN_JUMP) != 0;

		if (MoveTypeNow() == MOVETYPE_LADDER)
		{
			const bool ours = LadderJumpCommand == command;
			if (!pressed && !held && !ours)
				return;

			if (keys && !ours)
			{
				KeepMoveKeys(pCommand, pre, 0);

				// held only: the cmd without keys has to take you off the ladder, else the climb keys stay (no stuck climb)
				TrialPlayer start, after;
				if (!pressed && TrialTick(pCommand, start, after) && after.MoveType == MOVETYPE_LADDER)
				{
					KeepMoveKeys(pCommand, pre, keys);
					HoldRecorded(pCommand, keys, false);
					return;
				}
			}

			jumpCommand = command;
			heldAtJump = keys;
			NoRegrabCommand = command;
			static ULONGLONG lastJumpLog = 0;
			if (LogEvery(lastJumpLog, 500))
				MESSAGE_INFO("[ladder] no regrab: cmd %u jumps off the ladder (%s), move keys 0x%llx out", command, ours ? "edge jump" : pressed ? "pressed" : "held",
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
