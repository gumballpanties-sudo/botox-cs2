#include "leg_surf_internal.h"

#include <algorithm>
#include <cmath>

namespace LegSurf
{
	namespace
	{
		constexpr double HOLD_MESH = 0.02734375;
		constexpr double HOLD_GROUND = static_cast<double>(0.0057f);
		constexpr double FALLBACK_BAND = 0.03125;
		constexpr double FALLBACK_OUT = 0.062199999985750765;
		constexpr double WINDOW = static_cast<double>(0.0008f);
		constexpr double AIM = static_cast<double>(0.0003f);
		constexpr float WEAK_PUSH = 20.f; // a ducked hull's accel a tick is 16, a standing one's 47
		constexpr double SPEEDS[5] = { 30.0, 24.0, 18.0, 12.0, 6.0 };

		float GapOf(const Sit& s, const TickRec& r) { return s.GapAt(r.Origin.x, r.Origin.y); }

		bool NearEnough(const Sit& s, const TickRec& r)
		{
			const Vector3D& o = s.S->P.Origin;
			return ((s.Gap + (r.Origin.x - o.x) * s.Nx + (r.Origin.y - o.y) * s.Ny) - s.Gap) + s.MinGap <= 2.f;
		}

		bool SpeedTable(const World& w, const Sit& s, const Body& start, double T, double hi, double t, Cand& io)
		{
			const double lo2 = T + -0.0005, hi2 = hi + 0.002;
			for (double v : SPEEDS)
			{
				Sit tmp = s;
				tmp.VInto = static_cast<float>(v);
				Plan p0;
				double e0 = 0.0;
				WishAngle(tmp, 32, 1000.0, 0.0, p0, nullptr, &e0);
				double dg = static_cast<double>(s.Gap) - e0;
				if (!(0.0 <= dg))
					continue;

				double t2 = t + dg, e2 = 0.0;
				Plan p;
				WishAngle(s, 32, t2, v, p, nullptr, &e2);
				if (!(t2 + -0.0005 <= e2))
					continue;

				Body end;
				TickRec r = SimPlan(w, start, p, &end);
				if (!r.Ok || r.Ended)
					continue;
				float into = -(s.Nx * r.Vx + s.Ny * r.Vy);
				if (!(t2 + -0.002 < GapOf(s, r)) || !(into < v + 1.0) || !NearEnough(s, r))
					continue;

				Sit next{};
				next.S = &end;
				next.Tick = s.Tick + 1;
				next.SlideOk = true;
				next.SlideYaw = 0.f;
				next.Side = 1.f;
				next.VMax = next.AccelTick = next.HalfUlpN = next.TolF = next.Support = 0.f;
				if (!Acquire(w, next))
					continue;

				Plan p2;
				WishAngle(next, 32, t, 0.0, p2, nullptr, nullptr);
				TickRec r2 = SimPlan(w, end, p2);
				if (!r2.Ok || r2.Ended)
					continue;
				double g2 = GapOf(next, r2);
				// deviation: still short of the target after the next tick = keep this speed (else a wide gap creeps in 0.18 u a tick, 0.47 here)
				if (lo2 <= g2 && (g2 <= hi2 || SteerHold))
				{
					io.P = p;
					io.R = r;
					return true;
				}
			}
			return false;
		}

		// deviation (12-15): a rise has few ticks to its line: the longest press into the wall that can still stop at T. The speed table
		// creeps, a ducked hull (a third of the push) was 0.2 .. 0.5 u off when the line passed
		bool CloseIn(const World& w, const Sit& s, const Body& start, double T, Cand& io)
		{
			const float vz = start.P.Velocity.z;
			const double push = s.AccelTick * (vz > 140.f && vz - w.Rules.Gravity / 64.f <= 140.f ? 0.25 : 1.0);
			if (!(push > 1.0))
				return false;
			const auto takes = [&](int n)
				{
					Plan p;
					p.Fwd0 = n > 0;
					p.Yaw0 = p.Yaw1 = Norm180(90.f * s.Side + s.SlideYaw);
					if (n > 0 && n < 64)
					{
						p.Type = 2;
						p.N = n;
					}
					const TickRec r = SimPlan(w, start, p);
					if (!r.Ok || r.Ended)
						return false;
					double v = -(s.Nx * r.Vx + s.Ny * r.Vy), need = T;
					for (; v > 0.01; v -= (std::min)(push, v))
						need += (v - 0.5 * (std::min)(push, v)) * 0.015625;
					if (GapOf(s, r) < need)
						return false;
					io.P = p;
					io.R = r;
					return true;
				};
			if (takes(64))
				return true;
			int lo = 0, hi = 64;
			if (!takes(0))
				return false;
			while (hi - lo > 2)
			{
				const int mid = (lo + hi) / 2;
				(takes(mid) ? lo : hi) = mid;
			}
			return true;
		}

