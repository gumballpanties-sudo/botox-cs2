// CALL SITE: movement.cpp Movement::Run after EdgeStop, before Bhop (solace order) -> JumpBug(pCommand, Pre);
// CALL SITE: movement.cpp Movement::Run after JumpBug (solace order) -> Bhop(pCommand, Pre);
// bhop + jumpbug: Mori-cs2 CMovement\bunnyhop.h + velocity_jumpbug(_native).h + CPrediction\jump_timing.cpp, 1:1 on botox's
// trial (RunCommandTrial = mori predict_jump). interium's long jump / crouch bug, murky's mini jump
#include "velocity_movement.h"
#include "solace_common.h"
#include "../../config/variables.h"

#include <cstring>

namespace
{
	using namespace MovementInternal;

	// CS2's modern jump (client 0xb03e00 / 0xb04430, read in Mori's physics port): a press counts from a quarter tick before
	// the landing to a tick after it (jumping with the landing's speed), a press within sv_jump_spam_penalty_time of the last
	// one is spam and does nothing
	struct HopState
	{
		uint32_t PressCommand = 0; // our last press
		float PressWhen = 0.f;
	};
	HopState Hop;

	bool Ducked(const PreState& pre)
	{
		return (pre.Buttons & IN_DUCK) || pre.DuckAmount > 0.5f;
	}

	// the first moment of this cmd's tick a press of ours is not spam (1 = none in this tick)
	float SpamFree(uint32_t command)
	{
		if (!Hop.PressCommand || command < Hop.PressCommand || command - Hop.PressCommand > 8)
			return 0.f;

		const float penalty = ConVarFloat("sv_jump_spam_penalty_time", TICK_INTERVAL) / TICK_INTERVAL;
		const float need = penalty - (static_cast<float>(command - Hop.PressCommand) - Hop.PressWhen);
		if (need < 0.f)
			return 0.f;

		return std::fminf((std::floor(need * 64.f) + 1.f) / 64.f, 1.f);
	}

	// a jump tapped at `when` (interium DoLandingJump: pressed and let go at the same moment, the jump is not left held)
	void TapJump(CUserCmd* pCommand, float when)
	{
		TakeOver(pCommand, IN_JUMP, false);
		ReleaseButton(pCommand, IN_JUMP);
		Record.StripJump = true;
		AddButtonStep(pCommand, IN_JUMP, true, when);
		AddButtonStep(pCommand, IN_JUMP, false, when);
		DropRecorded(pCommand, IN_JUMP, true);
	}

	// the hull swept along this tick (or `seconds`), standing / ducked as the player is, then the three quarters of it (murky
	// 0x18025c010: a hull hanging over an edge hits the edge's side first, a quarter finds the floor under it)
	bool LandingTrace(const PreState& pre, bool holdingDuck, float seconds, Landing& out)
	{
		if (pre.Velocity.z > 0.f)
			return false;

		Vector3D mins = pre.Mins;
		Vector3D maxs = pre.Maxs;
		Vector3D traceOrigin = pre.Origin;
		if (holdingDuck && pre.DuckAmount > 0.f)
		{
			const float duckHullDiff = STANDING_HEIGHT - maxs.z;
			traceOrigin.z -= duckHullDiff * 0.5f;
			maxs.z = STANDING_HEIGHT;
		}

		const float standable = ConVarFloat("sv_standable_normal", 0.7f);

		Vector3D velocity = pre.Velocity;
		velocity.z -= (pre.GravityScale * pre.Gravity * seconds) * 0.5f;

		const Vector3D traceStart = traceOrigin;
		Vector3D traceEnd = traceOrigin + velocity * seconds;
		traceEnd.z -= 2.f;

		const Vector3D shapes[4][2] = {
			{ mins, maxs },
			{ Vector3D(0.f, 0.f, mins.z), maxs },
			{ Vector3D(mins.x, 0.f, mins.z), Vector3D(0.f, maxs.y, maxs.z) },
			{ Vector3D(0.f, mins.y, mins.z), Vector3D(maxs.x, 0.f, maxs.z) },
		};

		for (const auto& shape : shapes)
		{
			CGameTrace trace{};
			if (!TimedTraceHull("velocity landing", traceStart, traceEnd, shape[0], shape[1], &trace))
				continue;

			if (trace.Fraction >= 1.f || trace.Normal.z < standable || trace.AllSolid)
				continue;

			// touching already: the landing is at the start of the tick
			out.Fraction = std::fmaxf(trace.Fraction, 0.f) * seconds / TICK_INTERVAL;
			out.Normal = trace.Normal;
			out.Position = trace.Position;
			out.End = traceStart + (traceEnd - traceStart) * trace.Fraction;
			out.Velocity = velocity;
			out.TraceOrigin = traceOrigin;
			out.Mins = mins;
			out.Maxs = maxs;
			return true;
		}

		return false;
	}

