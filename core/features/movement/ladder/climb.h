#pragma once
#include <cmath>
#include <initializer_list>

// CS2 LadderMove (client.dll 0x1808dbd70, speed 0x1808c6770): climb speed = rate * (into * cos(pitch) - forward * sin(pitch) + side),
// keys count as +-1, rate 200, 68 with walk or duck held
namespace LadderClimb
{
	constexpr float RATE = 200.f;
	constexpr float RATE_WALK = 68.f;
	// the ground check finds nothing above this vz: no jump
	constexpr float GROUND_VZ = 140.f;

	// the view pitch these keys climb at `speed` with, the one nearest to `from`. false = they cannot (strafe keys climb the same at any pitch)
	// ponytail: upright ladder normal, a leaning one is off by its z
	inline bool PitchFor(float forward, float left, float yaw, float normalX, float normalY, float rate, float speed, float from, float& pitch)
	{
		constexpr float RAD = 0.01745329252f;
		const float c = std::cos(yaw * RAD), s = std::sin(yaw * RAD);
		const float into = -forward * (c * normalX + s * normalY);
		const float side = -left * (c * normalY - s * normalX);
		const float size = std::sqrt(into * into + forward * forward);
		const float want = speed / rate - side;
		if (size < 0.01f || !(std::fabs(want) <= size))
			return false;

		const float turn = std::acos(want / size), base = std::atan2(forward, into);
		bool any = false;
		for (const float angle : { turn - base, -turn - base })
		{
			const float p = std::remainder(angle / RAD, 360.f);
			if (std::fabs(p) > 89.f || (any && std::fabs(p - from) >= std::fabs(pitch - from)))
				continue;
			pitch = p;
			any = true;
		}
		return any;
	}
}
