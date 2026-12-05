#include "movement_internal.h"

namespace
{
	// ---- edgebug and pixelsurf, ported from strafe.one ----
	//
	// strafe.one ("C:\Users\user\Downloads\strafe.one movement", a reversal of the CS2 cheat Strafe) tells both from one
	// thing: the vertical velocity a tick ends with, inside [-8.293, -5.629] (0x940A34 / 0x940A30). A falling hull that
	// meets an edge has the fall clipped away for the rest of the tick and slides on along the top; off the edge again
	// before the tick's ground check, it ends the tick in the air with only the second half of the tick's gravity:
	// -0.5 * 800 / 64 = -6.25. Falling freely the velocity would be 12.5 lower than the tick before, landed it would be 0
	// with the ground flag. On a pixel of a wall that happens tick after tick: a pixelsurf.
	//
	// Its edgebug (sub_19CFB0, sub_19D7F0, sub_19D680) runs the game's movement up to its radius (64 ticks) ahead with the
	// movement cleared, first with duck let go (pass 0), then with duck held (pass 1); a pass stops on the ground. The
	// first tick in the window is the edgebug: the inputs of that pass are kept until then (active / tick_count, nothing is
	// predicted again while it lasts). Its pixelsurf (sub_1A29A0 with the scan sub_1A18D0) traces north, east, south and
	// west for a wall, takes the nearest one that runs within 45 degrees of the view, and moves along it with the side key
	// into it. The reversal calls those keys IN_JUMP / IN_ATTACK2, but its 0x200 / 0x400 are IN_MOVELEFT / IN_MOVERIGHT in
	// CS2. The rest of its pixelsurf (traces 16384 units down from points 1 unit apart, the wall's yaw taken from the hit
	// position) does not decode into anything and is left out.
	//
	// Different here:
	// - This SDK has no engine prediction to run a tick of the game's movement with (and 128 runs of it per tick would need
	//   the pawn and its services saved and put back, with landing sounds, fall damage and touches going off). The ticks
	//   are simulated instead, the way the game moves a player in the air: Source's TryPlayerMove (clip planes, creases)
	//   and CategorizePosition (2 units down, then the quarters of the hull) with the hull trace the bhop uses, and the air
	//   duck of client.dll (+9 / -9, sv_timebetweenducks, m_flDuckSpeed; see the risebug notes).
	// - A tick in the window counts only when the fall was stopped (higher than the tick before): the top of a jump can end
	//   a tick in it as well.
	// - While a lock lasts, its pass is run again every tick: a push (a player, a hit) lets go of a lock that would hold the
	//   movement up to a second for nothing, and the log says so.
	// - The pixelsurf runs the same simulation pushing into the wall and takes over when a surf (two ticks in a row held in
	//   the window) is ahead, with the duck of the pass that found it, or while one goes on.
	// - The push into the wall goes in as keys / analog of the cmd's own yaw (the best of the 8 key directions when the
	//   server rounds input), not as a turned view: the anti-aim and silent aim own the cmd's angles.
	// - While either holds the movement the tick is one piece: the game's angle-only steps and jump presses are taken out.
	//   A sub-tick split between the contact and leaving the edge runs a ground check on the edge: a landing.

	constexpr float DUCKED_HEIGHT = 54.f;
	constexpr float AIR_DUCK_SHIFT = 9.f;         // FinishDuck / FinishUnDuck in the air move the origin by half of 72 - 54
	constexpr float AIR_DUCK_FIX = 36.f;          // and FinishDuck lifts a stuck ducked hull this far at most
	constexpr float NON_JUMP_VELOCITY = 140.f;    // going up faster than this there is no ground check
	constexpr float GROUND_DISTANCE = 2.f;        // CategorizePosition's trace down
	constexpr float WALL_MAX_YAW = 45.f;          // its k_max_yaw_diff
}

namespace MovementInternal
{
	int PredictionTicks()
	{
		return std::clamp(Variables::Misc::PredictionTicks, 4, PREDICTION_MAX_TICKS);
	}

