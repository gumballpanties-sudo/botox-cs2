#pragma once

#include <cfloat>
#include <cmath>

// server wraps step yaw delta to [-180, 180], client not: delta past it = server yaw - 360, other sin/cos bits, catch lost (12-13)
namespace StepYaw
{
	// same angle, within half a turn of view
	inline float NearView(float viewYaw, float yaw)
	{
		for (int i = 0; i < 4 && yaw - viewYaw > 180.f; ++i)
			yaw -= 360.f;
		for (int i = 0; i < 4 && yaw - viewYaw < -180.f; ++i)
			yaw += 360.f;
		return yaw;
	}

	// yaw a cmd gives exactly: view + (yaw - view) == yaw
	inline float Reachable(float viewYaw, float yaw)
	{
		yaw = NearView(viewYaw, yaw);
		for (int i = 0; i < 4; ++i)
		{
			const float sum = viewYaw + (yaw - viewYaw);
			if (sum == yaw)
				break;
			yaw = sum;
		}
		return yaw;
	}

	// step delta giving exactly yaw (moved near view) on top of view
	inline float Delta(float viewYaw, float& yaw)
	{
		yaw = NearView(viewYaw, yaw);
		float delta = yaw - viewYaw;
		for (int i = 0; i < 8 && viewYaw + delta != yaw; ++i)
			delta = std::nextafterf(delta, viewYaw + delta < yaw ? FLT_MAX : -FLT_MAX);
		return delta;
	}
}
