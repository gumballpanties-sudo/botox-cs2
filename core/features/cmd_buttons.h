#pragma once

#include "../../valve/structs/c_user_cmd.h"

// Small helpers for editing the buttons of a user cmd the way the game stores them: once as the
// plain state and once as the protobuf message that is sent to the server.
namespace CmdButtons
{
	inline void SetButtonBits(CUserCmd* pCommand)
	{
		CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;

		if (CInButtonStatePb* pState = pBaseCmd->ButtonState)
		{
			pState->SetBits(BUTTON_STATE_PB_BITS_BUTTONSTATE1 | BUTTON_STATE_PB_BITS_BUTTONSTATE2 | BUTTON_STATE_PB_BITS_BUTTONSTATE3);
			pBaseCmd->SetBits(BASE_BITS_BUTTONS);
		}
	}

	// press = held now and registered as a fresh press this tick
	inline void PressButton(CUserCmd* pCommand, uint64_t button)
	{
		pCommand->ButtonState.Value |= button;
		pCommand->ButtonState.ValueChanged |= button;

		if (CInButtonStatePb* pState = pCommand->CSGOUserCmd.BaseUserCmd->ButtonState)
		{
			pState->ButtonPressed |= button;
			pState->ButtonChanged |= button;
		}

		SetButtonBits(pCommand);
	}

	inline void ReleaseButton(CUserCmd* pCommand, uint64_t button)
	{
		pCommand->ButtonState.Value &= ~button;
		pCommand->ButtonState.ValueScroll &= ~button;

		if (CInButtonStatePb* pState = pCommand->CSGOUserCmd.BaseUserCmd->ButtonState)
		{
			pState->ButtonPressed &= ~button;
			pState->ButtonScroll &= ~button;
		}

		SetButtonBits(pCommand);
	}

	inline bool IsButtonHeld(CUserCmd* pCommand, uint64_t button)
	{
		if (pCommand->ButtonState.Value & button)
			return true;

		CInButtonStatePb* pState = pCommand->CSGOUserCmd.BaseUserCmd->ButtonState;
		return pState && (pState->ButtonPressed & button);
	}

	// What the last spare step a press took still carried (2026-11-20). A step our code takes out of a cmd (the game's mouse
	// steps the move fix drops, the tick-start step of an earlier pass, a move step) stays behind the used ones with its
	// bits and values, and AddButton only adds the button bits: the ragebot's R8 press went out with an old turn of the view
	// or change of forward / left, moving the shot's tick somewhere else and leaving the cmd's end off its forward / left.
	struct StaleSpareNote
	{
		unsigned Count = 0;   // presses that found such a step (cleared first)
		uint64_t Bits = 0;    // what it carried, the last time
		float Forward = 0.f, Left = 0.f, Pitch = 0.f, Yaw = 0.f;
	};
	inline StaleSpareNote StaleSpare;

	// a spare step as a new one: nothing set, all values zero
	inline void ClearSpareStep(CSubtickMoveStep* pStep)
	{
		constexpr uint64_t moveBits = MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA | MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA;
		if (pStep->CachedBits & moveBits)
		{
			StaleSpare.Count++;
			StaleSpare.Bits = pStep->CachedBits;
			StaleSpare.Forward = (pStep->CachedBits & MOVESTEP_BITS_ANALOG_FORWARD_DELTA) ? pStep->AnalogForwardDelta : 0.f;
			StaleSpare.Left = (pStep->CachedBits & MOVESTEP_BITS_ANALOG_LEFT_DELTA) ? pStep->AnalogLeftDelta : 0.f;
			StaleSpare.Pitch = (pStep->CachedBits & MOVESTEP_BITS_ANALOG_PITCH_DELTA) ? pStep->AnalogPitchDelta : 0.f;
			StaleSpare.Yaw = (pStep->CachedBits & MOVESTEP_BITS_ANALOG_YAW_DELTA) ? pStep->AnalogYawDelta : 0.f;
		}

		pStep->CachedBits = 0;
		pStep->Buttons = 0;
		pStep->Pressed = false;
		pStep->When = 0.f;
		pStep->AnalogForwardDelta = 0.f;
		pStep->AnalogLeftDelta = 0.f;
		pStep->AnalogPitchDelta = 0.f;
		pStep->AnalogYawDelta = 0.f;
	}

	// Sub-tick press for a button at the very start of the tick. Only a spare, already allocated step is
	// reused: allocating new protobuf messages from here is not safe. Returns whether the cmd has a pressed
	// step for the button afterwards.
	inline bool AddSubtickPress(CUserCmd* pCommand, uint64_t button)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return false;

		const int count = subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize ? subtickMoves.nCurrentSize : subtickMoves.pRep->nAllocatedSize;

		for (int i = 0; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (pStep && (pStep->Buttons & button) && pStep->Pressed)
				return true;
		}

		if (subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize)
		{
			if (CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[subtickMoves.nCurrentSize])
			{
				subtickMoves.nCurrentSize++;
				ClearSpareStep(pStep);
				pStep->AddButton(button, 0.f, true);
				return true;
			}
		}

