#pragma once

#include <algorithm>
#include <cmath>
#include <deque>

/* csgo turn sway ( predicted_viewmodel.cpp CalcViewModelLag ). no game types in here: tools\csgo_viewmodel_check.cpp builds it alone */
namespace n_csgo_viewmodel
{
	struct vec_t {
		float x = 0.f, y = 0.f, z = 0.f;
		vec_t operator+( const vec_t& o ) const { return { x + o.x, y + o.y, z + o.z }; }
		vec_t operator-( const vec_t& o ) const { return { x - o.x, y - o.y, z - o.z }; }
		vec_t operator*( const float s ) const { return { x * s, y * s, z * s }; }
	};

	/* AngleVectors */
	inline void axes( const vec_t& angles, vec_t& forward, vec_t& right, vec_t& up )
	{
		constexpr float k_rad = 3.14159265358979323846f / 180.f;
		const float sp = std::sin( angles.x * k_rad ), cp = std::cos( angles.x * k_rad );
		const float sy = std::sin( angles.y * k_rad ), cy = std::cos( angles.y * k_rad );
		const float sr = std::sin( angles.z * k_rad ), cr = std::cos( angles.z * k_rad );
		forward = { cp * cy, cp * sy, -sp };
		right   = { -sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp };
		up      = { cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp };
	}

	inline vec_t forward_of( const vec_t& angles )
	{
		vec_t forward, right, up;
		axes( angles, forward, right, up );
		return forward;
	}

	class sway_t
	{
		struct lag_t {
			float m_time;
			vec_t m_angles;
		};
		std::deque< lag_t > m_history; /* newest first */

		/* CInterpolatedVar, linear: the angles 100 ms ago ( cl_wpn_sway_interp 0.1 ) */
		vec_t lagged( const float time, const vec_t& angles )
		{
			constexpr float k_interp = 0.1f;
			/* new map, demo jump, option was off */
			if ( !m_history.empty( ) && ( time < m_history.front( ).m_time || time - m_history.front( ).m_time > 1.f ) )
				m_history.clear( );
			if ( !m_history.empty( ) && m_history.front( ).m_time == time )
				m_history.front( ).m_angles = angles;
			else
				m_history.push_front( { time, angles } );

			const float target = time - k_interp;
			while ( m_history.size( ) > 2 && m_history[ m_history.size( ) - 2 ].m_time <= target )
				m_history.pop_back( );

			const lag_t& older = m_history.back( );
			if ( m_history.size( ) < 2 || target <= older.m_time )
				return older.m_angles;
			const lag_t& newer   = m_history[ m_history.size( ) - 2 ];
			const float fraction = ( target - older.m_time ) / ( newer.m_time - older.m_time );
			const auto mix       = [ & ]( const float a, const float b ) { return a + std::remainder( b - a, 360.f ) * fraction; };
			return { mix( older.m_angles.x, newer.m_angles.x ), mix( older.m_angles.y, newer.m_angles.y ), mix( older.m_angles.z, newer.m_angles.z ) };
		}

	public:
		/* position offset. scale = cl_wpn_sway_scale, 1.6 stock */
		vec_t frame( const float time, const vec_t& angles, const float scale )
		{
			vec_t forward, right, up;
			axes( angles, forward, right, up );
			const vec_t diff = ( vec_t{ 1.f, 0.f, 0.f } - forward_of( angles - lagged( time, angles ) ) ) * scale;
			const vec_t lag  = forward * diff.x + right * -diff.y + up * diff.z;
			return lag * std::clamp( std::fabs( up.z ) - 0.02f, 0.f, 1.f );
		}
	};

	/* viewmodel angles after cs2's own bob ( client 0x1810caf20 ), where both games add the sway. bob = arms +0x1364 forward, +0x1368 right, +0x136c up */
	inline vec_t cs2_bobbed( const vec_t& angles, const vec_t& bob )
	{
		return { std::clamp( angles.x - bob.z * 0.4f, -89.999f, 89.999f ), angles.y - bob.y * 0.3f, angles.z + bob.z * 0.5f };
	}

	/* what cs2 itself added for the turn. lag = arms +0x1388 */
	inline vec_t cs2_sway( const vec_t& bobbed, const vec_t& lag ) { return forward_of( bobbed - lag * 0.075f ) - forward_of( bobbed ); }
}
