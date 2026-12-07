#include "movement_internal.h"
#include "velocity_movement.h"
#include "mori_tb/knobs.h"
#include "mori_fr/options.h"

// ---- bunnyhop, jumpbug and air strafe, ported from velocity (edgebug and pixelsurf: strafe.one, further down) ----
//
// Every one of them works on the sub-tick steps of the command: the game's own movement steps are taken out first, the
// features write theirs (a jump or a duck at the moment of the tick the player touches the ground, the strafe as 32
// analog steps), and whatever plain movement is left is turned into one analog step at the end. All of it is decided
// from the player as it was before the command moved it.

namespace
{
	// the moments of the last cmds that went out, by cmd
	struct SentMoments
	{
		uint32_t Command = 0;
		uint64_t Moments = 0;
	};

	SentMoments SentHistory[16];
	int SentHistoryNext = 0;

	SentMove CurrentSent;   // the newest pass over the cmd being built
	SentMove PreviousSent;  // the cmd before it, as it went out
}

namespace MovementInternal
{
	// the cmd whose move one of ours wrote from where the server starts the tick (TurnMove, OverrideMove, the air strafe):
	// any other cmd gets FixTickStart
	uint32_t MoveRebuiltCommand = 0;

	// the cmd that went out before this one, as the server starts from it
	const SentMove* LastSentFor(uint32_t command)
	{
		if (CurrentSent.Valid && CurrentSent.Command + 1 == command)
			return &CurrentSent;
		if (CurrentSent.Valid && CurrentSent.Command == command && PreviousSent.Valid && PreviousSent.Command + 1 == command)
			return &PreviousSent;
		return nullptr;
	}

	// the forward / left the server starts the tick with: the last cmd's, on an axis whose key it left held (SetupMove)
	void TickStartMove(CUserCmd* pCommand, float& forward, float& left)
	{
		const SentMove* pLast = LastSentFor(pCommand->CommandNumber);
		if (pLast)
		{
			forward = (pLast->Held & (IN_FORWARD | IN_BACK)) ? pLast->Forward : 0.f;
			left = (pLast->Held & (IN_MOVELEFT | IN_MOVERIGHT)) ? pLast->Left : 0.f;
			return;
		}

		// no cmd before it on record (the first one, a gap): the services on the first pass, the best there is
		CaptureTickStart(pCommand);

		forward = (TickStart.Held & (IN_FORWARD | IN_BACK)) ? TickStart.Forward : 0.f;
		left = (TickStart.Held & (IN_MOVELEFT | IN_MOVERIGHT)) ? TickStart.Left : 0.f;
	}

	// ---- one command, one decision ----


	CommandRecord Record;
	PreState Pre;

	// the last cmd a jump press was put into (bhop, jumpbug, risebug): the tick a hop lands and jumps, when the
	// inaccuracy of the weapon jumps too
	uint32_t JumpCommand = 0;

	// whether the hull reaches the ground inside the tick of this cmd (decided on its first pass)
	uint32_t LandCheckCommand = 0;
	bool LandsInTick = false;

	// the risebug has the movement this cmd (no air strafe)
	bool RiseBugActive = false;
	bool PortActive = false; // the features run on this pass
	bool Replaying = false;  // this pass writes what the first one decided

	// what each feature did this command
	bool JumpBugActive = false;
	bool EdgeBugActive = false;   // edgebug holds the inputs (duck or not, no movement) until the predicted edgebug
	bool PixelSurfActive = false; // pixelsurf holds the duck and slides along the wall
	bool TextureBugActive = false; // texturebug.cpp has the movement
	bool PixelRecodeActive = false; // pixelsurf_recode.cpp has the movement (PixelSurfActive as well then)
	bool RunHeld = false;          // one of risebug / head surf / texturebug had it in the last command
	ULONGLONG TextureBugHitAt = 0;

