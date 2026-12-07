// CALL SITE: movement.cpp Movement::Run after EdgeStop, before Bhop -> JumpBug(pCommand, Pre);
#include "jump_common.h"

namespace
{
	using namespace MovementInternal;
	using namespace MovementInternal::Jump;

	struct JumpBugHit
	{
		float Fraction = 1.f;
		float Normal[3] = {};
		bool StartSolid = false;
	};

	bool JumpBugTrace(const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, JumpBugHit& hit)
	{
		const Vector3D bounds[2] = { mins, maxs };
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		if (const uintptr_t base = NativeJump::Base(); base && pawn && services)
			return NativeJump::Trace(base, services, pawn, &start, &end, bounds, hit.Fraction, hit.Normal, hit.StartSolid);

		CGameTrace trace{};
		if (!TrickCore::TraceHull("jumpbug", start, end, mins, maxs, trace))
			return false;
		hit.Fraction = trace.Fraction;
		hit.Normal[0] = trace.Normal.x;
		hit.Normal[1] = trace.Normal.y;
		hit.Normal[2] = trace.Normal.z;
		hit.StartSolid = trace.AllSolid;
		return true;
	}

	// the cmd's jump / duck edges out (the rest of each step stays), the duck pressed at 0 and let go at `when`, the jump let
	// go and pressed again there; the button words rebuilt from what the last cmd left held
	void PublishJumpBug(CUserCmd* pCommand, float when, uint64_t previous)
	{
		constexpr uint64_t mask = IN_JUMP | IN_DUCK;
		struct Pulse
		{
			uint64_t Button;
			bool Pressed;
			float When;
		};
		const Pulse pulse[] = { { IN_DUCK, true, 0.f }, { IN_DUCK, false, when }, { IN_JUMP, false, when }, { IN_JUMP, true, when } };

		TakeOver(pCommand, mask, false);
		for (const Pulse& step : pulse)
			AddStep(pCommand, step.Button, step.Pressed, step.When, 0.f, 0.f, true, false);

		uint64_t state1 = (pCommand->ButtonState.Value & ~mask) | (previous & mask);
		uint64_t state2 = pCommand->ButtonState.ValueChanged & ~mask;
		uint64_t state3 = pCommand->ButtonState.ValueScroll & ~mask;
		for (const Pulse& step : pulse)
		{
			const uint64_t changed = (state1 ^ (step.Pressed ? step.Button : 0)) & step.Button;
			state3 |= state2 & changed;
			state2 ^= changed;
			state1 ^= changed;
		}

		WriteButtonStates(pCommand, mask, state1, state2, state3);
		Record.StateMask |= mask;
		Record.State1 = (Record.State1 & ~mask) | (state1 & mask);
		Record.State2 = (Record.State2 & ~mask) | (state2 & mask);
		Record.State3 = (Record.State3 & ~mask) | (state3 & mask);
	}
}

namespace MovementInternal
{
	using namespace Jump;

	uint32_t JumpBugCommand = 0;

