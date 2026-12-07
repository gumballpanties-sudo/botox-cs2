// CALL SITE: movement.cpp Movement::Run after JumpBug -> Bhop(pCommand, Pre);
#include "jump_common.h"

namespace
{
	using namespace MovementInternal;
	using namespace MovementInternal::Jump;

	float Quantized(float when)
	{
		return std::nearbyint(when * 64.f) / 64.f;
	}

	bool HasButton(const CSubtickMoveStep* pStep)
	{
		return (pStep->CachedBits & MOVESTEP_BITS_BUTTON) && pStep->Buttons;
	}

	// room for `count` more steps within 32, merging plain analog steps outside the slots around `when`
	bool ReserveSteps(CUserCmd* pCommand, int count, float when)
	{
		auto& moves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		int size = SubtickStepCount(pCommand);
		if (size + count <= MAX_SUBTICK_STEPS)
			return true;
		if (!moves.pRep)
			return false;

		CSubtickMoveStep** elements = moves.pRep->tElements;
		for (int i = 0; i < size; ++i)
			if (!elements[i])
				return false;

		float before = 0.f, after = 1.f;
		for (int i = 0; i < size; ++i)
		{
			const float fraction = Quantized(elements[i]->When);
			if (fraction < when)
				before = (std::max)(before, fraction);
			else
				after = (std::min)(after, fraction);
		}

		const auto canMerge = [&](int i)
		{
			if (HasButton(elements[i]) || HasButton(elements[i + 1]))
				return false;
			const float fraction = Quantized(elements[i]->When);
			return fraction > 0.f && (fraction < before || fraction > after);
		};

		int available = MAX_SUBTICK_STEPS - size;
		for (int i = 1; i + 1 < size; ++i)
			if (canMerge(i))
				++available;
		if (available < count)
			return false;

		while (size + count > MAX_SUBTICK_STEPS)
		{
			int index = -1;
			for (int i = 1; i + 1 < size; ++i)
				if (canMerge(i) && (index == -1 || elements[i]->When > after))
					index = i;
			if (index == -1)
				return false;

			CSubtickMoveStep* pStep = elements[index];
			CSubtickMoveStep* pNext = elements[index + 1];
			pNext->SetBits(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA | MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA);
			pNext->AnalogForwardDelta += (pStep->CachedBits & MOVESTEP_BITS_ANALOG_FORWARD_DELTA) ? pStep->AnalogForwardDelta : 0.f;
			pNext->AnalogLeftDelta += (pStep->CachedBits & MOVESTEP_BITS_ANALOG_LEFT_DELTA) ? pStep->AnalogLeftDelta : 0.f;
			pNext->AnalogPitchDelta += (pStep->CachedBits & MOVESTEP_BITS_ANALOG_PITCH_DELTA) ? pStep->AnalogPitchDelta : 0.f;
			pNext->AnalogYawDelta += (pStep->CachedBits & MOVESTEP_BITS_ANALOG_YAW_DELTA) ? pStep->AnalogYawDelta : 0.f;
			for (int i = index; i + 1 < size; ++i)
				elements[i] = elements[i + 1];
			elements[--size] = pStep;
			moves.nCurrentSize = size;
		}
		return true;
	}

	// a step of ours in a 1/64 slot goes after the cmd's steps in that slot
	float GetWhen(CUserCmd* pCommand, float when)
	{
		auto& moves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!moves.pRep)
			return when;

		const float slot = Quantized(when);
		const int count = SubtickStepCount(pCommand);
		for (int i = 0; i < count; ++i)
		{
			const CSubtickMoveStep* pStep = moves.pRep->tElements[i];
			if (pStep && Quantized(pStep->When) == slot)
				when = (std::max)(when, pStep->When);
		}
		return when;
	}

	// 32 cap; the sort happens at the end of Movement::Run
	bool AddJumpStep(CUserCmd* pCommand, bool pressed, float when)
	{
		if (SubtickStepCount(pCommand) >= MAX_SUBTICK_STEPS)
			return false;
		return AddStep(pCommand, IN_JUMP, pressed, when, 0.f, 0.f, true, false) != nullptr;
	}

	// the jump timing as read off the trial of the cmd
	struct JumpTiming
	{
		bool Ground = false;     // on the ground at the tick's start
		bool Lands = false;      // starts in the air, ends on the ground
		bool Landed = false;     // last_landed_tick == tick after the cmd's movement (a press moment found)
		float LandedFrac = 0.f;
		float WindowFirst = -1.f, WindowLast = -1.f; // the trial's presses that jump (log)
		float NextJumpFrac = 0.f; // the first moment of the tick a press is past sv_jump_spam_penalty_time
		const char* Source = "";
	};

	bool ReadJumpTiming(CUserCmd* pCommand, const PreState& pre, JumpTiming& out)
	{
		out = JumpTiming{};
		const LandingTick& tick = FindLanding(pCommand);
		if (tick.Trial)
		{
			out.Ground = tick.StartGround;
			out.Lands = tick.Lands;
			out.Landed = tick.Found;
			out.LandedFrac = tick.Center;
			out.WindowFirst = tick.When;
			out.WindowLast = tick.Last;
			out.NextJumpFrac = tick.NextJumpFrac;
			out.Source = tick.Found ? tick.How : "trial";
			return true;
		}

		// ponytail: trial unavailable: the hull trace + our own press record
		Landing landing;
		out.Ground = pre.OnGround;
		out.Landed = !pre.OnGround && PredictLanding(pre, false, landing);
		out.Lands = out.Landed;
		out.LandedFrac = landing.Fraction;
		out.NextJumpFrac = SpamFree(pCommand->CommandNumber);
		out.Source = "trace";
		return true;
	}

	uint32_t BunnyHopCommand = 0;
}

