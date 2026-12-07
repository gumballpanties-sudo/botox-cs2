#include "jump_common.h"

#include <cstring>

namespace MovementInternal::Jump
{
	HopState Hop;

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

	// ---- native contract: client.dll build 14201. Another build: jumpbug falls back to TrickCore::TraceHull, the jump time to
	// the raw tick base ----
	namespace NativeJump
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
				MESSAGE_INFO("[jump] native contract (client.dll 14201): %s", found ? "matches" : "NOT this build, jumpbug on the hull trace, bhop jump time on the raw tick");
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
}

namespace
{
	using namespace MovementInternal;
	using namespace MovementInternal::Jump;

	// the hull swept along this tick (or `seconds`), standing / ducked as the player is, then the three quarters of it (a hull
	// hanging over an edge hits the edge's side first, a quarter finds the floor under it)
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
			if (!TimedTraceHull("jump landing", traceStart, traceEnd, shape[0], shape[1], &trace))
				continue;

			if (trace.Fraction >= 1.f || trace.Normal.z < standable || trace.AllSolid)
				continue;

			// touching already: the landing is at the start of the tick
			out.Fraction = std::fmaxf(trace.Fraction, 0.f) * seconds / TICK_INTERVAL;
			out.Normal = trace.Normal;
			return true;
		}

		return false;
	}

	// with the world-group tick conversion
	float NextJumpFrac(const MovementInternal::TrialPlayer& start)
	{
		if (!start.HasJumpPress)
			return 0.f;

		int tick = start.TickBase;
		const uintptr_t base = NativeJump::Base();
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t identity = TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("CEntityInstance", "m_pEntity"), 0);
		if (base && identity)
		{
			int converted = 0;
			if (NativeJump::FromGlobal(base, tick, TrickCore::Read<uint32_t>(identity, 0x38, 0), converted))
				tick = converted;
		}

		const float penalty = ConVarFloat("sv_jump_spam_penalty_time", TICK_INTERVAL);
		const float fraction = static_cast<float>(start.JumpPressTick - tick) + start.JumpPressFrac + penalty * 64.f;
		const float next = (std::max)(0.f, (std::floor(fraction * 64.f) + 1.f) / 64.f);
		return std::isfinite(next) ? next : 0.f;
	}
}

namespace MovementInternal::Jump
{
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

		// the window's last slot: a press past landing + half sv bhop window pays a ground tick (client 0xb03e00)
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
}

namespace MovementInternal
{
	bool LandingJumpAt(CUserCmd* pCommand, float& when)
	{
		const Jump::LandingTick& landing = Jump::FindLanding(pCommand);
		if (!landing.Trial || !landing.Lands || !landing.Found)
			return false;
		when = landing.When;
		return true;
	}

	bool PredictLanding(const PreState& pre, bool holdingDuck, Landing& out)
	{
		return LandingTrace(pre, holdingDuck, TICK_INTERVAL, out) && out.Fraction > 0.f && out.Fraction < 1.f;
	}
}
