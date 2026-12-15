#pragma once

#include <cmath>

namespace MovementInternal::StrafeCommon
{
	// side key that turns flight with mouse: 1 = A, -1 = D, 0 = mouse still. Facing back along flight the pair swaps.
	inline float MouseSide(float turn, float viewYaw, float velX, float velY)
	{
		if (std::fabsf(turn) <= 0.01f)
			return 0.f;

		const float side = turn > 0.f ? 1.f : -1.f;
		const float yaw = viewYaw * (3.14159265358979f / 180.f);
		const bool back = std::hypotf(velX, velY) >= 30.f && velX * std::cosf(yaw) + velY * std::sinf(yaw) < 0.f;
		return back ? -side : side;
	}
}
