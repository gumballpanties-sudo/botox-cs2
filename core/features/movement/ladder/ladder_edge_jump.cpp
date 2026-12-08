#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace MovementInternal
{
	uint8_t MoveTypeNow()
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		return TrickCore::Read<uint8_t>(pawn, TrickCore::Field("C_BaseEntity", "m_nActualMoveType"), MOVETYPE_WALK);
	}

	Vector3D LadderNormal()
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		return services ? TrickCore::Read<Vector3D>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_vecLadderNormal"), Vector3D(0.f, 0.f, 0.f)) : Vector3D(0.f, 0.f, 0.f);
	}

	// the game's movement says this cmd's tick ends off the ladder: jump on it (still on the ladder) with no move keys, and
	// keep the keys out of the tick after (they would pull you back on).
	// Over the top (user 12-05 "only works at the bottom"): a jump on a ladder tick is the ladder's own push (normal * 270, vz 0)
	// that throws you back off the lip, and with the keys out the climb stops on the ladder. There the keys stay
	// and the jump goes where it is a real one: this tick when the ladder ends inside it on ground, else at the landing on the top.
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled)
	{
		// climb exit vz 150..290 comes back to feet height 24..46 ticks later (24 sent every top past 150 u/s to the side push)
		constexpr uint32_t TOP_WAIT = 64;
		static uint32_t jumpCommand = 0;
		static uint32_t topCommand = 0;
		const bool onLadder = MoveTypeNow() == MOVETYPE_LADDER;
		if (!enabled)
		{
			jumpCommand = 0;
			// 12-08 log: armed tops died silent, the key let go before the landing; the exit (key held) decided it
			if (!topCommand)
				return false;
		}

		const uint32_t command = pCommand->CommandNumber;
		if (topCommand && onLadder)
		{
			if (command > topCommand + 1)
				MESSAGE_INFO("[ladder] edge jump: top jump from cmd %u dropped at cmd %u: back on the ladder before a landing (fell short of the lip)", topCommand, command);
			topCommand = 0;
			if (!enabled)
				return false;
		}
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

		// 12-07 log: 3 of 6 armed tops stood on the lip with no jump: the ground tap waited on a trial that never agreed
		static uint32_t topSeen = 0, topGaps = 0, topAir = 0;
		if (topCommand && !onLadder)
		{
			if (topSeen && command > topSeen + 1)
				topGaps += command - topSeen - 1;
			topSeen = command;

			if (pre.Buttons & IN_JUMP)
			{
				MESSAGE_INFO("[ladder] edge jump: cmd %u over the top, %u after the ladder: you pressed jump yourself, top jump dropped", command, command - topCommand);
				topCommand = 0;
				return false;
			}
			if (command > topCommand + TOP_WAIT)
			{
				MESSAGE_INFO("[ladder] edge jump: top jump from cmd %u gave up at cmd %u: %u air cmds without a landing, %u cmds not seen (key let go or another trick had them)",
					topCommand, command, topAir, topGaps);
				topCommand = 0;
				return false;
			}

			// on the ground a jump at 0 always runs: no trial to agree first
			float when = 0.f;
			const bool ground = pre.OnGround;
			if (!ground)
			{
				TrialPlayer probe;
				if (!(LandingJumpAt(pCommand, when) && TrialJumpAt(pCommand, when, probe)))
				{
					topAir++;
					return false;
				}
			}

			tap(ground ? 0.f : when);
			MESSAGE_INFO("[ladder] edge jump: cmd %u over the top, %u after the ladder: jump %s at %.4f (%u air cmds, %u not seen)", command, command - topCommand,
				ground ? "on the ground" : "at the landing", when, topAir, topGaps);
			topCommand = 0;
			return true;
		}
		topSeen = topGaps = topAir = 0;

		if (!onLadder || (pre.Buttons & IN_JUMP))
			return false;

		// the cmd as you made it leaves the ladder this tick: it is the last ladder tick
		TrialPlayer start, after;
		if (!TrialTick(pCommand, start, after) || start.MoveType != MOVETYPE_LADDER || after.MoveType == MOVETYPE_LADDER)
			return false;

		// "over the top" = still climbing, not moving off the face, and your keys land you at feet height or above within TOP_WAIT ticks.
		// A side end or a ladder ending in the air lands lower or never: that one gets the ladder push below
		const Vector3D normal = LadderNormal();
		bool landed = false;
		float landZ = 0.f;
		const bool rising = after.Velocity.z > 1.f && after.Velocity.x * normal.x + after.Velocity.y * normal.y < 1.f;
		const bool duck = (pre.Buttons & IN_DUCK) != 0;
		const bool fell = rising && TrialFall(pCommand, duck, duck, TOP_WAIT, landed, landZ);
		if (rising && (!fell || (landed && landZ > pre.Origin.z - 8.f)))
		{
			// climb speed alone passes TrialJumpAt (vz > 50): the jump has to add to the no-jump tick
			TrialPlayer jumped;
			if (TrialJumpAt(pCommand, 0.f, jumped) && jumped.Velocity.z > after.Velocity.z + 50.f)
			{
				tap(0.f);
				MESSAGE_INFO("[ladder] edge jump: cmd %u over the top, the ladder ends in this tick on ground: jump at 0, keys kept (vz after %.1f)", command, jumped.Velocity.z);
				return true;
			}

			topCommand = command;
			MESSAGE_INFO("[ladder] edge jump: cmd %u climbs over the top (vz after %.1f, normal %.2f %.2f, lands z %.1f from %.1f%s): keys kept, jump at the landing on it", command,
				after.Velocity.z, normal.x, normal.y, landZ, pre.Origin.z, fell ? "" : ", no fall trial");
			return false;
		}
		if (rising)
			MESSAGE_INFO("[ladder] edge jump: cmd %u leaves a side / open end climbing (vz after %.1f, %s z %.1f from %.1f): ladder push now", command,
				after.Velocity.z, landed ? "lands at" : "no landing in 64 ticks,", landZ, pre.Origin.z);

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
}
