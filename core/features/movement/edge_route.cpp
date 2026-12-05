#include "edge_route.h"

using namespace SolacePort;

namespace
{
	using namespace EdgeRoute;

	constexpr float WINDOW = 8.293f;      // a stopped fall ends its tick with half a tick of gravity (6.25), strafe.one's window
	constexpr int STRIDE = 8;             // ticks of free flight looked through with one trace
	constexpr float MARGIN = 0.75f;       // around them
	constexpr float WIDEST = 10.f;        // a box larger than this around the path is cut in half
	constexpr int HALVINGS = 15;
	constexpr int DIRECTIONS = 16;

	constexpr float ALL = 64.f;           // ticks: to the end

	Way Between(const Way& a, const Way& b, float part)
	{
		Way out = a.Amount > 0.f ? a : b;
		out.Duck = a.Duck;
		out.Turn = 0.f;
		out.Amount = a.Amount + (b.Amount - a.Amount) * part;

		// two directions: the one between them
		if (a.Amount > 0.f && b.Amount > 0.f)
		{
			const float from = std::atan2(a.Y, a.X);
			float turn = std::atan2(b.Y, b.X) - from;
			while (turn > PI_F)
				turn -= 2.f * PI_F;
			while (turn < -PI_F)
				turn += 2.f * PI_F;
			out.X = cosf(from + turn * part);
			out.Y = sinf(from + turn * part);
		}

		return out;
	}

	bool Same(const Outcome& a, const Outcome& b)
	{
		if (a.What != b.What)
			return false;
		return a.What != End::Lands || std::fabs(a.LandZ - b.LandZ) < 1.f;
	}

	// Whether there can be an edge between two ways that end differently. The fall's ticks end at the same heights whichever way it
	// is steered: a tick that ends within 2 units over a floor without meeting it is a landing for the ground check, and no way of
	// this duck state meets that floor's edge. What decides is the one that ends first.
	bool Open(const Outcome& a, const Outcome& b)
	{
		if (Same(a, b))
			return false;
		const Outcome& first = a.What == End::Falls ? b : b.What == End::Falls ? a : a.Tick <= b.Tick ? a : b;
		return first.What != End::Lands || first.Player.Touched;
	}

	bool TimeLeft(Search& search)
	{
		if (Clock() < search.UntilMs)
			return true;
		search.OutOfTime = true;
		return false;
	}

	// a free stretch from here: how many ticks, and their states
	int FreeStretch(Search& search, const AirModel::Player& player, const Way& way, int tick, AirModel::Player* states)
	{
		AirModel::Rules& world = search.Air;
		int steps = (std::min)(STRIDE, search.Ticks - tick + 1);
		AirModel::Player ahead = player;
		for (int i = 0; i < steps; ++i)
		{
			float x = 0.f, y = 0.f;
			const bool pressed = Push(world, ahead, way, tick + i, x, y);
			AirModel::Free(world, ahead, x, y, pressed ? 1.f : 0.f);
			states[i] = ahead;
		}

		for (; steps >= 2; steps /= 2)
		{
			// how far the path is off the straight line to its end
			const Vector3D& from = player.Origin;
			const Vector3D& to = states[steps - 1].Origin;
			float offX = 0.f, offY = 0.f, offUp = 0.f, offDown = 0.f;
			for (int i = 0; i + 1 < steps; ++i)
			{
				const float part = static_cast<float>(i + 1) / static_cast<float>(steps);
				const Vector3D& at = states[i].Origin;
				offX = (std::max)(offX, std::fabs(at.x - (from.x + (to.x - from.x) * part)));
				offY = (std::max)(offY, std::fabs(at.y - (from.y + (to.y - from.y) * part)));
				const float off = at.z - (from.z + (to.z - from.z) * part);
				offUp = (std::max)(offUp, off);
				offDown = (std::max)(offDown, -off);
			}

			if (steps > 2 && (std::max)(offX, offY) > WIDEST)
				continue;

			// and what the ground check reaches
			const Vector3D mins(world.Mins.x - offX - MARGIN, world.Mins.y - offY - MARGIN, world.Mins.z - 2.f - offDown - MARGIN);
			const Vector3D maxs(world.Maxs.x + offX + MARGIN, world.Maxs.y + offY + MARGIN, (player.Ducked ? 54.f : 72.f) + offUp + MARGIN);
			CGameTrace trace{};
			TraceHull("edge route", from, to, mins, maxs, trace);
			++world.Traces;
			if (!StartSolid(trace) && !(trace.Fraction < 1.f))
				return steps;

			// in it already: no shorter one is better
			if (StartSolid(trace))
				return 0;
		}

		return 0;
	}
}

