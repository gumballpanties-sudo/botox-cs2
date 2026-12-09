#pragma once

// A triangle of a convex hull (props, pipes, beams of world_physics m_hulls) as a wall face for the head surf lips: its level
// outward normal and plane, and its corners turned so their own normal points out. No game types: tools\head_hull_check.cpp.

#include <cmath>
#include <utility>

namespace head_hulls
{
	struct Face
	{
		float NormalX = 0.f, NormalY = 0.f;
		double Plane = 0.0;   // normal . a point of it
	};

	// false: not a wall (slanted, flat, degenerate). V: anything with x y z.
	template <class V> bool Vertical(V& a, V& b, V& c, double centreX, double centreY, Face& out)
	{
		const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
		const double vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
		double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz;
		const double nz = ux * vy - uy * vx;
		const double size = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (!(size > 1e-6) || std::fabs(nz / size) > 0.01)
			return false;

		const double flat = std::hypot(nx, ny);
		nx /= flat;
		ny /= flat;
		if ((centreX - a.x) * nx + (centreY - a.y) * ny > 0.0)
		{
			nx = -nx;
			ny = -ny;
			std::swap(b, c);
		}

		float x = static_cast<float>(nx), y = static_cast<float>(ny);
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
		out.Plane = static_cast<double>(x) * a.x + static_cast<double>(y) * a.y;
		return true;
	}
}
