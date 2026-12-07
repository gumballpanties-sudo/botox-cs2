#pragma once
// pure grenade solver of grenade_aim.cpp ( botox csgo grenade_aim.cpp ). no engine: the includer defines Vector3D first
// ( valve/vectors/vectors.h in the dll, a stand-in in tools\grenade_aim_check.cpp )

#include <algorithm>
#include <cmath>

namespace n_grenade_math
{
	constexpr float k_interval      = 1.f / 64.f;
	constexpr float k_launch_offset = 16.f;
	constexpr float k_elasticity    = 0.45f;

	inline float dot( const Vector3D& a, const Vector3D& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	/* CBaseCSGrenade::ThrowGrenade inputs */
	struct throw_t {
		Vector3D m_eye     = { };
		Vector3D m_inherit = { };
		float m_speed      = 0.f;
		float m_gravity    = 0.f;
		float m_max_time   = 0.f;
	};

	struct motion_t {
		Vector3D m_center   = { };
		Vector3D m_velocity = { };
		float m_lead        = 0.f;
		float m_gravity     = 0.f;
		float m_floor_z     = -1e9f;
		float m_wall_time   = 1e9f;
		bool m_airborne     = false;

		Vector3D at( const float t ) const
		{
			const float tau = std::min( t + m_lead, m_wall_time );
			Vector3D out    = m_center + m_velocity * tau;
			if ( m_airborne )
				out.z = std::max( out.z - 0.5f * m_gravity * tau * tau, m_floor_z );
			return out;
		}
	};

	inline Vector3D launch_delta( const throw_t& th, const Vector3D& target, const float t )
	{
		Vector3D delta = target - th.m_eye - th.m_inherit * t;
		delta.z += 0.5f * th.m_gravity * t * t;
		return delta;
	}

	/* first 2 sign changes of miss( t ), tick scan + bisect. root 0 = low arc, root 1 = lob */
	template< typename F >
	int find_roots( const F& miss, const float max_time, float out[ 2 ] )
	{
		int count    = 0;
		float last_t = k_interval;
		float last   = miss( last_t );

		for ( float t = k_interval * 2.f; t <= max_time && count < 2; t += k_interval ) {
			const float now = miss( t );
			if ( ( now > 0.f ) != ( last > 0.f ) ) {
				float lo = last_t, hi = t;
				for ( int i = 0; i < 16; ++i ) {
					const float mid = ( lo + hi ) * 0.5f;
					if ( ( miss( mid ) > 0.f ) == ( last > 0.f ) )
						lo = mid;
					else
						hi = mid;
				}
				out[ count++ ] = ( lo + hi ) * 0.5f;
			}
			last_t = t;
			last   = now;
		}
		return count;
	}

	/* eye + dir * ( 16 + v t ) + u t - g t^2 / 2 = target, so |launch_delta| = 16 + v t */
	inline int flight_times( const throw_t& th, const motion_t& motion, float out[ 2 ] )
	{
		return find_roots( [ & ]( const float t ) { return launch_delta( th, motion.at( t ), t ).Length( ) - ( k_launch_offset + th.m_speed * t ); },
		                   th.m_max_time, out );
	}

	/* vertical wall, plane for the grenade center: n . x = dist ( surface + box hull offset ) */
	struct wall_t {
		Vector3D m_normal = { };
		float m_dist      = 0.f;
	};

	/* total launch velocity from spawn that reaches target at t after one reflect * 0.45 off the wall:
	   normal speed s in, 0.45 s out; tangent and z scaled 0.45 at the hit */
	inline bool bounce_velocity( const throw_t& th, const wall_t& wall, const Vector3D& spawn, const Vector3D& target, const float t, Vector3D& velocity,
	                             float& hit_time )
	{
		const float e   = dot( spawn, wall.m_normal ) - wall.m_dist;
		const float tau = dot( target, wall.m_normal ) - wall.m_dist;
		if ( e <= 0.f || tau <= 0.f )
			return false;

		const float s    = ( e + tau / k_elasticity ) / t;
		const float t1   = e / s;
		const float t2   = t - t1;
		const float span = t1 + k_elasticity * t2;
		const float g    = th.m_gravity;

		const Vector3D side( -wall.m_normal.y, wall.m_normal.x, 0.f );
		const float vt = dot( target - spawn, side ) / span;
		const float vz = ( target.z - spawn.z + 0.5f * g * t1 * t1 + k_elasticity * g * t1 * t2 + 0.5f * g * t2 * t2 ) / span;

		velocity   = wall.m_normal * -s + side * vt;
		velocity.z = vz;
		hit_time   = t1;
		return true;
	}

	/* the 16 u spawn offset follows dir: re-solve from the moved spawn */
	inline bool bounce_launch( const throw_t& th, const wall_t& wall, const Vector3D& target, const float t, Vector3D& velocity, float& hit_time )
	{
		Vector3D spawn = th.m_eye;
		for ( int i = 0; i < 3; ++i ) {
			if ( !bounce_velocity( th, wall, spawn, target, t, velocity, hit_time ) )
				return false;
			const Vector3D launch = velocity - th.m_inherit;
			if ( launch.Length( ) < 1.f )
				return false;
			spawn = th.m_eye + launch.Normalize( ) * k_launch_offset;
		}
		return true;
	}

	inline int bounce_times( const throw_t& th, const wall_t& wall, const motion_t& motion, float out[ 2 ] )
	{
		return find_roots(
			[ & ]( const float t ) {
				Vector3D velocity{ };
				float hit_time = 0.f;
				return bounce_launch( th, wall, motion.at( t ), t, velocity, hit_time ) ? ( velocity - th.m_inherit ).Length( ) - th.m_speed : 1e9f;
			},
			th.m_max_time, out );
	}

	/* PhysicsClipVelocity backoff 2 + STOP_EPSILON */
	inline Vector3D reflect( const Vector3D& in, const Vector3D& normal )
	{
		Vector3D out = in - normal * ( dot( in, normal ) * 2.f );
		if ( std::fabs( out.x ) < 0.1f )
			out.x = 0.f;
		if ( std::fabs( out.y ) < 0.1f )
			out.y = 0.f;
		if ( std::fabs( out.z ) < 0.1f )
			out.z = 0.f;
		return out;
	}

	/* inverse of ThrowGrenade's pitch -= 10 * ( 90 - |pitch| ) / 90 ( velocity-cs2 setup_throw, same on cs2 ) */
	inline bool view_pitch( const float thrown, float& view )
	{
		view = thrown >= -10.f ? ( thrown + 10.f ) * 0.9f : ( thrown + 10.f ) * 1.125f;
		return view >= -89.f && view <= 89.f;
	}
}
