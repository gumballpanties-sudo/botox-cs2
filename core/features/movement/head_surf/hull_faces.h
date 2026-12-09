#pragma once

// A triangle of a convex hull (props, pipes, beams of world_physics m_hulls) as a wall face for the head surf lips: its outward
// normal (level part and full) and planes, and its corners turned so their own normal points out. Walls and faces leaning back
// up to maxLean (normal z) count. No game types: tools\head_hull_check.cpp.

#include <algorithm>
#include <cmath>
#include <utility>

namespace head_hulls
{
	struct Face
	{
		float NormalX = 0.f, NormalY = 0.f;   // level, unit (snapped to an axis when within 1e-4)
		float Normal[3] = {};                  // the face's own (a wall: the level one)
		double Plane = 0.0;                    // level normal . the first corner
		double Plane3 = 0.0;                   // Normal . the first corner
	};

	// false: not a wall (leans over, too flat, degenerate). V: anything with x y z.
	template <class V> bool Vertical(V& a, V& b, V& c, double centreX, double centreY, Face& out, float maxLean = 0.f)
	{
		const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
		const double vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
		double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
		const double size = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (!(size > 1e-6))
			return false;
		nx /= size;
		ny /= size;
		nz /= size;

		const double flat = std::hypot(nx, ny);
		if (!(flat > 0.5))
			return false;
		if ((centreX - a.x) * nx + (centreY - a.y) * ny > 0.0)
		{
			nx = -nx;
			ny = -ny;
			nz = -nz;
			std::swap(b, c);
		}
		if (nz < -0.01 || nz > (std::max)(0.01, static_cast<double>(maxLean)))
			return false;

		const bool wall = std::fabs(nz) <= 0.01;
		float x = static_cast<float>(nx / flat), y = static_cast<float>(ny / flat);
		if (std::fabs(x) < 0.0001f)
		{
			x = 0.f;
			y = y >= 0.f ? 1.f : -1.f;
		}
		else if (std::fabs(y) < 0.0001f)
		{
			x = x >= 0.f ? 1.f : -1.f;
			y = 0.f;
		}

		out.NormalX = x;
		out.NormalY = y;
		out.Normal[0] = wall ? x : static_cast<float>(nx);
		out.Normal[1] = wall ? y : static_cast<float>(ny);
		out.Normal[2] = wall ? 0.f : static_cast<float>(nz);
		out.Plane = static_cast<double>(x) * a.x + static_cast<double>(y) * a.y;
		out.Plane3 = static_cast<double>(out.Normal[0]) * a.x + static_cast<double>(out.Normal[1]) * a.y + static_cast<double>(out.Normal[2]) * a.z;
		return true;
	}
}