namespace EdgeRoute
{
	double Clock()
	{
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}

	float Curve(int kind, float p)
	{
		p = std::clamp(p, 0.f, 1.f);
		switch (kind)
		{
		case 1: return 1.f - (1.f - p) * (1.f - p);
		case 2: return p * p;
		case 3: return p < 0.5f ? 2.f * p * p : 1.f - 2.f * (1.f - p) * (1.f - p);
		case 4: return std::tanh(3.f * p) / std::tanh(3.f);
		default: return p;
		}
	}

	Way After(const Way& way)
	{
		Way out = way;
		out.Amount = (std::max)(way.Amount - 1.f, 0.f);
		if (way.Bend != 0.f)
			++out.BendDone;
		if (way.Turn != 0.f)
		{
			const float s = sinf(way.Turn * DEG_TO_RAD), c = cosf(way.Turn * DEG_TO_RAD);
			out.X = way.X * c - way.Y * s;
			out.Y = way.X * s + way.Y * c;
		}
		return out;
	}

	bool Push(const AirModel::Rules& world, const AirModel::Player& player, const Way& way, int tick, float& x, float& y)
	{
		x = way.X;
		y = way.Y;
		const float done = static_cast<float>(tick - 1);
		if (!(way.Amount > done + 0.001f))
			return false;

		if (!way.Best && way.Turn != 0.f && tick > 1)
		{
			const float radians = way.Turn * done * DEG_TO_RAD;
			const float s = sinf(radians);
			const float c = cosf(radians);
			x = way.X * c - way.Y * s;
			y = way.X * s + way.Y * c;
		}

		if (way.Bend != 0.f && way.BendTicks > 0)
		{
			const float p = static_cast<float>(way.BendDone + tick) / static_cast<float>(way.BendTicks);
			const float radians = way.Bend * Curve(0, p) * DEG_TO_RAD;
			const float s = sinf(radians), c = cosf(radians);
			const float dirX = x, dirY = y;
			x = dirX * c - dirY * s;
			y = dirX * s + dirY * c;
		}

		if (way.Best)
		{
			// The air gives speed up to 30 along the key's direction: faster than that along the way wanted, the key goes to the side
			// of it, the one that takes drift away.
			const float along = x * player.Velocity.x + y * player.Velocity.y;
			const float across = -y * player.Velocity.x + x * player.Velocity.y;
			const float most = world.MaxSpeed * world.AirAccelerate * player.Friction * TICK_F;
			const float side = across > 0.f ? -1.f : 1.f;
			const float drift = std::fabs(across);

			float best = -1.f, bestC = 1.f, bestS = 0.f;
			for (int i = 0; i < 13; ++i)
			{
				static constexpr float COS[13] = { 1.f, 0.991445f, 0.965926f, 0.923880f, 0.866025f, 0.793353f, 0.707107f, 0.608761f, 0.5f, 0.382683f, 0.258819f, 0.130526f, 0.05f };
				const float c = COS[i];
				const float s = std::sqrt(1.f - c * c);
				const float add = std::clamp(world.AirWishSpeed - (along * c - drift * s), 0.f, most);
				if (add * c > best)
				{
					best = add * c;
					bestC = c;
					bestS = s * side;
				}
			}

			const float dirX = x, dirY = y;
			x = dirX * bestC - dirY * bestS;
			y = dirX * bestS + dirY * bestC;
		}

		// the part of a tick: the key turned off the direction, so that it gives less that way
		const float part = way.Amount - done;
		if (part < 0.999f)
		{
			const float angle = (1.f - part) * 100.f * DEG_TO_RAD;
			const float s = sinf(angle), c = cosf(angle);
			const float dirX = x, dirY = y;
			x = dirX * c - dirY * s;
			y = dirX * s + dirY * c;
		}

		return true;
	}

