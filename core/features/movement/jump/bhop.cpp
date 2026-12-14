// CALL SITE: movement.cpp Movement::Run after JumpBug -> Bhop(pCommand, Pre);
#include "jump_common.h"
#include "../../prediction/prediction.h"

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
	uint32_t LandingDuckCommand = 0; // the last cmd our landing duck was held in
	int LandingDuckCount = 0;

	// game (0xb03e00): a press in the bhop window hops on the landing only if the landed 2D speed (after the landing clip: a
	// prop edge / slope eats it, log 12-08 277.9 -> 43.8) is over the step's max speed, else a tick late. Trial never records
	// the landing, so it skips that rule = says the press jumps. Ducked max speed = x0.34; in the air the duck is full at once
	// (feet lift, the landing moves), so the landing is searched again with it
	bool LandingDuck(CUserCmd* pCommand, const PreState& pre)
	{
		const uint32_t command = pCommand->CommandNumber;
		if (!GET_VARIABLE(g_variables.m_mv_bhop_landing_duck, bool) || (pre.Buttons & IN_DUCK) || (Record.TakenButtons & IN_DUCK))
		{
			LandingDuckCommand = 0;
			return false;
		}

		// held until the hop is taken (rising) or 16 cmds
		if (LandingDuckCommand && LandingDuckCommand + 1 == command)
		{
			if ((!pre.OnGround && pre.Velocity.z > 0.f) || ++LandingDuckCount > 16)
			{
				LandingDuckCommand = 0;
				return false;
			}
			TakeOver(pCommand, IN_DUCK, false);
			HoldRecorded(pCommand, IN_DUCK, false);
			ForgetLanding();
			LandingDuckCommand = command;
			return true;
		}
		LandingDuckCommand = 0;

		if (pre.OnGround || pre.DuckAmount > 0.f)
			return false;

		const LandingTick& tick = FindLanding(pCommand);
		if (!tick.Trial || !tick.Lands || !tick.Found)
			return false;

		// the landing step's max speed (0xb05450): weapon x landing penalty^2 x stamina
		// ponytail: velocity modifier (tagging) + walk left out, add if a log shows them
		const float vz = pre.Velocity.z - pre.Gravity * pre.GravityScale * tick.When * TICK_INTERVAL;
		const float landing = std::fminf(1.f, std::fmaxf(0.2f, 1.f + vz * 0.0005f));
		float maxSpeed = std::fminf(260.f, WeaponMaxSpeed(pre.MaxSpeed)) * landing * landing;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = pawn ? TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		const float stamina = services ? TrickCore::Read<float>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_flStamina"), 0.f) : 0.f;
		if (stamina > 0.f && std::isfinite(stamina))
		{
			const float left = std::fminf(1.f, std::fmaxf(0.f, 1.f - stamina / 100.f));
			maxSpeed *= left * left;
		}

		const bool late = tick.AfterSpeed <= maxSpeed;
		const bool fixable = tick.AfterSpeed > maxSpeed * 0.34f;
		if (!late || !fixable)
		{
			static ULONGLONG lastSkip = 0;
			if (late && LogEvery(lastSkip, 250))
				MESSAGE_INFO("[jump] bhop landing duck: cmd %u late hop, duck can't save it (landed %.1f <= ducked max %.1f)", command, tick.AfterSpeed, maxSpeed * 0.34f);
			return false;
		}

		TakeOver(pCommand, IN_DUCK, false);
		AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		HoldRecorded(pCommand, IN_DUCK, true);
		SortSubtickSteps(pCommand);
		ForgetLanding();
		LandingDuckCommand = command;
		LandingDuckCount = 0;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 250))
			MESSAGE_INFO("[jump] bhop landing duck: cmd %u landed %.1f <= max %.1f (landing vz %.1f, stamina %.1f) -> duck at 0, held to take off", command,
				tick.AfterSpeed, maxSpeed, vz, stamina);
		return true;
	}

	// A cmd late to the server runs there as a copy of the last one without its presses (prediction.cpp NetClient): the hop
	// pressed in it never happens, we fly on predicted until the correction lands us a few ticks late. A press counts up to a
	// tick after the landing, so the next cmd presses again at its start. Here (and on the server when the hop ran) we are
	// rising then: an air press, nothing happens. Not NoteJumpPress: long / mini jump would duck on it
	void RepressHop(CUserCmd* pCommand, const PreState& pre)
	{
		const uint32_t command = pCommand->CommandNumber;
		const uint32_t hop = command - 1;
		if ((BunnyHopCommand != hop && JumpBugCommand != hop) || Prediction::HopRepressCommand == command)
			return;
		// vz over 140: the game cannot put us on the ground this tick, so the press stays an air press here
		if (!(pre.Buttons & IN_JUMP) || pre.OnGround || pre.Velocity.z <= 140.f || MoveTypeNow() != MovementInternal::MOVETYPE_WALK || JumpPressCommand == command)
			return;

		TakeOver(pCommand, IN_JUMP, false);
		if (!ReserveSteps(pCommand, 2, 0.f))
			return;
		const float when = GetWhen(pCommand, 0.f);
		if (!AddJumpStep(pCommand, false, when) || !AddJumpStep(pCommand, true, when))
			return;
		Prediction::HopRepressCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[jump] hop press again: cmd %u at %.4f after the %s of cmd %u (vz %.1f here: air press; on the server a lost hop still jumps)", command, when,
				BunnyHopCommand == hop ? "bhop" : "jumpbug", hop, pre.Velocity.z);
	}

	// 12-13 online: 0 bhop lines in 129 takeoffs, menu off or the server autohops? Silent gates name themselves.
	void SkipLog(uint32_t command, const PreState& pre, const char* gate)
	{
		static ULONGLONG lastLog = 0;
		if (pre.OnGround && (pre.Buttons & IN_JUMP) && LogEvery(lastLog, 2000))
			MESSAGE_INFO("[jump] bhop skipped: cmd %u on the ground, jump held: %s (sv_autobunnyhopping %d, sv_enablebunnyhopping %d)", command, gate,
				ConVarBool("sv_autobunnyhopping") ? 1 : 0, ConVarBool("sv_enablebunnyhopping") ? 1 : 0);
	}
}

