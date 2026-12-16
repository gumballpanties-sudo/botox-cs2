#pragma once

#include <cmath>

namespace LegSurf
{
	// an angle as its cos / sin. A bisection turns the last one by the next half step: no sin / cos a step (12-16: they were a quarter of
	// the engine's CPU time), off by some 1e-15 at most
	struct Angle
	{
		double C = 1.0, S = 0.0;

		static Angle Deg(double deg)
		{
			const double r = deg * 3.141592653589793 / 180.0;
			return { std::cos(r), std::sin(r) };
		}
		Angle Plus(const Angle& b) const { return { C * b.C - S * b.S, S * b.C + C * b.S }; }
		// -90 .. 90 deg
		Angle Half() const
		{
			const double c = std::sqrt(0.5 * (1.0 + C));
			return { c, S / (2.0 * c) };
		}
	};
}