	bool JumpThisCommand(CUserCmd* pCommand, const PreState& pre, float& when, const char*& source)
	{
		if (JumpPressCommand == pCommand->CommandNumber)
		{
			when = JumpPressWhen;
			source = "ours";
			return true;
		}

		if (pre.OnGround && GameJumpPress(pCommand, when))
		{
			source = "your +jump";
			return true;
		}

		return false;
	}

	bool OtherOwnsTick()
	{
		return RideOwnsTick(Record.Command);
	}

	// the owner is a risebug / head surf / texturebug ride going on: it writes its own duck after us if it wants one, so a duck
	// held last cmd stays (let go mid ride = an unduck mid climb); jumpbug / edgebug / pixelsurf write the duck themselves
	bool RideKeepsDuck(uint32_t command)
	{
		return RunHeld && !JumpBugActive && JumpBugCommand != command && !EdgeBugActive && !PixelSurfActive && !PixelRecodeActive;
	}

	// the cmds of the last long / mini jump (their duck after it)
	uint32_t LongDuck = 0;
	uint32_t MiniDuck = 0;

	// a duck pressed at the jump's moment, run before the jump (the game runs steps of one moment in their order: ducked
	// first = a ducked jump). Ours: the duck goes before our jump steps; your +jump (interium's way): the game's jump steps
	// out, the duck, then the jump pressed again at the same moment
	void DuckAtJump(CUserCmd* pCommand, float when, bool ours)
	{
		TakeOver(pCommand, IN_DUCK, false);
		if (ours)
		{
			AddButtonStep(pCommand, IN_DUCK, true, when);
			PutBeforeJump(pCommand);
			return;
		}

		TakeOver(pCommand, IN_JUMP, false);
		AddButtonStep(pCommand, IN_DUCK, true, when);
		AddButtonStep(pCommand, IN_JUMP, true, when);
	}

	// ---- mori native contract: client.dll build 14201 (CPrediction\native_contract.h, velocity_jumpbug_native.h,
	// jump_timing.cpp). Another build: jumpbug falls back to SolacePort::TraceHull, the jump time to the raw tick base ----
	namespace MoriNative
	{
		constexpr uint32_t TIMESTAMP = 0x6b04b843;
		constexpr uint32_t IMAGE_SIZE = 0x2996000;
		constexpr uint32_t CODEVIEW = 0x1f94fec;
		constexpr uint32_t MOVEMENT_TABLE = 0x1c11968;
		constexpr unsigned char BUILD_ID[24] = { 0x52,0x53,0x44,0x53,0xb8,0x8b,0x9b,0x41,0xe2,0x78,0x68,0x48,0x8a,0x21,0x18,0x1a,0xbc,0x98,0x43,0x49,0x3f,0x00,0x00,0x00 };

		struct Function
		{
			uint32_t Rva;
			unsigned char Bytes[16];
		};
		// movement filter(pawn, mask, 11), TracePlayerBBox on services + 0x7b0, GetTraceMask, the world-group tick conversion
		constexpr Function FILTER{ 0x8bdac0, { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x0f } };
		constexpr Function HULL{ 0x8e0b20, { 0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x48,0x8d,0xac } };
		constexpr Function MASK{ 0x8e11e0, { 0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x83,0x79,0x38,0x00,0x48,0x8b,0xd9,0x75,0x05 } };
		constexpr Function FROM_GLOBAL{ 0x75a720, { 0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0x45,0x85,0xc0,0x74,0x0b,0x89,0x11 } };
		constexpr Function FUNCTIONS[] = { FILTER, HULL, MASK, FROM_GLOBAL };

		uintptr_t Identify()
		{
			__try
			{
				const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"client.dll"));
				if (!base)
					return 0;

				const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
				const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
				if (dos->e_magic != IMAGE_DOS_SIGNATURE || pe->Signature != IMAGE_NT_SIGNATURE || pe->FileHeader.TimeDateStamp != TIMESTAMP ||
					pe->OptionalHeader.SizeOfImage != IMAGE_SIZE || std::memcmp(reinterpret_cast<const void*>(base + CODEVIEW), BUILD_ID, sizeof(BUILD_ID)))
					return 0;

