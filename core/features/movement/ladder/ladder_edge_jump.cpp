#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../shared/trick_plan.h"
#include "../../../config/variables.h"
#include "climb.h"

namespace
{
	using namespace MovementInternal;

	// the slow climb has to land this soon, and the jump waits this long for it
	constexpr int LAND_TICKS = 24;
	// good enough: no other speed is tried
	constexpr int SOON_TICKS = 8;
	// a slow exit that fell back on the ladder: climb as you do for this long
	constexpr uint32_t RETRY_CMDS = 64;
	// a floor lower than this under your feet is no top. Ladders stick up over their platform: 4 missed every one that does
	constexpr float TOP_DROP = 32.f;

	// one cmd's climb: neither = your keys as they are
	struct Climb
	{
		bool Walk = false;
		float Turn = 0.f; // pitch, in the steps only: the view you send stays
		float Speed = 0.f;
	};

	void PitchStep(CUserCmd* pCommand, float when, float turn, bool record)
	{
		CSubtickMoveStep* pStep = AddStep(pCommand, 0, false, when, 0.f, 0.f, false, true, record);
		if (!pStep)
			return;

		pStep->SetBits(MOVESTEP_BITS_ANALOG_PITCH_DELTA);
		pStep->AnalogPitchDelta = turn;
		if (record && Record.StepCount)
			Record.Steps[Record.StepCount - 1].Pitch = turn;
	}

	void WriteClimb(CUserCmd* pCommand, const PreState& pre, const Climb& climb, bool record)
	{
		if (climb.Walk)
		{
			const bool fresh = !(pre.HeldBefore & IN_SPRINT);
			if (fresh)
				AddStep(pCommand, IN_SPRINT, true, 0.f, 0.f, 0.f, true, false, record);
			if (record)
				HoldRecorded(pCommand, IN_SPRINT, fresh);
			else
				WriteHeld(pCommand, IN_SPRINT, true, fresh);
		}
		else if (climb.Turn != 0.f)
		{
			// a piece moves with the angles of the step it ends at: without the step at 1 the last one is back on your view
			PitchStep(pCommand, 0.f, climb.Turn, record);
			PitchStep(pCommand, 1.f, 0.f, record);
		}
		SortSubtickSteps(pCommand);
	}

	bool ClimbAt(CUserCmd* pCommand, float speed, Climb& climb)
	{
		const CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase->ViewAngles)
			return false;

		const uint64_t held = pCommand->ButtonState.Value;
		const auto axis = [held](uint64_t plus, uint64_t minus) { return ((held & plus) ? 1.f : 0.f) - ((held & minus) ? 1.f : 0.f); };
		const Vector3D normal = LadderNormal();
		const float scale = ConVarFloat("sv_ladder_scale_speed", 1.f);
		const float rate = ((held & (IN_SPRINT | IN_DUCK)) ? LadderClimb::RATE_WALK : LadderClimb::RATE) * (scale > 0.f ? scale : 1.f);
		const float view = pBase->ViewAngles->Angle.x;
		float pitch = 0.f;
		if (!LadderClimb::PitchFor(axis(IN_FORWARD, IN_BACK), axis(IN_MOVELEFT, IN_MOVERIGHT), pBase->ViewAngles->Angle.y, normal.x, normal.y, rate, speed, view, pitch))
			return false;

