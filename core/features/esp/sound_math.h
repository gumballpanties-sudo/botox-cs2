#pragma once

#include <algorithm>
#include <cmath>

/* pure: tools/sound_shot_check.cpp */
namespace n_sound_math
{
	inline constexpr int k_max_points = 16;

	/* one soundevent's own volume + distance -> volume curve ( vsndevts "volume", "distance_volume_mapping_curve" ) */
	struct event_t {
		float m_volume = 1.f;
		int m_points   = 0; // 0 = no curve, same volume everywhere
		float m_distance[ k_max_points ]{ };
		float m_gain[ k_max_points ]{ };
	};

	// ponytail: straight lines between curve points, the game bends them with tangents ( few % off in volume, same start and end )
	inline float volume_at( const event_t& event, const float distance )
	{
		if ( event.m_points <= 0 )
			return event.m_volume;
		if ( distance <= event.m_distance[ 0 ] )
			return event.m_volume * event.m_gain[ 0 ];
		for ( int i = 1; i < event.m_points; ++i ) {
			if ( distance > event.m_distance[ i ] )
				continue;
			const float span = event.m_distance[ i ] - event.m_distance[ i - 1 ];
			const float t    = span > 0.f ? ( distance - event.m_distance[ i - 1 ] ) / span : 1.f;
			return event.m_volume * ( event.m_gain[ i - 1 ] + ( event.m_gain[ i ] - event.m_gain[ i - 1 ] ) * t );
		}
		return event.m_volume * event.m_gain[ event.m_points - 1 ];
	}

	/* botox csgo think( ): max_distance 0 = no limit. silent at this range = not heard, also with min volume 0 */
	inline bool heard( const event_t& event, const float distance, const float min_volume, const float max_distance )
	{
		if ( max_distance > 0.f && distance > max_distance )
			return false;
		const float volume = volume_at( event, distance );
		return volume > 0.001f && volume >= min_volume;
	}

	/* botox csgo alpha( ): second half of the time fades */
	inline float alpha( const float elapsed, const float duration, const bool fade )
	{
		if ( duration <= 0.f || elapsed < 0.f || elapsed > duration )
			return 0.f;
		const float hold = duration * 0.5f;
		return !fade || elapsed <= hold ? 1.f : 1.f - ( elapsed - hold ) / ( duration - hold );
	}
}