	Outcome Run(Search& search, const Way& way)
	{
		++search.Ways;
		Outcome out;
		AirModel::Rules& world = search.Air;
		AirModel::Player player = search.Start;
		if (!AirModel::SetDuck(world, player, way.Duck))
		{
			out.What = End::Other;
			return out;
		}

		AirModel::Player states[STRIDE];
		int exact = 0;

		for (int tick = 1; tick <= search.Ticks;)
		{
			if (exact == 0)
			{
				const int free = FreeStretch(search, player, way, tick, states);
				if (free > 0)
				{
					if (tick == 1)
					{
						out.Origin = states[0].Origin;
						out.Velocity = states[0].Velocity;
					}
					player = states[free - 1];
					tick += free;
					continue;
				}
				exact = 2;
			}

			--exact;
			const float before = player.Velocity.z;
			float x = 0.f, y = 0.f;
			const bool pressed = Push(world, player, way, tick, x, y);
			AirModel::Tick(world, player, x, y, pressed ? 1.f : 0.f);
			if (tick == 1)
			{
				out.Origin = player.Origin;
				out.Velocity = player.Velocity;
			}

			if (player.OnGround)
			{
				out.What = End::Lands;
				out.Tick = tick;
				out.LandZ = player.Origin.z;
				out.VelocityBefore = before;
				out.Player = player;
				return out;
			}

			// the fall stopped, still in the air
			if (before < -search.MinFall && player.Velocity.z >= -WINDOW * (world.Gravity / 800.f) && player.Velocity.z <= 0.f)
			{
				out.Tick = tick;
				out.VelocityBefore = before;
				out.LandZ = player.Origin.z;

				// and the tick after it: standing on the next thing is a landing, held at a wall is another thing
				const float stopped = player.Velocity.z;
				AirModel::Player after = player;
				const bool still = Push(world, after, way, tick + 1, x, y);
				AirModel::Tick(world, after, x, y, still ? 1.f : 0.f);
				out.What = after.OnGround ? End::Lands : after.Velocity.z < stopped - 1.f ? End::Edge : End::Other;
				out.Player = player;
				return out;
			}

			// slowed down by a slope or a wall
			if (player.Touched && player.Velocity.z > before + 20.f)
			{
				out.What = End::Other;
				out.Tick = tick;
				out.Player = player;
				return out;
			}

			++tick;
		}

		out.Player = player;
		out.Tick = search.Ticks;
		return out;
	}

	namespace
	{
		// The way that is an edge between two that end differently, the middle of those there are around it: what the game does
		// may be a hair off.
		bool Halve(Search& search, Way a, Way b, const Outcome& outA, Way& way, Outcome& outcome)
		{
			bool found = false;
			Way inside;
			for (int i = 0; i < HALVINGS && TimeLeft(search); ++i)
			{
				const Way middle = Between(a, b, 0.5f);
				const Outcome out = Run(search, middle);
				if (out.What == End::Edge)
				{
					inside = middle;
					outcome = out;
					found = true;
					break;
				}

				if (Same(out, outA))
					a = middle;
				else
					b = middle;
			}

			if (!found)
				return false;

			way = inside;
			Way low = inside, high = inside;
			for (int i = 0; i < 4 && TimeLeft(search); ++i)
			{
				const Way towardA = Between(a, low, 0.5f);
				if (Run(search, towardA).What == End::Edge)
					low = towardA;
				else
					a = towardA;

				const Way towardB = Between(high, b, 0.5f);
				if (Run(search, towardB).What == End::Edge)
					high = towardB;
				else
					b = towardB;
			}

			const Way middle = Between(low, high, 0.5f);
			const Outcome out = Run(search, middle);
			if (out.What == End::Edge)
			{
				way = middle;
				outcome = out;
			}
			return true;
		}
	}

	bool Find(Search& search, const Way* plain, int count, int first, bool steer, int want, std::vector<Found>& found)
	{
		want = (std::max)(want, 1);
		const size_t had = found.size();
		const auto enough = [&](const Way& way, const Outcome& outcome) {
			found.push_back({ way, outcome });
			return found.size() - had >= static_cast<size_t>(want);
		};

		Outcome base[4];
		count = (std::min)(count, 4);
		for (int i = 0; i < count; ++i)
		{
			base[i] = Run(search, plain[i]);
			if (base[i].What == End::Edge && enough(plain[i], base[i]))
				return true;
		}

		Way way;
		Outcome outcome;
		for (int p = 0; steer && p < count && TimeLeft(search); ++p)
		{
			// steered: from nothing pressed, with this one's duck
			Way still = plain[p];
			if (still.Amount > 0.f)
				continue;

			Outcome ends[DIRECTIONS];
			Way ways[DIRECTIONS];
			bool done[DIRECTIONS]{};
			for (int i = 0; i < DIRECTIONS && TimeLeft(search); ++i)
			{
				// the widest apart first
				static constexpr int ORDER[DIRECTIONS] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };
				const int k = (ORDER[i] + first) % DIRECTIONS;
				const float angle = static_cast<float>(k) * (360.f / DIRECTIONS) * DEG_TO_RAD;
				ways[k] = still;
				ways[k].X = cosf(angle);
				ways[k].Y = sinf(angle);
				ways[k].Amount = ALL;
				ways[k].Best = true;
				ends[k] = Run(search, ways[k]);
				done[k] = true;

				if (ends[k].What == End::Edge)
				{
					if (enough(ways[k], ends[k]))
						return true;
				}
				else if (Open(ends[k], base[p]) && Halve(search, still, ways[k], base[p], way, outcome) && enough(way, outcome))
					return true;

				// the four widest apart all end the same: so do those between them
				if (i == 3)
				{
					bool same = true;
					for (int n = 0; n < DIRECTIONS; ++n)
						same = same && (!done[n] || Same(ends[n], base[p]));
					if (same)
						break;
				}
			}

			for (int k = 0; k < DIRECTIONS && TimeLeft(search); ++k)
			{
				const int next = (k + 1) % DIRECTIONS;
				if (done[k] && done[next] && Open(ends[k], ends[next]) && Halve(search, ways[k], ways[next], ends[k], way, outcome) && enough(way, outcome))
					return true;
			}
		}

