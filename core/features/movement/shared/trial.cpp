// the game's own movement run on the cmd as it is (RunCommandTrial): where the trace guesses, this is what the server does
#include "feature_api.h"
#include "trick_common.h"

namespace
{
	using TrickCore::Field;
	using TrickCore::Read;

	void ReadPlayer(uintptr_t pawn, uintptr_t services, uintptr_t controller, MovementInternal::TrialPlayer& out)
	{
		out.TickBase = Read<int>(controller, Field("CBasePlayerController", "m_nTickBase"), 0);
		out.Flags = Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0);
		out.MoveType = Read<uint8_t>(pawn, Field("C_BaseEntity", "m_nActualMoveType"), 2);
		out.Velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
		out.DuckAmount = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flDuckAmount"), 0.f);
		out.LadderJumpTime = Read<float>(pawn, Field("C_CSPlayerPawn", "m_ignoreLadderJumpTime"), 0.f);

		float origin[3] = {};
		out.HasOrigin = RunCommandTrial::NodeOrigin(reinterpret_cast<C_CSPlayerPawn*>(pawn), origin);
		out.Origin = Vector3D(origin[0], origin[1], origin[2]);

		const uint32_t modern = Field("CCSPlayer_MovementServices", "m_ModernJump");
		const uint32_t tick = Field("CCSPlayerModernJump", "m_nLastLandedTick");
		const uint32_t frac = Field("CCSPlayerModernJump", "m_flLastLandedFrac");
		out.HasLanded = services && modern && tick && frac;
		if (out.HasLanded)
		{
			out.LandedTick = Read<int>(services + modern, tick, 0);
			out.LandedFrac = Read<float>(services + modern, frac, -1.f);
		}

		const uint32_t pressTick = Field("CCSPlayerModernJump", "m_nLastActualJumpPressTick");
		const uint32_t pressFrac = Field("CCSPlayerModernJump", "m_flLastActualJumpPressFrac");
		out.HasJumpPress = services && modern && pressTick && pressFrac;
		if (out.HasJumpPress)
		{
			out.JumpPressTick = Read<int>(services + modern, pressTick, 0);
			out.JumpPressFrac = Read<float>(services + modern, pressFrac, 0.f);
			out.HasJumpPress = TrickCore::Finite(out.JumpPressFrac);
		}

		out.Ok = TrickCore::Finite(out.Velocity);
	}

	struct TrialContext
	{
		C_CSPlayerPawn* Pawn = nullptr;
		CCSPlayerController* Controller = nullptr;
		uintptr_t Services = 0;
		std::vector<CUserCmd*> Before;
	};

	bool Prepare(CUserCmd* pCommand, TrialContext& ctx, MovementInternal::TrialPlayer* pStart)
	{
		ctx.Pawn = Globals::LocalPlayerPawn;
		ctx.Controller = Globals::LocalPlayerController;
		if (!pCommand || !ctx.Pawn || !ctx.Controller || !ctx.Pawn->IsEntityAlive() || !RunCommandTrial::Ready() || RunCommandTrial::Running())
			return false;

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(ctx.Pawn);
		ctx.Services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		if (!ctx.Services)
			return false;

		if (pStart)
		{
			*pStart = MovementInternal::TrialPlayer{};
			const bool started = RunCommandTrial::CommandStart(ctx.Controller, ctx.Pawn, pCommand, [&]() { ReadPlayer(pawn, ctx.Services, reinterpret_cast<uintptr_t>(ctx.Controller), *pStart); });
			if (!started || !pStart->Ok)
				return false;
		}

		return RunCommandTrial::Unpredicted(ctx.Controller, ctx.Pawn, pCommand, ctx.Before);
	}

	bool RunOne(CUserCmd* pCommand, TrialContext& ctx, MovementInternal::TrialPlayer& after, int ticks = 1)
	{
		after = MovementInternal::TrialPlayer{};
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(ctx.Pawn);
		RunCommandTrial::Run(ctx.Controller, ctx.Pawn, pCommand, ctx.Before, ticks, [&](int tick) -> bool
			{
				ReadPlayer(pawn, ctx.Services, reinterpret_cast<uintptr_t>(ctx.Controller), after);
				return tick >= ticks;
			}, false);
		return after.Ok;
	}
}

