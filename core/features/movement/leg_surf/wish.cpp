#ifndef LEG_SURF_WISH_CHECK
#include "leg_surf_internal.h"
#endif

#include "angle.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace LegSurf
{
	namespace
	{
		constexpr double DT = 0.015625;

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
		template <class F> double Bisect(F f, double want, bool& solved, Angle& at)
		{
			static const Angle LOW = Angle::Deg(-90.0), HIGH = Angle::Deg(90.0);
			static const std::array<Angle, 24> STEPS = []
			{
				std::array<Angle, 24> a;
				for (int i = 0; i < 24; i++)
					a[i] = Angle::Deg(std::ldexp(90.0, -i));
				return a;
			}();
			double lo = -90.0, hi = 90.0;
			double fLo = f(LOW);
			if (fLo <= want && want <= f(HIGH))
			{
				Angle low = LOW;
				at = HIGH;
				for (int i = 0; i < 24; i++)
				{
					double mid = 0.5 * (hi + lo);
					const Angle m = low.Plus(STEPS[i]);
					double v = f(m);
					if (want <= v)
					{
						hi = mid;
						at = m;
					}
					if (v < want)
					{
						lo = mid;
						low = m;
					}
				}
				solved = true;
				return hi;
			}
			solved = false;
			at = want < fLo ? LOW : HIGH;
			return want < fLo ? -90.0 : 90.0;
		}

		struct TwoPieceModel
		{
			double vx, vy, cap, k, gap, f1, f2, vyTarget;
			double a2 = 0.0, rem = 0.0;

			// frame-y travel over the tick with piece 1 at a1; piece 2 is solved so the tick ends at vyTarget
			double Eval(const Angle& a1)
			{
				const double c = a1.C, s = a1.S;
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
				auto gainY = [&](const Angle& a) { return a.S * PieceGain(cap - (a.C * vx1 + a.S * vy1), f2 * k); };
				bool solved;
				Angle at2;
				a2 = Bisect(gainY, need, solved, at2);
				double p1 = vy * f1 * DT + d1;
				rem = gap - p1;
				const double c2 = at2.C, s2 = at2.S;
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
		Angle at1;
		double a1 = Bisect([&](const Angle& a) { return m.Eval(a); }, want, solved, at1);
		double total = m.Eval(at1);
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
		auto g = [&](const Angle& a)
		{
			double add = cap - (vx * a.C + vy * a.S);
			return add > 0.0 ? a.S * (std::min)(add, lim) * fdt : 0.0;
		};
		static const Angle NEXT = Angle::Deg(0.0001), QUARTER = Angle::Deg(45.0);
		Angle low = Angle::Deg(90.0), step = QUARTER;
		double lo = 90.0, hi = 180.0;
		for (int i = 0; i < 20; i++, step = step.Half())
		{
			double mid = 0.5 * (hi + lo);
			const Angle m = low.Plus(step);
			if (g(m) < g(m.Plus(NEXT)))
			{
				lo = mid;
				low = m;
			}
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
			return [=](const Angle& a)
			{
				double add = cap - (pvx * a.C + pvy * a.S);
				double d = add > 0.0 ? a.S * (std::min)(add, f * k * 0.5) * (f * DT) : 0.0;
				return pvy * f * DT + d;
			};
		};
		bool ok1, ok2;
		Angle at1, at2;
		double a1 = Bisect(travel(vx, vy, f1), static_cast<double>(s.Gap) - gapAtCut, ok1, at1);
		const double c = at1.C, sn = at1.S;
		double tot = PieceGain(cap - (c * vx + vy * sn), f1 * k);
		double a2 = Bisect(travel(c * tot + vx, sn * tot + vy, f2), gapAtCut - endGap, ok2, at2);
		HeaderOut(s, n, a1, a2, out);
		return ok1 && ok2;
	}
}
