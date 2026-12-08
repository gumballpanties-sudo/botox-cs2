#include "ground_common.h"

namespace
{
	using MovementInternal::GroundCommon::Hull;
}

namespace MovementInternal
{
	// the game's movement says this tick walks off (ground before, air after), then halves the tick (64 moments) for the last
	// one a jump still runs at, the jump tapped there: the most distance from the very edge.
	// Stairs the game steps down keep you on the ground and are no edge. Without the game's movement: hull traces.
	void EdgeJump(CUserCmd* pCommand, const PreState& pre)
	{
		const bool edgeKey = GET_VARIABLE(g_variables.m_mv_edge_jump, bool) && BindActive(g_variables.m_mv_edge_jump_key);
		const bool longKey = GET_VARIABLE(g_variables.m_mv_long_jump, bool) && GET_VARIABLE(g_variables.m_mv_long_jump_edge_jump, bool) && BindActive(g_variables.m_mv_long_jump_key);
		const bool miniKey = GET_VARIABLE(g_variables.m_mv_mini_jump, bool) && GET_VARIABLE(g_variables.m_mv_mini_jump_edge_jump, bool) && BindActive(g_variables.m_mv_mini_jump_key);
		// before the key gate: a top jump armed at the ladder exit lands 24-48 cmds later, often after the key is let go
		const bool ladders = (edgeKey && GET_VARIABLE(g_variables.m_mv_edge_jump_ladder, bool)) || (longKey && GET_VARIABLE(g_variables.m_mv_long_jump_edge_jump_ladder, bool));
		if (LadderEdgeJump(pCommand, pre, ladders))
			return;
		if (!edgeKey && !longKey && !miniKey)
			return;

		const uint32_t command = pCommand->CommandNumber;

		if (!pre.OnGround || (pre.Buttons & IN_JUMP) || MoveTypeNow() != MOVETYPE_WALK)
			return;

		if (Speed2D(pre.Velocity) < 1.f)
			return;

		float when = 0.f;
		const char* how = "game";
		bool onto = false;
		TrialPlayer start, after;
		if (TrialTick(pCommand, start, after))
		{
			// off the top of a ladder (user 12-05): walking off the edge onto the ladder below is ground -> ladder, a "not on
			// ground after" check jumps there too; a ladder walked into from its floor climbs (vz > 0) or keeps the ground; off its top you hang on it going down
			onto = ladders && after.MoveType == MOVETYPE_LADDER && after.Velocity.z <= 1.f && !(after.Flags & FL_ONGROUND);
			if (ladders && after.MoveType == MOVETYPE_LADDER && !onto)
			{
				static ULONGLONG lastLadder = 0;
				if (LogEvery(lastLadder, 1000))
					MESSAGE_INFO("[jump] edge jump: cmd %u walks onto a ladder, not off its top (vz after %.1f, ground after %d): no jump", pCommand->CommandNumber,
						after.Velocity.z, (after.Flags & FL_ONGROUND) ? 1 : 0);
			}
			if (!(start.Flags & FL_ONGROUND) || (after.Flags & FL_ONGROUND) || (after.MoveType != MOVETYPE_WALK && !onto))
				return;

			TrialPlayer probe;
			if (!TrialJumpAt(pCommand, 0.f, probe))
			{
				static ULONGLONG lastNo = 0;
				if (LogEvery(lastNo, 1000))
					MESSAGE_INFO("[jump] edge jump: cmd %u walks off, but a jump at 0 does not run (vz after %.1f)", command, probe.Velocity.z);
				return;
			}

			int lo = 0, hi = 64;
			while (hi - lo > 1)
			{
				const int mid = (lo + hi) / 2;
				if (TrialJumpAt(pCommand, static_cast<float>(mid) / 64.f, probe))
					lo = mid;
				else
					hi = mid;
			}

			when = static_cast<float>(lo) / 64.f;
		}
		else
		{
			how = "trace";
			const float standable = ConVarFloat("sv_standable_normal", 0.7f);
			const float step = ConVarFloat("sv_stepsize", 18.f);
			const auto grounded = [&](float t) -> bool
			{
				Vector3D at = pre.Origin + pre.Velocity * (TICK_INTERVAL * t);
				at.z = pre.Origin.z;
				CGameTrace trace;
				return Hull("edge jump", Vector3D(at.x, at.y, at.z + 2.f), Vector3D(at.x, at.y, at.z - step - 2.f), pre.Mins, pre.Maxs, trace) &&
					trace.Fraction < 1.f && trace.Normal.z >= standable;
			};

			if (!grounded(0.f))
				return;

			int k = 1;
			while (k <= 16 && grounded(static_cast<float>(k) / 16.f))
				k++;
			if (k > 16)
				return;

			float lo = static_cast<float>(k - 1) / 16.f, hi = static_cast<float>(k) / 16.f;
			for (int i = 0; i < 4; i++)
			{
				const float mid = (lo + hi) * 0.5f;
				(grounded(mid) ? lo : hi) = mid;
			}

			when = std::floor(lo * 64.f) / 64.f;
		}

		TakeOver(pCommand, IN_JUMP, false);
		AddButtonStep(pCommand, IN_JUMP, true, when);
		AddButtonStep(pCommand, IN_JUMP, false, when);
		DropRecorded(pCommand, IN_JUMP, true);
		NoteJumpPress(command, when);
		EdgeJumpCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 300))
			MESSAGE_INFO("[jump] edge jump: cmd %u leaves the ground this tick (%s), jump tapped at %.4f (speed %.1f)%s%s%s", command, how, when, Speed2D(pre.Velocity),
				longKey ? ", long jump key" : "", miniKey ? ", mini jump key" : "", onto ? ", onto the ladder below (top of it)" : "");
	}
}
