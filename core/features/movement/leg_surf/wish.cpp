#ifndef LEG_SURF_WISH_CHECK
#include "leg_surf_internal.h"
#endif

#include <algorithm>
#include <cmath>

namespace LegSurf
{
	namespace
	{
		constexpr double DT = 0.015625;

		double Rad(double deg) { return deg * 3.141592653589793 / 180.0; }

		// velocity gain of one piece: half accel before the move, half after, same wish dir
		double PieceGain(double add, double full)
		{
			if (!(add > 0.0))
				return 0.0;
			double h = full * 0.5;
			if (!(h <= add))
				return add;
			return h + (add < full ? add - h : h);
		}

		// 24 steps on [-90, 90]: smallest angle whose value reaches want (f assumed rising)
		template <class F> double Bisect(F f, double want, bool& solved)
		{
			double lo = -90.0, hi = 90.0;
			double fLo = f(-90.0);
			if (fLo <= want && want <= f(90.0))
			{
				for (int i = 0; i < 24; i++)
				{
					double mid = 0.5 * (hi + lo);
					double v = f(mid);
					if (want <= v)
						hi = mid;
					if (v < want)
						lo = mid;
				}
				solved = true;
				return hi;
			}
			solved = false;
			return want < fLo ? -90.0 : 90.0;
		}

		struct TwoPieceModel
		{
			double vx, vy, cap, k, gap, f1, f2, vyTarget;
			double a2 = 0.0, rem = 0.0;

			// frame-y travel over the tick with piece 1 at a1; piece 2 is solved so the tick ends at vyTarget
			double Eval(double a1)
			{
				double r = Rad(a1), c = std::cos(r), s = std::sin(r);
				double add = cap - (c * vx + vy * s);
				double vxg = 0.0, vyg = 0.0, d1 = 0.0;
				if (add > 0.0)
				{
					double ga = f1 * k * 0.5;
					double tot = PieceGain(add, f1 * k);
					if (!(ga <= add))
						ga = add;
					vyg = s * tot;
					vxg = c * tot;
					d1 = s * f1 * DT * ga;
				}
				double vx1 = vxg + vx, vy1 = vyg + vy;
				double need = vyTarget - vy1;
				auto gainY = [&](double a)
				{
					double ra = Rad(a), ca = std::cos(ra), sa = std::sin(ra);
					return sa * PieceGain(cap - (ca * vx1 + sa * vy1), f2 * k);
				};
				bool solved;
				a2 = Bisect(gainY, need, solved);
				double p1 = vy * f1 * DT + d1;
				rem = gap - p1;
				double r2 = Rad(a2), c2 = std::cos(r2), s2 = std::sin(r2);
				double add2 = cap - (c2 * vx1 + s2 * vy1);
				double d2 = add2 > 0.0 ? s2 * f2 * DT * (std::min)(add2, f2 * k * 0.5) : 0.0;
				return f2 * vy1 * DT + p1 + d2;
			}
		};

		float FrameYaw(const Sit& s, double a) { return Norm180(static_cast<float>(a * s.Side + s.SlideYaw)); }

		void HeaderOut(const Sit& s, int n, double a1, double a2, Plan& out)
		{
			out = Plan{};
			out.Type = 2;
			out.N = n;
			out.Fwd0 = out.Fwd1 = true;
			out.Yaw0 = FrameYaw(s, a1);
			out.Yaw1 = FrameYaw(s, a2);
		}
	}

	bool WishAngle(const Sit& s, int n, double hold, double vyTarget, Plan& out, double* gapAtCut, double* endGap)
	{
		TwoPieceModel m{ s.VAlong, s.VInto, s.VMax, s.AccelTick, s.Gap, n * DT, 0.0, vyTarget };
		m.f2 = 1.0 - m.f1;
		double want = static_cast<double>(s.Gap) - hold;
		bool solved;
		double a1 = Bisect([&](double a) { return m.Eval(a); }, want, solved);
		double total = m.Eval(a1);
		HeaderOut(s, n, a1, m.a2, out);
		if (gapAtCut)
			*gapAtCut = m.rem;
		if (endGap)
			*endGap = static_cast<double>(s.Gap) - total;
		return solved;
	}

	double ThetaMax(const Sit& s, int n, double accelScale)
	{
		double f2 = 1.0 - n * DT, fdt = f2 * DT;
		double cap = s.VMax, vx = s.VAlong, vy = s.VInto, lim = 0.5 * s.AccelTick * accelScale * f2;
		auto g = [&](double a)
		{
			double r = Rad(a), c = std::cos(r), sn = std::sin(r);
			double add = cap - (vx * c + vy * sn);
			return add > 0.0 ? sn * (std::min)(add, lim) * fdt : 0.0;
		};
		double lo = 90.0, hi = 180.0;
		for (int i = 0; i < 20; i++)
		{
			double mid = 0.5 * (hi + lo);
			if (g(mid) < g(mid + 0.0001))
				lo = mid;
			else
				hi = mid;
		}
		return lo;
	}

	bool SolveTwoPiece(const Sit& s, int n, double gapAtCut, double endGap, Plan& out, double end)
	{
		double cap = s.VMax, k = s.AccelTick, vx = s.VAlong, vy = s.VInto;
		double f1 = n * DT, f2 = end - f1;
		auto travel = [&](double pvx, double pvy, double f)
		{
			return [=](double a)
			{
				double r = Rad(a), c = std::cos(r), sn = std::sin(r);
				double add = cap - (pvx * c + pvy * sn);
				double d = add > 0.0 ? sn * (std::min)(add, f * k * 0.5) * (f * DT) : 0.0;
				return pvy * f * DT + d;
			};
		};
		bool ok1, ok2;
		double a1 = Bisect(travel(vx, vy, f1), static_cast<double>(s.Gap) - gapAtCut, ok1);
		double r = Rad(a1), c = std::cos(r), sn = std::sin(r);
		double tot = PieceGain(cap - (c * vx + vy * sn), f1 * k);
		double a2 = Bisect(travel(c * tot + vx, sn * tot + vy, f2), gapAtCut - endGap, ok2);
		HeaderOut(s, n, a1, a2, out);
		return ok1 && ok2;
	}
}