				for (const Function& fn : FUNCTIONS)
					if (std::memcmp(reinterpret_cast<const void*>(base + fn.Rva), fn.Bytes, sizeof(fn.Bytes)))
						return 0;

				return base;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return 0;
			}
		}

		uintptr_t Base()
		{
			static const uintptr_t base = []
			{
				const uintptr_t found = Identify();
				MESSAGE_INFO("[jump] mori native contract (client.dll 14201): %s", found ? "matches" : "NOT this build, jumpbug on the solace trace, bhop jump time on the raw tick");
				return found;
			}();
			return base;
		}

		bool Trace(uintptr_t base, uintptr_t movement, uintptr_t pawn, const Vector3D* start, const Vector3D* end, const Vector3D* bounds, float& fraction, float normal[3], bool& startSolid)
		{
			__try
			{
				if (*reinterpret_cast<uintptr_t*>(movement) != base + MOVEMENT_TABLE || *reinterpret_cast<uintptr_t*>(movement + 0x38) != pawn)
					return false;

				alignas(16) unsigned char filter[0x48]{};
				alignas(16) unsigned char result[0x110]{};
				const uint64_t mask = reinterpret_cast<uint64_t (*)(void*)>(base + MASK.Rva)(reinterpret_cast<void*>(movement));
				reinterpret_cast<void (*)(void*, void*, uint64_t, int)>(base + FILTER.Rva)(filter, reinterpret_cast<void*>(pawn), mask, 11);
				reinterpret_cast<void (*)(void*, void*, const Vector3D*, const Vector3D*, const Vector3D*, void*)>(base + HULL.Rva)(
					reinterpret_cast<void*>(movement + 0x7b0), result, start, end, bounds, filter);
				std::memcpy(&fraction, result + 0xac, 4);
				std::memcpy(normal, result + 0x90, 12);
				std::memcpy(&startSolid, result + 0xbb, 1);
				return std::isfinite(fraction) && fraction >= 0.f && fraction <= 1.f && std::isfinite(normal[0]) && std::isfinite(normal[1]) && std::isfinite(normal[2]);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}

		bool FromGlobal(uintptr_t base, int tick, uint32_t group, int& out)
		{
			__try
			{
				reinterpret_cast<int* (*)(int*, int, uint32_t)>(base + FROM_GLOBAL.Rva)(&out, tick, group);
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
	}

	// ---- mori bunnyhop.h (Reverie GetSubtickWhen / ReserveSubtickMoveSteps / PressJump / BunnyHop) ----

	float Quantized(float when)
	{
		return std::nearbyint(when * 64.f) / 64.f;
	}

	bool HasButton(const CSubtickMoveStep* pStep)
	{
		return (pStep->CachedBits & MOVESTEP_BITS_BUTTON) && pStep->Buttons;
	}

	// bhop::reserve: room for `count` more steps within 32, merging plain analog steps outside the slots around `when`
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

	// bhop::get_when: a step of ours in a 1/64 slot goes after the cmd's steps in that slot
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

	// bhop::add (32 cap); the sort happens at the end of Movement::Run
	bool AddJumpStep(CUserCmd* pCommand, bool pressed, float when)
	{
		if (SubtickStepCount(pCommand) >= MAX_SUBTICK_STEPS)
			return false;
		return AddStep(pCommand, IN_JUMP, pressed, when, 0.f, 0.f, true, false) != nullptr;
	}

	// mori prediction::JumpTiming, as read off botox's trial of the cmd (mori predict_jump)
	struct JumpTiming
	{
		bool Ground = false;     // ground_tick == tick && ground_frac == 0: on the ground at the tick's start
		bool Lands = false;      // starts in the air, ends on the ground
		bool Landed = false;     // last_landed_tick == tick after the cmd's movement (a press moment found)
		float LandedFrac = 0.f;
		float WindowFirst = -1.f, WindowLast = -1.f; // the trial's presses that jump (log)
		float NextJumpFrac = 0.f; // the first moment of the tick a press is past sv_jump_spam_penalty_time
		const char* Source = "";
	};

	// jump_timing.cpp, Reverie UpdateJumpTime with its world-group tick conversion
	float NextJumpFrac(const MovementInternal::TrialPlayer& start)
	{
		if (!start.HasJumpPress)
			return 0.f;

		int tick = start.TickBase;
		const uintptr_t base = MoriNative::Base();
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t identity = SolacePort::Read<uintptr_t>(pawn, SolacePort::Field("CEntityInstance", "m_pEntity"), 0);
		if (base && identity)
		{
			int converted = 0;
			if (MoriNative::FromGlobal(base, tick, SolacePort::Read<uint32_t>(identity, 0x38, 0), converted))
				tick = converted;
		}

		const float penalty = ConVarFloat("sv_jump_spam_penalty_time", TICK_INTERVAL);
		const float fraction = static_cast<float>(start.JumpPressTick - tick) + start.JumpPressFrac + penalty * 64.f;
		const float next = (std::max)(0.f, (std::floor(fraction * 64.f) + 1.f) / 64.f);
		return std::isfinite(next) ? next : 0.f;
	}

	// this cmd's landing off the game's movement. Mori reads m_nLastLandedTick after its run or the moment its SetGroundEntity
	// hook saw; botox's trial leaves m_nLastLandedTick alone (log 12-03: no landing tick found in 100+ hops, every hop paid a
	// ground tick), so a tick that starts in the air and ends on the ground is searched: the first 1/64 where letting go of
	// the held jump and pressing it again jumps (edge jump's search). Once per cmd: jumpbug and bhop share it, later passes too
	struct LandingTick
	{
		uint32_t Command = 0;
		bool Trial = false;
		bool StartGround = false;
		bool Lands = false; // starts in the air, ends on the ground (or a landing recorded)
		bool Found = false; // a press in the tick jumps, first at When
		float When = 1.f;
		float Last = 1.f;   // the last press of the window that still jumps
		float Center = 1.f; // mori presses at m_flLastLandedFrac = the window's middle; the window's first slot is its edge
		float NextJumpFrac = 0.f;
		int LandedBefore = 0, LandedAfter = 0;
		float LandedFrac = 0.f;
		const char* How = "";
	};

	const LandingTick& FindLanding(CUserCmd* pCommand)
	{
		static LandingTick cache;
		if (cache.Command == pCommand->CommandNumber)
			return cache;

		cache = LandingTick{};
		cache.Command = pCommand->CommandNumber;

		MovementInternal::TrialPlayer start, after;
		if (!MovementInternal::TrialTick(pCommand, start, after))
			return cache;

		cache.Trial = true;
		cache.StartGround = (start.Flags & FL_ONGROUND) != 0;
		cache.NextJumpFrac = NextJumpFrac(start);
		cache.LandedBefore = start.LandedTick;
		cache.LandedAfter = after.LandedTick;
		cache.LandedFrac = after.LandedFrac;

		const bool recorded = after.HasLanded && (after.LandedTick != start.LandedTick || after.LandedFrac != start.LandedFrac);
		cache.Lands = !cache.StartGround && (recorded || (after.Flags & FL_ONGROUND));
		if (!cache.Lands)
			return cache;

		if (recorded && after.LandedFrac >= 0.f && after.LandedFrac < 1.f)
		{
			cache.Found = true;
			cache.When = cache.Last = cache.Center = after.LandedFrac;
			cache.How = "trial landed frac";
			return cache;
		}

		MovementInternal::TrialPlayer probe;
		if (!MovementInternal::TrialJumpAt(pCommand, 63.f / 64.f, probe, true))
		{
			cache.How = "trial: no press in the tick jumps";
			return cache;
		}

		int lo = -1, hi = 63;
		while (hi - lo > 1)
		{
			const int mid = (lo + hi) / 2;
			if (MovementInternal::TrialJumpAt(pCommand, static_cast<float>(mid) / 64.f, probe, true))
				hi = mid;
			else
				lo = mid;
		}

		// the window's last slot: a press past landing + half sv bhop window pays a ground tick (mori physics 0xb03e00)
		int first = hi, last = 63;
		if (!MovementInternal::TrialJumpAt(pCommand, 63.f / 64.f, probe, true))
		{
			// ponytail: assumes the jumping presses are one run of slots [first, last]
			lo = first;
			hi = 63;
			while (hi - lo > 1)
			{
				const int mid = (lo + hi) / 2;
				if (MovementInternal::TrialJumpAt(pCommand, static_cast<float>(mid) / 64.f, probe, true))
					lo = mid;
				else
					hi = mid;
			}
			last = lo;
		}

		cache.Found = true;
		cache.When = static_cast<float>(first) / 64.f;
		cache.Last = static_cast<float>(last) / 64.f;
		const int center = (first + last) / 2;
		const bool centerJumps = center == first || center == last || MovementInternal::TrialJumpAt(pCommand, static_cast<float>(center) / 64.f, probe, true);
		cache.Center = static_cast<float>(centerJumps ? center : first) / 64.f;
		cache.How = centerJumps ? "trial search" : "trial search (center missed, first)";
		return cache;
	}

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

		// ponytail: trial unavailable (mori has no bhop then): the hull trace + our own press record
		Landing landing;
		out.Ground = pre.OnGround;
		out.Landed = !pre.OnGround && PredictLanding(pre, false, landing);
		out.Lands = out.Landed;
		out.LandedFrac = landing.Fraction;
		out.NextJumpFrac = SpamFree(pCommand->CommandNumber);
		out.Source = "trace";
		return true;
	}

	uint32_t BunnyHopCommand = 0; // mori bunny_hop_command

	// ---- mori velocity_jumpbug.h ----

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
		const uintptr_t services = SolacePort::Read<uintptr_t>(pawn, SolacePort::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		if (const uintptr_t base = MoriNative::Base(); base && pawn && services)
			return MoriNative::Trace(base, services, pawn, &start, &end, bounds, hit.Fraction, hit.Normal, hit.StartSolid);

		CGameTrace trace{};
		if (!SolacePort::TraceHull("jumpbug", start, end, mins, maxs, trace))
			return false;
		hit.Fraction = trace.Fraction;
		hit.Normal[0] = trace.Normal.x;
		hit.Normal[1] = trace.Normal.y;
		hit.Normal[2] = trace.Normal.z;
		hit.StartSolid = trace.AllSolid;
		return true;
	}

	// velocity_jb::detail::publish: the cmd's jump / duck edges out (the rest of each step stays), the duck pressed at 0 and
	// let go at `when`, the jump let go and pressed again there; the button words rebuilt from what the last cmd left held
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
	bool LandingJumpAt(CUserCmd* pCommand, float& when)
	{
		const LandingTick& landing = FindLanding(pCommand);
		if (!landing.Trial || !landing.Lands || !landing.Found)
			return false;
		when = landing.When;
		return true;
	}

	uint32_t BhopPressCommand = 0;
	float BhopPressWhen = 1.f;
	uint32_t LongJumpCommand = 0;
	uint32_t MiniJumpCommand = 0;
	uint32_t JumpBugCommand = 0;
	uint32_t CrouchBugCommand = 0;
	uint32_t DelayHopCommand = 0;
	uint32_t AirDuckCommand = 0;
	uint32_t AutoDuckCommand = 0;

	bool PredictLanding(const PreState& pre, bool holdingDuck, Landing& out)
	{
		return LandingTrace(pre, holdingDuck, TICK_INTERVAL, out) && out.Fraction > 0.f && out.Fraction < 1.f;
	}

	// mori velocity_jb::Controller::run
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

		if (!GET_VARIABLE(g_variables.m_mv_jump_bug, bool) || !VelocityKey(g_variables.m_mv_jump_bug_key))
			return;

		if (EdgeBugActive)
			return;

		const uint64_t buttons = pCommand->ButtonState.Value;
		if (!(buttons & IN_JUMP) || pre.OnGround || pre.Velocity.z > 0.f)
			return;

		const bool holdingDuck = (buttons & IN_DUCK) != 0;

		// interium's poses: standing / crouching (both on = every landing)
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

		// the moment off the game's movement: mori's sweep runs 2 units past the tick, its fraction is no time (a hit past ~0.75
		// lands early next tick: the pulse went off in the air and its press spent the jump's spam window before the landing)
		const LandingTick& landing = FindLanding(pCommand);
		float when = 0.f;
		const char* how = "swept hull";
		if (landing.Trial)
		{
			// the trial is the game's own landing: mori's hull normal veto (walls hit falling along them, ramps < 0.985) is not asked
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
		else if (traced && hit.Normal[2] >= standable && hit.Normal[2] >= 0.985f) // mori's floor: standable and flat
			when = std::clamp(hit.Fraction, 0.001f, 0.99f);
		else
		{
			static ULONGLONG lastSlope = 0;
			if (traced && LogEvery(lastSlope, 250))
				MESSAGE_INFO("[jump] jumpbug miss: cmd %u floor normal z %.3f < 0.985 (mori flat rule, no trial), hull hit %.4f", pCommand->CommandNumber, hit.Normal[2], hit.Fraction);
			return;
		}

		PublishJumpBug(pCommand, when, pre.HeldBefore);

		JumpBugActive = true;
		JumpCommand = pCommand->CommandNumber;
		JumpBugCommand = pCommand->CommandNumber;
		resultCommand = pCommand->CommandNumber + 1;
		fallSpeed = pre.Velocity.z;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 250))
			MESSAGE_INFO("[jump] jumpbug: cmd %u %s lands at %.4f (%s; swept hull %.4f, normal z %.3f, held before %s%s) -> duck 0..%.4f, jump release + press at %.4f",
				pCommand->CommandNumber, ducked ? "crouching" : "standing", when, how, traced ? hit.Fraction : -1.f, traced ? hit.Normal[2] : -1.f,
				(pre.HeldBefore & IN_JUMP) ? "jump " : "", (pre.HeldBefore & IN_DUCK) ? "duck" : "", when, when);
	}

	// interium DoCrouchBug: the jumpbug's duck without the jump, once per fall: unducked exactly at the landing
	void CrouchBug(CUserCmd* pCommand, const PreState& pre)
	{
		static bool doneThisFall = false;
		if (pre.OnGround)
		{
			doneThisFall = false;
			return;
		}

		if (!GET_VARIABLE(g_variables.m_mv_crouch_bug, bool) || !VelocityKey(g_variables.m_mv_crouch_bug_key))
			return;

		if (doneThisFall || pre.Velocity.z > 0.f || OtherOwnsTick() || JumpBugCommand == pCommand->CommandNumber)
			return;

		const bool ducked = Ducked(pre);
		if (ducked ? !GET_VARIABLE(g_variables.m_mv_crouch_bug_crouching, bool) : !GET_VARIABLE(g_variables.m_mv_crouch_bug_standing, bool))
			return;

		Landing landing;
		if (!PredictLanding(pre, ducked, landing))
			return;

		const float when = std::clamp(landing.Fraction, 0.001f, 0.99f);
		TakeOver(pCommand, IN_DUCK, false);
		if (!ducked)
			AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		AddButtonStep(pCommand, IN_DUCK, false, when);
		DropRecorded(pCommand, IN_DUCK, true);

		doneThisFall = true;
		CrouchBugCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[jump] crouch bug: cmd %u %s, lands at %.4f (normal z %.3f) -> %s unduck at %.4f", pCommand->CommandNumber,
				ducked ? "crouching" : "standing", landing.Fraction, landing.Normal.z, ducked ? "" : "duck 0,", when);
	}

	// botox csgo delay hop: on the ground the jump waits `ticks` ticks after the landing, then jumps (its key held)
	void DelayHop(CUserCmd* pCommand, const PreState& pre)
	{
		static uint32_t lastAir = 0;
		const uint32_t command = pCommand->CommandNumber;

		if (!pre.OnGround)
			lastAir = command;

		if (!GET_VARIABLE(g_variables.m_mv_delay_hop, bool) || !VelocityKey(g_variables.m_mv_delay_hop_key) || OtherOwnsTick())
			return;

		const uint8_t moveType = MoveTypeNow();
		if (moveType == MOVETYPE_LADDER || moveType == MOVETYPE_NOCLIP)
			return;

		DelayHopCommand = command;
		const int wait = std::clamp(GET_VARIABLE(g_variables.m_mv_delay_hop_ticks, int), 1, 8);

		if (!pre.OnGround)
		{
			lastAir = command;
			TakeOver(pCommand, IN_JUMP, false);
			ReleaseButton(pCommand, IN_JUMP);
			Record.StripJump = true;
			return;
		}

		if (command > lastAir + static_cast<uint32_t>(wait) || command < lastAir)
		{
			const float when = SpamFree(command);
			if (when >= 1.f)
				return;

			TapJump(pCommand, when);
			Hop.PressCommand = command;
			Hop.PressWhen = when;
			NoteJumpPress(command, when);
			lastAir = command;

			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 500))
				MESSAGE_INFO("[jump] delay hop: cmd %u jumps at %.4f after %d ground ticks", command, when, wait);
			return;
		}

		// still waiting: a held jump must not go early
		TakeOver(pCommand, IN_JUMP, false);
		ReleaseButton(pCommand, IN_JUMP);
		Record.StripJump = true;
	}

	// mori bhop::Controller::run (+ bhop::prepare without preserve: the game's jump steps go, the held jump stays held)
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

		// mori allow_bhop: jumpbug / edgebug / pixelsurf / texturebug own the cmd, or an edge / ladder jump pressed in it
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
		BhopPressWhen = when;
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

	// the duck long / mini jump keep after their jump: before the bhop, so its landing runs with the hull it will have
	void JumpDuckHold(CUserCmd* pCommand, const PreState& pre)
	{
		const uint32_t command = pCommand->CommandNumber;

		// a risebug / head surf / texturebug ride picking up mid flight keeps the held duck (no unduck mid climb)
		const bool keep = RideKeepsDuck(command);
		const bool longOn = GET_VARIABLE(g_variables.m_mv_long_jump, bool) && VelocityKey(g_variables.m_mv_long_jump_key) && (!OtherOwnsTick() || keep);
		if (!longOn)
			LongDuck = 0;
		else if (LongDuck && command == LongDuck + 1)
		{
			TakeOver(pCommand, IN_DUCK, false);
			HoldRecorded(pCommand, IN_DUCK, false);
			return;
		}

		const bool miniOn = GET_VARIABLE(g_variables.m_mv_mini_jump, bool) && VelocityKey(g_variables.m_mv_mini_jump_key) && (!OtherOwnsTick() || keep);
		if (!miniOn || !GET_VARIABLE(g_variables.m_mv_mini_jump_hold_duck, bool))
		{
			MiniDuck = 0;
			return;
		}

		// hold crouch: the duck stays for the flight
		if (!MiniDuck || command <= MiniDuck)
			return;

		if (pre.OnGround && command > MiniDuck + 1)
		{
			MiniDuck = 0;
			return;
		}

		if (!(pre.Buttons & IN_DUCK))
		{
			TakeOver(pCommand, IN_DUCK, false);
			HoldRecorded(pCommand, IN_DUCK, false);
		}
	}

	// only while your jump is in the cmd: a held key with no jump would log every tick
	void DuckJumpSkipped(const char* name, uint32_t command, const PreState& pre, const char* reason)
	{
		static ULONGLONG lastLog = 0;
		if ((pre.Buttons & IN_JUMP) && LogEvery(lastLog, 1000))
			MESSAGE_INFO("[jump] %s: cmd %u skipped, %s (on the ground %d)", name, command, reason, pre.OnGround ? 1 : 0);
	}

	// what the game makes of the duck + jump as written; the trial only runs when it logs
	void CheckDuckJump(CUserCmd* pCommand, const char* name, float when)
	{
		static ULONGLONG lastLog = 0;
		if (!LogEvery(lastLog, 500))
			return;

		SortSubtickSteps(pCommand);
		TrialPlayer start, after;
		if (!TrialTick(pCommand, start, after))
		{
			MESSAGE_INFO("[jump] %s check: cmd %u, trial could not run", name, pCommand->CommandNumber);
			return;
		}

		MESSAGE_INFO("[jump] %s check: cmd %u jump at %.4f -> %s, vz %.1f, duck %.2f -> %.2f", name, pCommand->CommandNumber, when,
			(after.Flags & FL_ONGROUND) ? "NO JUMP, still on the ground" : "in the air", after.Velocity.z, start.DuckAmount, after.DuckAmount);
	}

	// interium DoLongJump: duck pressed at the jump's moment (before it), held through the next tick: a ducked jump
	void LongJump(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_long_jump, bool) || !VelocityKey(g_variables.m_mv_long_jump_key))
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (OtherOwnsTick())
		{
			DuckJumpSkipped("long jump", command, pre, "a jumpbug / edgebug / ride owns the cmd");
			return;
		}

		float when = 0.f;
		const char* source = "";
		if (!JumpThisCommand(pCommand, pre, when, source))
		{
			DuckJumpSkipped("long jump", command, pre, "no jump press of ours or yours in it");
			return;
		}

		if (!(pre.Buttons & IN_DUCK))
		{
			DuckAtJump(pCommand, when, JumpPressCommand == command);
			HoldRecorded(pCommand, IN_DUCK, !(pre.HeldBefore & IN_DUCK));
		}

		LongDuck = command;
		LongJumpCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[jump] long jump: cmd %u, %s jump at %.4f -> duck pressed there%s, held through cmd %u", command, source, when,
				(pre.Buttons & IN_DUCK) ? " (yours already)" : "", command + 1);
		CheckDuckJump(pCommand, "long jump", when);
	}

	// murky's mini jump (cstrike 0x18025cd60): duck tapped at the jump's moment, let go 0.01 of a tick later
	void MiniJump(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_mini_jump, bool) || !VelocityKey(g_variables.m_mv_mini_jump_key))
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (OtherOwnsTick())
		{
			DuckJumpSkipped("mini jump", command, pre, "a jumpbug / edgebug / ride owns the cmd");
			return;
		}

		if (LongJumpCommand == command)
		{
			DuckJumpSkipped("mini jump", command, pre, "long jump took the cmd (both keys on)");
			return;
		}

		float when = 0.f;
		const char* source = "";
		if (!JumpThisCommand(pCommand, pre, when, source))
		{
			DuckJumpSkipped("mini jump", command, pre, "no jump press of ours or yours in it");
			return;
		}

		// a duck you hold stays: only the jump
		if (pre.Buttons & IN_DUCK)
		{
			DuckJumpSkipped("mini jump", command, pre, "your duck is held");
			return;
		}

		const bool holdDuck = GET_VARIABLE(g_variables.m_mv_mini_jump_hold_duck, bool);
		DuckAtJump(pCommand, when, JumpPressCommand == command);
		if (holdDuck)
			HoldRecorded(pCommand, IN_DUCK, !(pre.HeldBefore & IN_DUCK));
		else
		{
			AddButtonStep(pCommand, IN_DUCK, false, std::fminf(when + 0.01f, 1.f));
			DropRecorded(pCommand, IN_DUCK, true);
		}

		MiniDuck = command;
		MiniJumpCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[jump] mini jump: cmd %u, %s jump at %.4f -> duck %.4f..%s", command, source, when, when, holdDuck ? "held" : "+0.01");
		CheckDuckJump(pCommand, "mini jump", when);
	}

	// interium Air Duck: crouch held while airborne
	void AirDuck(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_air_duck, bool) || !VelocityKey(g_variables.m_mv_air_duck_key) || pre.OnGround)
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (OtherOwnsTick())
		{
			if (AirDuckCommand + 1 == command && RideKeepsDuck(command))
			{
				HoldRecorded(pCommand, IN_DUCK, false);
				AirDuckCommand = command;
			}
			return;
		}

		if ((pre.Buttons & IN_DUCK) || CrouchBugCommand == command || MoveTypeNow() == MOVETYPE_LADDER)
			return;

		TakeOver(pCommand, IN_DUCK, false);
		const bool fresh = !(pre.HeldBefore & IN_DUCK);
		if (fresh)
			AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		HoldRecorded(pCommand, IN_DUCK, fresh);
		AirDuckCommand = command;

		static ULONGLONG lastLog = 0;
		if (fresh && LogEvery(lastLog, 1000))
			MESSAGE_INFO("[jump] air duck: cmd %u ducks in the air (vz %.1f)", command, pre.Velocity.z);
	}

	// interium Auto Duck (Lumia's rule as in Mori's autocrouch): standing the flight lands nowhere within 12 ticks, ducked it
	// does: duck, and keep it until the ground
	void AutoDuck(CUserCmd* pCommand, const PreState& pre)
	{
		static bool ducking = false;
		if (pre.OnGround || !GET_VARIABLE(g_variables.m_mv_auto_duck, bool) || !VelocityKey(g_variables.m_mv_auto_duck_key))
		{
			ducking = false;
			return;
		}

		const uint32_t command = pCommand->CommandNumber;
		if (OtherOwnsTick())
		{
			if (ducking && AutoDuckCommand + 1 == command && RideKeepsDuck(command))
			{
				HoldRecorded(pCommand, IN_DUCK, false);
				AutoDuckCommand = command;
			}
			else
				ducking = false;
			return;
		}

		if ((pre.Buttons & IN_DUCK) || CrouchBugCommand == command || AirDuckCommand == command || MoveTypeNow() == MOVETYPE_LADDER)
			return;

		constexpr int HORIZON = 12;
		if (!ducking)
		{
			SimWorld world;
			BuildSimWorld(pre, world);
			const SimPlayer start = SimStart(pre);
			if (start.Ducked || !AnythingInReach(world, start, HORIZON))
				return;

			const PassResult standing = RunPass(world, start, false, HORIZON, 1000, false);
			if (standing.Landed || standing.Stuck)
				return;

			const PassResult crouched = RunPass(world, start, true, HORIZON, 1000, false);
			if (!crouched.Landed)
				return;

			ducking = true;
			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 500))
				MESSAGE_INFO("[jump] auto duck: cmd %u standing lands nowhere in %d ticks, ducked lands in %d (z %.1f): duck held to the ground", command, HORIZON,
				crouched.Ticks, crouched.Origin.z);
		}

		TakeOver(pCommand, IN_DUCK, false);
		const bool fresh = !(pre.HeldBefore & IN_DUCK);
		if (fresh)
			AddButtonStep(pCommand, IN_DUCK, true, 0.f);
		HoldRecorded(pCommand, IN_DUCK, fresh);
		AutoDuckCommand = command;
	}
}
