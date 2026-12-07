#include "movement_internal.h"
#include "velocity_movement.h"
#include "wall_surf.h"
#include "mori_fr/options.h"
#include "../../config/variables.h"

namespace MovementInternal
{
	// solace defines these in autostop.cpp / no_land.cpp (not ported)
	uint64_t OwnMoveKeys = 0;
	bool NoLandActive = false;
}

bool Movement::JumpsThisTick(uint32_t commandNumber)
{
	return JumpCommand == commandNumber;
}

bool Movement::LandsThisTick(uint32_t commandNumber)
{
	return LandCheckCommand == commandNumber && LandsInTick;
}

void Movement::RunPost(CUserCmd* pCommand)
{
	if (UI::Toggled || !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	// fireman's command is final-trialed as planned: nothing may rewrite it
	if (!FiremanActive)
	{
		QuickStop(pCommand);
		FastLadder(pCommand);
	}

	// the risebug / head surf / leg surf / texturebug / pixelsurf recode / fireman has the movement (RunLast writes it)
	if (RiseBugActive || HeadSurfActive || WallSurfActive || TextureBugActive || PixelRecodeActive || FiremanActive || EdgeAssistMoves(pCommand->CommandNumber))
	{
		if (PortActive && Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	if (!PortActive)
		return;

	if (Replaying)
	{
		if (Record.MoveSet)
			SetBaseMove(pCommand, Record.ForwardMove, Record.LeftMove);

		return;
	}

	// whatever the features added, in the order of the tick
	if (Record.StepCount)
		SortSubtickSteps(pCommand);
}

void Movement::RunLast(CUserCmd* pCommand)
{
	if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	// edgebug / pixelsurf hold the movement (none, or into the wall) for the yaw the cmd goes out with, the tick in one piece
	if (HoldMovement(pCommand))
		return;

	// the edgebug's / risebug's / head surf's / wall surf's command exactly as its trial ran it
	if (!UI::Toggled && (WriteEdgeAssist(pCommand) || WritePixelSurfSolace(pCommand) || WriteRiseBug(pCommand) || WriteWallSurf(pCommand) || WriteHeadSurf(pCommand) || WriteTextureBug(pCommand) || WriteFireman(pCommand)))
		return;

	if (!UI::Toggled)
		EmitStrafe(pCommand);

	// A cmd none of ours rebuilt still has to start where the game wrote it from. With the menu open as well: anti-aim
	// keeps turning cmds then (spin 180 with the menu open walked backwards on W).
	FixTickStart(pCommand);
}

void Movement::Run(CUserCmd* pCommand)
{
	PortActive = false;
	Replaying = false;
	MoveRebuiltCommand = 0;
	CmdClockStart = std::chrono::steady_clock::now();

	if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	// your keys before any of ours (the quick stop leaves an axis you hold alone)
	OwnMoveKeys = pCommand->ButtonState.Value & MOVE_KEYS;

	// before anything moves the services: the start of this cmd's tick, for OverrideMove / TurnMove on every pass
	if (Globals::LocalPlayerPawn)
		CaptureTickStart(pCommand);

	if (UI::Toggled)
		return;

	// where the player looks before the aim assist may turn the view
	Vector3D viewAngles(0.f, 0.f, 0.f);
	if (Interfaces::pCSGOInput)
	{
		if (Vector3D* pViewAngles = Interfaces::pCSGOInput->GetViewAngles())
			viewAngles = *pViewAngles;
	}

	MoveState state;
	if (!BuildState(state))
	{
		FiremanActive = false;
		return;
	}

	// A landing inside this cmd's tick, on its first pass (the later ones see this cmd's movement already done): the tick's
	// shot is fired after the movement, with the ground's inaccuracy (and the punch of a hard landing), not the air's the
	// nospread planned with (an SSG shot of 2026-10-22: planned 0.352, fired 0.205 and 1.28 deg lower, missed).
	if (LandCheckCommand != pCommand->CommandNumber)
	{
		LandCheckCommand = pCommand->CommandNumber;
		LandsInTick = false;

		// Two ticks of the fall are traced: the drawn origin trails where the tick starts by up to one (the bhop's one-tick
		// trace missed 28 landings in 4 minutes, "standing with jump held"; an AWP shot on one fired 1.89 deg lower)
		PreState before;
		if (!state.OnGround && !state.OnLadder && BuildPreState(state, before) && before.Velocity.z <= 0.f)
		{
			const float gravity = before.Gravity * before.GravityScale;
			const float seconds = TICK_INTERVAL * 2.f;
			Vector3D end = before.Origin + before.Velocity * seconds;
			end.z -= 0.5f * gravity * seconds * seconds + 2.f;

			CGameTrace trace{};
			if (TimedTraceHull("landing check", before.Origin, end, before.Mins, before.Maxs, &trace) && trace.Fraction < 1.f && !trace.AllSolid)
				LandsInTick = trace.Normal.z >= ConVarFloat("sv_standable_normal", 0.7f);
		}
	}

	if (!PortWanted())
	{
		Record.Valid = false;
		Plan.Valid = false;
		RiseBugActive = false;
		HeadSurfActive = false;
		WallSurfActive = false;
		TextureBugActive = false;
		PixelRecodeActive = false;
		NoLandActive = false;
		ResetWallSurf();
		ResetFireman();
		return;
	}

	const ULONGLONG now = GetTickCount64();

	// a later pass over a command that was already decided
	if (Record.Valid && Record.Command == pCommand->CommandNumber && now - Record.Time < 1000)
	{
		PortActive = true;
		Replaying = true;
		ReplayRecord(pCommand);
		return;
	}

	PreState pre;
	if (!BuildPreState(state, pre))
	{
		static bool reported = false;
		if (!reported)
		{
			reported = true;
			MESSAGE_ERROR("movement: the movement services could not be read, bhop / strafe / jumpbug / edgebug / pixelsurf are off");
		}

		return;
	}

	pre.ViewAngles = viewAngles;

	// the drawn origin trails the tick start by up to one tick (solace's note above); the last cmd's prediction ends exactly there
	if (Prediction::Post.Valid && Prediction::PostCommand + 1 == pCommand->CommandNumber && (Prediction::Post.Origin - pre.Origin).Length() < 64.f)
	{
		static ULONGLONG lastOriginLog = 0;
		if (now - lastOriginLog > 2000)
		{
			lastOriginLog = now;
			MESSAGE_INFO("[movement] tick start: drawn origin off by %.3f from the predicted one", (Prediction::Post.Origin - pre.Origin).Length());
		}
		pre.Origin = Prediction::Post.Origin;
	}

	// the cmd as the game built it: the ragebot and anti-aim change its keys and angles later
	CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;
	pre.Buttons = pCommand->ButtonState.Value;
	pre.BaseForward = pBaseCmd->ForwardMove;
	pre.BaseLeft = pBaseCmd->SideMove;
	pre.BaseYaw = pBaseCmd->ViewAngles ? pBaseCmd->ViewAngles->Angle.y : viewAngles.y;

	Pre = pre;

	Record = CommandRecord{};
	Record.Valid = true;
	Record.Command = pCommand->CommandNumber;
	Record.Time = now;

	PortActive = true;
	RunHeld = RiseBugActive || HeadSurfActive || WallSurfActive || TextureBugActive;
	EdgeBugActive = false;
	PixelSurfActive = false;
	TextureBugActive = false;
	PixelRecodeActive = false;
	Hold.Valid = false;

	// botox csgo fireman (user 12-05): passive, only while no move key is held; a key stands it down, mid-ride too. Binds never
	// outrank it (an always-on edge jump bind made it yield forever); ej / lj / jb run when it does not own the cmd
	const bool userSteering = (Pre.Buttons & MOVE_KEYS) != 0 || std::fabsf(Pre.BaseForward) > 0.1f || std::fabsf(Pre.BaseLeft) > 0.1f;
	const bool frHeld = MoriFr::Enabled && VelocityKey(g_variables.m_mv_fireman_key) && !userSteering;
	const bool frSide = MoriFr::Enabled && VelocityKey(g_variables.m_mv_fireman_side_key);

	// on a ladder only the ladder pieces; risebug / head surf end their rides there themselves
	if (state.OnLadder)
	{
		HeadSurfActive = false;
		WallSurfActive = false;
		ResetWallSurf();
		NoLandActive = false;

		// Mori: only the fireman writes in ladder movement while it owns it
		Fireman(pCommand, frHeld, frSide, nullptr);
		if (FiremanActive)
		{
			if (Record.StepCount)
				SortSubtickSteps(pCommand);
			return;
		}

		RiseBug(pCommand, Pre);
		HeadSurf(pCommand, Pre);
		EdgeJump(pCommand, Pre);
		LadderRegrab(pCommand, Pre);
		if (Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	TrackFall(pCommand->CommandNumber, Pre);
	SlowWalk(pCommand, Pre);

	// Mori's order (CMovement.cpp run): pixelsurf, edgebug, texturebug, risebug / head surf, then jumps / bhop / strafe. The
	// first that owns the cmd ends the chain; risebug / head surf end their own runs when one before them owns it.
	HeadSurfActive = false;
	WallSurfActive = false;
	NoLandActive = false;

	// solace's pixelsurf (Steer, then its own search); Mori's PixelSurfRecode is out of the chain (user 12-03)
	PixelSurfSolace(pCommand, Pre);
	if (PixelRecodeActive)
		EdgeBugFeedback(pCommand->CommandNumber, Pre);
	else
		EdgeBug(pCommand, Pre);
	TextureBug(pCommand, Pre);
	RiseBug(pCommand, Pre);
	WallSurf(pCommand, Pre);
	if (Variables::Misc::HeadSurfMode == 1 && !WallSurfActive)
		HeadSurf(pCommand, Pre);

	const bool ebOwns = EdgeBugActive || EdgeAssistMoves(pCommand->CommandNumber);
	const bool earlier = PixelRecodeActive || ebOwns || TextureBugActive || RiseBugActive || WallSurfActive || HeadSurfActive;
	const char* frOwner = PixelRecodeActive ? "Pixelsurf owns command" : ebOwns ? "Edgebug owns command" : TextureBugActive ? "Texturebug owns command"
		: WallSurfActive ? (WallSurfHeadMode ? "Head Surf owns command" : "Leg Surf owns command")
		: (RiseBugActive || HeadSurfActive) ? "Rise Bug / Wallsurf owns command" : nullptr;
	Fireman(pCommand, frHeld, frSide, frOwner);
	if (earlier || FiremanActive)
	{
		if (FiremanActive && Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	EdgeJump(pCommand, Pre);
	EdgeStop(pCommand, Pre);
	LadderRegrab(pCommand, Pre);
	JumpBug(pCommand, Pre);
	SnapTap(pCommand, Pre);
	NullStrafes(pCommand, Pre);
	CrouchBug(pCommand, Pre);
	DelayHop(pCommand, Pre);
	AirDuck(pCommand, Pre);
	AutoDuck(pCommand, Pre);
	JumpDuckHold(pCommand, Pre);
	Bhop(pCommand, Pre);
	LongJump(pCommand, Pre);
	MiniJump(pCommand, Pre);
	LegitStrafe(pCommand, Pre);

	if (Record.StepCount)
		SortSubtickSteps(pCommand);

	PlanStrafe(pCommand, Pre);
}

void Movement::Paint()
{
	if (UI::Toggled || !Globals::LocalPlayerPawn || !Globals::LocalPlayerPawn->IsEntityAlive())
		return;

	DrawRiseBug();
	DrawWallSurf();
	if (Variables::Misc::HeadSurfMode == 1)
		DrawHeadSurf();
	DrawTextureBug();
	DrawEdgeBug();
	DrawMoriPixelSurf();
}