		climb = Climb{ false, pitch - view, speed };
		return true;
	}

	// the first moment a press in this cmd is a real jump: a climb alone passes TrialJumpAt, the ladder's push has no vz. -1 = none
	float JumpMoment(CUserCmd* pCommand, float noJumpVz, float& vz)
	{
		for (int k = 0; k < 16; k++)
		{
			TrialPlayer jumped;
			const float when = static_cast<float>(k) / 16.f;
			if (TrialJumpAt(pCommand, when, jumped) && jumped.MoveType == MovementInternal::MOVETYPE_WALK && jumped.Velocity.z > 200.f && jumped.Velocity.z > noJumpVz + 50.f)
			{
				vz = jumped.Velocity.z;
				return when;
			}
		}
		return -1.f;
	}

	// The exit keeps the last ladder tick's climb speed (200 - 290): above 140 the game finds no ground, so no jump ran before you came back
	// down 24 - 46 cmds later. The last cmds climb slower: up close under the top, then over it at the speed that lands soonest.
	// true = this cmd is written; over = it goes over the top and lands
	bool SlowClimb(CUserCmd* pCommand, const PreState& pre, bool leaves, bool& over)
	{
		const uint32_t command = pCommand->CommandNumber;
		const bool fast = GET_VARIABLE(g_variables.m_mv_fast_ladder, bool) && BindActive(g_variables.m_mv_fast_ladder_key);

		TrickCore::CommandSave save;
		if (!save.Save(pCommand, pre.BaseYaw))
			return false;

		TrialPlayer start, after;
		if (!leaves)
		{
			// fast ladder writes 400 up after this (RunPost), whatever your keys climb: 2 ticks of 210 reach as far
			Climb look;
			if (fast && ClimbAt(pCommand, 210.f, look))
				WriteClimb(pCommand, pre, look, false);
			const bool ends = TrialTick(pCommand, start, after, fast ? 3 : 2) && after.MoveType != MOVETYPE_LADDER;
			save.Restore(pCommand);
			if (!ends)
				return false;
		}

		Climb best;
		int ticks = 0;
		bool found = false;
		if (!leaves)
		{
			// on the ladder after 2 ticks = the first one ends under the top
			const auto stays = [&](const Climb& climb) -> bool
				{
					WriteClimb(pCommand, pre, climb, false);
					const bool on = TrialTick(pCommand, start, after, 2) && after.MoveType == MOVETYPE_LADDER;
					save.Restore(pCommand);
					return on;
				};

			for (const float speed : { 180.f, 130.f, 90.f })
			{
				found = ClimbAt(pCommand, speed, best) && stays(best);
				if (found)
					break;
			}
		}

		if (!found)
		{
			const bool duck = (pre.Buttons & IN_DUCK) != 0;
			ticks = LAND_TICKS + 1;
			const auto lands = [&](const Climb& climb)
				{
					bool landed = false;
					float z = 0.f;
					WriteClimb(pCommand, pre, climb, false);
					const int ran = ticks > SOON_TICKS ? TrialFall(pCommand, duck, duck, ticks - 1, landed, z) : 0;
					save.Restore(pCommand);
					if (!landed || z < pre.Origin.z - TOP_DROP)
						return;
					best = climb;
					ticks = ran;
					found = true;
				};

			// 45 stays inside the ground check's 2 units over the lip all the way, the faster ones clear a lip above the ladder
			Climb climb;
			for (const float speed : { 45.f, 60.f, 90.f, 120.f })
			{
				if (ClimbAt(pCommand, speed, climb))
					lands(climb);
			}
			lands(Climb{ true, 0.f, 0.f });
		}

		static ULONGLONG lastLog = 0;
		if (!found)
		{
			if (LogEvery(lastLog, 500))
				MESSAGE_INFO("[ladder] edge jump: cmd %u the ladder ends, no slow climb lands in %d ticks: left alone", command, LAND_TICKS);
			return false;
		}

		over = ticks > 0;
		WriteClimb(pCommand, pre, best, true);
		LadderTopCommand = command;
		if (ticks || LogEvery(lastLog, 500))
			MESSAGE_INFO("[ladder] edge jump: cmd %u top in reach, climb %s (speed %.0f, pitch turn %.1f), %s %d", command, best.Walk ? "with the walk key" : "slowed",
				best.Speed, best.Turn, ticks ? "lands in" : "still under it", ticks);
		return true;
	}
}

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

	// climbing = jump on the lip (above). Off the ladder's end going down = murky MOVEMENT::LadderJump 1:1: cmd predicted off the ladder =
	// exit cmd; exit + next = jump held, keys out; 2..14 = duck held, keys out
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled)
	{
		static uint32_t topCommand = 0;   // climbing over the top slowly: the jump is owed (the key may be let go)
		static bool airborne = false;     // off the ladder since
		static uint32_t retryCommand = 0;
		static uint32_t savedCommand = 0;
		static bool found = false;

		const uint32_t command = pCommand->CommandNumber;
		const bool onLadder = MoveTypeNow() == MOVETYPE_LADDER;
		// yours, held or inside the cmd (wheel)
		float pressedAt = 0.f;
		const bool jumps = ((pre.Buttons | pCommand->ButtonState.ValueScroll) & IN_JUMP) != 0 || GameJumpPress(pCommand, pressedAt);

		const auto tap = [&](float when, float vz)
			{
				TakeOver(pCommand, IN_JUMP, false);
				AddButtonStep(pCommand, IN_JUMP, true, when);
				AddButtonStep(pCommand, IN_JUMP, false, when);
				DropRecorded(pCommand, IN_JUMP, true);
				NoteJumpPress(command, when);
				EdgeJumpCommand = LadderTopCommand = command;
				MESSAGE_INFO("[ladder] edge jump: cmd %u jump on the top at %.4f (vz %.1f), %u cmds after the ladder", command, when, vz, topCommand ? command - topCommand : 0);
				topCommand = 0;
			};

		if (topCommand)
		{
			const uint32_t since = command - topCommand;
			airborne = airborne || !onLadder;
			const bool back = onLadder && airborne;
			if (back || since > LAND_TICKS || jumps)
			{
				MESSAGE_INFO("[ladder] edge jump: cmd %u top jump dropped %u cmds after the ladder: %s", command, since, back ? "back on the ladder" : since > LAND_TICKS ? "no ground" : "you pressed jump");
				topCommand = 0;
				if (back)
					retryCommand = command;
			}
			else if (!onLadder)
			{
				float when = 0.f, vz = 0.f;
				if (!pre.OnGround)
				{
					TrialPlayer start, after;
					if (!TrialTick(pCommand, start, after) || !(after.Flags & FL_ONGROUND) || (when = JumpMoment(pCommand, after.Velocity.z, vz)) < 0.f)
					{
						LadderTopCommand = command;
						return false;
					}
				}
				tap(when, vz);
				return true;
			}
		}

		if (!enabled)
		{
			found = false;
			return false;
		}

		if (!found && onLadder)
		{
			TrialPlayer start, after;
			const bool tried = TrialTick(pCommand, start, after);
			static ULONGLONG lastQuiet = 0;
			if ((!tried || jumps) && LogEvery(lastQuiet, 1000))
				MESSAGE_INFO("[ladder] edge jump: cmd %u on the ladder, kept out: %s", command, tried ? "jump is held / pressed" : "the trial could not run");
			const bool leaves = tried && after.MoveType != MOVETYPE_LADDER;
			// a top that lands inside this tick ends at vz 0
			if (tried && (start.Velocity.z > 0.f || after.Velocity.z > 0.f))
			{
				topCommand = 0;
				if (jumps)
					return false;

				bool off = leaves, wrote = false, over = false;
				float vz = 0.f;
				const bool slow = after.Velocity.z <= LadderClimb::GROUND_VZ;
				float when = off && slow ? JumpMoment(pCommand, after.Velocity.z, vz) : -1.f;
				if (when < 0.f && off && slow)
				{
					// out at a side or an open end: no jump owed
					const bool duck = (pre.Buttons & IN_DUCK) != 0;
					float z = 0.f;
					TrialFall(pCommand, duck, duck, LAND_TICKS, over, z);
					over = over && z > pre.Origin.z - TOP_DROP;
				}
				else if (when < 0.f && (!retryCommand || command - retryCommand > RETRY_CMDS) && SlowClimb(pCommand, pre, off, over))
				{
					wrote = true;
					off = TrialTick(pCommand, start, after) && after.MoveType != MOVETYPE_LADDER;
					when = off ? JumpMoment(pCommand, after.Velocity.z, vz) : -1.f;
				}

				if (when >= 0.f)
				{
					tap(when, vz);
					return true;
				}
				if (over)
				{
					topCommand = LadderTopCommand = command;
					airborne = false;
				}
				return wrote;
			}

			if (leaves)
			{
				savedCommand = command;
				found = true;
				MESSAGE_INFO("[ladder] edge jump: cmd %u leaves the ladder (move type after %u, vz after %.1f) -> jump 2 cmds, duck 13, keys out", command,
					static_cast<unsigned>(after.MoveType), after.Velocity.z);
			}
		}

		const uint32_t since = command - savedCommand;
		// deviation: murky clears found only on key release; botox bind style 0 (always) would never release = once per session.
		// cmd numbers restart per level: an old mark is ahead, the wrap makes it far
		if (!savedCommand || since >= 15)
		{
			found = false;
			savedCommand = 0;
			return false;
		}

		const uint64_t button = since <= 1 ? IN_JUMP : IN_DUCK;
		KeepMoveKeys(pCommand, pre, 0);
		TakeOver(pCommand, button, false);
		const bool fresh = !(pre.HeldBefore & button);
		if (fresh)
			AddButtonStep(pCommand, button, true, 0.f);
		HoldRecorded(pCommand, button, fresh);
		if (button == IN_JUMP)
		{
			if (fresh)
				NoteJumpPress(command, 0.f);
			LadderJumpCommand = command;
		}
		return true;
	}
}