	CSubtickMoveStep* AddStep(CUserCmd* pCommand, uint64_t button, bool pressed, float when, float forward, float left, bool hasButton, bool hasAnalog, bool record)
	{
		CSubtickMoveStep* pStep = AcquireSubtickStep(pCommand);
		if (!pStep)
			return nullptr;

		if (hasButton)
		{
			pStep->SetBits(MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_PRESSED);
			pStep->Buttons = button;
			pStep->Pressed = pressed;
		}

		pStep->SetBits(MOVESTEP_BITS_WHEN);
		pStep->When = when;

		if (hasAnalog)
		{
			pStep->SetBits(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
			pStep->AnalogForwardDelta = forward;
			pStep->AnalogLeftDelta = left;
		}

		if (record && Record.StepCount < static_cast<int>(sizeof(Record.Steps) / sizeof(Record.Steps[0])))
			Record.Steps[Record.StepCount++] = { button, pressed, when, forward, left, hasButton, hasAnalog };

		return pStep;
	}

	// A feature takes over these inputs of the command: the game's own steps for them are taken out, once. Nothing else
	// of the command is touched, a command no feature acts on stays as the game made it.
	void TakeOver(CUserCmd* pCommand, uint64_t buttons, bool analog)
	{
		const uint64_t newButtons = buttons & ~Record.TakenButtons;
		const bool newAnalog = analog && !Record.TakenAnalog;

		if (!newButtons && !newAnalog)
			return;

		RemoveMovementSteps(pCommand, newButtons, newAnalog);

		Record.TakenButtons |= newButtons;
		Record.TakenAnalog = Record.TakenAnalog || newAnalog;
	}

	// a button press or release at a moment of the tick, with no movement change
	void AddButtonStep(CUserCmd* pCommand, uint64_t button, bool pressed, float when)
	{
		AddStep(pCommand, button, pressed, when, 0.f, 0.f, true, true);
	}

	// The held state of buttons for the whole cmd (changed: pressed / let go in it). The game builds the buttons again on
	// the later passes over a cmd: a PressButton on the first pass alone never reached the server (the risebug's "hold
	// duck" test had a duck amount of 0 the whole time), so it is recorded and written again.
	void WriteHeld(CUserCmd* pCommand, uint64_t buttons, bool held, bool changed)
	{
		if (!buttons)
			return;

		if (held)
			pCommand->ButtonState.Value |= buttons;
		else
			pCommand->ButtonState.Value &= ~buttons;

		if (changed)
			pCommand->ButtonState.ValueChanged |= buttons;

		if (CInButtonStatePb* pState = pCommand->CSGOUserCmd.BaseUserCmd->ButtonState)
		{
			if (held)
				pState->ButtonPressed |= buttons;
			else
				pState->ButtonPressed &= ~buttons;

			if (changed)
				pState->ButtonChanged |= buttons;
		}

		SetButtonBits(pCommand);
	}

	void WriteButtonStates(CUserCmd* pCommand, uint64_t mask, uint64_t state1, uint64_t state2, uint64_t state3)
	{
		if (!mask)
			return;

		auto& buttons = pCommand->ButtonState;
		buttons.Value = (buttons.Value & ~mask) | (state1 & mask);
		buttons.ValueChanged = (buttons.ValueChanged & ~mask) | (state2 & mask);
		buttons.ValueScroll = (buttons.ValueScroll & ~mask) | (state3 & mask);

		if (CInButtonStatePb* pState = pCommand->CSGOUserCmd.BaseUserCmd->ButtonState)
		{
			pState->ButtonPressed = (pState->ButtonPressed & ~mask) | (state1 & mask);
			pState->ButtonChanged = (pState->ButtonChanged & ~mask) | (state2 & mask);
			pState->ButtonScroll = (pState->ButtonScroll & ~mask) | (state3 & mask);
		}

		SetButtonBits(pCommand);
	}

	void HoldRecorded(CUserCmd* pCommand, uint64_t buttons, bool changed)
	{
		WriteHeld(pCommand, buttons, true, changed);
		Record.HoldButtons |= buttons;
		Record.DropButtons &= ~buttons;
		if (changed)
			Record.ChangedButtons |= buttons;
	}

	void DropRecorded(CUserCmd* pCommand, uint64_t buttons, bool changed)
	{
		WriteHeld(pCommand, buttons, false, changed);
		Record.DropButtons |= buttons;
		Record.HoldButtons &= ~buttons;
		if (changed)
			Record.ChangedButtons |= buttons;
	}
}

namespace
{
	// the plain forward / left values of the command, remembered for the later passes over it
	void SetMoveRecorded(CUserCmd* pCommand, float forward, float left)
	{
		SetBaseMove(pCommand, forward, left);
		Record.MoveSet = true;
		Record.ForwardMove = forward;
		Record.LeftMove = left;
	}
}

namespace MovementInternal
{
	void SetBaseMove(CUserCmd* pCommand, float forward, float left)
	{
		CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;

		pBaseCmd->SetBits(BASE_BITS_FORWARDMOVE);
		pBaseCmd->ForwardMove = forward;

		pBaseCmd->SetBits(BASE_BITS_LEFTMOVE);
		pBaseCmd->SideMove = left;
	}

	int SubtickStepCount(CUserCmd* pCommand)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return 0;

		return subtickMoves.nCurrentSize < subtickMoves.pRep->nAllocatedSize ? subtickMoves.nCurrentSize : subtickMoves.pRep->nAllocatedSize;
	}

