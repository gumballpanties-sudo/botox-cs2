#pragma once
#include <cmath>

/* client GetPositionInPanelSpace ( 0x180e41340 ): row-major 4x4 view-projection at 3d panel +0x2F8, ScreenTransform ( 0x180c15240 )
   uses rows 0 / 1 / 3, w < 0.001 = behind. panel px = ( x / w + 1 ) / 2 * width, ( 1 - y / w ) / 2 * height */
namespace n_preview_proj
{
	inline bool to_uv( const float m[ 4 ][ 4 ], const float x, const float y, const float z, float& u, float& v )
	{
		const float w = m[ 3 ][ 0 ] * x + m[ 3 ][ 1 ] * y + m[ 3 ][ 2 ] * z + m[ 3 ][ 3 ];
		if ( !( w >= 0.001f ) )
			return false;
		u = ( ( m[ 0 ][ 0 ] * x + m[ 0 ][ 1 ] * y + m[ 0 ][ 2 ] * z + m[ 0 ][ 3 ] ) / w + 1.f ) * 0.5f;
		v = ( 1.f - ( m[ 1 ][ 0 ] * x + m[ 1 ][ 1 ] * y + m[ 1 ][ 2 ] * z + m[ 1 ][ 3 ] ) / w ) * 0.5f;
		return true;
	}

	/* eye = the point rows 0, 1, 3 all send to 0 ( Cramer ) */
	inline bool eye( const float m[ 4 ][ 4 ], float out[ 3 ] )
	{
		const float* const r[ 3 ] = { m[ 0 ], m[ 1 ], m[ 3 ] };
		const auto det = [ & ]( const int c0, const int c1, const int c2 ) {
			return r[ 0 ][ c0 ] * ( r[ 1 ][ c1 ] * r[ 2 ][ c2 ] - r[ 1 ][ c2 ] * r[ 2 ][ c1 ] ) -
			       r[ 0 ][ c1 ] * ( r[ 1 ][ c0 ] * r[ 2 ][ c2 ] - r[ 1 ][ c2 ] * r[ 2 ][ c0 ] ) +
			       r[ 0 ][ c2 ] * ( r[ 1 ][ c0 ] * r[ 2 ][ c1 ] - r[ 1 ][ c1 ] * r[ 2 ][ c0 ] );
		};
		const float d = det( 0, 1, 2 );
		if ( !( d > 1e-12f || d < -1e-12f ) )
			return false;
		/* M * p = -t: column 3 replaces each column in turn */
		out[ 0 ] = -det( 3, 1, 2 ) / d;
		out[ 1 ] = -det( 0, 3, 2 ) / d;
		out[ 2 ] = -det( 0, 1, 3 ) / d;
		return true;
	}

	/* preview camera on the agent's front: agent at the origin facing +x, camera on +x looking back down -x. d3d depth 0..1, vertical fov.
	   rows = clip x, y, z, w ( to_uv convention ) */
	inline void front_camera( const float aspect, const float vfov_deg, const float distance, const float centre_z, float m[ 4 ][ 4 ], float eye_out[ 3 ] )
	{
		const float eye[ 3 ]   = { distance, 0.f, centre_z };
		const float right[ 3 ] = { 0.f, 1.f, 0.f }; // forward ( -x ) cross up
		const float up[ 3 ]    = { 0.f, 0.f, 1.f };
		const float fwd[ 3 ]   = { -1.f, 0.f, 0.f };
		const float ty = 1.f / std::tan( vfov_deg * 3.14159265f / 360.f ), tx = ty / aspect;
		const float n = 4.f, f = 4000.f, a = f / ( f - n ), b = -n * f / ( f - n );
		const auto row = [ & ]( float out[ 4 ], const float axis[ 3 ], const float k, const float add_w ) {
			out[ 0 ] = axis[ 0 ] * k;
			out[ 1 ] = axis[ 1 ] * k;
			out[ 2 ] = axis[ 2 ] * k;
			out[ 3 ] = -( axis[ 0 ] * eye[ 0 ] + axis[ 1 ] * eye[ 1 ] + axis[ 2 ] * eye[ 2 ] ) * k + add_w;
		};
		row( m[ 0 ], right, tx, 0.f );
		row( m[ 1 ], up, ty, 0.f );
		row( m[ 2 ], fwd, a, b );
		row( m[ 3 ], fwd, 1.f, 0.f );
		for ( int i = 0; i < 3; ++i )
			eye_out[ i ] = eye[ i ];
	}

	/* the esp preview card: agent ~ 58 % of its height, room for names, bars and flags round it */
	inline void menu_camera( const float aspect, float m[ 4 ][ 4 ], float eye_out[ 3 ] ) { front_camera( aspect, 30.f, 245.f, 37.f, m, eye_out ); }
}
