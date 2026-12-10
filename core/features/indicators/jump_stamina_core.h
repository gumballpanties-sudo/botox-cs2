#pragma once

/* 2026 jump code ( sv_legacy_jump 0 ): m_flStamina stays 0, jump strength = client 0x1808c07c0. no game deps: tools/jump_stamina_check.cpp */

#include <algorithm>
#include <cmath>

namespace n_jump_stamina
{
	/* since_land_s = ( now - m_ModernJump landed tick/frac + 1 tick ) seconds; land_vz < 0 when falling */
	inline float impulse_mul( const float land_vz, const float since_land_s, const float stamina )
	{
		float mul = std::min( std::clamp( 1.f + land_vz * 0.0005f, 0.2f, 1.f ) + since_land_s * 0.6f, 1.f );
		if ( stamina > 0.f )
			mul *= std::clamp( 1.f - stamina / 100.f, 0.f, 1.f );
		return mul;
	}

	/* csgo scale: jump mul = 1 - stamina / 100 */
	inline float as_stamina( const float mul ) { return std::isfinite( mul ) ? std::clamp( ( 1.f - mul ) * 100.f, 0.f, 100.f ) : 0.f; }
}
