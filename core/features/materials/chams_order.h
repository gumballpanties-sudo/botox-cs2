#pragma once

#include <cstdint>

/* painter's order for occluded chams, lost in the game's sort: player prims all sit in the opaque layer ( flags of the mesh's own material decide,
   GeneratePrimitives 0x18007d7c0 ), and that layer compares by material address, so the no z test pass ends up over the live model.
   pure: tools/chams_order_check.cpp */
namespace n_chams_order
{
	/* opaque lists get sorted in buckets of 256 prims ( scenesystem 0x1800edb90 ) */
	inline constexpr int k_max = 256;

	/* [ others ][ occluded passes ][ other passes of the same objects + carried objects ], generation order kept. returns how many prims sit at
	   the end, not for the game's sort. reads every object before the first write */
	template< class P, class X, class C >
	int reorder( P* prims, const int count, const X& is_xqz, const C& is_carried )
	{
		if ( !prims || count <= 1 || count > k_max )
			return 0;

		const void* objects[ k_max ];
		std::uint8_t rank[ k_max ]{ };
		int object_count = 0;
		for ( int i = 0; i < count; ++i ) {
			if ( !is_xqz( prims[ i ] ) )
				continue;
			rank[ i ] = 1;
			if ( !object_count || objects[ object_count - 1 ] != prims[ i ].m_scene_object )
				objects[ object_count++ ] = prims[ i ].m_scene_object;
		}
		if ( !object_count )
			return 0;

		for ( int i = 0; i < count; ++i ) {
			const void* const object = prims[ i ].m_scene_object;
			if ( rank[ i ] || !object )
				continue;
			for ( int k = 0; k < object_count && !rank[ i ]; ++k )
				rank[ i ] = objects[ k ] == object ? 2 : 0;
			if ( !rank[ i ] && is_carried( object ) )
				rank[ i ] = 2;
		}

		/* stable by rank, moved in place along the permutation's cycles: no 28 KB copy on a job thread's stack */
		std::uint8_t from[ k_max ];
		int placed = 0, others = 0;
		for ( int r = 0; r <= 2; ++r ) {
			for ( int i = 0; i < count; ++i )
				if ( rank[ i ] == r )
					from[ placed++ ] = static_cast< std::uint8_t >( i );
			if ( !r )
				others = placed;
		}
		for ( int i = 0; i < count; ++i ) {
			if ( from[ i ] == i )
				continue;
			const P held = prims[ i ];
			int at       = i;
			while ( from[ at ] != i ) {
				const int next = from[ at ];
				prims[ at ]    = prims[ next ];
				from[ at ]     = static_cast< std::uint8_t >( at );
				at             = next;
			}
			prims[ at ] = held;
			from[ at ]  = static_cast< std::uint8_t >( at );
		}
		return count - others;
	}
}
