#include "materials.h"
#include "sheen_draw.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace n_ambient_occlusion { float proxy_scale( ); } // screen/ambient_occlusion.cpp

/* weapon sheen ( tf2 killstreak sheen, botox weapon_sheen.cpp ) on the own first person weapon only: the weapon's primitives are
   generated a second time with an additive material. sheen_draw.cpp swaps that material's shaders for model space ones ( band along
   the gun's longest axis, tf2 look ); without the draw hook the old mat pans a mask band across the gun's uv */
namespace
{
	using n_materials::output_buffer_t;
	using n_materials::prim_vector_t;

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

	/* model space path: marker textures only, sheen_draw.cpp's shaders replace csgo_effects' on these draws ( never seen = invisible:
	   both textures are zero ) */
	constexpr char k_marker_kv3[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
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
	g_tColor = resource:"%s"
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
	/* carried world weapons ( knife, guns, 4 nades, c4, zeus ... ) */
	constexpr int k_carried = 16;

	struct shared_t {
		std::atomic< int > m_weapon{ -1 };
		std::atomic< int > m_weapons[ k_weapons ]{ -1, -1, -1, -1, -1, -1, -1, -1 };
		std::atomic< std::uint32_t > m_rgba{ 0 };
		std::atomic< void** > m_material{ nullptr };
		std::atomic< int > m_hidden_pawn{ -1 };
		std::atomic< int > m_hidden_weapons[ k_carried ]{ }; // index + 1, 0 = empty
		std::atomic< void* > m_hidden_ao{ nullptr };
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
	void** g_band_material   = nullptr;
	void** g_marker_material = nullptr;
	bool g_marker_tried      = false;

	n_materials::fn_generate_t o_generate    = nullptr;
	n_materials::fn_generate_t o_ao_generate = nullptr;
	std::uint32_t g_ao_offset                = 0; // C_BaseModelEntity -> its CAmbientOcclusionProxySceneObject*
	std::uint32_t g_my_weapons               = 0; // CPlayer_WeaponServices m_hMyWeapons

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
		const bool sane = entries && count <= ( 1u << 20 ) && !g_ctx.m_unloading;
		const int ours  = sane ? n_materials::chams_order( static_cast< n_materials::draw_primitive_t* >( entries ), static_cast< int >( count ) ) : 0;
		o_sort( a1, view, entries, count - static_cast< unsigned int >( ours ) );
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
		/* first person legs = own pawn model + carried weapon world models: never generated, so no primitive in either array ( takes
		   their shadows too ) */
		const int owner  = object && !g_ctx.m_unloading ? seh_owner_index( object ) : -1;
		const int hidden = g_shared.m_hidden_pawn;
		if ( owner >= 0 && hidden >= 0 ) {
			bool skip = owner == hidden;
			for ( const auto& weapon : g_shared.m_hidden_weapons )
				skip = skip || weapon.load( std::memory_order_relaxed ) == owner + 1;
			if ( skip )
				return nullptr;
		}

		void* result = nullptr;
		if ( owner < 0 || !buffer || !n_materials::chams_generate( o_generate, desc, object, view, buffer, owner, result ) )
			result = o_generate( desc, object, view, buffer );

		if ( g_shared.m_weapon >= 0 && object )
			note_owner( owner );

		const std::uint32_t rgba = g_shared.m_rgba;
		if ( g_ctx.m_unloading || g_shared.m_weapon < 0 || !( rgba >> 24 ) || !object || !buffer )
			return result;
		bool ours = false;
		for ( const auto& weapon : g_shared.m_weapons )
			ours = ours || ( owner >= 0 && weapon.load( std::memory_order_relaxed ) == owner );
		if ( !ours )
			return result;

		void* const material = n_materials::handle_material( g_shared.m_material );
		const int before     = n_materials::buffer_count( buffer );
		if ( !material || before < 0 )
			return result;
		prim_vector_t* const dispatch = n_materials::dispatch_prims( buffer );
		const int dispatch_before     = dispatch ? dispatch->m_size : 0;

		o_generate( desc, object, view, buffer );
		const int after          = n_materials::buffer_count( buffer );
		const int dispatch_after = dispatch ? dispatch->m_size : 0;
		if ( after > before )
			seh_paint( buffer, before, after, material, rgba );
		if ( dispatch && dispatch_after > dispatch_before )
			seh_paint_dispatch( dispatch, dispatch_before, material, rgba );
		g_main_added     = after - before;
		g_dispatch_added = dispatch_after - dispatch_before;
		g_matched++;
		n_sheen_draw::generated( owner );
		return result;
	}

	/* CAmbientOcclusionProxySceneObjectDesc vtable[4] ( scenesystem 0x1800511f0 ): one prim per ao object, prim alpha = ao strength read
	   by DrawArray vt[1]. no prim = no ao blob. object only compared, never followed */
	/* prim alpha = proxy strength ( RE 12-14 ) */
	void seh_scale_alpha( output_buffer_t* buffer, const int from, const int to, prim_vector_t* dispatch, const int dispatch_from, const float scale )
	{
		const auto scaled = [ scale ]( std::uint8_t& alpha ) {
			const std::uint8_t before = alpha;
			alpha                     = static_cast< std::uint8_t >( std::clamp( before * scale + 0.5f, 0.f, 255.f ) );
			static std::atomic< bool > s_logged{ false };
			if ( !s_logged.exchange( true ) )
				MESSAGE_INFO( "[f_world] ao: proxy prim alpha %u -> %u", before, alpha );
		};
		__try {
			for ( int i = from; i < to; i++ )
				scaled( buffer->at( i )->m_rgba[ 3 ] );
			for ( int i = dispatch_from; dispatch && i < dispatch->m_size; i++ )
				scaled( dispatch->m_memory[ i ].m_rgba[ 3 ] );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void* __fastcall hk_ao_generate( void* desc, void* object, void* view, output_buffer_t* buffer )
	{
		if ( object && !g_ctx.m_unloading && object == g_shared.m_hidden_ao.load( std::memory_order_relaxed ) )
			return nullptr;
		const float scale = n_ambient_occlusion::proxy_scale( );
		const int before  = scale != 1.f && buffer && !g_ctx.m_unloading ? n_materials::buffer_count( buffer ) : -1;
		if ( before < 0 )
			return o_ao_generate( desc, object, view, buffer );

		prim_vector_t* const dispatch = n_materials::dispatch_prims( buffer );
		const int dispatch_before     = dispatch ? dispatch->m_size : 0;
		void* const result            = o_ao_generate( desc, object, view, buffer );
		const int after               = n_materials::buffer_count( buffer );
		seh_scale_alpha( buffer, before, after, dispatch, dispatch_before, scale );
		return result;
	}

	void* seh_ao_object( void* entity )
	{
		__try {
			return *reinterpret_cast< void** >( static_cast< std::uint8_t* >( entity ) + g_ao_offset );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	/* m_hMyWeapons ( CNetworkUtlVectorBase: int count +0, handle array +8 ) -> entity index + 1 */
	void seh_hidden_weapons( C_CSPlayerPawn* pawn, const bool hide )
	{
		int found = 0;
		if ( hide ) {
			__try {
				auto* const services = reinterpret_cast< std::uint8_t* >( pawn->GetWeaponServices( ) );
				if ( services && g_my_weapons ) {
					const int count              = *reinterpret_cast< const int* >( services + g_my_weapons );
					const std::uint32_t* handles = *reinterpret_cast< const std::uint32_t* const* >( services + g_my_weapons + 8 );
					for ( int i = 0; handles && i < count && i < 64 && found < k_carried; i++ )
						if ( handles[ i ] != 0xffffffffu )
							g_shared.m_hidden_weapons[ found++ ].store( static_cast< int >( handles[ i ] & 0x7fff ) + 1, std::memory_order_relaxed );
				}
			} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			}
		}
		for ( int i = found; i < k_carried; i++ )
			g_shared.m_hidden_weapons[ i ].store( 0, std::memory_order_relaxed );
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

int n_materials::buffer_count( output_buffer_t* buffer )
{
	__try {
		return buffer->count( );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return -1;
	}
}

/* 0x18007d7c0 puts a primitive here instead of the main array when the desc vtable[26] gate passes ( two render convars on,
   mesh +0x230 null ) */
n_materials::prim_vector_t* n_materials::dispatch_prims( output_buffer_t* buffer )
{
	__try {
		auto* vector = *reinterpret_cast< prim_vector_t** >( reinterpret_cast< std::uint8_t* >( buffer ) + 0x8e8 );
		return vector && vector->m_size >= 0 && vector->m_size <= vector->m_capacity && ( !vector->m_size || vector->m_memory ) ? vector : nullptr;
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return nullptr;
	}
}

void n_materials::sheen_setup( )
{
	HooksManager::CreateHook( "GenerateSceneObjectPrimitives", "scenesystem.dll",
	                          "48 8B C4 48 89 58 20 4C 89 40 18 48 89 50 10 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 44 0F 29 40",
	                          false, &o_generate, reinterpret_cast< void* >( hk_generate ) );
	HooksManager::CreateHook( "SortScenePrimitives", "scenesystem.dll", "45 85 C9 0F 84 ? ? ? ? 55 56 57 48 83 EC 30", false, &o_sort,
	                          reinterpret_cast< void* >( hk_sort ) );
	HooksManager::CreateHook( "GenerateAoProxyPrimitives", "scenesystem.dll",
	                          "48 89 5C 24 08 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 20 48 8B F2 49 8B C9 33 D2 49 8B F8 E8 ? ? ? ? F3 0F 10 4F", false,
	                          &o_ao_generate, reinterpret_cast< void* >( hk_ao_generate ) );

	/* client 0x180957ea9: mov rdx, [rdi + ao object]; call [r11 + 0x4f8] ( scenesystem UpdateAOProxySceneObject ) */
	if ( const std::uint8_t* hit = Utils::Memory::SignatureScan( "client.dll", "48 8B 97 ? ? ? ? 41 FF 93 F8 04 00 00" ) ) {
		const std::uint32_t offset = *reinterpret_cast< const std::uint32_t* >( hit + 3 );
		g_ao_offset                = offset > 0x400 && offset < 0x4000 ? offset : 0;
	}
	g_my_weapons = SchemaManager::GetOffset( "CPlayer_WeaponServices", "m_hMyWeapons" );
	MESSAGE_INFO( "[f_materials] legs removal: ao hook %p, ao object at entity +0x%x, m_hMyWeapons +0x%x", reinterpret_cast< void* >( o_ao_generate ), g_ao_offset,
	              g_my_weapons );
}

void n_materials::sheen_frame( const bool restore )
{
	C_CSPlayerPawn* pawn = restore ? nullptr : local_pawn( );

	int hidden = -1;
	if ( pawn && pawn->IsEntityAlive( ) && GET_VARIABLE( g_variables.m_remove_first_person_legs, bool ) && Interfaces::pCSGOInput &&
	     !Interfaces::pCSGOInput->IsInThirdPerson( ) )
		if ( CCSPlayerController* controller = CCSPlayerController::GetLocalPlayer( ) )
			hidden = controller->GetPawnHandle( ).GetEntryIndex( );
	seh_hidden_weapons( pawn, hidden >= 0 );
	g_shared.m_hidden_ao   = hidden >= 0 && g_ao_offset ? seh_ao_object( pawn ) : nullptr;
	g_shared.m_hidden_pawn = hidden;

	if ( !pawn || !pawn->IsEntityAlive( ) || !GET_VARIABLE( g_variables.m_weapon_sheen, bool ) ) {
		g_shared.m_rgba   = 0;
		g_shared.m_weapon = -1;
		n_sheen_draw::publish( false, 0.f, { }, false, 0.f );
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
			g_band_material = created;
		MESSAGE_INFO( "[f_materials] sheen band delay %.2f width %.2f -> mask1 scale %.4f pan %.4f", qdelay, qwidth, band.m_scale, band.m_pan );
	}

	const c_color sheen_color = GET_VARIABLE( g_variables.m_weapon_sheen_color, c_color );
	const float tint[ 4 ]     = { sheen_color[ 0 ] / 255.f, sheen_color[ 1 ] / 255.f, sheen_color[ 2 ] / 255.f, sheen_color[ 3 ] / 255.f };
	n_sheen_draw::publish( true, delay, tint, GET_VARIABLE( g_variables.m_weapon_sheen_normal, bool ), GET_VARIABLE( g_variables.m_weapon_sheen_env, float ) );
	const bool marker = n_sheen_draw::ok( );
	if ( marker && !g_marker_tried ) {
		g_marker_tried          = true;
		const char* const color = n_sheen_draw::marker_texture( false );
		const char* const mask  = n_sheen_draw::marker_texture( true );
		char kv3[ sizeof( k_marker_kv3 ) + 128 ];
		std::snprintf( kv3, sizeof( kv3 ), k_marker_kv3, color, mask );
		precache( color, 'xetv' );
		precache( mask, 'xetv' );
		if ( void** const created = create_material( "materials/botox/weapon_sheen_model.vmat", kv3 ); handle_material( created ) )
			g_marker_material = created;
		MESSAGE_INFO( "[f_materials] sheen model space mat %s", g_marker_material ? "created" : "CREATE FAILED, old uv band" );
	}
	g_shared.m_material = marker && g_marker_material ? g_marker_material : g_band_material;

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
