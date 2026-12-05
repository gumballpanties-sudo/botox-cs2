#include "movement_internal.h"
#include "velocity_movement.h"

// botox: solace's move_fix.cpp (OverrideMove) is not in the donor. Its one use here is the edgebug lock's (0, 0): the move from
// the server's tick start to it as one step at 0 (velocity's VelocityMove, not recorded: RunLast writes it every pass) and the
// move keys held to match, changed against what the last cmd left held.
void Movement::OverrideMove(CUserCmd* pCommand, float forward, float left)
{
	VelocityMove(pCommand, forward, left, false);

	uint64_t keys = 0;
	if (forward > 0.f) keys |= IN_FORWARD;
	else if (forward < 0.f) keys |= IN_BACK;
	if (left > 0.f) keys |= IN_MOVELEFT;
	else if (left < 0.f) keys |= IN_MOVERIGHT;

	pCommand->ButtonState.ValueChanged &= ~MOVE_KEYS;
	if (CInButtonStatePb* pState = pCommand->CSGOUserCmd.BaseUserCmd->ButtonState)
		pState->ButtonChanged &= ~MOVE_KEYS;

	const uint64_t before = Pre.HeldBefore & MOVE_KEYS;
	WriteHeld(pCommand, MOVE_KEYS & ~keys & ~before, false, false);
	WriteHeld(pCommand, MOVE_KEYS & ~keys & before, false, true);
	WriteHeld(pCommand, keys & before, true, false);
	WriteHeld(pCommand, keys & ~before, true, true);
}

namespace MovementInternal
{
	// ---- holding the inputs ----


	MoveHold Hold;

	// duck held or let go for the whole tick, the game's own duck steps out; a change goes in at the start of the tick
	void HoldDuck(CUserCmd* pCommand, const PreState& pre, bool duck)
	{
		TakeOver(pCommand, IN_DUCK, false);

		const bool heldBefore = (pre.HeldBefore & IN_DUCK) != 0;
		if (duck)
		{
			if (!heldBefore)
				AddButtonStep(pCommand, IN_DUCK, true, 0.f);

			HoldRecorded(pCommand, IN_DUCK, !heldBefore);
		}
		else
		{
			if (heldBefore)
				AddButtonStep(pCommand, IN_DUCK, false, 0.f);

			DropRecorded(pCommand, IN_DUCK, heldBefore);
		}
	}

	// no jump press in the tick: it would cut it
	void HoldNoJump(CUserCmd* pCommand)
	{
		TakeOver(pCommand, IN_JUMP, false);
		ReleaseButton(pCommand, IN_JUMP);
		Record.StripJump = true;
	}

	// edgebug: the duck of the pass, no movement (a strafe pass: your movement)
	void HoldInputs(CUserCmd* pCommand, const PreState& pre, bool duck, bool strafe)
	{
		HoldDuck(pCommand, pre, duck);
		HoldNoJump(pCommand);

		Hold = MoveHold{};
		Hold.Valid = true;
		Hold.Command = pCommand->CommandNumber;
		Hold.Own = strafe;
	}

	// RunLast, on every pass: no movement (edgebug) or the slide (pixelsurf / texturebug) for the yaw the cmd carries now,
	// and the tick in one piece
	bool HoldMovement(CUserCmd* pCommand)
	{
		if (!Hold.Valid || Hold.Command != pCommand->CommandNumber)
			return false;

		CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBaseCmd->ViewAngles)
			return false;

		// your keys as they are, the tick in one piece for them (the rest of RunLast still runs: the cmd is the game's)
		if (Hold.Own)
		{
			RemoveAngleOnlySteps(pCommand);
			SortSubtickSteps(pCommand);
			return false;
		}

		Movement::OverrideMove(pCommand, 0.f, 0.f);

		RemoveAngleOnlySteps(pCommand);
		SortSubtickSteps(pCommand);
		return true;
	}
}