	double PredictionClock()
	{
		static const double frequency = []() { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart); }();
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return static_cast<double>(now.QuadPart) * 1000.0 / frequency;
	}
}

namespace
{
	float Dot3D(const Vector3D& a, const Vector3D& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	Vector3D Cross3D(const Vector3D& a, const Vector3D& b)
	{
		return Vector3D(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
	}
}

namespace MovementInternal
{
	// ---- the simulation ----


	bool InWindow(const SimWorld& world, float velocityZ)
	{
		return velocityZ < 0.f && velocityZ >= world.WindowLower && velocityZ <= world.WindowUpper;
	}

	Vector3D SimMaxs(const SimWorld& world, bool ducked)
	{
		return Vector3D(world.Maxs.x, world.Maxs.y, ducked ? DUCKED_HEIGHT : STANDING_HEIGHT);
	}

	// The game's trace returns whether it HIT something, not whether it worked: false is a clear path. Read as a failure,
	// every pass of edgebug and pixelsurf ended in "hull stuck in tick 1" (all 470 of them on 2026-10-22, falling freely
	// in the open), so neither ever predicted anything; the pixelsurf only held surfs it was already on.
	bool SimTrace(SimWorld& world, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace)
	{
		world.Traces++;
		if (TraceManager::TraceHull(start, end, mins, maxs, &trace))
			return true;

		trace = CGameTrace{};
		trace.Fraction = 1.f;
		trace.AllSolid = false;
		return true;
	}
}

namespace MovementInternal
{
	// a zero-length test of the hull where it is: in solid or not
	bool HullStuckAt(const Vector3D& origin, const Vector3D& mins, const Vector3D& maxs)
	{
		CGameTrace trace{};
		if (!TraceManager::TraceHull(origin, origin + Vector3D(0.f, 0.f, -0.05f), mins, maxs, &trace))
			return false;

		return trace.AllSolid || (trace.Fraction <= 0.f && trace.DidHit());
	}

	const DuckOffsets& GetDuckOffsets()
	{
		static const DuckOffsets offsets = []()
		{
			DuckOffsets o;
			o.Services = SchemaManager::GetOffset("C_BasePlayerPawn", "m_pMovementServices");
			o.Speed = SchemaManager::GetOffset("CCSPlayer_MovementServices", "m_flDuckSpeed");
			o.LastDuck = SchemaManager::GetOffset("CCSPlayer_MovementServices", "m_flLastDuckTime");
			MESSAGE_INFO("air sim: duck speed +0x%X, last duck time +0x%X", o.Speed, o.LastDuck);
			return o;
		}();

		return offsets;
	}
}

namespace
{
	// the hull in solid where it is
	bool SimStuck(SimWorld& world, const Vector3D& origin, bool ducked)
	{
		world.Traces++;
		return HullStuckAt(origin, world.Mins, SimMaxs(world, ducked));
	}
}

namespace MovementInternal
{
	SimPlayer SimStart(const PreState& pre)
	{
		SimPlayer player;
		player.Origin = pre.Origin;
		player.Velocity = pre.Velocity;
		player.Ducked = pre.Maxs.z < (STANDING_HEIGHT + DUCKED_HEIGHT) * 0.5f;
		player.OnGround = pre.OnGround;
		return player;
	}

	void BuildSimWorld(const PreState& pre, SimWorld& world)
	{
		world.Mins = Vector3D(pre.Mins.x, pre.Mins.y, 0.f);
		world.Maxs = Vector3D(pre.Maxs.x, pre.Maxs.y, STANDING_HEIGHT);
		world.Gravity = pre.Gravity * pre.GravityScale;
		world.Standable = ConVarFloat("sv_standable_normal", 0.7f);
		world.MaxVelocity = ConVarFloat("sv_maxvelocity", 3500.f);
		world.AirAccelerate = ConVarFloat("sv_airaccelerate", 12.f);
		world.AirMaxWishSpeed = ConVarFloat("sv_air_max_wishspeed", 30.f);
		world.MaxSpeed = pre.MaxSpeed;
		world.Friction = pre.SurfaceFriction;

		// strafe.one's numbers are for a gravity of 800: the window is half a tick of it
		const float scale = world.Gravity / 800.f;
		world.WindowLower = WINDOW_LOWER * scale;
		world.WindowUpper = WINDOW_UPPER * scale;

		const DuckOffsets& d = GetDuckOffsets();
		const uintptr_t services = ReadField<uintptr_t>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn), d.Services, 0);
		world.DuckSpeed = ReadField<float>(services, d.Speed, 8.f);

		const float lastDuck = ReadField<float>(services, d.LastDuck, -1000.f);
		const float wait = lastDuck + ConVarFloat("sv_timebetweenducks", 0.4f) - static_cast<float>(pre.TickBase) * TICK_INTERVAL;
		world.DuckFromTick = wait > 0.f ? static_cast<int>(std::ceil(wait / TICK_INTERVAL - 0.001f)) : 0;
	}
}