namespace MovementInternal
{
	using namespace Jump;

	uint32_t BhopPressCommand = 0;

	// the game's jump steps go, the held jump stays held
	void Bhop(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_bhop, bool))
			return;

		const uint32_t command = pCommand->CommandNumber;

		static uint32_t resultCommand = 0;
		static float pressSpeed = 0.f;
		static bool pressGround = false;
		if (resultCommand == command)
		{
			resultCommand = 0;
			static ULONGLONG lastResult = 0;
			if (LogEvery(lastResult, 250))
				MESSAGE_INFO("[jump] bhop result: cmd %u after a %s press starts %s, vz %.1f, speed %.1f -> %.1f", command, pressGround ? "ground start" : "landing tick",
					pre.OnGround ? "ON THE GROUND (no jump)" : "in the air", pre.Velocity.z, pressSpeed, Speed2D(pre.Velocity));
		}

		if (ConVarBool("sv_autobunnyhopping"))
			return;

		// a ladder's jump is its own (holding jump on it must stay a ladder jump)
		if (!(pre.Buttons & IN_JUMP) || DelayHopCommand == command || MoveTypeNow() != MOVETYPE_WALK)
			return;

		// jumpbug / edgebug / pixelsurf / texturebug own the cmd, or an edge / ladder jump pressed in it
		if (JumpBugActive || EdgeBugActive || PixelSurfActive || TextureBugActive || JumpPressCommand == command || BunnyHopCommand == command)
			return;

		TakeOver(pCommand, IN_JUMP, false);

		JumpTiming timing;
		ReadJumpTiming(pCommand, pre, timing);

		float when = 0.f;
		if (timing.Ground)
			when = 0.f;
		else if (timing.Landed)
			when = timing.LandedFrac;
		else
		{
			if (timing.Lands)
			{
				static ULONGLONG lastNoPress = 0;
				if (LogEvery(lastNoPress, 250))
					MESSAGE_INFO("[jump] bhop miss: cmd %u ends on the ground, no press in it jumps (next allowed %.4f, %s)", command, timing.NextJumpFrac, timing.Source);
			}
			return;
		}

		if (when < 0.f || when >= 1.f || timing.NextJumpFrac >= 1.f)
		{
			static ULONGLONG lastSpam = 0;
			if (LogEvery(lastSpam, 1000))
				MESSAGE_INFO("[jump] bhop miss: cmd %u %s at %.4f, next press allowed at %.4f (%s)", command, timing.Ground ? "on the ground" : "lands", when,
					timing.NextJumpFrac, timing.Source);
			return;
		}

		// legit: ~15% of the landings left out on purpose, rolled once per landing (a miss in the air tick = the ground tick
		// presses at its start, a late hop)
		static uint32_t legitRollCommand = 0;
		if (GET_VARIABLE(g_variables.m_mv_bhop_legit, bool) && legitRollCommand + 1 != command)
		{
			legitRollCommand = command;
			static uint32_t rngState = 0xDEADBEEFu;
			rngState ^= rngState << 13;
			rngState ^= rngState >> 17;
			rngState ^= rngState << 5;
			if ((rngState % 100u) < 15u)
			{
				static ULONGLONG lastMiss = 0;
				if (LogEvery(lastMiss, 1000))
					MESSAGE_INFO("[jump] bhop: cmd %u legit miss on purpose", command);
				return;
			}
		}

		if (!ReserveSteps(pCommand, 2, when))
			return;

		when = GetWhen(pCommand, (std::max)(when, timing.NextJumpFrac));
		if (!AddJumpStep(pCommand, false, when) || !AddJumpStep(pCommand, true, when))
			return;

		BunnyHopCommand = command;
		Hop.PressCommand = command;
		Hop.PressWhen = when;
		BhopPressCommand = command;
		NoteJumpPress(command, when);
		resultCommand = command + 1;
		pressSpeed = Speed2D(pre.Velocity);
		pressGround = timing.Ground;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 250))
			MESSAGE_INFO("[jump] bhop: cmd %u %s -> jump release + press at %.4f (window %.4f..%.4f, next allowed %.4f, %s; speed %.1f, vz %.1f)", command,
				timing.Ground ? "on the ground at the start" : "lands in the tick", when, timing.WindowFirst, timing.WindowLast, timing.NextJumpFrac, timing.Source,
				Speed2D(pre.Velocity), pre.Velocity.z);
	}
}