		return found.size() > had;
	}

	bool Sweep(Search& search, const Way& base, float most, int samples, int maxWays, int want, std::vector<Found>& found)
	{
		want = (std::max)(want, 1);
		samples = most > 0.f ? std::clamp(samples, 1, 32) : 1;
		const size_t had = found.size();
		const int limit = search.Ways + maxWays;
		const auto room = [&]() { return search.Ways < limit && TimeLeft(search); };
		const auto bent = [&](float bend) {
			Way way = base;
			way.Bend = bend;
			way.BendDone = 0;
			return way;
		};

		float bends[32];
		Outcome ends[32];
		int ran = 0;
		for (int i = 0; i < samples && room(); ++i)
		{
			bends[i] = samples == 1 ? 0.f : -most + 2.f * most * static_cast<float>(i) / static_cast<float>(samples - 1);
			ends[i] = Run(search, bent(bends[i]));
			ran = i + 1;
			if (ends[i].What == End::Edge)
			{
				found.push_back({ bent(bends[i]), ends[i] });
				if (found.size() - had >= static_cast<size_t>(want))
					return true;
			}
		}

		// between two neighbours that end differently: halved on the bend
		for (int i = 0; i + 1 < ran && room(); ++i)
		{
			if (ends[i].What == End::Edge || ends[i + 1].What == End::Edge || !Open(ends[i], ends[i + 1]))
				continue;

			float a = bends[i], b = bends[i + 1];
			const Outcome outA = ends[i];
			for (int h = 0; h < 10 && room(); ++h)
			{
				const float middle = (a + b) * 0.5f;
				const Outcome out = Run(search, bent(middle));
				if (out.What == End::Edge)
				{
					found.push_back({ bent(middle), out });
					if (found.size() - had >= static_cast<size_t>(want))
						return true;
					break;
				}
				if (Same(out, outA))
					a = middle;
				else
					b = middle;
			}
		}

		return found.size() > had;
	}

	bool Mend(Search& search, const Way& was, bool steer, Way& way, Outcome& outcome)
	{
		const Outcome now = Run(search, was);
		if (now.What == End::Edge)
		{
			way = was;
			outcome = now;
			return true;
		}
		if (!steer)
			return false;

		// further out until it ends differently, then between: more and less of it, to both sides, and each way when there is none
		Way from = was;
		from.Turn = 0.f;
		for (float step : { 0.3f, 1.f, 2.5f, 6.f, 16.f })
		{
			for (int k = 0; k < (was.Amount > 0.f ? 4 : 8) && TimeLeft(search); ++k)
			{
				Way other = from;
				if (was.Amount > 0.f)
				{
					if (k < 2)
						other.Amount = std::clamp(was.Amount + (k == 0 ? step : -step), 0.f, ALL);
					else
					{
						const float angle = std::atan2(was.Y, was.X) + (k == 2 ? 1.f : -1.f) * (std::min)(step * 9.f, 100.f) * DEG_TO_RAD;
						other.X = cosf(angle);
						other.Y = sinf(angle);
					}
					if (other.Amount == was.Amount && k < 2)
						continue;
				}
				else
				{
					const float angle = static_cast<float>(k) * 45.f * DEG_TO_RAD;
					other.X = cosf(angle);
					other.Y = sinf(angle);
					other.Best = true;
					other.Amount = step;
				}

				const Outcome out = Run(search, other);
				if (out.What == End::Edge)
				{
					way = other;
					outcome = out;
					return true;
				}

				if (Open(out, now) && Halve(search, from, other, now, way, outcome))
					return true;
			}
		}

		return false;
	}
}