namespace
{
	// ClipVelocity: the part of the velocity into the plane is taken away (overbounce 1, sv_bounce is 0)
	Vector3D ClipVelocity(const Vector3D& in, const Vector3D& normal)
	{
		Vector3D out = in - normal * Dot3D(in, normal);

		const float adjust = Dot3D(out, normal);
		if (adjust < 0.f)
			out = out - normal * adjust;

		return out;
	}

	// AirAccelerate with the push: towards it up to sv_air_max_wishspeed (turned by WishTurn for each tick after the first)
	void SimAirAccelerate(const SimWorld& world, SimPlayer& player, int tick)
	{
		if (world.Wish.x == 0.f && world.Wish.y == 0.f)
			return;

		Vector3D wish = world.Wish;
		if (world.WishTurn != 0.f && tick > 0)
		{
			const float radians = world.WishTurn * static_cast<float>(tick) * DEG_TO_RAD;
			const float s = sinf(radians);
			const float c = cosf(radians);
			wish = Vector3D(world.Wish.x * c - world.Wish.y * s, world.Wish.x * s + world.Wish.y * c, 0.f);
		}

		const float wishSpeed = world.MaxSpeed;
		const float capped = (std::min)(wishSpeed, world.AirMaxWishSpeed);
		const float current = player.Velocity.x * wish.x + player.Velocity.y * wish.y;
		const float add = capped - current;
		if (add <= 0.f)
			return;

		const float accel = (std::min)(world.AirAccelerate * wishSpeed * TICK_INTERVAL * world.Friction, add);
		player.Velocity.x += wish.x * accel;
		player.Velocity.y += wish.y * accel;
	}

	// The air duck of client.dll: a duck starts with m_flDuckSpeed >= 1.5 and sv_timebetweenducks after the last one and
	// finishes in the same tick (FinishDuck): the origin goes up 9, then a unit at a time (36 at most) while the ducked
	// hull is stuck. An unduck (FinishUnDuck) goes down 9 when the standing hull fits there.
	void SimDuck(SimWorld& world, SimPlayer& player, bool duck, int tick)
	{
		if (duck && !player.Ducked)
		{
			if (world.DuckSpeed < 1.5f || tick < world.DuckFromTick)
				return;

			Vector3D origin = player.Origin + Vector3D(0.f, 0.f, AIR_DUCK_SHIFT);
			float lifted = 0.f;
			while (SimStuck(world, origin, true))
			{
				// never free: put back
				if (lifted >= AIR_DUCK_FIX)
					return;

				origin.z += 1.f;
				lifted += 1.f;
			}

			player.Origin = origin;
			player.Ducked = true;
		}
		else if (!duck && player.Ducked)
		{
			const Vector3D origin = player.Origin - Vector3D(0.f, 0.f, AIR_DUCK_SHIFT);
			if (SimStuck(world, origin, false))
				return;

			player.Origin = origin;
			player.Ducked = false;
		}
	}

