#include "leg_surf_internal.h"

using namespace TrickCore;
using namespace MovementInternal;

namespace
{
	// held through the cmd, changed only against what the last cmd held
	void SetKey(CUserCmd* cmd, uint64_t key, bool held)
	{
		const bool before = (Pre.HeldBefore & key) != 0;
		if (held)
			HoldRecorded(cmd, key, held != before);
		else
			DropRecorded(cmd, key, held != before);
		if (held == before)
			cmd->ButtonState.ValueChanged &= ~key;
		cmd->ButtonState.ValueScroll &= ~key;
	}

	void DuckStep(CUserCmd* cmd, bool pressed)
	{
		bool recorded = false;
		for (int i = 0; i < Record.StepCount && !recorded; ++i)
			recorded = Record.Steps[i].Button == IN_DUCK && Record.Steps[i].When == 0.f && Record.Steps[i].Pressed == pressed;
		AddStep(cmd, IN_DUCK, pressed, 0.f, 0.f, 0.f, true, false, !recorded);
	}
}

namespace LegSurf
{
	bool WritePlan(CUserCmd* cmd, const Plan& p, float viewYaw, float startForward, float startLeft)
	{
		CBaseUserCmdPB* pBase = cmd ? cmd->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase || !pBase->ViewAngles)
			return false;

		float ends[16], yaws[16];
		bool fwds[16];
		const int count = Pieces(p, ends, yaws, fwds);
		if (count < 1)
			return false;

		// a second write finds its own duck step: out with every jump / duck press first
		RemoveMovementSteps(cmd, IN_JUMP | IN_DUCK, false);
		SetKey(cmd, IN_JUMP, false);
		if (p.Duck != ((Pre.HeldBefore & IN_DUCK) != 0))
			DuckStep(cmd, p.Duck);
		SetKey(cmd, IN_DUCK, p.Duck);

		MovePlan move;
		move.Forward = fwds[0] ? 1.f : 0.f;
		move.Yaw = yaws[0];
		ApplyMove(cmd, startForward, startLeft, viewYaw, move, 0.f, SILENT);

		if (count > 1)
		{
			StrafePhases phases;
			phases.Count = count - 1;
			for (int k = 0; k < phases.Count; ++k)
			{
				phases.When[k] = ends[k];
				phases.Yaw[k] = yaws[k + 1];
			}

			// no move key at 0: ApplyMove left the view as it was
			if (!ApplyPhases(cmd, fwds[0] ? yaws[0] : viewYaw, phases))
				return false;

			for (int k = 0; k < phases.Count; ++k)
			{
				const float change = (fwds[k + 1] ? 1.f : 0.f) - (fwds[k] ? 1.f : 0.f);
				if (change == 0.f)
					continue;

				CSubtickMoveStep* pCut = nullptr;
				auto* pRep = pBase->SubtickMoves.pRep;
				for (int i = 1; pRep && i < StepCount(cmd) && i < pRep->nAllocatedSize && !pCut; ++i)
				{
					CSubtickMoveStep* pStep = pRep->tElements[i];
					if (pStep && pStep->Buttons == 0 && pStep->When == ends[k])
						pCut = pStep;
				}
				if (!pCut)
					return false;

				pCut->SetBits(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
				pCut->AnalogForwardDelta = change;
				pCut->AnalogLeftDelta = 0.f;
			}
		}

		if (fwds[count - 1] != fwds[0])
		{
			pBase->SetBits(BASE_BITS_FORWARDMOVE);
			pBase->ForwardMove = fwds[count - 1] ? 1.f : 0.f;
			if (fwds[count - 1])
				cmd->ButtonState.Value |= IN_FORWARD;
			else
				cmd->ButtonState.Value &= ~static_cast<uint64_t>(IN_FORWARD);
			cmd->ButtonState.ValueChanged |= IN_FORWARD;
		}

		SortSubtickSteps(cmd);
		DropEmptySteps(cmd);
		SyncButtons(cmd);
		return true;
	}
}