	void JumpBug(CUserCmd* pCommand, const PreState& pre)
	{
		JumpBugActive = false;

		static uint32_t resultCommand = 0;
		static float fallSpeed = 0.f;
		if (resultCommand == pCommand->CommandNumber)
		{
			resultCommand = 0;
			static ULONGLONG lastResult = 0;
			if (LogEvery(lastResult, 250))
				MESSAGE_INFO("[jump] jumpbug result: cmd %u starts %s, vz %.1f (fell at %.1f), speed %.1f", pCommand->CommandNumber,
					pre.OnGround ? "ON THE GROUND (no jump)" : "in the air", pre.Velocity.z, fallSpeed, Speed2D(pre.Velocity));
		}

		if (!GET_VARIABLE(g_variables.m_mv_jump_bug, bool) || !BindActive(g_variables.m_mv_jump_bug_key))
			return;

		if (EdgeBugActive)
			return;

		const uint64_t buttons = pCommand->ButtonState.Value;
		if (!(buttons & IN_JUMP) || pre.OnGround || pre.Velocity.z > 0.f)
			return;

		const bool holdingDuck = (buttons & IN_DUCK) != 0;

		// poses: standing / crouching (both on = every landing)
		const bool ducked = holdingDuck || pre.DuckAmount > 0.5f;
		if (ducked ? !GET_VARIABLE(g_variables.m_mv_jump_bug_crouching, bool) : !GET_VARIABLE(g_variables.m_mv_jump_bug_standing, bool))
			return;

		Vector3D maxs = pre.Maxs;
		Vector3D start = pre.Origin;
		if (holdingDuck && pre.DuckAmount > 0.f)
		{
			start.z -= (STANDING_HEIGHT - maxs.z) * 0.5f;
			maxs.z = STANDING_HEIGHT;
		}

		Vector3D velocity = pre.Velocity;
		velocity.z -= pre.GravityScale * pre.Gravity * (1.f / 64.f) * 0.5f;
		const Vector3D end(start.x + velocity.x / 64.f, start.y + velocity.y / 64.f, start.z + velocity.z / 64.f - 2.f);

		JumpBugHit hit;
		const float standable = ConVarFloat("sv_standable_normal", 0.7f);
		const bool traced = JumpBugTrace(start, end, pre.Mins, maxs, hit) && !hit.StartSolid && std::isfinite(hit.Fraction) && hit.Fraction > 0.f && hit.Fraction < 1.f &&
			std::isfinite(hit.Normal[2]);

		// the moment off the game's movement: the hull sweep runs 2 units past the tick, its fraction is no time (a hit past ~0.75
		// lands early next tick: the pulse went off in the air and its press spent the jump's spam window before the landing)
		const LandingTick& landing = FindLanding(pCommand);
		float when = 0.f;
		const char* how = "swept hull";
		if (landing.Trial)
		{
			// the trial is the game's own landing: the hull normal veto (walls hit falling along them, ramps < 0.985) is not asked
			if (!landing.Lands)
				return;

			if (!landing.Found)
			{
				static ULONGLONG lastMiss = 0;
				if (LogEvery(lastMiss, 250))
					MESSAGE_INFO("[jump] jumpbug miss: cmd %u lands, but %s (landed tick %d -> %d, next press allowed %.4f)", pCommand->CommandNumber, landing.How,
						landing.LandedBefore, landing.LandedAfter, landing.NextJumpFrac);
				return;
			}

			// the window came from a plain press; the cmd also ducks at 0 and unducks at `when`, which moves the hull's floor.
			// First slot from the window's start where the game jumps with the whole pulse in the tick
			// ponytail: 16 slots (1/4 tick) cap on trial runs; none jumps = the plain window's first slot, as before
			const int first = static_cast<int>(landing.When * 64.f + 0.5f);
			int slot = -1;
			TrialPlayer probe;
			for (int s = first; s <= (std::min)(first + 16, 63) && slot < 0; ++s)
				if (TrialJumpAt(pCommand, static_cast<float>(s) / 64.f, probe, true, true))
					slot = s;

			when = std::clamp(slot >= 0 ? static_cast<float>(slot) / 64.f : landing.When, 0.001f, 0.99f);
			how = slot == first ? landing.How : slot > first ? "trial pulse search (moved later)" : "trial: pulse never jumped, plain window";
		}
		else if (traced && hit.Normal[2] >= standable && hit.Normal[2] >= 0.985f) // floor: standable and flat
			when = std::clamp(hit.Fraction, 0.001f, 0.99f);
		else
		{
			static ULONGLONG lastSlope = 0;
			if (traced && LogEvery(lastSlope, 250))
				MESSAGE_INFO("[jump] jumpbug miss: cmd %u floor normal z %.3f < 0.985 (flat rule, no trial), hull hit %.4f", pCommand->CommandNumber, hit.Normal[2], hit.Fraction);
			return;
		}

		PublishJumpBug(pCommand, when, pre.HeldBefore);

		JumpBugActive = true;
		JumpBugCommand = pCommand->CommandNumber;
		resultCommand = pCommand->CommandNumber + 1;
		fallSpeed = pre.Velocity.z;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 250))
			MESSAGE_INFO("[jump] jumpbug: cmd %u %s lands at %.4f (%s; swept hull %.4f, normal z %.3f, held before %s%s) -> duck 0..%.4f, jump release + press at %.4f",
				pCommand->CommandNumber, ducked ? "crouching" : "standing", when, how, traced ? hit.Fraction : -1.f, traced ? hit.Normal[2] : -1.f,
				(pre.HeldBefore & IN_JUMP) ? "jump " : "", (pre.HeldBefore & IN_DUCK) ? "duck" : "", when, when);
	}
}
