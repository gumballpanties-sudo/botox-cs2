#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// server 0x180b6f610 runs on every received cmd; the client's copy (0x180961020) runs inside the game's CreateMove, before our
// edits. Out-of-range values we write are predicted raw here and changed on the server: change them the same way first.
namespace server_sanitize
{
	inline bool Finite(float v)
	{
		uint32_t bits;
		std::memcpy(&bits, &v, 4);
		return (bits & 0x7f800000u) != 0x7f800000u;
	}

	// base view angle (inline in 0x180b6f610), NaN / inf -> 0
	inline float BaseAngle(float v)
	{
		if (v < -180.f || 180.f < v)
		{
			v = v - std::floor(v * 0.0027777778f + 0.5f) * 360.f;
			if (v <= -180.f)
				v = -180.f;
			if (180.f <= v)
				v = 180.f;
		}
		return Finite(v) ? v : 0.f;
	}

	// AngleNormalize 0x1801fd590 for step pitch / yaw deltas (comiss: NaN takes the wrap path, stays NaN), NaN / inf -> 0
	inline float StepAngle(float v)
	{
		if (!(v >= -180.f) || !(v <= 180.f))
		{
			v = v - std::floor(v * 0.0027777778f + 0.5f) * 360.f;
			v = (std::max)(v, -180.f);
			v = (std::min)(v, 180.f);
		}
		return Finite(v) ? v : 0.f;
	}

	// base moves (limit 10), step analog moves (10), step when (2): out of range or not finite -> 0
	inline float Limit(float v, float limit)
	{
		return !Finite(v) || std::fabs(v) > limit ? 0.f : v;
	}

	// writes `value` when its bits differ; true = changed
	inline bool Set(float& field, float value)
	{
		if (!std::memcmp(&field, &value, 4))
			return false;
		field = value;
		return true;
	}
}
