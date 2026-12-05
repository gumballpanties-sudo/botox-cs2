#include "materials.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

/* weapon sheen ( tf2 killstreak sheen, botox weapon_sheen.cpp ) on the own first person weapon only: the weapon's primitives are
   generated a second time with an additive material whose mask band pans across the gun's uv */
namespace
{
	/* CMeshPrimitiveOutputBuffer ( ZOPA c_mesh_primitive_output_buffer, 0x28 ): checked like ZOPA before every use */
	struct output_buffer_t {
		n_materials::draw_primitive_t* m_array;
		int m_capacity;
		int m_size;
		int m_overflow_size;
		int m_reserved;
		n_materials::draw_primitive_t* m_overflow;
		int m_overflow_capacity;
		int m_flags;

		int count( ) const
		{
			if ( m_size < 0 || m_overflow_size < 0 || m_capacity < 0 || m_overflow_capacity < 0 || m_size > m_capacity ||
			     m_overflow_size > m_overflow_capacity || ( m_size && !m_array ) || ( m_overflow_size && !m_overflow ) || m_size > ( 1 << 20 ) - m_overflow_size )
				return -1;
			return m_size + m_overflow_size;
		}

		n_materials::draw_primitive_t* at( const int index ) const
		{
			return index < m_size ? &m_array[ index ] : &m_overflow[ index - m_size ];
		}
	};
	static_assert( sizeof( output_buffer_t ) == 0x28 );

