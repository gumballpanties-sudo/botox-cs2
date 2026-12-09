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
				if (lo2 <= g2 && g2 <= hi2)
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
