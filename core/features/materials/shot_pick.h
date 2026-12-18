#pragma once

#include <cmath>

/* pure: tools/sound_shot_check.cpp */
namespace n_shot_pick
{
	/* player_hurt lands one round trip after the shot ( botox csgo hit_pose ): the shot whose send time + rtt is nearest to now.
	   sent 0 = empty. -1 = none within 0.2 s ( knife, nade ) */
	inline int nearest( const float* sent, const int count, const float now, const float rtt )
	{
		int best       = -1;
		float best_off = 0.2f;
		for ( int i = 0; i < count; ++i ) {
			if ( sent[ i ] <= 0.f || sent[ i ] > now )
				continue;
			const float off = std::fabs( now - sent[ i ] - rtt );
			if ( off <= best_off ) {
				best     = i;
				best_off = off;
			}
		}
		return best;
	}

	/* CBoneData ( x y z, scale, quat x y z w ) -> row major 3x4, what the client writes into the scene object ( 0x180abb1b0 ).
	   false = junk: bone never computed, far from the root */
	inline bool bone_matrix( const float* bone, const float* root, float* out )
	{
		const float s = bone[ 3 ], x = bone[ 4 ], y = bone[ 5 ], z = bone[ 6 ], w = bone[ 7 ];
		const float norm = x * x + y * y + z * z + w * w;
		if ( !( norm > 0.9f && norm < 1.1f ) || !( s > 0.1f && s < 10.f ) )
			return false;
		for ( int i = 0; i < 3; ++i )
			if ( !( std::fabs( bone[ i ] - root[ i ] ) < 200.f ) )
				return false;
		const float rows[ 3 ][ 3 ] = { { 1.f - 2.f * ( y * y + z * z ), 2.f * ( x * y - w * z ), 2.f * ( x * z + w * y ) },
			                           { 2.f * ( x * y + w * z ), 1.f - 2.f * ( x * x + z * z ), 2.f * ( y * z - w * x ) },
			                           { 2.f * ( x * z - w * y ), 2.f * ( y * z + w * x ), 1.f - 2.f * ( x * x + y * y ) } };
		for ( int r = 0; r < 3; ++r ) {
			for ( int c = 0; c < 3; ++c )
				out[ r * 4 + c ] = rows[ r ][ c ] * s;
			out[ r * 4 + 3 ] = bone[ r ];
		}
		return true;
	}
}
