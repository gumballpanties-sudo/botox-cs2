#pragma once
// Mori CAim spread_policy.h 1:1: inverse of the native spread for one seeded sample
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <optional>

namespace n_nospread
{
	struct Angles {
		float pitch = 0, yaw = 0;
	};
	struct Shot {
		float pitch = 0, yaw = 0, roll = 0;
	};

	inline float wrap( float v ) { return std::remainder( v, 360.f ); }
	inline bool finite( Angles a ) { return std::isfinite( a.pitch ) && std::isfinite( a.yaw ); }
	inline bool valid( const Shot& s )
	{
		return std::isfinite( s.pitch ) && std::isfinite( s.yaw ) && std::isfinite( s.roll ) && std::abs( s.pitch ) <= 89.f && std::abs( s.yaw ) <= 180.f &&
		       std::abs( s.roll ) <= 180.f;
	}

	inline constexpr unsigned maximum_probes = 512;

	inline std::optional< Shot > inverse_at_yaw( Angles desired, float yaw, std::array< float, 2 > offset, float sign )
	{
		constexpr double radians = .017453292519943295, degrees = 57.29577951308232;
		const double x = offset[ 0 ], y = offset[ 1 ], radius = std::hypot( x, y );
		if ( !finite( desired ) || !std::isfinite( yaw ) || !std::isfinite( radius ) )
			return { };
		const double pitch = desired.pitch * radians;
		const double delta = wrap( yaw - desired.yaw ) * radians;
		const double a = std::sin( pitch ), b = std::cos( pitch ) * std::cos( delta );
		const double length = std::hypot( a, b ), forward = 1. / std::sqrt( 1. + radius * radius );
		if ( length < forward - 1e-12 || length < 1e-12 )
			return { };
		const double command_pitch = std::atan2( a, b ) + sign * std::acos( std::clamp( forward / length, -1., 1. ) );
		const double right         = std::cos( pitch ) * std::sin( delta );
		const double up            = std::cos( pitch ) * std::sin( command_pitch ) * std::cos( delta ) - std::sin( pitch ) * std::cos( command_pitch );
		const double roll          = radius > 1e-8 ? ( std::atan2( y, x ) - std::atan2( up, right ) ) * degrees : 0.;
		const Shot answer{ float( command_pitch * degrees ), wrap( yaw ), wrap( float( roll ) ) };
		return valid( answer ) ? std::optional< Shot >{ answer } : std::nullopt;
	}

	// seed( Shot ) -> native seed, sample( seed ) -> spread offset, accept( Shot, seed ) -> caller's final check
	template< class Seed, class Sample, class Accept >
	std::optional< Shot > solve( Angles desired, float maximum_radius, Seed seed, Sample sample, Accept accept )
	{
		if ( !finite( desired ) || !std::isfinite( maximum_radius ) || maximum_radius < 0 || maximum_radius > 2 )
			return { };
		desired.yaw = wrap( desired.yaw );
		constexpr float degrees = 57.29577951308232f;
		if ( desired.pitch < -89 || desired.pitch > 89 )
			return { };
		// native seed bins pitch in half degrees: only bins inside the correction cone can be fixed points
		const float maximum_angle = std::atan( maximum_radius ) * degrees;
		unsigned probes           = 0;
		for ( float sign : { 1.f, -1.f } ) {
			const float bound = std::clamp( desired.pitch + sign * maximum_angle, -89.f, 89.f );
			const int first   = int( std::floor( ( std::min )( desired.pitch, bound ) * 2 ) ) - 1;
			const int last    = int( std::ceil( ( std::max )( desired.pitch, bound ) * 2 ) ) + 1;
			std::uint32_t previous = 0;
			bool have_previous     = false;
			for ( int bin = first; bin <= last; ++bin ) {
				if ( probes++ >= maximum_probes )
					return { };
				const auto random = seed( Shot{ bin * .5f, desired.yaw, 0 } );
				if ( have_previous && random == previous )
					continue;
				previous      = random;
				have_previous = true;
				const auto offset = sample( random );
				if ( !std::isfinite( offset[ 0 ] ) || !std::isfinite( offset[ 1 ] ) )
					continue;
				const float radius = std::hypot( offset[ 0 ], offset[ 1 ] );
				if ( radius > maximum_radius + 1e-5f )
					continue;
				float roll = radius > 1e-8f ? -std::atan2( offset[ 0 ], offset[ 1 ] ) * degrees : 0.f;
				if ( sign < 0 && radius > 1e-8f )
					roll = wrap( roll + 180.f );
				const Shot answer{ desired.pitch + sign * std::atan( radius ) * degrees, desired.yaw, roll };
				if ( valid( answer ) && seed( answer ) == random && accept( answer, random ) )
					return answer;
			}
		}
		if ( maximum_radius == 0 )
			return { };
		// fixed yaw is only a fast path: finer yaw offsets inside the cone, same probe cap
		const double cosine   = std::abs( std::cos( desired.pitch * .017453292519943295 ) );
		const double sine     = std::sin( std::atan( double( maximum_radius ) ) );
		const float yaw_limit = sine >= cosine ? 180.f : float( std::asin( sine / cosine ) * degrees );
		const int first       = int( std::floor( ( std::max )( -89.f, desired.pitch - maximum_angle ) * 2 ) ) - 1;
		const int last        = int( std::ceil( ( std::min )( 89.f, desired.pitch + maximum_angle ) * 2 ) ) + 1;
		for ( unsigned divisions = 2; divisions <= 64; divisions *= 2 )
			for ( unsigned numerator = 1; numerator < divisions; numerator += 2 )
				for ( float direction : { 1.f, -1.f } ) {
					const float yaw = wrap( desired.yaw + direction * yaw_limit * float( numerator ) / float( divisions ) );
					std::uint32_t previous = 0;
					bool have_previous     = false;
					for ( int bin = first; bin <= last; ++bin ) {
						if ( probes++ >= maximum_probes )
							return { };
						const auto random = seed( Shot{ bin * .5f, yaw, 0 } );
						if ( have_previous && random == previous )
							continue;
						previous      = random;
						have_previous = true;
						const auto offset = sample( random );
						if ( !std::isfinite( offset[ 0 ] ) || !std::isfinite( offset[ 1 ] ) || std::hypot( offset[ 0 ], offset[ 1 ] ) > maximum_radius + 1e-5f )
							continue;
						for ( float sign : { 1.f, -1.f } ) {
							const auto answer = inverse_at_yaw( desired, yaw, offset, sign );
							if ( answer && seed( *answer ) == random && accept( *answer, random ) )
								return answer;
						}
					}
				}
		return { };
	}
}
