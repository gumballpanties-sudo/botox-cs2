#pragma once
#include "../esp/inner_glow_vtex.h"
#include "../../menu/particle_shapes.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

/* clipart sprite texture: n_particle_shape outline rasterized ( 4x4 samples ) into a BGRA8888 vtex_c, white premultiplied
   ( rgb = alpha ) so additive and alpha blended sprites both cut the shape. header = inner glow's patched pak01 template */
namespace n_clipart_vtex
{
	inline constexpr int k_size   = 64;
	inline constexpr int k_mips   = 7; // 64 .. 1
	inline constexpr float k_fill = 0.92f; // tip radius per half texture, rest = margin for filtering

	inline float coverage( const int shape, const float x, const float y )
	{
		const float px = x / k_fill, py = y / k_fill, r = std::sqrt( px * px + py * py );
		float unit[ n_particle_shape::k_max_points ][ 2 ];
		const int n = shape ? n_particle_shape::outline( shape, unit ) : 0;
		if ( n < 3 )
			return r <= 1.f ? 1.f : 0.f;
		if ( r < n_particle_shape::hole( shape ) )
			return 0.f;
		bool inside = false;
		for ( int i = 0, j = n - 1; i < n; j = i++ ) {
			const float xi = unit[ i ][ 0 ], yi = unit[ i ][ 1 ], xj = unit[ j ][ 0 ], yj = unit[ j ][ 1 ];
			if ( ( yi > py ) != ( yj > py ) && px < ( xj - xi ) * ( py - yi ) / ( yj - yi ) + xi )
				inside = !inside;
		}
		return inside ? 1.f : 0.f;
	}

	inline std::uint32_t u32( const unsigned char* p )
	{
		std::uint32_t v;
		std::memcpy( &v, p, 4 );
		return v;
	}

	/* empty = template has no DATA block */
	inline std::vector< unsigned char > build( const int shape )
	{
		const unsigned char* const tpl = n_inner_glow_vtex::k_mark_visible;
		std::vector< unsigned char > out( tpl, tpl + u32( tpl ) );
		std::size_t data = 0;
		for ( std::uint32_t b = 0, count = u32( tpl + 12 ); b < count; b++ ) {
			const std::size_t at = 8 + u32( tpl + 8 ) + b * 12;
			if ( !std::memcmp( tpl + at, "DATA", 4 ) )
				data = at + 4 + u32( tpl + at + 4 );
		}
		if ( !data )
			return { };
		const std::uint16_t dims[ 3 ] = { k_size, k_size, 1 };
		std::memcpy( &out[ data + 20 ], dims, sizeof( dims ) );
		out[ data + 26 ] = 28; // BGRA8888
		out[ data + 27 ] = k_mips;

		std::vector< std::vector< float > > levels( k_mips );
		levels[ 0 ].resize( k_size * k_size );
		constexpr int k_ss = 4;
		for ( int y = 0; y < k_size; y++ )
			for ( int x = 0; x < k_size; x++ ) {
				float sum = 0.f;
				for ( int sy = 0; sy < k_ss; sy++ )
					for ( int sx = 0; sx < k_ss; sx++ )
						sum += coverage( shape, ( x + ( sx + 0.5f ) / k_ss ) / k_size * 2.f - 1.f, 1.f - ( y + ( sy + 0.5f ) / k_ss ) / k_size * 2.f );
				levels[ 0 ][ y * k_size + x ] = sum / ( k_ss * k_ss );
			}
		for ( int m = 1; m < k_mips; m++ ) {
			const int w = k_size >> m, pw = w * 2;
			const std::vector< float >& p = levels[ m - 1 ];
			levels[ m ].resize( w * w );
			for ( int y = 0; y < w; y++ )
				for ( int x = 0; x < w; x++ )
					levels[ m ][ y * w + x ] = ( p[ 2 * y * pw + 2 * x ] + p[ 2 * y * pw + 2 * x + 1 ] + p[ ( 2 * y + 1 ) * pw + 2 * x ] + p[ ( 2 * y + 1 ) * pw + 2 * x + 1 ] ) * 0.25f;
		}
		// vtex mip order = smallest first
		for ( int m = k_mips - 1; m >= 0; m-- )
			for ( const float c : levels[ m ] ) {
				const unsigned char v = static_cast< unsigned char >( c * 255.f + 0.5f );
				out.insert( out.end( ), { v, v, v, v } );
			}
		return out;
	}
}