		return false;
	}

	// Press at a chosen moment of the tick (0 = its start, 1 = its end): the press the player made himself is moved there,
	// else a spare step is used. The server splits the tick at every input and runs a jump in the part where it falls.
	inline bool SetSubtickPress(CUserCmd* pCommand, uint64_t button, float when)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return false;

		const int count = subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize ? subtickMoves.nCurrentSize : subtickMoves.pRep->nAllocatedSize;
		bool found = false;

		for (int i = 0; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (pStep && (pStep->Buttons & button) && pStep->Pressed)
			{
				pStep->SetBits(MOVESTEP_BITS_WHEN);
				pStep->When = when;
				found = true;
			}
		}

		if (found)
			return true;

		if (subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize)
		{
			if (CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[subtickMoves.nCurrentSize])
			{
				subtickMoves.nCurrentSize++;
				ClearSpareStep(pStep);
				pStep->AddButton(button, when, true);
				return true;
			}
		}

		return false;
	}

	// A zeroed step at the end of the cmd's sub-tick moves: a spare one when the cmd has one, otherwise a new message made
	// in the arena of the field and added the way the game adds them.
	inline CSubtickMoveStep* AcquireSubtickStep(CUserCmd* pCommand)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		CSubtickMoveStep* pStep = nullptr;

		if (subtickMoves.pRep && subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize)
		{
			pStep = subtickMoves.pRep->tElements[subtickMoves.nCurrentSize];
			if (pStep)
				subtickMoves.nCurrentSize++;
		}

		if (!pStep)
		{
			pStep = CSubtickMoveStep::Create(subtickMoves.pArena);
			if (!pStep)
				return nullptr;

			subtickMoves.Add(pStep);
		}

		pStep->CachedBits = 0;
		pStep->Buttons = 0;
		pStep->Pressed = false;
		pStep->When = 0.f;
		pStep->AnalogForwardDelta = 0.f;
		pStep->AnalogLeftDelta = 0.f;
		pStep->AnalogPitchDelta = 0.f;
		pStep->AnalogYawDelta = 0.f;

		return pStep;
	}

	// Takes presses of the given buttons out of the cmd's sub-tick steps, and with analog also the forward and left
	// deltas. Whatever else a step carries (a shot, the turning of the view) stays; a step left with nothing is dropped and
	// kept for reuse behind the used ones.
	inline void RemoveMovementSteps(CUserCmd* pCommand, uint64_t movementButtons, bool analog = true)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return;

		const int count = subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize ? subtickMoves.nCurrentSize : subtickMoves.pRep->nAllocatedSize;
		int kept = 0;

		for (int i = 0; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (!pStep)
				continue;

			if ((pStep->CachedBits & MOVESTEP_BITS_BUTTON) && (pStep->Buttons & movementButtons))
			{
				pStep->Buttons &= ~movementButtons;

				if (!pStep->Buttons)
					pStep->CachedBits &= ~static_cast<uint64_t>(MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_PRESSED);
			}

			if (analog)
			{
				pStep->CachedBits &= ~static_cast<uint64_t>(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
				pStep->AnalogForwardDelta = 0.f;
				pStep->AnalogLeftDelta = 0.f;
			}

			const bool useful = (pStep->CachedBits & (MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA | MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA)) != 0;
			if (!useful)
				continue;

			// the step stays: it moves to the front, the one it swaps with is spare from now on
			subtickMoves.pRep->tElements[i] = subtickMoves.pRep->tElements[kept];
			subtickMoves.pRep->tElements[kept] = pStep;
			kept++;
		}

		subtickMoves.nCurrentSize = kept;
	}

	// the steps in the order of their moment in the tick; steps at the same moment keep the order they were added in
	inline void SortSubtickSteps(CUserCmd* pCommand)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return;

		const int count = subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize ? subtickMoves.nCurrentSize : subtickMoves.pRep->nAllocatedSize;

		for (int i = 1; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			const float when = pStep ? pStep->When : 0.f;

			int j = i - 1;
			while (j >= 0 && subtickMoves.pRep->tElements[j] && subtickMoves.pRep->tElements[j]->When > when)
			{
				subtickMoves.pRep->tElements[j + 1] = subtickMoves.pRep->tElements[j];
				j--;
			}

			subtickMoves.pRep->tElements[j + 1] = pStep;
		}
	}

	// a sub-tick press recorded mid-air would still register as held on the server
	inline void CancelSubtickPresses(CUserCmd* pCommand, uint64_t button)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return;

		const int count = subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize ? subtickMoves.nCurrentSize : subtickMoves.pRep->nAllocatedSize;

		for (int i = 0; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (pStep && (pStep->Buttons & button) && pStep->Pressed)
			{
				pStep->SetBits(MOVESTEP_BITS_PRESSED);
				pStep->Pressed = false;
			}
		}
	}
}