	// Source's TryPlayerMove for a player in the air: up to 4 moves, each one ended by what the hull hits, the velocity
	// clipped along the planes met (two of them: along their crease; more, or turned against the velocity it started with:
	// stopped). False when the hull is stuck or a trace failed.
	bool SimTryPlayerMove(SimWorld& world, SimPlayer& player, int& touches)
	{
		constexpr int MAX_PLANES = 5;
		Vector3D planes[MAX_PLANES];
		int planeCount = 0;

		const Vector3D primal = player.Velocity;
		Vector3D original = player.Velocity;
		const Vector3D maxs = SimMaxs(world, player.Ducked);
		float timeLeft = TICK_INTERVAL;
		float allFraction = 0.f;

		for (int bump = 0; bump < 4; bump++)
		{
			if (player.Velocity.Length() == 0.f)
				break;

			const Vector3D end = player.Origin + player.Velocity * timeLeft;

			CGameTrace trace{};
			if (!SimTrace(world, player.Origin, end, world.Mins, maxs, trace))
				return false;

			if (trace.AllSolid)
			{
				player.Velocity = Vector3D();
				return false;
			}

			allFraction += trace.Fraction;

			if (trace.Fraction > 0.f)
			{
				// The engine's end position where it hit something: it stands off the plane (DIST_EPSILON) the way the game
				// moves the player. Placed by the fraction instead, the hull could end on the wall or a hair in it and the next
				// trace start in solid ("hull stuck" next to walls, 2026-10-23). Only when it agrees with the fraction.
				const Vector3D byFraction = player.Origin + (end - player.Origin) * (std::min)(trace.Fraction, 1.f);
				const Vector3D offEnd = trace.End - byFraction;
				player.Origin = trace.Fraction < 1.f && offEnd.Length() < 0.1f ? trace.End : byFraction;
				original = player.Velocity;
				planeCount = 0;
			}

			if (trace.Fraction >= 1.f)
				break;

			touches++;
			timeLeft -= timeLeft * trace.Fraction;

			if (planeCount >= MAX_PLANES)
			{
				player.Velocity = Vector3D();
				break;
			}

			planes[planeCount++] = trace.Normal;

			// the first plane, in the air: along it
			if (planeCount == 1)
			{
				player.Velocity = ClipVelocity(original, planes[0]);
				original = player.Velocity;
				continue;
			}

			int i = 0;
			for (; i < planeCount; i++)
			{
				player.Velocity = ClipVelocity(original, planes[i]);

				int j = 0;
				for (; j < planeCount; j++)
				{
					if (j != i && Dot3D(player.Velocity, planes[j]) < 0.f)
						break;
				}

				if (j == planeCount)
					break;
			}

			if (i == planeCount)
			{
				if (planeCount != 2)
				{
					player.Velocity = Vector3D();
					break;
				}

				const Vector3D crease = Cross3D(planes[0], planes[1]).Normalize();
				player.Velocity = crease * Dot3D(crease, player.Velocity);
			}

			if (Dot3D(player.Velocity, primal) <= 0.f)
			{
				player.Velocity = Vector3D();
				break;
			}
		}

		if (allFraction == 0.f)
			player.Velocity = Vector3D();

		return true;
	}

