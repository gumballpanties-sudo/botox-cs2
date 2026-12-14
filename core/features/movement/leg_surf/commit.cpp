#include "leg_surf_internal.h"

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

		// T0 = the commit's first target: the coast accept bound moves with T - T0 on the fallback calls
		bool GapSolve(const World& w, const Sit& s, double T, double T0, Cand& io)
		{
			const Body& start = s.Base ? *s.Base : *s.S;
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
			if (!reach && t + 0.002 < pred && SpeedTable(w, s, start, T, hi, t, io))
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

	bool Commit(const World& w, const Sit& s, Cand& io)
	{
		if (!s.MeshPlane && !s.GroundFound)
			return false;
		const double T0 = s.MeshPlane ? HOLD_MESH : (s.GroundFound ? HOLD_GROUND : HOLD_MESH);
		const float yaw = 0.0174532924f * s.SlideYaw;
		const float cs = std::cos(yaw), sn = std::sin(yaw);
		auto keeps = [&](const TickRec& r) { return s.VAlong * 0.5f <= cs * r.Vx + sn * r.Vy; };

		// deviation: a coast that holds (z kept) while the gap is still under the target stays; pushing out to 7/256 dropped deep catches
		{
			const Body& start = s.Base ? *s.Base : *s.S;
			if (SteerHold && HoldOn(w, s, start, io))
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
