#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace MovementInternal
{
	uint32_t GlideCommand = 0;

	static bool GlideOn()
	{
		return GET_VARIABLE(g_variables.m_mv_ladder_glide, bool) && BindActive(g_variables.m_mv_ladder_glide_key);
	}

	// Ladder Glide (airborne walk only): the catch needs a wish into the ladder (LadderMove), so the
	// cmd that would catch one goes without move keys: no catch, no air accel = speed and line kept
	// ponytail: trial sees your keys only, a strafer's own wish into the ladder is not tried (PlanStrafe skips glide cmds only)
	void LadderGlide(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GlideOn() || pre.OnGround || RideOwnsTick(pCommand->CommandNumber))
			return;

		const uint32_t command = pCommand->CommandNumber;
		TrialPlayer start, after;
		if (!TrialTick(pCommand, start, after) || start.MoveType != MOVETYPE_WALK || after.MoveType != MOVETYPE_LADDER)
			return;

		const uint64_t keys = pCommand->ButtonState.Value & MOVE_KEYS;
		KeepMoveKeys(pCommand, pre, 0);
		TrialPlayer kept;
		if (!TrialTick(pCommand, start, kept) || kept.MoveType == MOVETYPE_LADDER)
		{
			KeepMoveKeys(pCommand, pre, keys);
			HoldRecorded(pCommand, keys, false);

			static ULONGLONG lastNo = 0;
			if (LogEvery(lastNo, 1000))
				MESSAGE_INFO("[ladder] glide: cmd %u catches the ladder, without keys %s", command, kept.Ok ? "too: left alone" : "could not be tried");
			return;
		}

		GlideCommand = command;
		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[ladder] glide: cmd %u would catch the ladder (keys 0x%llx) -> keys out, speed %.1f -> %.1f", command,
				static_cast<unsigned long long>(keys), Speed2D(after.Velocity), Speed2D(kept.Velocity));
	}

	// stuck on the ladder the cmd after a glide (same or last cmd): jump at 0, move out
	bool LadderGlideOff(CUserCmd* pCommand, const PreState& pre)
	{
		const uint32_t command = pCommand->CommandNumber;
		if (!GlideOn() || pre.OnGround || !GlideCommand || (command != GlideCommand && command != GlideCommand + 1))
			return false;

		KeepMoveKeys(pCommand, pre, 0);
		TakeOver(pCommand, IN_JUMP, false);
		AddButtonStep(pCommand, IN_JUMP, true, 0.f);
		AddButtonStep(pCommand, IN_JUMP, false, 0.f);
		DropRecorded(pCommand, IN_JUMP, true);
		NoteJumpPress(command, 0.f);
		LadderJumpCommand = command;
		GlideCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[ladder] glide: cmd %u caught anyway -> jump off at 0, keys out", command);
		return true;
	}
}