	// CategorizePosition: on the ground when the hull 2 units lower meets something standable, or one of its quarters does
	// (TryTouchGroundInQuadrants: how the game stands on the edge of a slope); never while going up faster than 140
	void SimCategorize(SimWorld& world, SimPlayer& player)
	{
		player.OnGround = false;
		if (player.Velocity.z > NON_JUMP_VELOCITY)
			return;

		const Vector3D& mins = world.Mins;
		const Vector3D maxs = SimMaxs(world, player.Ducked);
		const Vector3D end = player.Origin - Vector3D(0.f, 0.f, GROUND_DISTANCE);

		CGameTrace trace{};
		if (!SimTrace(world, player.Origin, end, mins, maxs, trace) || trace.Fraction >= 1.f)
			return;

		if (trace.Normal.z >= world.Standable)
		{
			player.OnGround = true;
			return;
		}

		const Vector3D quarters[4][2] = {
			{ mins, Vector3D((std::min)(0.f, maxs.x), (std::min)(0.f, maxs.y), maxs.z) },
			{ Vector3D((std::max)(0.f, mins.x), (std::max)(0.f, mins.y), mins.z), maxs },
			{ Vector3D(mins.x, (std::max)(0.f, mins.y), mins.z), Vector3D((std::min)(0.f, maxs.x), maxs.y, maxs.z) },
			{ Vector3D((std::max)(0.f, mins.x), mins.y, mins.z), Vector3D(maxs.x, (std::min)(0.f, maxs.y), maxs.z) },
		};

		for (const auto& quarter : quarters)
		{
			CGameTrace part{};
			if (SimTrace(world, player.Origin, end, quarter[0], quarter[1], part) && part.Fraction < 1.f && part.Normal.z >= world.Standable)
			{
				player.OnGround = true;
				return;
			}
		}
	}
}

namespace MovementInternal
{
	// One tick in the air, in the order of the game's PlayerMove / FullWalkMove: the duck, half the gravity, the air
	// acceleration, the move, the ground check, the other half of the gravity (on the ground the fall is 0).
	bool SimTick(SimWorld& world, SimPlayer& player, bool duck, int tick, int& touches)
	{
		SimDuck(world, player, duck, tick);

		player.Velocity.z -= world.Gravity * TICK_INTERVAL * 0.5f;
		SimAirAccelerate(world, player, tick);

		player.Velocity.x = std::clamp(player.Velocity.x, -world.MaxVelocity, world.MaxVelocity);
		player.Velocity.y = std::clamp(player.Velocity.y, -world.MaxVelocity, world.MaxVelocity);
		player.Velocity.z = std::clamp(player.Velocity.z, -world.MaxVelocity, world.MaxVelocity);

		if (!SimTryPlayerMove(world, player, touches))
			return false;

		SimCategorize(world, player);

		player.Velocity.z -= world.Gravity * TICK_INTERVAL * 0.5f;
		if (player.OnGround)
			player.Velocity.z = 0.f;

		return true;
	}

	// One of strafe.one's passes: tick after tick with the pass's duck (held or let go) and the push, until the ground, a
	// stuck hull, or `inRow` ticks in a row in the window with the fall stopped. `startInWindow`: the tick before this cmd
	// already was the first of those (a surf going on counts it).
	PassResult RunPass(SimWorld& world, const SimPlayer& start, bool duck, int ticks, int inRow, bool startInWindow)
	{
		PassResult result;
		SimPlayer player = start;
		float previousZ = start.Velocity.z;
		int row = startInWindow ? 1 : 0;
		int rowStart = 1;

		for (int tick = 1; tick <= ticks; tick++)
		{
			const int touchesBefore = result.Touches;
			if (!SimTick(world, player, duck, tick - 1, result.Touches))
			{
				result.Stuck = true;
				break;
			}

			result.Ticks = tick;
			if (result.Touches > touchesBefore && !result.FirstTouch)
				result.FirstTouch = tick;

			if (player.OnGround)
			{
				result.Landed = true;
				break;
			}

			const float z = player.Velocity.z;
			if (InWindow(world, z) && (z > previousZ + 1.f || row > 0))
			{
				if (row == 0)
					rowStart = tick;

				if (++row >= inRow)
				{
					result.Found = true;
					result.Tick = rowStart;
					break;
				}
			}
			else
			{
				row = 0;
			}

			previousZ = z;
		}

		result.Origin = player.Origin;
		result.VelocityZ = player.Velocity.z;
		return result;
	}

