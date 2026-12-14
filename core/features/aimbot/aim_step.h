#pragma once
#include <cmath>
#include <cstdint>

namespace n_aim_step
{
	// part of the way to the target this pass covers: 1/smooth per 64 Hz tick by real time, smooth 1 = all of it
	inline float share( const float smooth, const float dt )
	{
		return smooth <= 1.f ? 1.f : 1.f - std::pow( 1.f - 1.f / smooth, dt * 64.f );
	}

	struct shot_hold_t {
		bool on           = false;
		std::uint32_t cmd = 0;
		float pitch = 0.f, yaw = 0.f;

		bool holds( const std::uint32_t number ) const { return on && cmd == number; }

		// first ready pass of a cmd wins; smooth on = nothing held
		void take( const std::uint32_t number, const float smooth, const bool ready, const float p, const float y )
		{
			if ( smooth > 1.f || !ready || holds( number ) )
				return;
			*this = { true, number, p, y };
		}
	};
}