namespace MovementInternal
{
	bool TrialTick(CUserCmd* pCommand, TrialPlayer& start, TrialPlayer& after, int ticks)
	{
		TrialContext ctx;
		if (!Prepare(pCommand, ctx, &start))
			return false;

		return RunOne(pCommand, ctx, after, ticks);
	}

	bool TrialJumpAt(CUserCmd* pCommand, float when, TrialPlayer& after, bool held, bool duckPulse)
	{
		TrialContext ctx;
		if (!Prepare(pCommand, ctx, nullptr))
			return false;

		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		const int count = TrickCore::StepCount(pCommand);

		// duck steps first: same order at `when` as PublishJumpBug (duck up, jump up, jump down)
		const bool duckAdded = !duckPulse || (AddStep(pCommand, IN_DUCK, true, 0.f, 0.f, 0.f, true, false, false) && AddStep(pCommand, IN_DUCK, false, when, 0.f, 0.f, true, false, false));
		// a tap: pressed and let go at the same moment (the jump runs on the press); held: let go and pressed again (bhop)
		if (!duckAdded || !AddStep(pCommand, IN_JUMP, !held, when, 0.f, 0.f, true, false, false) || !AddStep(pCommand, IN_JUMP, held, when, 0.f, 0.f, true, false, false) || !subtickMoves.pRep)
		{
			TrickCore::SetStepCount(pCommand, count);
			return false;
		}

		// the elements as they are now: the sort below moves the new ones, the spare slots have to get them back
		CSubtickMoveStep* saved[MAX_SUBTICK_STEPS + 4] = {};
		const int added = SubtickStepCount(pCommand);
		if (added > MAX_SUBTICK_STEPS + 4)
		{
			TrickCore::SetStepCount(pCommand, count);
			return false;
		}

		for (int i = 0; i < added; i++)
			saved[i] = subtickMoves.pRep->tElements[i];

		SortSubtickSteps(pCommand);
		const bool ran = RunOne(pCommand, ctx, after);

		for (int i = 0; i < added; i++)
			subtickMoves.pRep->tElements[i] = saved[i];
		TrickCore::SetStepCount(pCommand, count);

		return ran && after.Velocity.z > 50.f && !(after.Flags & FL_ONGROUND);
	}

	int TrialFall(CUserCmd* pCommand, bool duck, bool heldBefore, int ticks, bool& landed, float& z)
	{
		landed = false;
		z = 0.f;
		TrialContext ctx;
		if (!Prepare(pCommand, ctx, nullptr))
			return 0;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		auto& subtickMoves = pBase->SubtickMoves;
		CInButtonStatePb* pState = pBase->ButtonState;
		const int count = TrickCore::StepCount(pCommand);
		const uint64_t value = pCommand->ButtonState.Value;
		const uint64_t pressed = pState ? pState->ButtonPressed : 0;

		const bool toggle = duck != heldBefore;
		if ((toggle && !AddStep(pCommand, IN_DUCK, duck, 0.f, 0.f, 0.f, true, false, false)) || !subtickMoves.pRep)
		{
			TrickCore::SetStepCount(pCommand, count);
			return 0;
		}

		CSubtickMoveStep* saved[MAX_SUBTICK_STEPS + 4] = {};
		const int added = SubtickStepCount(pCommand);
		if (added > MAX_SUBTICK_STEPS + 4)
		{
			TrickCore::SetStepCount(pCommand, count);
			return 0;
		}

		for (int i = 0; i < added; i++)
			saved[i] = subtickMoves.pRep->tElements[i];

		if (toggle)
			SortSubtickSteps(pCommand);
		WriteHeld(pCommand, IN_DUCK, duck, false);

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(ctx.Pawn);
		const uint32_t flags = Field("C_BaseEntity", "m_fFlags");
		int ran = 0; // Run's own count has the replayed cmds in
		RunCommandTrial::Run(ctx.Controller, ctx.Pawn, pCommand, ctx.Before, ticks, [&](int tick) -> bool
			{
				ran = tick;
				if (!(Read<uint32_t>(pawn, flags, 0) & FL_ONGROUND))
					return false;

				float origin[3] = {};
				landed = RunCommandTrial::NodeOrigin(ctx.Pawn, origin);
				z = origin[2];
				return true;
			}, false);

		for (int i = 0; i < added; i++)
			subtickMoves.pRep->tElements[i] = saved[i];
		TrickCore::SetStepCount(pCommand, count);
		pCommand->ButtonState.Value = value;
		if (pState)
			pState->ButtonPressed = pressed;

		return ran;
	}
}