	// Strafe.one runs every pass in full. Here the ticks are not simulated while nothing at all is near the way the player
	// flies: without input that way is a parabola, and a hull swept along its chords of 8 ticks, grown by what the arc
	// stands off a chord (g * T^2 / 8, 1.6 units), a duck or unduck (9) and the ground check (2), misses nothing the ticks
	// could touch. 8 traces for a second of flight instead of up to 256.
	bool AnythingInReach(SimWorld& world, const SimPlayer& start, int ticks)
	{
		const Vector3D mins(world.Mins.x, world.Mins.y, -(AIR_DUCK_SHIFT + GROUND_DISTANCE + 2.f));
		const Vector3D maxs(world.Maxs.x, world.Maxs.y, STANDING_HEIGHT + 3.f);

		Vector3D origin = start.Origin;
		Vector3D velocity = start.Velocity;

		for (int done = 0; done < ticks;)
		{
			const int chunk = (std::min)(8, ticks - done);

			Vector3D end = origin;
			for (int i = 0; i < chunk; i++)
			{
				velocity.z -= world.Gravity * TICK_INTERVAL * 0.5f;
				end = end + velocity * TICK_INTERVAL;
				velocity.z -= world.Gravity * TICK_INTERVAL * 0.5f;
			}

			CGameTrace trace{};
			if (!SimTrace(world, origin, end, mins, maxs, trace) || trace.AllSolid || trace.Fraction < 1.f)
				return true;

			origin = end;
			done += chunk;
		}

		return false;
	}

	const char* PassName(bool duck)
	{
		return duck ? "with duck (pass 1)" : "without duck (pass 0)";
	}

	// Standing, with no duck the game would allow within the ticks (duck speed, sv_timebetweenducks), pass 1 is pass 0
	// again: it is not run.
	bool DuckPassDiffers(const SimWorld& world, const SimPlayer& start, int ticks)
	{
		return start.Ducked || (world.DuckSpeed >= 1.5f && world.DuckFromTick < ticks);
	}

	void DescribePass(const PassResult& result, char* text, size_t size)
	{
		if (result.Found)
			snprintf(text, size, "found at tick %d", result.Tick);
		else if (result.Stuck)
			snprintf(text, size, "hull stuck in tick %d", result.Ticks + 1);
		else if (result.Landed)
			snprintf(text, size, "lands in tick %d (z %.1f%s)", result.Ticks, result.Origin.z, result.FirstTouch && result.FirstTouch < result.Ticks ? ", touched something before" : "");
		else if (result.FirstTouch)
			snprintf(text, size, "touches in tick %d, no stopped fall in %d ticks (vz %.0f at the end)", result.FirstTouch, result.Ticks, result.VelocityZ);
		else
			snprintf(text, size, "touches nothing in %d ticks", result.Ticks);
	}

	void DescribeDuckPass(const PassResult& result, bool run, char* text, size_t size)
	{
		if (run)
			DescribePass(result, text, size);
		else
			snprintf(text, size, "not run (no duck possible, the same as without)");
	}

	// ---- what really happened ----


	FallState Fall;

	void TrackFall(uint32_t command, const PreState& pre)
	{
		const bool follows = Fall.Valid && Fall.Command + 1 == command;
		const float lower = WINDOW_LOWER * (pre.Gravity * pre.GravityScale / 800.f);
		const float z = pre.Velocity.z;
		const bool inAir = follows && !Fall.OnGround && !pre.OnGround;

		Fall.Stopped = inAir && Fall.VelocityZ < 0.f && z < 0.f && z > Fall.VelocityZ + 1.f;
		Fall.Surfing = inAir && Fall.VelocityZ < 0.f && Fall.VelocityZ >= lower && z < 0.f && z >= lower;
		Fall.PreviousZ = follows ? Fall.VelocityZ : z;
		Fall.Valid = true;
		Fall.Command = command;
		Fall.OnGround = pre.OnGround;
		Fall.VelocityZ = z;
	}
}
