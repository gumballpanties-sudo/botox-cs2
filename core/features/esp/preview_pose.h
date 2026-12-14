#pragma once
#include <cmath>

/* menu esp preview skeleton math: agent space = feet at the origin, facing +x ( preview_model_data.h, front_camera ) */
namespace n_preview_pose
{
	struct bone_t {
		float pos[ 3 ]{ };
		float rot[ 4 ]{ 0.f, 0.f, 0.f, 1.f }; // quaternion x y z w ( game CBoneData order )
	};

	inline void quat_mul( const float a[ 4 ], const float b[ 4 ], float out[ 4 ] )
	{
		const float r[ 4 ] = { a[ 3 ] * b[ 0 ] + a[ 0 ] * b[ 3 ] + a[ 1 ] * b[ 2 ] - a[ 2 ] * b[ 1 ], a[ 3 ] * b[ 1 ] - a[ 0 ] * b[ 2 ] + a[ 1 ] * b[ 3 ] + a[ 2 ] * b[ 0 ],
			                   a[ 3 ] * b[ 2 ] + a[ 0 ] * b[ 1 ] - a[ 1 ] * b[ 0 ] + a[ 2 ] * b[ 3 ], a[ 3 ] * b[ 3 ] - a[ 0 ] * b[ 0 ] - a[ 1 ] * b[ 1 ] - a[ 2 ] * b[ 2 ] };
		for ( int i = 0; i < 4; ++i )
			out[ i ] = r[ i ];
	}

	/* row-major 3x3 */
	inline void quat_matrix( const float q[ 4 ], float m[ 3 ][ 3 ] )
	{
		const float x = q[ 0 ], y = q[ 1 ], z = q[ 2 ], w = q[ 3 ];
		m[ 0 ][ 0 ] = 1.f - 2.f * ( y * y + z * z ), m[ 0 ][ 1 ] = 2.f * ( x * y - z * w ), m[ 0 ][ 2 ] = 2.f * ( x * z + y * w );
		m[ 1 ][ 0 ] = 2.f * ( x * y + z * w ), m[ 1 ][ 1 ] = 1.f - 2.f * ( x * x + z * z ), m[ 1 ][ 2 ] = 2.f * ( y * z - x * w );
		m[ 2 ][ 0 ] = 2.f * ( x * z - y * w ), m[ 2 ][ 1 ] = 2.f * ( y * z + x * w ), m[ 2 ][ 2 ] = 1.f - 2.f * ( x * x + y * y );
	}

	/* world bone -> agent space: undo the root's origin and yaw */
	inline bone_t to_local( const bone_t& world, const float origin[ 3 ], const float yaw_deg )
	{
		const float half = -yaw_deg * 3.14159265f / 360.f;
		const float undo[ 4 ] = { 0.f, 0.f, std::sin( half ), std::cos( half ) };
		const float c = std::cos( 2.f * half ), s = std::sin( 2.f * half );
		const float dx = world.pos[ 0 ] - origin[ 0 ], dy = world.pos[ 1 ] - origin[ 1 ];
		bone_t out;
		out.pos[ 0 ] = dx * c - dy * s;
		out.pos[ 1 ] = dx * s + dy * c;
		out.pos[ 2 ] = world.pos[ 2 ] - origin[ 2 ];
		quat_mul( undo, world.rot, out.rot );
		return out;
	}

	/* joint the game model lacks: rides its parent, keeping the bind offset to it */
	inline bone_t follow_parent( const bone_t& parent_now, const bone_t& parent_bind, const bone_t& child_bind )
	{
		const float inv[ 4 ] = { -parent_bind.rot[ 0 ], -parent_bind.rot[ 1 ], -parent_bind.rot[ 2 ], parent_bind.rot[ 3 ] };
		float delta[ 4 ], m[ 3 ][ 3 ];
		quat_mul( parent_now.rot, inv, delta );
		quat_matrix( delta, m );
		const float d[ 3 ] = { child_bind.pos[ 0 ] - parent_bind.pos[ 0 ], child_bind.pos[ 1 ] - parent_bind.pos[ 1 ], child_bind.pos[ 2 ] - parent_bind.pos[ 2 ] };
		bone_t out;
		for ( int i = 0; i < 3; ++i )
			out.pos[ i ] = parent_now.pos[ i ] + m[ i ][ 0 ] * d[ 0 ] + m[ i ][ 1 ] * d[ 1 ] + m[ i ][ 2 ] * d[ 2 ];
		quat_mul( delta, child_bind.rot, out.rot );
		return out;
	}

	/* skin = [ R( q ) | t ] * inverse bind, both row-major 3x4 */
	inline void skin_matrix( const bone_t& bone, const float inverse_bind[ 12 ], float out[ 12 ] )
	{
		float r[ 3 ][ 3 ];
		quat_matrix( bone.rot, r );
		for ( int i = 0; i < 3; ++i ) {
			for ( int j = 0; j < 4; ++j )
				out[ i * 4 + j ] = r[ i ][ 0 ] * inverse_bind[ j ] + r[ i ][ 1 ] * inverse_bind[ 4 + j ] + r[ i ][ 2 ] * inverse_bind[ 8 + j ];
			out[ i * 4 + 3 ] += bone.pos[ i ];
		}
	}
}