		// deviation (12-17): a gap one tick cannot close: the hardest push that can still stop at T, straight off the wall (the whole accel a
		// tick). The speed table never goes over 30 u/s in. Falls only (a rise: bounces after a bhop 577 -> 563)
		bool FastIn(const World& w, const Sit& s, const Body& start, double T, Cand& io)
		{
			if (!SteerHold || s.Rising || !s.SlideOk || !(s.AccelTick > 1.f))
				return false;
			const double push = s.AccelTick;
			bool have = false;
			const auto takes = [&](float yaw)
				{
					Plan p;
					p.Fwd0 = true;
					p.Yaw0 = p.Yaw1 = Norm180(yaw * s.Side + s.SlideYaw);
					const TickRec r = SimPlan(w, start, p);
					if (!r.Ok || r.Ended)
						return false;
					double v = -(s.Nx * r.Vx + s.Ny * r.Vy), need = T;
					for (; v > 0.01; v -= (std::min)(push, v))
						need += (v - 0.5 * (std::min)(push, v)) * 0.015625;
					if (GapOf(s, r) < need || !NearEnough(s, r))
						return false;
					io.P = p;
					io.R = r;
					return have = true;
				};
			float lo = -90.f, hi = (std::min)(atan2f(s.VInto, (std::max)(s.VAlong, 0.f)) * 57.29578f + 90.f, 120.f);
			if (takes(hi))
				return true;
			for (int i = 0; i < 8; ++i)
			{
				const float mid = 0.5f * (lo + hi);
				(takes(mid) ? lo : hi) = mid;
			}
			return have;
		}

		// T0 = the commit's first target: the coast accept bound moves with T - T0 on the fallback calls
		bool GapSolve(const World& w, const Sit& s, double T, double T0, Cand& io)
		{
			const Body& start = *s.S;
			const double g0 = s.GapAt(s.Pred.x, s.Pred.y);
			const double hi = T + WINDOW;

			if (T <= g0 && g0 <= hi && std::fabs(s.VInto) < 0.1f)
			{
				TickRec r = SimPlan(w, start, Plan{});
				if (r.Ok && !r.Ended && GapOf(s, r) < static_cast<float>((T - T0) + 0.03125) + -0.0002f)
				{
					io.P = Plan{};
					io.P.Type = 3;
					io.R = r;
					return true;
				}
			}

			double t = T + AIM;
			Plan p;
			double pred = 0.0;
			bool reach = WishAngle(s, 32, t, 0.0, p, nullptr, &pred);
			if (!reach && t + 0.002 < pred && ((s.Rising && s.AccelTick < WEAK_PUSH && CloseIn(w, s, start, T, io)) || FastIn(w, s, start, T, io) || SpeedTable(w, s, start, T, hi, t, io)))
				return true;

			double corr = 0.0;
			for (int it = 0;; it++)
			{
				if (it)
					WishAngle(s, 32, t - corr, 0.0, p, nullptr, &pred);
				TickRec r = SimPlan(w, start, p);
				if (!r.Ok || r.Ended)
					return false;
				double g = GapOf(s, r);
				double err = g - pred;
				bool hit = pred <= hi ? (g <= hi && T <= g && std::fabs(err) < 0.002) : hi < g;
				if (hit)
				{
					if (!NearEnough(s, r))
						return false;
					io.P = p;
					io.R = r;
					return true;
				}
				if (it == 2)
					return false;
				if (std::fabs(err) < 0.01)
					corr += err;
				else
					t += AIM;
			}
		}
	}

	bool SteerHold = false;
	double RiseGap = 0.0;

	namespace
	{
		constexpr float HELD_VZ = -9.5f;

		// the tick after a catch or a hold (vz still reset): stay on the edge. A coast whose next tick also stays, else steer the gap to
		// a spot where it does (into-wall speed 0). Lab 12-12: engine-alone falls held 258 -> 537
		bool HoldOn(const World& w, const Sit& s, const Body& start, Cand& io)
		{
			const float vz = start.P.Velocity.z;
			if (!s.SlideOk || !(vz > HELD_VZ && vz < 0.f) || !(s.Gap < 0.0625f))
				return false;
			const auto held = [](const TickRec& r, float z) { return r.Ok && !r.Ended && r.Vz > HELD_VZ && r.Vz < 0.f && r.Origin.z > z - 0.0625f; };
			const float yaw = 0.0174532924f * s.SlideYaw, cs = std::cos(yaw), sn = std::sin(yaw);
			bool have = false;
			const auto take = [&](const Plan& p) -> bool
				{
					Body end;
					const TickRec r = SimPlan(w, start, p, &end);
					if (!held(r, start.P.Origin.z) || !(s.VAlong * 0.5f <= cs * r.Vx + sn * r.Vy))
						return false;
					const bool stays = held(SimPlan(w, end, Plan{}), r.Origin.z);
					if (stays || !have)
					{
						have = true;
						io.P = p;
						io.R = r;
					}
					return stays;
				};
			Plan p;
			p.Type = 3;
			if (take(p))
				return true;
			for (const double t : { static_cast<double>(s.Gap), 0.020, 0.016, 0.024, 0.012, 0.027, 0.008, 0.004 })
			{
				WishAngle(s, 32, t, 0.0, p, nullptr, nullptr);
				if (take(p))
					return true;
			}
			return have;
		}
	}

