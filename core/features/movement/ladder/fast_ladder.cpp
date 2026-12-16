#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace
{
	constexpr uint8_t MOVETYPE_LADDER_V = 9;
}

namespace MovementInternal
{
	void FastLadder(CUserCmd* pCommand)
	{
		if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd || !GET_VARIABLE(g_variables.m_mv_fast_ladder, bool) || !BindActive(g_variables.m_mv_fast_ladder_key))
			return;
		// no ladder regrab took the keys out of this jump off the ladder
		if (NoRegrabCommand == pCommand->CommandNumber || LadderTopCommand == pCommand->CommandNumber)
			return;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		if (!pPawn || !pPawn->IsEntityAlive())
			return;

		static const uint32_t moveTypeOffset = SchemaManager::GetOffset("C_BaseEntity", "m_nActualMoveType");
		if (!moveTypeOffset)
		{
			static bool reported = false;
			if (!reported)
			{
				reported = true;
				MESSAGE_ERROR("[ladder] fast ladder off: schema C_BaseEntity::m_nActualMoveType missing");
			}
			return;
		}

		const uint8_t moveType = *reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(pPawn) + moveTypeOffset);
		if (moveType != MOVETYPE_LADDER_V)
			return;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const float forwardMove = pBase->ForwardMove;
		const float sideMove = pBase->SideMove;

		if (forwardMove == 0.f && sideMove == 0.f)
			return;

		Vector3D viewAngles = pBase->ViewAngles ? pBase->ViewAngles->Angle : Vector3D(0.f, 0.f, 0.f);
		if (Interfaces::pCSGOInput)
		{
			if (Vector3D* pViewAngles = Interfaces::pCSGOInput->GetViewAngles())
				viewAngles = *pViewAngles;
		}

		// decided on the cmd's first pass: a later pass may read our own -1 back
		static uint32_t latchCommand = 0;
		static bool goingUp = false;
		if (latchCommand != pCommand->CommandNumber)
		{
			latchCommand = pCommand->CommandNumber;
			goingUp = std::fabsf(forwardMove) > 0.01f ? forwardMove > 0.f : viewAngles.x < 0.f;
		}

		const Vector3D modified(89.f, NormalizeYaw(viewAngles.y + (goingUp ? -90.f : 90.f)), 0.f);

		FeatureMove(pCommand, -1.f, goingUp ? 1.f : -1.f, false);

		const uint64_t keys = IN_BACK | (goingUp ? IN_MOVELEFT : IN_MOVERIGHT);
		WriteHeld(pCommand, MOVE_KEYS & ~keys, false, false);
		WriteHeld(pCommand, keys, true, false);

		if (pBase->ViewAngles)
		{
			pBase->SetBits(BASE_BITS_VIEWANGLES);
			pBase->ViewAngles->Angle = modified;
		}

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[ladder] fast ladder: cmd %u %s, view yaw %.1f -> cmd angles %.1f/%.1f", pCommand->CommandNumber, goingUp ? "up" : "down", viewAngles.y, modified.x, modified.y);
	}
}
