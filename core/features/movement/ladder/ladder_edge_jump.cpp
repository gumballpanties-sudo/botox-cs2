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

	// murky MOVEMENT::LadderJump 1:1: cmd predicted off the ladder = exit cmd; exit + next = jump held, keys out; 2..14 = duck held, keys out
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled)
	{
		static uint32_t savedCommand = 0;
		static bool found = false;
		if (!enabled)
		{
			found = false;
			return false;
		}

		const uint32_t command = pCommand->CommandNumber;
		if (!found && MoveTypeNow() == MOVETYPE_LADDER)
		{
			TrialPlayer start, after;
			if (TrialTick(pCommand, start, after) && after.MoveType != MOVETYPE_LADDER)
			{
				savedCommand = command;
				found = true;
				MESSAGE_INFO("[ladder] edge jump: cmd %u leaves the ladder (move type after %u, vz after %.1f) -> jump 2 cmds, duck 13, keys out", command,
					static_cast<unsigned>(after.MoveType), after.Velocity.z);
			}
		}

		if (!savedCommand || command < savedCommand)
			return false;
		const uint32_t since = command - savedCommand;
		// deviation: murky clears found only on key release; botox bind style 0 (always) would never release = once per session
		if (since >= 15)
		{
			found = false;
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