	namespace
	{
		constexpr float DEEP_VZ = -60.f; // slower falls (a jump just over the ledge) lose catches with it
		constexpr double DEEP_GAP = 0.012;

		// on the fall, already inside the 7/256 skin: creep on toward the wall as fast as no sweep meets it. A held tick on a line flush in the
		// wall leaves the box 1/2048 u further off, past 7/256 nothing holds: the gap it arrives with is how long it rides (lab 12-15).
		// Not over a slope's edge: it catches from 7/256, not from deep in (lab 12-17: 77 won, 7 lost)
		bool Deepen(const World& w, const Sit& s, const Body& start, Cand& io)
		{
			const float vz = start.P.Velocity.z;
			if (!s.MeshPlane || s.SlopeTop || !(vz < DEEP_VZ) || !(s.Gap < BAND) || !(s.Gap > DEEP_GAP))
				return false;
			const float full = (start.P.Ducked ? w.Rules.MaxSpeed * DUCK_WISH : w.Rules.MaxSpeed) * w.Rules.AirAccelerate * start.P.Friction / 64.f;
			const float in0 = -(s.Nx * start.P.Velocity.x + s.Ny * start.P.Velocity.y), along0 = -s.Ny * start.P.Velocity.x + s.Nx * start.P.Velocity.y;
			const float into = atan2f(-s.Ny, -s.Nx) * 57.29578f, sign = along0 >= 0.f ? -1.f : 1.f;
			for (const float v : { 0.2f, 0.14f, 0.1f, 0.075f, 0.055f, 0.04f, 0.028f, 0.0157f })
			{
				if (s.Gap - v / 64.f < DEEP_GAP - 0.0005f)
					continue;
				float in = in0, along = std::fabs(along0);
				Plan p;
				p.Fwd0 = true;
				p.Yaw0 = p.Yaw1 = Norm180(into + sign * LeanFor(full, v, 1.f, 1.f, in, along));
				const TickRec r = SimPlan(w, start, p);
				if (!r.Ok || r.Ended || !(GapOf(s, r) < s.Gap - 1e-4f) || !(r.Vz < vz - 12.f) || !(-(s.Nx * r.Vx + s.Ny * r.Vy) > 0.f))
					continue;
				io.P = p;
				io.R = r;
				return true;
			}
			return false;
		}
	}

	bool Commit(const World& w, const Sit& s, Cand& io)
	{
		if (!s.MeshPlane && !s.GroundFound)
			return false;
		const double T0 = s.MeshPlane && s.Rising && RiseGap > 0.0 ? RiseGap : s.MeshPlane ? HOLD_MESH : (s.GroundFound ? HOLD_GROUND : HOLD_MESH);
		const float yaw = 0.0174532924f * s.SlideYaw;
		const float cs = std::cos(yaw), sn = std::sin(yaw);
		auto keeps = [&](const TickRec& r) { return s.VAlong * 0.5f <= cs * r.Vx + sn * r.Vy; };

		// deviation: a coast that holds (z kept) while the gap is still under the target stays; pushing out to 7/256 dropped deep catches
		{
			const Body& start = *s.S;
			if (SteerHold && HoldOn(w, s, start, io))
				return true;
			if (SteerHold && Deepen(w, s, start, io))
				return true;
			if (s.GapAt(s.Pred.x, s.Pred.y) < T0)
			{
				TickRec r = SimPlan(w, start, Plan{});
				if (r.Ok && !r.Ended && r.Origin.z == start.P.Origin.z)
				{
					io.P = Plan{};
					io.P.Type = 3;
					io.R = r;
					return true;
				}
			}
		}
		Cand tmp = io;
		if (!GapSolve(w, s, T0, T0, tmp))
			return false;
		io = tmp;
		if (!s.SlideOk || s.VAlong < 10.f || keeps(io.R))
			return true;

		tmp = io;
		if (GapSolve(w, s, FALLBACK_BAND, T0, tmp) && keeps(tmp.R))
		{
			io = tmp;
			return true;
		}
		tmp = io;
		if (GapSolve(w, s, FALLBACK_OUT, T0, tmp) && keeps(tmp.R))
			io = tmp;
		return true;
	}
}
