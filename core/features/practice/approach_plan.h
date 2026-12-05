#pragma once
#include <algorithm>
#include <cmath>

/* recorder walk to the route start, pure math ( tools\rec_approach_check.bat runs it ). only whole keys ( fwd / back / none,
   run / walk / duck ): sv_quantize_movement_input rounds analog move to keys, so a speed asked as a fraction never arrives.
   the sent yaw aims the key at the start. ground tick = Mori physics.cpp WalkMove: friction ( its leftover eats accel ),
   Accelerate ( max( wish, 250 ) * accel, duck 0.34, walk 0.52 ), move by the start / end velocity average, under 1 u/s =
   stop without moving. flat ground, no collision */
namespace n_approach
{
	constexpr float k_dt = 1.f / 64.f;

	struct vars_t {
		float friction = 5.2f, stop_speed = 80.f, accelerate = 5.5f, surface = 1.f;
		/* weapon max speed: the planner guesses 250, closed loop absorbs the rest */
		float weapon = 250.f;
	};

	struct v2_t {
		float x = 0.f, y = 0.f;
	};

	enum e_mode { mode_run, mode_walk, mode_duck };
	/* sign 1 = key toward the start, -1 = away, 0 = no key */
	struct act_t {
		int sign = 0, mode = mode_run;
	};

	inline float len( const v2_t& v ) { return std::sqrt( v.x * v.x + v.y * v.y ); }

	/* one ground tick: v in / out, returns the move */
	inline v2_t step( const vars_t& m, v2_t& v, const v2_t& dir, const act_t a, const bool held_duck )
	{
		const bool duck   = held_duck || a.mode == mode_duck;
		const bool walk   = a.mode == mode_walk && !duck;
		const v2_t start  = v;
		/* walk slows the wish only under 0.52 max + 25; held duck = fully ducked, 0.34 max */
		const bool walk_slow = walk && len( v ) < m.weapon * 0.52f + 25.f;
		const float speed    = m.weapon * ( walk_slow ? 0.52f : 1.f ) * ( held_duck ? 0.34f : 1.f );

		float leftover = 0.f;
		if ( const float s = len( v ); s >= 0.1f ) {
			const float drop = k_dt * m.friction * m.surface * std::max( m.stop_speed, s );
			leftover         = std::max( 0.f, drop - s );
			const float k    = std::max( 0.f, s - drop ) / s;
			v.x *= k;
			v.y *= k;
		}

		if ( a.sign != 0 ) {
			const v2_t d{ dir.x * a.sign, dir.y * a.sign };
			const float cur  = v.x * d.x + v.y * d.y;
			const float left = speed - cur;
			if ( left > 0.f ) {
				const float base  = std::max( speed, 250.f );
				const float ratio = std::min( m.weapon / 250.f, 1.f );
				float accel       = m.accelerate;
				float stop        = base * ratio;
				if ( duck )
					stop = 0.34f * base;
				else if ( walk ) {
					stop               = 0.52f * base;
					const float target = ratio * base * 0.52f;
					if ( const float along = std::max( cur, 0.f ); along > target - 5.f )
						accel *= std::clamp( 1.f - ( along - ( target - 5.f ) ) / 5.f, 0.f, 1.f );
				}
				if ( const float rate = stop * accel * m.surface - leftover / k_dt; rate > 0.f ) {
					const float add = std::min( rate * k_dt, left );
					v.x += d.x * add;
					v.y += d.y * add;
				}
			}
		}

		if ( const float s = len( v ); s > speed ) {
			v.x *= speed / s;
			v.y *= speed / s;
		}
		if ( len( v ) < 1.f ) {
			v = { };
			return { };
		}
		return { ( start.x + v.x ) * 0.5f * k_dt, ( start.y + v.y ) * 0.5f * k_dt };
	}

	/* first key of the best 3 tick sequence ( then no key until stopped ): cost = miss at rest + time.
	   dir_out = the way the keys point ( toward the start ) */
	inline act_t plan( const vars_t& m, const v2_t& delta, const v2_t& vel, const bool held_duck, v2_t& dir_out )
	{
		static constexpr act_t k_acts[] = { { 0, mode_run },  { 1, mode_run },  { 1, mode_walk },  { 1, mode_duck },
		                                    { -1, mode_run }, { -1, mode_walk }, { -1, mode_duck } };
		constexpr int k_count           = sizeof( k_acts ) / sizeof( k_acts[ 0 ] );

		const float dist = len( delta );
		dir_out          = dist > 1e-4f ? v2_t{ delta.x / dist, delta.y / dist } : v2_t{ 1.f, 0.f };

		act_t best{ };
		float best_cost = 1e30f;
		for ( int i = 0; i < k_count * k_count * k_count; ++i ) {
			const act_t seq[ 3 ] = { k_acts[ i % k_count ], k_acts[ i / k_count % k_count ], k_acts[ i / ( k_count * k_count ) ] };
			v2_t v = vel, p{ };
			for ( const act_t& a : seq ) {
				const v2_t mv = step( m, v, dir_out, a, held_duck );
				p.x += mv.x;
				p.y += mv.y;
			}
			int coast = 0;
			for ( ; ( v.x != 0.f || v.y != 0.f ) && coast < 64; ++coast ) {
				const v2_t mv = step( m, v, dir_out, { }, held_duck );
				p.x += mv.x;
				p.y += mv.y;
			}
			const float cost = len( { delta.x - p.x, delta.y - p.y } ) + 0.002f * static_cast< float >( 3 + coast );
			if ( cost < best_cost ) {
				best_cost = cost;
				best      = seq[ 0 ];
			}
		}
		return best;
	}
}