	// steps that only turn the view (the game writes one per mouse move): their yaw is rewritten anyway and the pitch
	// does not steer, so they only take room
	void RemoveAngleOnlySteps(CUserCmd* pCommand)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return;

		const int count = SubtickStepCount(pCommand);
		int kept = 0;

		for (int i = 0; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (!pStep)
				continue;

			if (!(pStep->CachedBits & (MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA)))
				continue;

			subtickMoves.pRep->tElements[i] = subtickMoves.pRep->tElements[kept];
			subtickMoves.pRep->tElements[kept] = pStep;
			kept++;
		}

		subtickMoves.nCurrentSize = kept;
	}
}

namespace
{
	// ---- the start of a tick the game's own cmd does not know about ----
	//
	// The game builds a cmd from where it thinks the tick starts: its own last move. After a cmd of ours went out turned
	// (anti-aim's keys and forward / left), the server starts from that one instead. A cmd we leave as the game built it
	// (anti-aim paused for a shot / E / a grenade, a turn of exactly 0: spin 180 that lands on 0 every other tick, "mirrored
	// until set to 0 and back") then ran the whole tick on the turned start, backwards. A step at 0, first in the cmd, takes
	// the server's start to the one the game's steps were written from: the cmd's own forward / left less what its move
	// steps add up to.
	unsigned StartFixes = 0;
}

namespace MovementInternal
{
	void FixTickStart(CUserCmd* pCommand)
	{
		const uint32_t command = pCommand->CommandNumber;
		if (MoveRebuiltCommand == command)
			return;

		const SentMove* pLast = LastSentFor(command);
		if (!pLast)
			return;

		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;

		// an earlier pass's step of ours (analog only, at 0, no button) goes first, then the game's steps are added up
		float sumForward = 0.f, sumLeft = 0.f;
		if (subtickMoves.pRep)
		{
			const int count = SubtickStepCount(pCommand);
			int kept = 0;

			for (int i = 0; i < count; i++)
			{
				CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
				if (!pStep)
					continue;

				const bool hasButton = (pStep->CachedBits & MOVESTEP_BITS_BUTTON) != 0;
				const bool hasAnalog = (pStep->CachedBits & (MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA)) != 0;
				if (!hasButton && hasAnalog && pStep->When <= 0.0001f && !(pStep->CachedBits & (MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA)))
					continue;

				if (hasButton)
				{
					const float sign = pStep->Pressed ? 1.f : -1.f;
					if (pStep->Buttons & IN_FORWARD) sumForward += sign;
					if (pStep->Buttons & IN_BACK) sumForward -= sign;
					if (pStep->Buttons & IN_MOVELEFT) sumLeft += sign;
					if (pStep->Buttons & IN_MOVERIGHT) sumLeft -= sign;
				}

				if (pStep->CachedBits & MOVESTEP_BITS_ANALOG_FORWARD_DELTA)
					sumForward += pStep->AnalogForwardDelta;
				if (pStep->CachedBits & MOVESTEP_BITS_ANALOG_LEFT_DELTA)
					sumLeft += pStep->AnalogLeftDelta;

				subtickMoves.pRep->tElements[i] = subtickMoves.pRep->tElements[kept];
				subtickMoves.pRep->tElements[kept] = pStep;
				kept++;
			}

			subtickMoves.nCurrentSize = kept;
		}

		CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;
		const float gameForward = pBaseCmd->ForwardMove - sumForward;
		const float gameLeft = pBaseCmd->SideMove - sumLeft;

		const float serverForward = (pLast->Held & (IN_FORWARD | IN_BACK)) ? pLast->Forward : 0.f;
		const float serverLeft = (pLast->Held & (IN_MOVELEFT | IN_MOVERIGHT)) ? pLast->Left : 0.f;

		if (fabsf(gameForward - serverForward) < 0.001f && fabsf(gameLeft - serverLeft) < 0.001f)
			return;

		CSubtickMoveStep* pFix = AddStep(pCommand, 0, false, 0.f, gameForward - serverForward, gameLeft - serverLeft, false, true, false);
		if (!pFix || !subtickMoves.pRep)
			return;

		const int count = SubtickStepCount(pCommand);
		for (int i = count - 1; i > 0; i--)
		{
			if (subtickMoves.pRep->tElements[i] == pFix)
			{
				for (int j = i; j > 0; j--)
					subtickMoves.pRep->tElements[j] = subtickMoves.pRep->tElements[j - 1];
				subtickMoves.pRep->tElements[0] = pFix;
				break;
			}
		}

		if (StartFixes++ < 10 || (StartFixes % 500) == 0)
			MESSAGE_INFO("movement: cmd %u starts on the server at %.2f/%.2f (the last cmd went out turned or slid), the game wrote it from %.2f/%.2f: a step at 0 takes it there (%u so far)",
				command, serverForward, serverLeft, gameForward, gameLeft, StartFixes);
	}