	/* fresnel exp 0.001 / min 0 / max 1 = flat, what every stock csgo_effects vmat ships ( old 1.5 / 1 / 0 = the rim glow look ).
	   the band = mask1 retake_gradient ( BC4, 4 soft rows per tile, peak ~0.047 tex wide, used panned by retakes_blocker_dynamic ),
	   panned along v by the engine clock: mask uv = uv * scale + pan * time. %s = mask, %.4f = scale v, %.4f = pan v */
	constexpr char k_band_vtex[] = "materials/dev/retake_gradient_psd_6bba7e99.vtex";
	constexpr char k_sheen_kv3[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 0.001
	g_flFresnelFalloff = 1.0
	g_flFresnelMax = 1.0
	g_flFresnelMin = 0.0
	g_flColorBoost = 8.0
	g_flOpacityScale = 1.0
	g_vMask1Scale = [1.0, %.4f, 0.0, 0.0]
	g_vMask1PanSpeed = [0.0, %.4f, 0.0, 0.0]
	g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask1 = resource:"%s"
	g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
})";

	/* botox: animatedsheen0 = 60 frames at 25 fps, then the delay */
	constexpr float k_sweep = 60.f / 25.f;

	/* one band per 0.25 tex. period = cross + delay, crossing 1 uv takes cross: pan = 0.25 / period, scale = pan * cross.
	   width 0.4 = stock 2.4 s cross; wider = faster cross = band covers more of the gun */
	struct band_t {
		float m_scale;
		float m_pan;
	};

	band_t band_for( const float delay, const float width )
	{
		const float cross  = k_sweep * 0.4f / width;
		const float pan    = 0.25f / ( cross + delay );
		return { pan * cross, pan };
	}

	/* every C_CS2HudModelWeapon index: one per carried weapon, only the drawn one generates primitives ( log 12-05: first index
	   17096 never drew, 17097 / 17098 did ). -1 = empty slot */
	constexpr int k_weapons = 8;

	struct shared_t {
		std::atomic< int > m_weapon{ -1 };
		std::atomic< int > m_weapons[ k_weapons ]{ -1, -1, -1, -1, -1, -1, -1, -1 };
		std::atomic< std::uint32_t > m_rgba{ 0 };
		std::atomic< void** > m_material{ nullptr };
		std::atomic< int > m_hidden_pawn{ -1 };
	};
	shared_t g_shared{ };

	std::atomic< int > g_matched{ 0 };
	std::atomic< int > g_main_added{ -1 };
	std::atomic< int > g_dispatch_added{ -1 };
	int g_scan_frame         = 0;
	bool g_reported_mismatch = false;

	/* created materials are never freed: rebuild only once delay / width ( 0.05 steps ) sat still 0.5 s */
	int g_built_key   = -1;
	int g_pending_key = -1;
	float g_pending_since = 0.f;

	using fn_generate_t = void*( __fastcall* )( void*, void*, void*, output_buffer_t* );
	fn_generate_t o_generate = nullptr;

	using fn_sort_t = void( __fastcall* )( void*, void*, void*, unsigned int );
	fn_sort_t o_sort = nullptr;
	std::atomic< int > g_sorted{ 0 };

	/* sheen prims drawn last in their layer ( ZOPA apply_overlay + SortPrimitives ): sorted in front of the weapon, the opaque weapon
	   pass covers the additive copy at equal depth. no allocation: up to 64 sheen prims parked on the stack */
	void seh_sheen_last( n_materials::draw_primitive_t* prims, const int count, void* material )
	{
		constexpr int k_park = 64;
		n_materials::draw_primitive_t parked[ k_park ];
		__try {
			int ours = 0;
			for ( int i = 0; i < count; i++ )
				ours += prims[ i ].m_material == material;
			if ( !ours || ours == count || ours > k_park )
				return;
			int write = 0, park = 0;
			for ( int i = 0; i < count; i++ ) {
				if ( prims[ i ].m_material == material )
					parked[ park++ ] = prims[ i ];
				else {
					if ( write != i )
						prims[ write ] = prims[ i ];
					write++;
				}
			}
			std::memcpy( &prims[ write ], parked, sizeof( n_materials::draw_primitive_t ) * park );
			g_sorted++;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* CSceneAnimatableObject::SortPrimitives ( scenesystem 0x1800ed4c0, ZOPA pattern ): ( a1, view, prims stride 0x70, count ) */
	void __fastcall hk_sort( void* a1, void* view, void* entries, const unsigned int count )
	{
		o_sort( a1, view, entries, count );
		if ( g_ctx.m_unloading || g_shared.m_weapon < 0 || !entries || count <= 1 || count > ( 1u << 20 ) )
			return;
		if ( void* const material = n_materials::handle_material( g_shared.m_material ) )
			seh_sheen_last( static_cast< n_materials::draw_primitive_t* >( entries ), static_cast< int >( count ), material );
	}

	/* scene object +0xc0 = owner entity handle ( ZOPA c_scene_animatable_object m_owner ); only compared, never followed */
	int seh_owner_index( void* object )
	{
		__try {
			const std::uint32_t handle = *reinterpret_cast< std::uint32_t* >( static_cast< std::uint8_t* >( object ) + 0xc0 );
			return handle == 0xffffffffu ? -1 : static_cast< int >( handle & 0x7fff );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return -1;
		}
	}

	void seh_paint( output_buffer_t* buffer, const int from, const int to, void* material, const std::uint32_t rgba )
	{
		__try {
			for ( int i = from; i < to; i++ ) {
				n_materials::draw_primitive_t* prim = buffer->at( i );
				prim->m_material                    = material;
				prim->m_material2                   = material;
				std::memcpy( prim->m_rgba, &rgba, 4 );
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	int seh_count( output_buffer_t* buffer )
	{
		__try {
			return buffer->count( );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return -1;
		}
	}

	/* m_pDuplicateDispatchPrimitives ( output buffer +0x8e8 ): 0x18007d7c0 puts a primitive here instead of the main array when
	   the desc vtable[26] gate passes ( two render convars on, mesh +0x230 null ); CUtlVector count +0, memory +8, capacity +0x10 */
	struct prim_vector_t {
		int m_size;
		int m_pad;
		n_materials::draw_primitive_t* m_memory;
		int m_capacity;
	};

	prim_vector_t* seh_dispatch( output_buffer_t* buffer )
	{
		__try {
			auto* vector = *reinterpret_cast< prim_vector_t** >( reinterpret_cast< std::uint8_t* >( buffer ) + 0x8e8 );
			return vector && vector->m_size >= 0 && vector->m_size <= vector->m_capacity && ( !vector->m_size || vector->m_memory ) ? vector : nullptr;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	void seh_paint_dispatch( prim_vector_t* vector, const int from, void* material, const std::uint32_t rgba )
	{
		__try {
			for ( int i = from; i < vector->m_size; i++ ) {
				vector->m_memory[ i ].m_material  = material;
				vector->m_memory[ i ].m_material2 = material;
				std::memcpy( vector->m_memory[ i ].m_rgba, &rgba, 4 );
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* probe: distinct owner indices this hook sees, logged once with class names */
	std::atomic< int > g_owners[ 128 ]{ };

	void note_owner( const int index )
	{
		const int key = index + 2;
		for ( auto& slot : g_owners ) {
			int seen = slot.load( std::memory_order_relaxed );
			if ( seen == key )
				return;
			if ( !seen && slot.compare_exchange_strong( seen, key ) )
				return;
			if ( seen == key )
				return;
		}
	}

	/* CAnimatableSceneObjectDesc vtable[4] GeneratePrimitives ( scenesystem 0x18007d7c0, returns void, only appends to buffer ), render workers */
	void* __fastcall hk_generate( void* desc, void* object, void* view, output_buffer_t* buffer )
	{
		/* first person legs = own pawn model: never generated, so no primitive in either array ( also takes its shadow ) */
		const int hidden = g_shared.m_hidden_pawn;
		if ( hidden >= 0 && object && !g_ctx.m_unloading && seh_owner_index( object ) == hidden )
			return nullptr;

		const int chams_before = ( !g_ctx.m_unloading && buffer && n_materials::chams_any_enabled( ) ) ? seh_count( buffer ) : -1;
				const int chams_before = ( !g_ctx.m_unloading && buffer && n_materials::chams_any_enabled( ) ) ? seh_count( buffer ) : -1;
		void* result           = o_generate( desc, object, view, buffer );

		if ( chams_before >= 0 ) {
			const int chams_after = seh_count( buffer );
			if ( chams_after > chams_before ) {
				bool dual = false;
				for ( int i = chams_before; i < chams_after; ++i ) {
					if ( n_materials::chams_wants_dual_pass( buffer->at( i ) ) ) {
						dual = true;
						break;
					}
				}
				if ( dual ) {
					for ( int i = chams_before; i < chams_after; ++i )
						n_materials::chams_paint_prim( buffer->at( i ), true );
					o_generate( desc, object, view, buffer );
					const int chams_after2 = seh_count( buffer );
					for ( int i = chams_after; i < chams_after2; ++i )
						n_materials::chams_paint_prim( buffer->at( i ), false );
				} else {
					for ( int i = chams_before; i < chams_after; ++i ) {
						if ( !n_materials::chams_paint_prim( buffer->at( i ), false ) )
							n_materials::chams_paint_prim( buffer->at( i ), true );
					}
				}
			}
		}

		if ( chams_before >= 0 ) {
			const int chams_after = seh_count( buffer );
			if ( chams_after > chams_before ) {
				bool dual = false;
				for ( int i = chams_before; i < chams_after; ++i ) {
					if ( n_materials::chams_wants_dual_pass( buffer->at( i ) ) ) {
						dual = true;
						break;
					}
				}
				if ( dual ) {
					for ( int i = chams_before; i < chams_after; ++i )
						n_materials::chams_paint_prim( buffer->at( i ), true );
					o_generate( desc, object, view, buffer );
					const int chams_after2 = seh_count( buffer );
					for ( int i = chams_after; i < chams_after2; ++i )
						n_materials::chams_paint_prim( buffer->at( i ), false );
				} else {
					for ( int i = chams_before; i < chams_after; ++i ) {
						if ( !n_materials::chams_paint_prim( buffer->at( i ), false ) )
							n_materials::chams_paint_prim( buffer->at( i ), true );
					}
				}
			}
		}

		if ( g_shared.m_weapon >= 0 && object )
			note_owner( seh_owner_index( object ) );

		const std::uint32_t rgba = g_shared.m_rgba;
		if ( g_ctx.m_unloading || g_shared.m_weapon < 0 || !( rgba >> 24 ) || !object || !buffer )
			return result;
		const int owner = seh_owner_index( object );
		bool ours       = false;
		for ( const auto& weapon : g_shared.m_weapons )
			ours = ours || ( owner >= 0 && weapon.load( std::memory_order_relaxed ) == owner );
		if ( !ours )
			return result;

		void* const material = n_materials::handle_material( g_shared.m_material );
		const int before     = seh_count( buffer );
		if ( !material || before < 0 )
			return result;
		prim_vector_t* const dispatch = seh_dispatch( buffer );
		const int dispatch_before     = dispatch ? dispatch->m_size : 0;

		o_generate( desc, object, view, buffer );
		const int after          = seh_count( buffer );
		const int dispatch_after = dispatch ? dispatch->m_size : 0;
		if ( after > before )
			seh_paint( buffer, before, after, material, rgba );
		if ( dispatch && dispatch_after > dispatch_before )
			seh_paint_dispatch( dispatch, dispatch_before, material, rgba );
		g_main_added     = after - before;
		g_dispatch_added = dispatch_after - dispatch_before;
		g_matched++;
		return result;
	}

	/* the own first person weapons: C_CS2HudModelWeapon exists only for the local view. returns how many, -1 none */
	int find_weapons( )
	{
		int found = 0;
		if ( EntitySystem::pEntitySystem ) {
			const int highest = EntitySystem::GetHighestEntityIndex( );
			for ( int index = 65; index <= highest && found < k_weapons; index++ ) {
				C_BaseEntity* entity = EntitySystem::GetEntityByIndex( index );
				const char* name     = entity ? n_materials::class_name( entity ) : nullptr;
				if ( name && std::strcmp( name, "C_CS2HudModelWeapon" ) == 0 )
					g_shared.m_weapons[ found++ ] = index;
			}
		}
		for ( int i = found; i < k_weapons; i++ )
			g_shared.m_weapons[ i ] = -1;
		return found ? found : -1;
	}
}

void n_materials::sheen_setup( )
{
	HooksManager::CreateHook( "GenerateSceneObjectPrimitives", "scenesystem.dll",
	                          "48 8B C4 48 89 58 20 4C 89 40 18 48 89 50 10 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 44 0F 29 40",
	                          false, &o_generate, reinterpret_cast< void* >( hk_generate ) );
	HooksManager::CreateHook( "SortScenePrimitives", "scenesystem.dll", "45 85 C9 0F 84 ? ? ? ? 55 56 57 48 83 EC 30", false, &o_sort,
	                          reinterpret_cast< void* >( hk_sort ) );
}

void n_materials::sheen_frame( const bool restore )
{
	C_CSPlayerPawn* pawn = restore ? nullptr : local_pawn( );

	int hidden = -1;
	if ( pawn && pawn->IsEntityAlive( ) && GET_VARIABLE( g_variables.m_remove_first_person_legs, bool ) && Interfaces::pCSGOInput &&
	     !Interfaces::pCSGOInput->IsInThirdPerson( ) )
		if ( CCSPlayerController* controller = CCSPlayerController::GetLocalPlayer( ) )
			hidden = controller->GetPawnHandle( ).GetEntryIndex( );
	g_shared.m_hidden_pawn = hidden;

	if ( !pawn || !pawn->IsEntityAlive( ) || !GET_VARIABLE( g_variables.m_weapon_sheen, bool ) ) {
		g_shared.m_rgba   = 0;
		g_shared.m_weapon = -1;
		return;
	}

	const float now   = n_materials::now( );
	const float delay = std::clamp( GET_VARIABLE( g_variables.m_weapon_sheen_delay, float ), 0.f, 10.f );
	const float width = std::clamp( GET_VARIABLE( g_variables.m_weapon_sheen_width, float ), 0.1f, 1.f );
	const int key     = static_cast< int >( std::lround( delay * 20.f ) ) * 100 + static_cast< int >( std::lround( width * 20.f ) );
	if ( key != g_pending_key ) {
		g_pending_key   = key;
		g_pending_since = now;
	}
	if ( key != g_built_key && ( g_built_key < 0 || now - g_pending_since > 0.5f ) ) {
		g_built_key        = key;
		const float qdelay = static_cast< float >( key / 100 ) / 20.f, qwidth = static_cast< float >( key % 100 ) / 20.f;
		const band_t band  = band_for( qdelay, qwidth );
		char name[ 96 ], kv3[ sizeof( k_sheen_kv3 ) + 128 ];
		std::snprintf( name, sizeof( name ), "materials/botox/weapon_sheen_%d.vmat", key );
		std::snprintf( kv3, sizeof( kv3 ), k_sheen_kv3, band.m_scale, band.m_pan, k_band_vtex );
		precache( k_band_vtex, 'xetv' );
		if ( void** const created = create_material( name, kv3 ); handle_material( created ) )
			g_shared.m_material = created;
		MESSAGE_INFO( "[f_materials] sheen band delay %.2f width %.2f -> mask1 scale %.4f pan %.4f", qdelay, qwidth, band.m_scale, band.m_pan );
	}

	/* weapons get picked up / dropped: rescan twice a second */
	int weapon = g_shared.m_weapon;
	if ( ++g_scan_frame % 30 == 1 ) {
		const int was = weapon;
		weapon        = find_weapons( );
		if ( weapon != was )
			MESSAGE_INFO( "[f_materials] sheen hud weapons %d ( first %d ), matched draws so far %d", weapon, g_shared.m_weapons[ 0 ].load( ),
			              g_matched.load( ) );
	}
	g_shared.m_weapon = weapon;

	/* sweep timing lives in the material ( mask pan ); env = brightness ( 3 = stock ) */
	const float env     = std::clamp( GET_VARIABLE( g_variables.m_weapon_sheen_env, float ) / 3.f, 0.f, 4.f );
	c_color color       = GET_VARIABLE( g_variables.m_weapon_sheen_color, c_color );
	const auto channel  = [ & ]( const int i ) { return static_cast< std::uint32_t >( std::clamp( color[ i ] * env, 0.f, 255.f ) ); };
	const auto alpha    = static_cast< std::uint32_t >( std::clamp( static_cast< float >( color[ 3 ] ), 0.f, 255.f ) );
	g_shared.m_rgba     = channel( 0 ) | channel( 1 ) << 8 | channel( 2 ) << 16 | alpha << 24;

	static bool s_reported_split = false;
	if ( !s_reported_split && g_matched > 0 ) {
		s_reported_split = true;
		MESSAGE_INFO( "[f_materials] sheen first match: main +%d dispatch +%d primitives", g_main_added.load( ), g_dispatch_added.load( ) );
	}
	static bool s_reported_sort = false;
	if ( !s_reported_sort && g_sorted > 0 ) {
		s_reported_sort = true;
		MESSAGE_INFO( "[f_materials] sheen: prims moved behind the weapon in sort" );
	}

	static int s_frames_with_weapon = 0;
	if ( weapon >= 0 && !g_reported_mismatch && ++s_frames_with_weapon > 600 && g_matched == 0 ) {
		g_reported_mismatch = true;
		MESSAGE_INFO( "[f_materials] sheen: hud weapon %d never matched a scene object owner ( +0xc0 stale? )", weapon );
		for ( const auto& slot : g_owners ) {
			const int index = slot.load( ) - 2;
			if ( index < -1 )
				break;
			C_BaseEntity* entity = index >= 0 ? EntitySystem::GetEntityByIndex( index ) : nullptr;
			const char* name     = entity ? class_name( entity ) : nullptr;
			MESSAGE_INFO( "[f_materials] sheen probe owner %d %s", index, name ? name : "?" );
		}
	}
}
