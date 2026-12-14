#include "world_internal.h"
#include "../materials/materials.h"
#include "vp_surface.h"
#include "vp_lights.h"
#include "vp_rain.h"
#include "vp_sky_lightning.h"
#include "../view/vp_removals.h"

#include <vector>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace
{
	enum e_group : int { group_world = 0, group_prop, group_sky, group_light, group_sun, group_clouds, group_max };

	struct scene_cfg_t {
		std::atomic< int > m_mask{ 0 };
		std::atomic< float > m_rgb[ group_max ][ 3 ]{ };
	};
	scene_cfg_t g_cfg{ };

	/* CMeshDrawPrimitive_t: stride 0x70, scene object +0x18, material +0x20, rgba +0x50 ( scenesystem 0x18007a540 reads ) */
	struct draw_primitive_t {
		std::uint8_t m_pad0[ 0x18 ];
		void* m_scene_object;
		void* m_material;
		std::uint8_t m_pad1[ 0x28 ];
		std::uint8_t m_rgba[ 4 ];
		std::uint8_t m_pad2[ 0x1c ];
	};
	static_assert( sizeof( draw_primitive_t ) == 0x70 && offsetof( draw_primitive_t, m_material ) == 0x20 && offsetof( draw_primitive_t, m_rgba ) == 0x50 );

	bool sane( const std::uintptr_t p ) { return p > 0x10000 && p < 0x00007FF000000000ull; }

	/* Mori sun / clouds targets: name match, skipped for its decal / weapon / player list. before the effects skip, the sun glows
	   and clouds_001 live under materials/effects */
	int classify_sun_clouds( const char* name, const int mask )
	{
		static const char* const k_skip[] = { "sprays", "stickers", "patches", "glass", "blood", "materials/models/weapons", "weapons/models",
			                                  "characters/models", "compmat_", "_ignorez" };
		for ( const char* skip : k_skip )
			if ( std::strstr( name, skip ) )
				return -1;
		if ( ( mask & ( 1 << group_sun ) ) && std::strstr( name, "sun" ) )
			return group_sun;
		if ( ( mask & ( 1 << group_clouds ) ) && std::strstr( name, "cloud" ) )
			return group_clouds;
		return -1;
	}

	/* generic DrawArray prims: sky / cloud meshes + props drawn as plain scene objects. world geometry never comes through here
	   ( CAggregateSceneObjectDesc has its own DrawArray ), only decals / overlays did: that was "world modulation tints decals" */
	int classify( void* material, const int mask )
	{
		const char* name = n_materials::material_name( material );
		if ( !name )
			return -1;
		if ( mask & ( ( 1 << group_sun ) | ( 1 << group_clouds ) ) ) {
			const int group = classify_sun_clouds( name, mask );
			if ( group >= 0 )
				return group;
		}
		if ( std::strstr( name, "effects" ) )
			return -1;
		if ( std::strstr( name, "sky" ) || std::strstr( name, "clouds" ) || std::strstr( name, "sun" ) )
			return group_sky;
		return n_materials::material_group( material ) == 1 ? group_prop : -1;
	}

	/* ---- aggregates ( world geometry + baked static props ), scenesystem 1.42.0.1 ----
	   CAggregateSceneObjectDesc vtable[1] DrawArray 0x180042330: prim +0x18 = CAggregateSceneObject, +0x20 = material.
	   vtable[7] 0x18003c5a0 ( ZOPA "UpdateAggregateSceneObject" ): ( desc, view, arr ); scene object = *( arr[0] + 0x28 ),
	   arr[1] +4 = draw count, +0x38 = first record. records live in the light data queue ( CMemoryStack* global, base +0x18 ),
	   0x20 bytes each, dword +0 = rgba the world shader multiplies by ( from draw entry +0x28 ) */
	/* object -> group, open addressing ( 64k slots, linear probe ). the old 4096-slot direct map let colliding objects evict each other
	   frame to frame: their tint came and went = part of the 12-05 flicker. entries stay until level shutdown */
	constexpr std::size_t k_objects = 1 << 16;
	constexpr int k_probe           = 32;
	std::array< std::atomic< std::uint64_t >, k_objects > g_object_group{ };
	std::uintptr_t* g_light_queue = nullptr;

	std::uint64_t object_key( const void* object ) { return reinterpret_cast< std::uintptr_t >( object ) & 0x00FFFFFFFFFFFFFFull; }
	std::size_t object_hash( const void* object )
	{
		return static_cast< std::size_t >( ( ( reinterpret_cast< std::uintptr_t >( object ) >> 4 ) * 0x9E3779B97F4A7C15ull ) >> 48 );
	}

	/* -1 = not drawn yet / mixed, else group_world / group_prop ( first classified prim wins ) */
	int object_group( const void* object )
	{
		const std::uint64_t key = object_key( object );
		const std::size_t home  = object_hash( object );
		for ( int i = 0; i < k_probe; i++ ) {
			const std::uint64_t entry = g_object_group[ ( home + i ) & ( k_objects - 1 ) ].load( std::memory_order_relaxed );
			if ( !entry )
				return -1;
			if ( ( entry >> 8 ) == key )
				return static_cast< int >( entry & 0xff ) - 1;
		}
		return -1;
	}

	/* ponytail: full probe run = object stays untinted ( 64k slots vs a few thousand aggregates a map ) */
	void remember_group( const void* object, const int group )
	{
		const std::uint64_t key   = object_key( object );
		const std::uint64_t value = ( key << 8 ) | static_cast< std::uint64_t >( group + 1 );
		const std::size_t home    = object_hash( object );
		for ( int i = 0; i < k_probe; i++ ) {
			std::atomic< std::uint64_t >& slot = g_object_group[ ( home + i ) & ( k_objects - 1 ) ];
			std::uint64_t entry                = slot.load( std::memory_order_relaxed );
			if ( !entry && slot.compare_exchange_strong( entry, value, std::memory_order_relaxed ) )
				return;
			if ( ( entry >> 8 ) == key )
				return;
		}
	}

	void remember_groups( n_materials::draw_primitive_t* prims, const int count )
	{
		__try {
			for ( int i = 0; i < count; i++ ) {
				void* object = prims[ i ].m_scene_object;
				if ( !object || object_group( object ) >= 0 )
					continue;
				const int group = n_materials::material_group( prims[ i ].m_material );
				if ( group >= 0 )
					remember_group( object, group == 1 ? group_prop : group_world );
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* aggregate draw arr[ 1 ] +0x38 = first record, -1 until this frame's records exist */
	int seh_first_record( void** arr )
	{
		__try {
			return *reinterpret_cast< int* >( static_cast< std::uint8_t* >( arr[ 1 ] ) + 0x38 );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	std::atomic< bool > g_logged_records{ false };

	/* returns records tinted ( 0 = skipped ), object / first for the one log line */
	int tint_records( void** arr, void*& logged_object, int& logged_first )
	{
		__try {
			void* object       = *reinterpret_cast< void** >( static_cast< std::uint8_t* >( arr[ 0 ] ) + 0x28 );
			auto* data         = static_cast< std::uint8_t* >( arr[ 1 ] );
			const int count    = *reinterpret_cast< int* >( data + 4 );
			const int first    = *reinterpret_cast< int* >( data + 0x38 );
			const int group    = object_group( object );
			const int mask     = g_cfg.m_mask;
			if ( group < 0 || !( mask & ( 1 << group ) ) || count <= 0 || count > ( 1 << 20 ) || first < 0 || first > ( 1 << 22 ) )
				return 0;
			const std::uintptr_t stack = *g_light_queue;
			if ( !sane( stack ) )
				return 0;
			auto* records = *reinterpret_cast< std::uint8_t** >( stack + 0x18 );
			if ( !sane( reinterpret_cast< std::uintptr_t >( records ) ) )
				return 0;

			float rgb[ 3 ];
			for ( int c = 0; c < 3; c++ )
				rgb[ c ] = g_cfg.m_rgb[ group ][ c ].load( );
			for ( int i = 0; i < count; i++ ) {
				std::uint8_t* color = records + static_cast< std::size_t >( first + i ) * 0x20;
				/* ponytail: byte colour, so brightness above 100 % only lifts what the map tinted below white */
				for ( int c = 0; c < 3; c++ )
					color[ c ] = static_cast< std::uint8_t >( std::clamp( color[ c ] * rgb[ c ], 0.f, 255.f ) );
			}
			logged_object = object;
			logged_first  = first;
			return count;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	void tint_primitives( draw_primitive_t* data, const int count, const int mask )
	{
		std::uint8_t rgb[ group_max ][ 3 ]{ };
		for ( int g = 0; g < group_max; g++ )
			for ( int c = 0; c < 3; c++ )
				rgb[ g ][ c ] = static_cast< std::uint8_t >( std::clamp( g_cfg.m_rgb[ g ][ c ].load( ) * 255.f, 0.f, 255.f ) );

		for ( int i = 0; i < count; i++ ) {
			__try {
				if ( !data[ i ].m_material )
					continue;
				const int group = classify( data[ i ].m_material, mask );
				if ( group < 0 || !( mask & ( 1 << group ) ) )
					continue;
				std::memcpy( data[ i ].m_rgba, rgb[ group ], 3 );
			} __except ( EXCEPTION_EXECUTE_HANDLER ) {
				return;
			}
		}
	}

	using fn_draw_array_t = void*( __fastcall* )( void*, void*, void*, int, void*, void*, void*, void* );

	bool seh_hide_decal( const draw_primitive_t* prim )
	{
		__try {
			return n_materials::hide_decal( prim->m_material );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* remove decals: the decal / overlay prims are left out by drawing the runs between them ( array never edited, the caller's
	   other passes keep it whole ). false = nothing hidden, caller draws normally */
	bool draw_without_decals( const fn_draw_array_t original, void* a1, void* a2, void* data, const int count, void* a5, void* a6, void* a7, void* a8,
	                          void*& result )
	{
		if ( !n_materials::decals_hidden( ) )
			return false;
		auto* prims = static_cast< draw_primitive_t* >( data );
		int start   = 0;
		bool hidden = false;
		for ( int i = 0; i <= count; i++ ) {
			if ( i < count && !seh_hide_decal( &prims[ i ] ) )
				continue;
			hidden = hidden || i < count;
			if ( hidden && i > start )
				result = original( a1, a2, &prims[ start ], i - start, a5, a6, a7, a8 );
			start = i + 1;
		}
		return hidden;
	}
	fn_draw_array_t o_draw_aggregate = nullptr;
	fn_draw_array_t o_draw_skybox    = nullptr;

	using fn_draw_light_t = void( __fastcall* )( void*, void*, std::int64_t );
	fn_draw_light_t o_draw_light = nullptr;

	void* draw_aggregate_body( void* a1, void* a2, void* data, int count, void* a5, void* a6, void* a7, void* a8 );

	/* scenesystem 0x18007a540, render worker threads: config only through g_cfg */
	void* __fastcall hk_draw_aggregate( void* a1, void* a2, void* data, int count, void* a5, void* a6, void* a7, void* a8 )
	{
		n_materials::on_draw_array( static_cast< n_materials::draw_primitive_t* >( data ), count );
		const int mask = g_cfg.m_mask & ( ( 1 << group_prop ) | ( 1 << group_sky ) | ( 1 << group_sun ) | ( 1 << group_clouds ) );
		if ( !g_ctx.m_unloading && mask && data && count > 0 && count <= ( 1 << 20 ) )
			tint_primitives( static_cast< draw_primitive_t* >( data ), count, mask );
		return draw_aggregate_body( a1, a2, data, count, a5, a6, a7, a8 );
	}

	void* draw_aggregate_body( void* a1, void* a2, void* data, int count, void* a5, void* a6, void* a7, void* a8 )
	{
		void* result = nullptr;
		if ( !g_ctx.m_unloading && data && count > 0 && count <= ( 1 << 20 ) && n_vp_surface::active( ) ) {
			n_vp_surface::draw( data, count, [ & ]( void* list, const int n ) {
				if ( !draw_without_decals( o_draw_aggregate, a1, a2, list, n, a5, a6, a7, a8, result ) )
					result = o_draw_aggregate( a1, a2, list, n, a5, a6, a7, a8 );
			} );
			return result;
		}
		if ( !g_ctx.m_unloading && data && count > 0 && count <= ( 1 << 20 ) &&
		     draw_without_decals( o_draw_aggregate, a1, a2, data, count, a5, a6, a7, a8, result ) )
			return result;
		return o_draw_aggregate( a1, a2, data, count, a5, a6, a7, a8 );
	}

	fn_draw_array_t o_draw_aggregate_desc = nullptr;

	/* CAggregateSceneObjectDesc DrawArray: world / prop texture swap ( same prim layout ) + which group each aggregate is */
	void* __fastcall hk_draw_aggregate_desc( void* a1, void* a2, void* data, int count, void* a5, void* a6, void* a7, void* a8 )
	{
		/* velocity remove world: world geometry + baked static props skipped whole ( every pass, so no depth / shadows left ) */
		if ( n_vp_removals::world_removed( ) ) {
			static std::atomic< bool > s_logged{ false };
			if ( !s_logged.exchange( true ) )
				MESSAGE_INFO( "[f_world] remove world live: aggregate draw skipped ( %d prims )", count );
			return nullptr;
		}
		if ( !g_ctx.m_unloading && data && count > 0 && count <= ( 1 << 20 ) ) {
			auto* prims = static_cast< n_materials::draw_primitive_t* >( data );
			if ( g_cfg.m_mask & ( ( 1 << group_world ) | ( 1 << group_prop ) ) )
				remember_groups( prims, count );
			n_materials::on_draw_array( prims, count );
			void* result = nullptr;
			if ( n_vp_surface::active( ) ) {
				n_vp_surface::draw( data, count, [ & ]( void* list, const int n ) {
					if ( !draw_without_decals( o_draw_aggregate_desc, a1, a2, list, n, a5, a6, a7, a8, result ) )
						result = o_draw_aggregate_desc( a1, a2, list, n, a5, a6, a7, a8 );
				} );
				return result;
			}
			if ( draw_without_decals( o_draw_aggregate_desc, a1, a2, data, count, a5, a6, a7, a8, result ) )
				return result;
		}
		return o_draw_aggregate_desc( a1, a2, data, count, a5, a6, a7, a8 );
	}

	using fn_update_aggregate_t = void( __fastcall* )( void*, void*, void** );
	fn_update_aggregate_t o_update_aggregate = nullptr;

	/* records are written inside the original; recolour them right after, before the frame uploads them ( ZOPA / velocity spot ).
	   0x18003cdf0: arr[ 1 ] +0x38 != -1 = records already built this frame by an earlier view, the original returns without writing.
	   the old hook multiplied those again on every extra view: tint ^ n, n changing frame to frame = the 12-05 flicker */
	void __fastcall hk_update_aggregate( void* desc, void* view, void** arr )
	{
		const int first_before = arr ? seh_first_record( arr ) : 0;
		o_update_aggregate( desc, view, arr );
		if ( first_before != -1 || g_ctx.m_unloading || !g_light_queue || !arr || !( g_cfg.m_mask & ( ( 1 << group_world ) | ( 1 << group_prop ) ) ) )
			return;
		void* object = nullptr;
		int first    = 0;
		const int tinted = tint_records( arr, object, first );
		if ( tinted && !g_logged_records.exchange( true ) )
			MESSAGE_INFO( "[f_world] aggregate tint live: object %p, %d records from %d", object, tinted, first );
	}

	/* scenesystem 0x180154fb0 reads the sky object at prim[ count - 1 ] +0x18, tint floats +0xe8..+0xf0 ( ctor 0x180155830 sets 1.0 ) */
	float* sky_tint( void* data, const int count )
	{
		__try {
			const std::uintptr_t object = *reinterpret_cast< std::uintptr_t* >( reinterpret_cast< std::uintptr_t >( data ) + ( count - 1 ) * 0x70 + 0x18 );
			return sane( object ) ? reinterpret_cast< float* >( object + 0xe8 ) : nullptr;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	/* sky descriptor tint written absolute from a cached original, never changed + put back around the draw: two workers drawing the same sky
	   at once made the second save the first one's tint as the original, the relative rain flash then compounded. current != what we wrote =
	   the engine changed it, current is the new original */
	struct sky_slot_t {
		float* m_tint = nullptr;
		float m_original[ 3 ]{ };
		float m_patched[ 3 ]{ };
	};
	constexpr int k_sky_slots = 8;
	std::mutex g_sky_mutex{ };
	sky_slot_t g_sky_slots[ k_sky_slots ]{ };
	std::atomic< int > g_sky_used{ 0 };

	bool seh_read3( const float* at, float* out )
	{
		__try {
			std::memcpy( out, at, sizeof( float ) * 3 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_write3( float* at, const float* value )
	{
		__try {
			std::memcpy( at, value, sizeof( float ) * 3 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* g_sky_mutex held */
	sky_slot_t* find_sky_slot( float* tint, const bool create )
	{
		sky_slot_t* empty = nullptr;
		for ( sky_slot_t& slot : g_sky_slots ) {
			if ( slot.m_tint == tint )
				return &slot;
			if ( !empty && !slot.m_tint )
				empty = &slot;
		}
		if ( !create || !empty )
			return nullptr;
		empty->m_tint = tint;
		return empty;
	}

	/* modulation stays absolute ( its colour replaces the map tint ), the rain flash adds on top */
	void sky_apply( float* tint, const bool sky_mod, const float flash )
	{
		std::lock_guard lock( g_sky_mutex );
		float current[ 3 ];
		if ( !seh_read3( tint, current ) )
			return;
		sky_slot_t* slot = find_sky_slot( tint, false );
		if ( !slot ) {
			if ( !( slot = find_sky_slot( tint, true ) ) ) {
				static bool s_logged = false;
				if ( !s_logged ) {
					s_logged = true;
					MESSAGE_ERROR( "[f_world] sky tint: %d sky objects already cached, %p left untinted", k_sky_slots, static_cast< void* >( tint ) );
				}
				return;
			}
			std::memcpy( slot->m_original, current, sizeof( current ) );
			g_sky_used.fetch_add( 1, std::memory_order_relaxed );
		} else if ( std::memcmp( current, slot->m_patched, sizeof( current ) ) != 0 )
			std::memcpy( slot->m_original, current, sizeof( current ) );

		std::array< float, 3 > out{ };
		for ( int c = 0; c < 3; c++ )
			out[ c ] = sky_mod ? g_cfg.m_rgb[ group_sky ][ c ].load( ) : slot->m_original[ c ];
		if ( flash > 0.f )
			out = n_vp_sky_lightning::tint( out, flash );
		if ( seh_write3( tint, out.data( ) ) )
			std::memcpy( slot->m_patched, out.data( ), sizeof( slot->m_patched ) );
	}

	/* nothing wants the sky tinted any more: the original goes back if the value is still ours */
	void sky_release( float* tint )
	{
		std::lock_guard lock( g_sky_mutex );
		sky_slot_t* const slot = find_sky_slot( tint, false );
		if ( !slot )
			return;
		float current[ 3 ];
		if ( seh_read3( tint, current ) && std::memcmp( current, slot->m_patched, sizeof( current ) ) == 0 )
			seh_write3( tint, slot->m_original );
		*slot = { };
		g_sky_used.fetch_sub( 1, std::memory_order_relaxed );
	}

	void* __fastcall hk_draw_skybox( void* a1, void* a2, void* data, int count, void* a5, void* a6, void* a7, void* a8 )
	{
		/* velocity remove skybox: the env_sky draw is skipped whole */
		if ( n_vp_world::sky_2d_removed( ) )
			return nullptr;
		/* skybox modulation ( absolute ), rain lightning flash ( + ): written from the cached original, kept between draws */
		const bool sane_array = data && count > 0 && count <= 65536;
		const bool sky_mod    = !g_ctx.m_unloading && ( g_cfg.m_mask & ( 1 << group_sky ) ) != 0;
		const float flash     = g_ctx.m_unloading ? 0.f : n_vp_rain::sky_flash( );
		if ( sane_array && ( sky_mod || flash > 0.f ) ) {
			if ( float* const tint = sky_tint( data, count ) )
				sky_apply( tint, sky_mod, flash );
		} else if ( sane_array && g_sky_used.load( std::memory_order_relaxed ) > 0 ) {
			if ( float* const tint = sky_tint( data, count ) )
				sky_release( tint );
		}
		void* sky_original = nullptr;
		void** sky_slot    = n_materials::sky_swap( data, count, sky_original );
		void* result       = o_draw_skybox( a1, a2, data, count, a5, a6, a7, a8 );
		if ( sky_slot )
			*sky_slot = sky_original;
		return result;
	}

	/* scenesystem 0x18019f300 ( scene, CSceneLightObject*, ... ); colour floats +0xe4 ( ZOPA c_scene_light_object ), put back after the draw */
	void __fastcall hk_draw_light( void* scene, void* light, const std::int64_t a3 )
	{
		float* color = nullptr;
		float saved[ 3 ]{ };
		if ( !g_ctx.m_unloading && ( g_cfg.m_mask & ( 1 << group_light ) ) && sane( reinterpret_cast< std::uintptr_t >( light ) ) ) {
			color = reinterpret_cast< float* >( static_cast< std::uint8_t* >( light ) + 0xe4 );
			std::memcpy( saved, color, sizeof( saved ) );
			/* offset is ZOPA's, not traced here: only touch it while it reads as a colour */
			for ( const float value : saved )
				if ( !std::isfinite( value ) || value < 0.f || value > 10000.f )
					color = nullptr;
			if ( color )
				for ( int c = 0; c < 3; c++ )
					color[ c ] *= g_cfg.m_rgb[ group_light ][ c ];
		}
		n_vp_lights::on_draw_light( reinterpret_cast< std::uintptr_t >( light ) );
		o_draw_light( scene, light, a3 );
		if ( color )
			std::memcpy( color, saved, sizeof( saved ) );
	}

	/* ---- fog: own client env_gradient_fog ( ZOPA ), C_GradientFog vtable[10] PostDataUpdate, [151] SUB_Remove ---- */

	struct fog_state_t {
		C_BaseEntity* m_entity = nullptr;
		bool m_applied = false, m_failed = false;
		float m_start = 0.f, m_end = 0.f, m_opacity = 0.f;
		std::uint32_t m_color = 0;
	};
	fog_state_t g_fog{ };

	enum e_fog_field : int { fog_enabled = 0, fog_start, fog_end, fog_strength, fog_falloff, fog_opacity, fog_color, fog_field_max };
	std::uint32_t g_fog_offsets[ fog_field_max ]{ };

	bool fog_offsets_ok( )
	{
		static const bool ok = [ ] {
			const char* const names[ fog_field_max ] = { "m_bIsEnabled",          "m_flFogStartDistance", "m_flFogEndDistance", "m_flFogStrength",
				                                         "m_flFogFalloffExponent", "m_flFogMaxOpacity",    "m_fogColor" };
			for ( int i = 0; i < fog_field_max; i++ )
				if ( !( g_fog_offsets[ i ] = SchemaManager::GetOffset( "C_GradientFog", names[ i ] ) ) )
					return false;
			return true;
		}( );
		return ok;
	}

	template< class T >
	T& field( C_BaseEntity* entity, const e_fog_field index )
	{
		return *reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( entity ) + g_fog_offsets[ index ] );
	}

	void fog_write( C_BaseEntity* entity, const bool enabled, const fog_state_t& want )
	{
		__try {
			field< bool >( entity, fog_enabled )    = enabled;
			field< float >( entity, fog_strength ) = enabled ? 1.f : 0.f;
			field< float >( entity, fog_opacity )  = enabled ? want.m_opacity : 0.f;
			if ( enabled ) {
				field< float >( entity, fog_start )          = want.m_start;
				field< float >( entity, fog_end )            = want.m_end;
				field< float >( entity, fog_falloff )        = 1.f;
				field< std::uint32_t >( entity, fog_color ) = want.m_color;
			}
			Utils::Memory::CallVMT< void >( entity, 10, 1 );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void fog_remove( )
	{
		if ( !g_fog.m_entity )
			return;
		fog_write( g_fog.m_entity, false, g_fog );
		__try {
			Utils::Memory::CallVMT< void >( g_fog.m_entity, 151 );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		g_fog.m_entity  = nullptr;
		g_fog.m_applied = false;
	}

	/* CreateEntityByClassName ( client 0x1815b32c0, "Attempted to create unknown entity classname" ) */
	using fn_create_t = void*( __fastcall* )( void*, int, const char*, int, int, int, char );
	fn_create_t create_fn( )
	{
		static const auto create = reinterpret_cast< fn_create_t >(
			Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 49 8B F8 44 8B F2" ) );
		return create;
	}

	C_BaseEntity* fog_create( )
	{
		const fn_create_t create = create_fn( );
		if ( !create || !EntitySystem::pEntitySystem )
			return nullptr;
		__try {
			return static_cast< C_BaseEntity* >( create( EntitySystem::pEntitySystem, -1, "env_gradient_fog", 0, -1, -1, 0 ) );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}
}

void n_world::scene_setup( )
{
	HooksManager::CreateHook( "DrawAggregateSceneObject", "scenesystem.dll", "48 8B C4 4C 89 40 ? 48 89 50 ? 55 53 41 57", false, &o_draw_aggregate,
	                          reinterpret_cast< void* >( hk_draw_aggregate ) );
	HooksManager::CreateHook( "DrawSkyboxArray", "scenesystem.dll", "45 85 C9 0F 8E ? ? ? ? 4C 8B DC", false, &o_draw_skybox,
	                          reinterpret_cast< void* >( hk_draw_skybox ) );
	HooksManager::CreateHook( "DrawLightScene", "scenesystem.dll", "48 89 54 24 ? 55 57 41 56 48 83 EC", false, &o_draw_light,
	                          reinterpret_cast< void* >( hk_draw_light ) );
	HooksManager::CreateHook( "AggregateDrawArray", "scenesystem.dll",
	                          "45 85 C9 0F 8E ? ? ? ? 48 8B C4 4C 89 40 18 48 89 50 10 48 89 48 08 55 56 57 41 55 41 56 48 8D A8", false,
	                          &o_draw_aggregate_desc, reinterpret_cast< void* >( hk_draw_aggregate_desc ) );

	/* light data queue global ( scenesystem 0x180921a28, ZOPA pattern, 1 hit ); without it the update hook stays off */
	if ( std::uint8_t* hit = Utils::Memory::SignatureScan( "scenesystem.dll", "48 8B 05 ? ? ? ? 4C 63 D3" ) )
		g_light_queue = reinterpret_cast< std::uintptr_t* >( Utils::Memory::RelativeAddress( hit, 3, 7 ) );
	if ( g_light_queue )
		HooksManager::CreateHook( "UpdateAggregateSceneObject", "scenesystem.dll",
		                          "48 8B C4 48 89 50 ? 48 89 48 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70", false,
		                          &o_update_aggregate, reinterpret_cast< void* >( hk_update_aggregate ) );
	else
		MESSAGE_ERROR( "[f_world] light data queue pattern missing: world / prop modulation off" );
}

/* scene objects are freed with the map, their addresses come back on the next one */
void n_world::scene_level_shutdown( )
{
	for ( auto& slot : g_object_group )
		slot.store( 0, std::memory_order_relaxed );
	g_logged_records = false;
	/* sky objects die with the map: dropped, never written back */
	std::lock_guard lock( g_sky_mutex );
	for ( sky_slot_t& slot : g_sky_slots )
		slot = { };
	g_sky_used = 0;
}

/* botox world_modulation: colour * brightness ( 0..400 % ) per group */
void n_world::scene_snapshot( )
{
	struct group_vars_t {
		std::uint32_t m_enable, m_color, m_brightness;
	};
	const group_vars_t groups[] = {
		{ g_variables.m_world_modulation, g_variables.m_world_modulation_color, g_variables.m_world_modulation_brightness },
		{ g_variables.m_prop_modulation, g_variables.m_prop_modulation_color, g_variables.m_prop_modulation_brightness },
		{ g_variables.m_skybox_modulation, g_variables.m_skybox_modulation_color, g_variables.m_skybox_modulation_brightness },
		{ 0, 0, 0 },
		{ g_variables.m_sun_modulation, g_variables.m_sun_modulation_color, g_variables.m_sun_modulation_brightness },
		{ g_variables.m_cloud_modulation, g_variables.m_cloud_modulation_color, g_variables.m_cloud_modulation_brightness },
	};
	static_assert( sizeof( groups ) / sizeof( groups[ 0 ] ) == group_max );

	int mask = 0;
	for ( int g = 0; g < group_max; g++ ) {
		if ( g == group_light )
			continue;
		if ( !GET_VARIABLE( groups[ g ].m_enable, bool ) )
			continue;
		const c_color color    = GET_VARIABLE( groups[ g ].m_color, c_color );
		const float brightness = std::clamp( GET_VARIABLE( groups[ g ].m_brightness, float ) * 0.01f, 0.f, 4.f );
		g_cfg.m_rgb[ g ][ 0 ]  = color.base< color_type_r >( ) * brightness;
		g_cfg.m_rgb[ g ][ 1 ]  = color.base< color_type_g >( ) * brightness;
		g_cfg.m_rgb[ g ][ 2 ]  = color.base< color_type_b >( ) * brightness;
		mask |= 1 << g;
	}

	if ( GET_VARIABLE( g_variables.m_lighting_modulation, bool ) ) {
		const c_color color             = GET_VARIABLE( g_variables.m_lighting_modulation_color, c_color );
		/* velocity lighting intensity */
		const float scale               = std::clamp( GET_VARIABLE( g_variables.m_lighting_modulation_scale, float ), 0.f, 2.f );
		g_cfg.m_rgb[ group_light ][ 0 ] = color.base< color_type_r >( ) * scale;
		g_cfg.m_rgb[ group_light ][ 1 ] = color.base< color_type_g >( ) * scale;
		g_cfg.m_rgb[ group_light ][ 2 ] = color.base< color_type_b >( ) * scale;
		mask |= 1 << group_light;
	}

	g_cfg.m_mask = mask;
}

void n_world::fog_update( const bool restore )
{
	if ( restore || !GET_VARIABLE( g_variables.m_fog, bool ) || !fog_offsets_ok( ) ) {
		fog_remove( );
		return;
	}

	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return;

	const c_color color = GET_VARIABLE( g_variables.m_fog_color, c_color );
	fog_state_t want{ };
	want.m_start   = std::clamp( GET_VARIABLE( g_variables.m_fog_start, float ), 0.f, 16383.f );
	want.m_end     = std::clamp( GET_VARIABLE( g_variables.m_fog_end, float ), want.m_start + 1.f, 16384.f );
	want.m_opacity = std::clamp( GET_VARIABLE( g_variables.m_fog_density, float ) * 0.01f, 0.f, 1.f );
	want.m_color   = static_cast< std::uint32_t >( color[ 0 ] ) | static_cast< std::uint32_t >( color[ 1 ] ) << 8 |
	               static_cast< std::uint32_t >( color[ 2 ] ) << 16 | 0xFF000000u;

	const bool changed = g_fog.m_start != want.m_start || g_fog.m_end != want.m_end || g_fog.m_opacity != want.m_opacity || g_fog.m_color != want.m_color;
	if ( g_fog.m_applied && !changed )
		return;

	/* ZOPA: a live gradient fog does not pick up new values, rebuild it */
	if ( changed )
		fog_remove( );

	if ( g_fog.m_failed )
		return;

	if ( !g_fog.m_entity && !( g_fog.m_entity = fog_create( ) ) ) {
		g_fog.m_failed = true;
		MESSAGE_ERROR( "world: env_gradient_fog create failed, fog off until the next map" );
		return;
	}

	fog_write( g_fog.m_entity, true, want );
	want.m_entity = g_fog.m_entity;
	want.m_applied = true;
	g_fog          = want;
}

/* the entity system frees our fog with the level */
void n_world::fog_level_shutdown( ) { g_fog = { }; }