	// ---- the command as a whole ----

	bool PortWanted()
	{
		// the edgebug runs without its key too: every edgebug you hit is told
		return (Variables::Misc::Bhop && Variables::Misc::BhopKey.IsActive()) || (Variables::Misc::AutoStrafe && Variables::Misc::AutoStrafeKey.IsActive() && !Variables::Misc::SafeMode) ||
			(Variables::Misc::JumpBug && Variables::Misc::JumpBugKey.IsActive()) || Variables::Misc::EdgeBug ||
			(Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive()) || (Variables::Misc::RiseBug && Variables::Misc::RiseBugKey.IsActive()) ||
			(Variables::Misc::TextureBug && Variables::Misc::TextureBugKey.IsActive()) || (Variables::Misc::PixelSurfRecode && Variables::Misc::PixelSurfRecodeKey.IsActive()) ||
			(Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive()) || (Variables::Misc::LegSurf && Variables::Misc::LegSurfKey.IsActive()) ||
			(Variables::Misc::NoLand && Variables::Misc::NoLandKey.IsActive()) || VelocityWanted() ||
			(MoriAs::Enabled && MoriAs::Key.IsActive()) || MoriFr::Enabled;
	}

	void ReplayRecord(CUserCmd* pCommand)
	{
		if (Record.TakenButtons || Record.TakenAnalog)
			RemoveMovementSteps(pCommand, Record.TakenButtons, Record.TakenAnalog);

		for (int i = 0; i < Record.StepCount; i++)
		{
			const RecordedStep& step = Record.Steps[i];
			AddStep(pCommand, step.Button, step.Pressed, step.When, step.Forward, step.Left, step.HasButton, step.HasAnalog, false);
		}

		if (Record.StripJump)
			ReleaseButton(pCommand, IN_JUMP);

		WriteHeld(pCommand, Record.HoldButtons & ~Record.ChangedButtons, true, false);
		WriteHeld(pCommand, Record.HoldButtons & Record.ChangedButtons, true, true);
		WriteHeld(pCommand, Record.DropButtons & ~Record.ChangedButtons, false, false);
		WriteHeld(pCommand, Record.DropButtons & Record.ChangedButtons, false, true);
		WriteButtonStates(pCommand, Record.StateMask, Record.State1, Record.State2, Record.State3);

		if (Record.StepCount)
			SortSubtickSteps(pCommand);
	}
}

void Movement::NoteSent(CUserCmd* pCommand)
{
	if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	if (CurrentSent.Valid && CurrentSent.Command != pCommand->CommandNumber)
	{
		PreviousSent = CurrentSent;

		// the cmd before went out as it was: its moments on record
		SentHistory[SentHistoryNext] = { PreviousSent.Command, PreviousSent.Moments };
		SentHistoryNext = (SentHistoryNext + 1) % 16;
	}

	CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;
	CurrentSent.Valid = true;
	CurrentSent.Command = pCommand->CommandNumber;
	CurrentSent.Forward = pBaseCmd->ForwardMove;
	CurrentSent.Left = pBaseCmd->SideMove;
	CurrentSent.Held = pBaseCmd->ButtonState ? pBaseCmd->ButtonState->ButtonPressed : pCommand->ButtonState.Value;

	// the moments the server splits the tick at (rounded to 1/64), after 0
	uint64_t moments = 0;
	auto& subtickMoves = pBaseCmd->SubtickMoves;
	if (subtickMoves.pRep)
	{
		const int count = SubtickStepCount(pCommand);
		for (int i = 0; i < count; i++)
		{
			CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (!pStep)
				continue;

			const int slot = std::clamp(static_cast<int>(std::floor(pStep->When * 64.f + 0.5f)), 0, 64);
			if (slot <= 0 || slot >= 64)
				continue;

			moments |= 1ull << slot;
		}
	}

	CurrentSent.Moments = moments;
}

bool Movement::GetSentMoments(uint32_t commandNumber, uint64_t& moments)
{
	// the last one out goes into the history only when the next cmd's first pass ends
	if (CurrentSent.Valid && CurrentSent.Command == commandNumber)
	{
		moments = CurrentSent.Moments;
		return true;
	}

	for (const SentMoments& entry : SentHistory)
	{
		if (entry.Command && entry.Command == commandNumber)
		{
			moments = entry.Moments;
			return true;
		}
	}

	return false;
}