namespace MovementInternal
{
	using namespace Jump;

	uint32_t BhopPressCommand = 0;

	// the game's jump steps go, the held jump stays held
	void Bhop(CUserCmd* pCommand, const PreState& pre)
	{
		RepressHop(pCommand, pre);
		const uint32_t command = pCommand->CommandNumber;
		// auto bounce owes a jump on its landing: pressed here with the bhop's timing, jump held or not, bhop on or not
		const bool bounceJump = AutoBounceJumpCommand == command;
		if (!GET_VARIABLE(g_variables.m_mv_bhop, bool) && !bounceJump)
		{
			SkipLog(command, pre, "bunny hop off in the menu");
			return;
		}

		static uint32_t resultCommand = 0;
		static float pressSpeed = 0.f;
		static bool pressGround = false;
		static bool pressDucked = false;
		if (resultCommand == command)
		{
			resultCommand = 0;
			static ULONGLONG lastResult = 0;
			if (LogEvery(lastResult, 250))
				MESSAGE_INFO("[jump] bhop result: cmd %u after a %s press starts %s, vz %.1f, speed %.1f -> %.1f%s", command, pressGround ? "ground start" : "landing tick",
					pre.OnGround ? "ON THE GROUND (no jump)" : "in the air", pre.Velocity.z, pressSpeed, Speed2D(pre.Velocity), pressDucked ? ", landing duck" : "");
		}

		// 12-13 online: held jump after a ride that dropped it = server autohopped, our prediction stayed on the ground (6 of 18
		// landings). The game hops on per-step held jump, rebuilt unlike on the server; our release + press is the same on both.
		const bool autohop = ConVarBool("sv_autobunnyhopping");

		// a ladder's jump is its own (holding jump on it must stay a ladder jump)
		if (!((pre.Buttons & IN_JUMP) || bounceJump) || DelayHopCommand == command || MoveTypeNow() != MOVETYPE_WALK)
		{
			SkipLog(command, pre, DelayHopCommand == command ? "delay hop owns the jump" : "not walking");
			return;
		}

		// jumpbug / edgebug / pixelsurf / texturebug own the cmd, or an edge / ladder jump pressed in it
		if (JumpBugActive || EdgeBugActive || PixelSurfActive || TextureBugActive || JumpPressCommand == command || BunnyHopCommand == command)
		{
			SkipLog(command, pre, JumpBugActive ? "jumpbug owns the cmd" : EdgeBugActive ? "edgebug owns the cmd" : PixelSurfActive ? "pixelsurf owns the cmd" :
				TextureBugActive ? "texturebug owns the cmd" : JumpPressCommand == command ? "an edge / ladder jump pressed in it" : "pressed already");
			return;
		}

		TakeOver(pCommand, IN_JUMP, false);
		const bool landingDuck = LandingDuck(pCommand, pre);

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

		// hit chance: rolled once per landing (a miss in the air tick = the ground tick presses at its start, a late hop)
		static uint32_t legitRollCommand = 0;
		const int hitChance = GET_VARIABLE(g_variables.m_mv_bhop_hit_chance, int);
		if (!autohop && !bounceJump && hitChance < 100 && legitRollCommand + 1 != command)
		{
			legitRollCommand = command;
			static uint32_t rngState = 0xDEADBEEFu;
			rngState ^= rngState << 13;
			rngState ^= rngState >> 17;
			rngState ^= rngState << 5;
			if (static_cast<int>(rngState % 100u) >= hitChance)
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
		// the bounce's jump with jump not held: a tap (press + let go, the edge jump's), else release + press of the held one
		const bool tap = bounceJump && !(pre.Buttons & IN_JUMP);
		if (tap ? (!AddJumpStep(pCommand, true, when) || !AddJumpStep(pCommand, false, when)) : (!AddJumpStep(pCommand, false, when) || !AddJumpStep(pCommand, true, when)))
			return;
		if (tap)
			DropRecorded(pCommand, IN_JUMP, true);

		BunnyHopCommand = command;
		Prediction::HopCommand = command;
		Hop.PressCommand = command;
		Hop.PressWhen = when;
		BhopPressCommand = command;
		NoteJumpPress(command, when);
		resultCommand = command + 1;
		pressSpeed = Speed2D(pre.Velocity);
		pressGround = timing.Ground;
		pressDucked = landingDuck;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 250))
			MESSAGE_INFO("[jump] bhop: cmd %u %s -> jump release + press at %.4f (window %.4f..%.4f, next allowed %.4f, %s; speed %.1f, vz %.1f%s)", command,
				timing.Ground ? "on the ground at the start" : "lands in the tick", when, timing.WindowFirst, timing.WindowLast, timing.NextJumpFrac, timing.Source,
				Speed2D(pre.Velocity), pre.Velocity.z, autohop ? ", server autohops too" : "");
	}
}
