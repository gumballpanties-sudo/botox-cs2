#include "air_model.h"

using namespace TrickCore;

namespace
{
	using namespace AirModel;

	constexpr float CLIP = 0.03125f;
	constexpr float STAND_TOP = 72.f;
	constexpr float DUCK_TOP = 54.f;

	float Dot(const Vector3D& a, const Vector3D& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	Vector3D Cross(const Vector3D& a, const Vector3D& b)
	{
		return Vector3D(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
	}

	Vector3D Along(const Vector3D& a, const Vector3D& b, float s)
	{
		return Vector3D(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s);
	}

	float Length(const Vector3D& a)
	{
		return std::sqrt(Dot(a, a));
	}

	// to 1/64
	float Grid(float value)
	{
		volatile float big = value + 196608.f;
		return big - 196608.f;
	}

	Vector3D ClipVelocity(const Vector3D& v, const Vector3D& normal)
	{
		float into = -Dot(v, normal);
		if (into <= 0.f)
			into = 0.f;
		return Along(v, normal, into + CLIP);
	}

	Vector3D Top(const Rules& world, bool ducked)
	{
		return Vector3D(world.Maxs.x, world.Maxs.y, ducked ? DUCK_TOP : STAND_TOP);
	}

	// refused = the trace budget is out (the synthetic trace must not read as a hit)
	bool Trace(Rules& world, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace, bool* refused = nullptr)
	{
		const bool ran = TraceHull("air model", start, end, mins, maxs, trace);
		if (refused)
			*refused = !ran;
		return ran && (trace.Fraction < 1.f || StartSolid(trace));
	}

	// where a move of `left` seconds ends, z on the 1/64 grid and what that leaves over
	Vector3D EndOf(const Vector3D& o, const Vector3D& v, float left, float& remainder)
	{
		const float rise = v.z * left + remainder;
		const float grid = Grid(v.z * left);
		Vector3D end(v.x * left + o.x, v.y * left + o.y, 0.f);
		volatile float z = (rise - grid) + grid;
		z = z + 196608.f;
		z = z + o.z;
		end.z = z - 196608.f;
		remainder = rise - (end.z - o.z);
		return end;
	}

	// the air acceleration's first half now, the second after the move
	Vector3D Accelerate(const Rules& world, Player& player, float wishX, float wishY, float strength, float time)
	{
		Vector3D late(0.f, 0.f, 0.f);
		if (!(strength > 0.f))
			return late;

		const float speed = strength * world.MaxSpeed;
		const float add = (std::min)(world.AirWishSpeed, speed) - (wishX * player.Velocity.x + wishY * player.Velocity.y);
		if (add > 0.f)
		{
			const float full = speed * world.AirAccelerate * player.Friction * time;
			const float half = full * 0.5f;
			float now = add;
			if (half <= add)
			{
				now = half;
				const float rest = full <= add ? half : add - half;
				late = Vector3D(wishX * rest, wishY * rest, 0.f);
			}
			player.Velocity.x += wishX * now;
			player.Velocity.y += wishY * now;
		}

		return late;
	}

	float FrictionOf(const Player& player)
	{
		return !player.OnGround && player.Velocity.z > 0.f && player.Velocity.z <= 140.f ? 0.25f : 1.f;
	}

	// the game's IsValidGround 0x1808d9980 for a world / prop hit (player hits: team rules there, treated as world here)
	bool ValidGround(const Rules& world, const CGameTrace& trace)
	{
		return trace.Entity != nullptr && !StartSolid(trace) && trace.Normal.z >= world.Standable;
	}

	// true = one of the game's zero exits ended the move: velocity and the tick's late halves are all dropped
	bool TryPlayerMove(Rules& world, Player& player, float time)
	{
		const Vector3D maxs = Top(world, player.Ducked);
		Vector3D& o = player.Origin;
		Vector3D& v = player.Velocity;
		Vector3D planes[5];
		int count = 0;
		float left = time;
		float all = 0.f;
		const Vector3D primal = v;
		Vector3D original = v;
		const float size = (std::max)(1.f, Length(v));
		const bool airborne = !player.OnGround;
		player.Touched = false;
		const float startZ = o.z;

		for (int bump = 0; bump < 4; ++bump)
		{
			const float speed = Length(v);
			if (speed == 0.f)
				break;

			Vector3D end = EndOf(o, v, left, player.Remainder);
			if (count == 1)
				end = Along(end, planes[0], CLIP);

			CGameTrace trace{};
			bool refused = false;
			const bool hit = Trace(world, o, end, world.Mins, maxs, trace, &refused);
			if (refused)
				return false;
			const float fraction = hit ? trace.Fraction : 1.f;
			float counted = fraction;
			if (all == 0.f && counted < 1.f && CLIP <= speed * left && counted * speed * left < CLIP)
				counted = 0.f;
			if (AirModel::Debug && AirModel::Debug->Count < 12)
				AirModel::Debug->B[AirModel::Debug->Count++] = { o, end, trace.Normal, fraction, counted, StartSolid(trace), player.Ducked, v };

			if (CLIP < counted * size)
			{
				original = v;
				o = fraction >= 1.f ? end : Vector3D(o.x + (end.x - o.x) * fraction, o.y + (end.y - o.y) * fraction, o.z + (end.z - o.z) * fraction);
				count = 0;
				if (world.HoldOnly && o.z != startZ)
					return false;
			}

			all += counted;
			if (counted == 1.f)
				break;

			player.Touched = true;
			left -= left * counted;
			if (count > 4)
			{
				v = Vector3D(0.f, 0.f, 0.f);
				return true;
			}

			// stop dead (0x1808e904b): falling onto a standable hit slower than 1 u/s flat
			if (airborne && v.z < 0.f && ValidGround(world, trace) && std::sqrt(v.x * v.x + v.y * v.y) < 1.f)
			{
				v = Vector3D(0.f, 0.f, 0.f);
				return true;
			}

			planes[count++] = trace.Normal;
			if (count == 1)
			{
				original = ClipVelocity(original, planes[0]);
				v = original;
				continue;
			}

			int i = 0;
			for (; i < count; ++i)
			{
				v = ClipVelocity(original, planes[i]);
				int j = 0;
				for (; j < count; ++j)
					if (j != i && Dot(v, planes[j]) < 0.f)
						break;
				if (j == count)
					break;
			}

			if (i == count)
			{
				if (count != 2)
				{
					v = Vector3D(0.f, 0.f, 0.f);
					return true;
				}

				Vector3D crease = Cross(planes[0], planes[1]);
				const float length = Length(crease);
				if (length > 0.f)
					crease = Vector3D(crease.x / length, crease.y / length, crease.z / length);
				const float along = Dot(v, crease);
				v = Vector3D(crease.x * along, crease.y * along, crease.z * along);
			}

			if (Dot(v, primal) <= 0.f)
			{
				v = Vector3D(0.f, 0.f, 0.f);
				return true;
			}
		}

		if (all == 0.f && count > 0)
		{
			v = Vector3D(0.f, 0.f, 0.f);
			return true;
		}
		return false;
	}

	// 2 units down, then the quarters of the hull
	void Categorize(Rules& world, Player& player)
	{
		player.OnGround = false;
		if (player.Velocity.z <= 140.f)
		{
			const Vector3D maxs = Top(world, player.Ducked);
			const Vector3D end(player.Origin.x, player.Origin.y, player.Origin.z - 2.f);
			CGameTrace trace{};
			if (Trace(world, player.Origin, end, world.Mins, maxs, trace) && !StartSolid(trace))
			{
				bool stand = trace.Normal.z >= world.Standable;
				for (int q = 0; q < 4 && !stand; ++q)
				{
					const Vector3D low((q & 1) ? 0.f : world.Mins.x, (q & 2) ? 0.f : world.Mins.y, world.Mins.z);
					const Vector3D high((q & 1) ? maxs.x : 0.f, (q & 2) ? maxs.y : 0.f, maxs.z);
					CGameTrace quarter{};
					stand = Trace(world, player.Origin, end, low, high, quarter) && !StartSolid(quarter) && quarter.Normal.z >= world.Standable;
				}

				if (stand)
				{
					player.OnGround = true;
					player.Velocity.z = 0.f;
				}
			}
		}

		player.Friction = FrictionOf(player);
	}
}

namespace AirModel
{
	BumpLog* Debug = nullptr;

	void Build(uintptr_t pawn, uintptr_t services, Rules& out)
	{
		out = Rules{};
		PlayerHull(pawn, services, out.Mins, out.Maxs);
		out.Maxs.z = STAND_TOP;
		out.Gravity = Read<float>(pawn, Field("C_BaseEntity", "m_flGravityScale"), 1.f) * Gravity();
		if (!Finite(out.Gravity) || out.Gravity < 1.f)
			out.Gravity = 800.f;
		out.Standable = StandableNormal();
		// the weapon caps the wish speed (live 12-08: a brake tick got 240 / 250 of the predicted speed-up with a pistol)
		out.MaxSpeed = WeaponMaxSpeed(pawn, PositiveOr(Read<float>(services, Field("CPlayer_MovementServices", "m_flMaxspeed"), 250.f), 250.f));
		out.AirWishSpeed = PositiveOr(ConVarFloat("sv_air_max_wishspeed", 30.f), 30.f);
		out.AirAccelerate = PositiveOr(ConVarFloat("sv_airaccelerate", 12.f), 12.f);
		// AirMove 0x1808e5bda..0x1808e5c0d: -(1/64 * sv_gravity * 0.5), the gravity scale not applied
		out.ApexFloor = -(0.015625f * (Gravity() * 0.5f));
	}

	void Land(Rules& world, Player& player)
	{
		Categorize(world, player);
	}

	void Tick(Rules& world, Player& player, float wishX, float wishY, float strength, float time, bool land)
	{
		const float startZ = player.Origin.z;
		// AirMove 0x1808e5bab: the jump's apex flag is read (and cleared) once vz is no longer rising
		bool apex = false;
		if (player.ApexPending && !(0.f < player.Velocity.z))
		{
			apex = player.Velocity.z > world.ApexFloor;
			player.ApexPending = false;
		}
		const Vector3D late = Accelerate(world, player, wishX, wishY, strength, time);
		const float half = world.Gravity * 0.5f * time;
		player.Velocity.z = (player.Velocity.z - world.Gravity * time) + half;
		const float flat = std::sqrt(player.Velocity.x * player.Velocity.x + player.Velocity.y * player.Velocity.y);
		if (apex && flat > 0.f)
		{
			// 0x1808e6019: flat move (3/32 at least along the wish), then the vertical one, velocity restored: never a zero exit
			const Vector3D keep = player.Velocity;
			player.Velocity.z = 0.f;
			if (flat * time < 0.09375f)
			{
				const float s = strength > 0.f ? (1.f / time) * 0.09375f : 0.f;
				player.Velocity = Vector3D(wishX * s, wishY * s, 0.f);
			}
			TryPlayerMove(world, player, time);
			player.Velocity = Vector3D(0.f, 0.f, keep.z);
			TryPlayerMove(world, player, time);
			player.Velocity = keep;
			player.Stopped = false;
		}
		else
			player.Stopped = TryPlayerMove(world, player, time);
		if (!player.Stopped)
		{
			player.Velocity.x += late.x;
			player.Velocity.y += late.y;
			player.Velocity.z -= half;
		}
		if (land && !(world.HoldOnly && player.Origin.z != startZ))
			Categorize(world, player);
	}

	void Free(const Rules& world, Player& player, float wishX, float wishY, float strength)
	{
		if (player.ApexPending && !(0.f < player.Velocity.z))
			player.ApexPending = false;
		const Vector3D late = Accelerate(world, player, wishX, wishY, strength, TICK_F);
		const float half = world.Gravity * 0.5f * TICK_F;
		player.Velocity.z = (player.Velocity.z - world.Gravity * TICK_F) + half;
		player.Origin = EndOf(player.Origin, player.Velocity, TICK_F, player.Remainder);
		player.Velocity.x += late.x;
		player.Velocity.y += late.y;
		player.Velocity.z -= half;
		player.Touched = false;
		player.Stopped = false;
		player.OnGround = false;
		player.Friction = FrictionOf(player);
	}

	void FindCuts(Rules& world, CutSearch& search, double (*clock)(), const std::function<bool(const Player& end)>& accept, std::vector<Cut>& out)
	{
		constexpr double NUDGE = 0.031;
		constexpr int SAMPLES = 60000;
		const double alongX = -search.NormalY, alongY = search.NormalX;
		const Player& start = search.Start;
		const double phase = search.Seed * 0.7548776662466927;
		const float gravity = world.Gravity;

		for (int i = 0; i < SAMPLES && out.size() < search.Wanted; ++i)
		{
			if ((i & 63) == 0 && clock() >= search.UntilMs)
				break;

			// a cut on the 1/64 and a direction: into the wall, up to a little off it
			const double a = std::fmod(phase + i * 0.6180339887498949, 1.0);
			const double b = std::fmod(0.25 + i * 0.7548776662466927, 1.0);
			const int at = 2 + static_cast<int>(a * 61.0);
			const float first = static_cast<float>(at) / 64.f * TICK_F;
			const float second = TICK_F - first;
			const double angle = (b * 2.0 - 1.0) * 1.9;
			const double c = std::cos(angle), s = std::sin(angle);
			const float x = static_cast<float>(-c * search.NormalX + s * alongX);
			const float y = static_cast<float>(-c * search.NormalY + s * alongY);

			// without a trace: which piece passes the edge, and how near it comes to the face in it
			Player p = start;
			double gap = search.Gap, inside = search.Inside;
			bool fits = false;
			for (int piece = 0; piece < 2; ++piece)
			{
				const float time = piece == 0 ? first : second;
				const Vector3D late = Accelerate(world, p, x, y, 1.f, time);
				const double up = p.Velocity.z - gravity * 0.5f * time;
				const double across = (p.Velocity.x * search.OutX + p.Velocity.y * search.OutY + up * search.OutZ) * time;
				const double approach = -(p.Velocity.x * search.NormalX + p.Velocity.y * search.NormalY) * time;
				if (across > inside * 1.006 && inside > 0.0002)
				{
					const double longest = gap * across / inside;
					fits = approach > gap * 1.0005 && approach < longest * 0.998 && (!search.Level || approach > longest - NUDGE);
					break;
				}

				gap -= approach;
				inside -= across;
				if (gap < 0.0004 || gap > 0.0312)
					break;
				p.Velocity.x += late.x;
				p.Velocity.y += late.y;
				p.Velocity.z = static_cast<float>(up - gravity * 0.5f * time);
				p.Friction = FrictionOf(p);
			}

			if (!fits)
				continue;

			++search.Tried;
			Player end = start;
			Tick(world, end, x, y, 1.f, first);
			if (end.OnGround)
				continue;
			Tick(world, end, x, y, 1.f, second);
			if (end.OnGround || !accept(end))
				continue;

			Cut cut;
			cut.X = x;
			cut.Y = y;
			cut.At = static_cast<float>(at) / 64.f;
			cut.End = end;
			out.push_back(cut);
		}
	}

	double Clock()
	{
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}
}
