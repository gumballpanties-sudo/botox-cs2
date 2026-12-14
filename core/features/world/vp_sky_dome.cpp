#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "world_internal.h"
#include "vp_sky.h"
#include "../materials/materials.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

/* amphs sky_dome.cpp + client_props spawn_world: a client-only prop_dynamic ( nuke sky dome, no shadows, not solid ) follows the camera
   position, scaled to size ( shrunk under the far plane ). materials/chams.cpp draws it with the sky chams layer only ( kind_sky ).
   spawner = CEntitySpawner<C_BaseModelEntity> exactly like client 0x180211d00 builds it ( layout read there 12-14 ) */
namespace
{
	constexpr const char* k_model         = "models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_skydome_001.vmdl";
	constexpr float k_fallback_radius     = 1024.f;
	constexpr std::uint32_t k_invalid     = 0xffffffffu;

	struct alignas( 16 ) spawner_t {
		std::uintptr_t m_vtable{ };        // 0x00
		std::uint64_t m_reserved_08{ };    // 0x08
		std::uintptr_t m_kv{ };            // 0x10 CEntityKeyValues*
		std::uintptr_t m_kv_allocator{ };  // 0x18 entity system + 0xD50
		std::uintptr_t m_factory{ };       // 0x20
		char* m_alias{ };                  // 0x28 CUtlString
		std::int32_t m_create_mode{ };     // 0x30
		std::uint32_t m_spawn_group{ };    // 0x34
		std::uint8_t m_reserved_38[ 8 ]{ }; // 0x38
		float m_xform[ 12 ]{ };            // 0x40 matrix3x4
		std::uint8_t m_tools_mode{ };      // 0x70
		std::uint8_t m_kv_writing{ };      // 0x71
		std::uint8_t m_reserved_72[ 6 ]{ }; // 0x72
		std::uintptr_t m_callbacks{ };     // 0x78
		std::uint8_t m_reserved_80[ 0x10 ]{ };
		std::uintptr_t m_defer_queue{ };   // 0x90 0 = create now
		std::int32_t m_forced_index{ -1 }; // 0x98
		std::int32_t m_forced_serial{ -1 }; // 0x9C
		std::uint8_t m_reserved_a0{ };     // 0xA0
	};
	static_assert( offsetof( spawner_t, m_kv ) == 0x10 && offsetof( spawner_t, m_spawn_group ) == 0x34 && offsetof( spawner_t, m_xform ) == 0x40 &&
	               offsetof( spawner_t, m_tools_mode ) == 0x70 && offsetof( spawner_t, m_callbacks ) == 0x78 && offsetof( spawner_t, m_defer_queue ) == 0x90 &&
	               offsetof( spawner_t, m_forced_index ) == 0x98 && sizeof( spawner_t ) == 0xB0 );

	struct entity_key_t {
		std::uint32_t m_hash{ };
		std::uint32_t m_high{ k_invalid };
		const char* m_name{ };
	};

	using fn_init_t        = void( __fastcall* )( spawner_t* );
	using fn_spawn_t       = void( __fastcall* )( spawner_t*, std::uint32_t* );
	using fn_factory_t     = std::uintptr_t( __fastcall* )( std::uintptr_t, const char*, char** );
	using fn_member_t      = std::uintptr_t( __fastcall* )( std::uintptr_t, const entity_key_t* );
	using fn_set_string_t  = void( __fastcall* )( std::uintptr_t, std::uintptr_t, const char* );
	using fn_remove_t      = void( __fastcall* )( void* );
	using fn_set_origin_t  = void( __fastcall* )( void*, const Vector3D* );
	using fn_set_scale_t   = void( __fastcall* )( void*, float );
	using fn_free_t        = void( __cdecl* )( void* );

	struct api_t {
		std::uintptr_t* m_es_global = nullptr;
		std::uintptr_t m_vtable     = 0;
		std::int32_t m_kv_offset    = 0;
		std::int32_t m_group_offset = 0;
		fn_spawn_t m_spawn          = nullptr;
		fn_factory_t m_factory      = nullptr;
		fn_member_t m_member        = nullptr;
		fn_set_string_t m_set_string = nullptr;
		fn_remove_t m_remove        = nullptr;
		fn_set_origin_t m_set_origin = nullptr;
		fn_set_scale_t m_set_scale  = nullptr;
		fn_free_t m_free            = nullptr;
		bool m_ok                   = false;
	};

	/* every pattern 1 hit on the installed client.dll ( 12-14 scan ) */
	const api_t& api( )
	{
		static const api_t s_api = [ ] {
			api_t a{ };
			/* breakables spawner site: mov rcx, [es]; .. lea rax, [vtable]; mov [rbp-18h], r15; lea rbx, [rcx+0D50h]; .. call spawn group getter */
			std::uint8_t* const site = Utils::Memory::SignatureScan(
				"client.dll", "48 8B 0D ? ? ? ? 4C 89 70 C8 4D 8B F0 4C 89 78 C0 45 33 FF 48 8D 05 ? ? ? ? 4C 89 7D E8 48 8D 99 ? ? ? ? 44 88 7D 31 4C 89 7D 38 "
				              "48 89 45 C0 4C 89 45 50 48 C7 45 58 FF FF FF FF 44 88 7D 60 E8" );
			if ( site ) {
				a.m_es_global = reinterpret_cast< std::uintptr_t* >( Utils::Memory::RelativeAddress( site, 3, 7 ) );
				a.m_vtable    = reinterpret_cast< std::uintptr_t >( Utils::Memory::RelativeAddress( site + 0x15, 3, 7 ) );
				std::memcpy( &a.m_kv_offset, site + 0x23, sizeof( a.m_kv_offset ) );
				/* getter = mov eax, [rcx + disp32]; ret */
				const std::uint8_t* const getter = Utils::Memory::RelativeAddress( site + 0x43, 1, 5 );
				if ( getter[ 0 ] == 0x8B && getter[ 1 ] == 0x81 && getter[ 6 ] == 0xC3 )
					std::memcpy( &a.m_group_offset, getter + 2, sizeof( a.m_group_offset ) );
			}
			if ( std::uint8_t* const call = Utils::Memory::SignatureScan( "client.dll", "E8 ? ? ? ? 48 8B 5F 10 44 38 7B 24" ) )
				a.m_spawn = reinterpret_cast< fn_spawn_t >( Utils::Memory::RelativeAddress( call, 1, 5 ) );
			a.m_factory    = reinterpret_cast< fn_factory_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 08 48 89 74 24 18 48 89 54 24 10" ) );
			a.m_member     = reinterpret_cast< fn_member_t >( Utils::Memory::SignatureScan( "client.dll", "48 83 EC 38 8B 02 45 33 C0" ) );
			a.m_set_string = reinterpret_cast< fn_set_string_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 10 48 89 6C 24 18 56 48 83 EC 20 48 83 39 00" ) );
			a.m_remove     = reinterpret_cast< fn_remove_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 10 57 48 83 EC 20 48 8B F9 E8 ? ? ? ? 48 8B D8" ) );
			a.m_set_origin = reinterpret_cast< fn_set_origin_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 08 57 48 83 EC 60 48 8B 01 48 8B FA 48" ) );
			a.m_set_scale  = reinterpret_cast< fn_set_scale_t >(
				Utils::Memory::SignatureScan( "client.dll", "48 8B 89 30 03 00 00 E9 ? ? ? ? CC CC CC CC 48 89 5C 24 10 48 89 6C" ) );
			if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) )
				a.m_free = reinterpret_cast< fn_free_t >( GetProcAddress( tier0, "MemAlloc_FreeFunc" ) );
			a.m_ok = a.m_es_global && a.m_vtable && a.m_kv_offset == 0xD50 && a.m_group_offset > 0 && a.m_spawn && a.m_factory && a.m_member && a.m_set_string &&
			         a.m_remove && a.m_set_origin && a.m_set_scale && a.m_free;
			MESSAGE_INFO( "[vp_sky] sky chams api %s: es %p vt %p kv +0x%X group +0x%X spawn %p factory %p member %p string %p remove %p origin %p scale %p",
			              a.m_ok ? "ok" : "MISSING", static_cast< void* >( a.m_es_global ), reinterpret_cast< void* >( a.m_vtable ), a.m_kv_offset, a.m_group_offset,
			              reinterpret_cast< void* >( a.m_spawn ), reinterpret_cast< void* >( a.m_factory ), reinterpret_cast< void* >( a.m_member ),
			              reinterpret_cast< void* >( a.m_set_string ), reinterpret_cast< void* >( a.m_remove ), reinterpret_cast< void* >( a.m_set_origin ),
			              reinterpret_cast< void* >( a.m_set_scale ) );
			return a;
		}( );
		return s_api;
	}

	/* CUtlStringToken: lowercase MurmurHash2, seed 0x31415926 */
	std::uint32_t string_token( const std::string_view text )
	{
		constexpr std::uint32_t m = 0x5bd1e995;
		auto len                  = static_cast< std::uint32_t >( text.size( ) );
		std::uint32_t h           = 0x31415926u ^ len;
		const auto lower          = [ & ]( const std::size_t i ) -> std::uint32_t {
			const auto c = static_cast< unsigned char >( text[ i ] );
			return ( c >= 'A' && c <= 'Z' ) ? c + 32u : c;
		};
		std::size_t i = 0;
		while ( len >= 4 ) {
			std::uint32_t k = lower( i ) | ( lower( i + 1 ) << 8 ) | ( lower( i + 2 ) << 16 ) | ( lower( i + 3 ) << 24 );
			k *= m;
			k ^= k >> 24;
			k *= m;
			h *= m;
			h ^= k;
			i += 4;
			len -= 4;
		}
		switch ( len ) {
		case 3: h ^= lower( i + 2 ) << 16; [[fallthrough]];
		case 2: h ^= lower( i + 1 ) << 8; [[fallthrough]];
		case 1:
			h ^= lower( i );
			h *= m;
		}
		h ^= h >> 13;
		h *= m;
		h ^= h >> 15;
		return h;
	}

	struct dome_t {
		std::uint32_t m_handle = k_invalid;
		C_BaseEntity* m_entity = nullptr;
		int m_index            = -1;
		float m_native_radius = 0.f, m_native_center_z = 0.f, m_native_min_z = 0.f, m_native_max_z = 0.f, m_applied_scale = 0.f;
		float m_logged_far = 0.f;
		bool m_logged_clamped = false;
		float m_next_attempt  = 0.f;
		unsigned m_failures   = 0;
		/* a spawned dome went wrong ( lookup, class, fault ): no more spawns until the next map */
		bool m_dead_for_map   = false;
	} g_dome{ };

	std::atomic< int > g_owner{ -1 };

	/* no C++ objects in here: seh only */
	bool seh_spawn( const api_t& a, const char* model, std::uint32_t& handle, char*& alias )
	{
		__try {
			const std::uintptr_t es = *a.m_es_global;
			if ( !es )
				return false;
			spawner_t spawner{ };
			spawner.m_vtable       = a.m_vtable;
			spawner.m_kv_allocator = es + static_cast< std::uintptr_t >( a.m_kv_offset );
			spawner.m_spawn_group  = *reinterpret_cast< const std::uint32_t* >( es + static_cast< std::uintptr_t >( a.m_group_offset ) );
			spawner.m_xform[ 0 ] = spawner.m_xform[ 5 ] = spawner.m_xform[ 10 ] = 1.f;
			reinterpret_cast< fn_init_t >( *reinterpret_cast< std::uintptr_t* >( a.m_vtable ) )( &spawner );
			if ( !spawner.m_kv )
				return false;
			spawner.m_factory = a.m_factory( es, "prop_dynamic", &spawner.m_alias );
			alias             = spawner.m_alias;
			if ( !spawner.m_factory )
				return false;

			spawner.m_kv_writing = 1;
			const struct {
				const char* m_key;
				const char* m_value;
			} kvs[] = { { "classname", "prop_dynamic" }, { "model", model }, { "disableshadows", "1" }, { "disablereceiveshadows", "1" }, { "solid", "0" } };
			for ( const auto& kv : kvs ) {
				const entity_key_t key{ string_token( kv.m_key ), k_invalid, kv.m_key };
				if ( const std::uintptr_t member = a.m_member( spawner.m_kv, &key ) )
					a.m_set_string( spawner.m_kv, member, kv.m_value );
			}
			spawner.m_kv_writing = 0;
			a.m_spawn( &spawner, &handle );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_call_remove( const api_t& a, C_BaseEntity* entity )
	{
		__try {
			a.m_remove( entity );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_place( const api_t& a, C_BaseEntity* entity, const float scale, const bool set_scale, const Vector3D& position )
	{
		__try {
			if ( set_scale )
				a.m_set_scale( entity, scale );
			a.m_set_origin( entity, &position );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	struct bounds_offsets_t {
		std::uint32_t m_collision, m_mins, m_maxs;
	};

	const bounds_offsets_t& bounds_offsets( )
	{
		static const bounds_offsets_t s_offsets{ SchemaManager::GetOffset( "C_BaseModelEntity", "m_Collision" ),
			                                     SchemaManager::GetOffset( "CCollisionProperty", "m_vecMins" ),
			                                     SchemaManager::GetOffset( "CCollisionProperty", "m_vecMaxs" ) };
		return s_offsets;
	}

	bool seh_bounds( C_BaseEntity* entity, const bounds_offsets_t& offsets, Vector3D& mins, Vector3D& maxs )
	{
		const std::uint32_t collision = offsets.m_collision, o_mins = offsets.m_mins, o_maxs = offsets.m_maxs;
		if ( !collision || !o_mins || !o_maxs )
			return false;
		__try {
			const auto base = reinterpret_cast< std::uintptr_t >( entity ) + collision;
			mins            = *reinterpret_cast< const Vector3D* >( base + o_mins );
			maxs            = *reinterpret_cast< const Vector3D* >( base + o_maxs );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool finite3( const Vector3D& v ) { return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z ); }

	bool is_prop( C_BaseEntity* entity )
	{
		const CSchemaClassBinding* binding = entity ? entity->GetSchemaClassBinding( ) : nullptr;
		return binding && binding->szName && !std::strcmp( binding->szName, "C_DynamicProp" );
	}

	/* identity slot in the spawner's own entity system ( client 0x1809f6210 GetEntityByIndex: chunks at +0x10 + ( i >> 9 ) * 8, 0x70 a slot,
	   entity +0, handle +0x10 ). raw = the slot's whole handle ( serial included ) */
	bool seh_slot( const std::uintptr_t* es_global, const int index, C_BaseEntity*& entity, std::uint32_t& raw )
	{
		entity = nullptr;
		raw    = k_invalid;
		if ( !es_global || index < 0 || index > 0x7ffe )
			return false;
		__try {
			const std::uintptr_t es = *es_global;
			if ( !es )
				return false;
			const std::uintptr_t chunk = *reinterpret_cast< const std::uintptr_t* >( es + 0x10 + static_cast< std::uintptr_t >( index >> 9 ) * 8 );
			if ( !chunk )
				return false;
			const std::uintptr_t slot = chunk + static_cast< std::uintptr_t >( index & 0x1ff ) * 0x70;
			raw                       = *reinterpret_cast< const std::uint32_t* >( slot + 0x10 );
			entity                    = *reinterpret_cast< C_BaseEntity* const* >( slot );
			return ( raw & 0x7fff ) == static_cast< std::uint32_t >( index ) && entity;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			entity = nullptr;
			return false;
		}
	}

	/* the dome while its slot still holds it: same pointer and same whole handle ( a reused slot gets a new serial ) */
	C_BaseEntity* live_dome( )
	{
		if ( !g_dome.m_entity || g_dome.m_index < 0 )
			return nullptr;
		C_BaseEntity* entity = nullptr;
		std::uint32_t raw    = k_invalid;
		if ( !seh_slot( api( ).m_es_global, g_dome.m_index, entity, raw ) )
			return nullptr;
		return entity == g_dome.m_entity && raw == g_dome.m_handle ? entity : nullptr;
	}

	void forget( )
	{
		g_owner.store( -1, std::memory_order_release );
		g_dome.m_handle        = k_invalid;
		g_dome.m_entity        = nullptr;
		g_dome.m_index         = -1;
		g_dome.m_native_radius = 0.f;
		g_dome.m_applied_scale = 0.f;
	}

	void remove( )
	{
		if ( C_BaseEntity* const entity = live_dome( ) )
			seh_call_remove( api( ), entity );
		forget( );
	}

	/* amphs camera_from_matrix: eye from the view projection ( rows 0, 1, 3 ), far plane ( Gribb-Hartmann ), 0 = no finite far */
	struct matrix_camera_t {
		Vector3D m_eye{ };
		float m_far = 0.f;
		bool m_valid = false;
	};

	matrix_camera_t camera_from_matrix( )
	{
		matrix_camera_t out{ };
		const auto* const live = Math::ViewMatrix( );
		if ( !live )
			return out;
		float m[ 4 ][ 4 ];
		std::memcpy( m, *live, sizeof( m ) );

		const double a[ 3 ][ 3 ]{ { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] }, { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] }, { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] } };
		const double rhs[ 3 ]{ -m[ 0 ][ 3 ], -m[ 1 ][ 3 ], -m[ 3 ][ 3 ] };
		const auto det3 = []( const double x[ 3 ][ 3 ] ) {
			return x[ 0 ][ 0 ] * ( x[ 1 ][ 1 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 1 ] ) - x[ 0 ][ 1 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 0 ] ) +
			       x[ 0 ][ 2 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 1 ] - x[ 1 ][ 1 ] * x[ 2 ][ 0 ] );
		};
		const double det = det3( a );
		if ( !( std::fabs( det ) > 1e-12 ) )
			return out;
		double eye[ 3 ]{ };
		for ( int col = 0; col < 3; ++col ) {
			double t[ 3 ][ 3 ]{ };
			for ( int r = 0; r < 3; ++r )
				for ( int c = 0; c < 3; ++c )
					t[ r ][ c ] = c == col ? rhs[ r ] : a[ r ][ c ];
			eye[ col ] = det3( t ) / det;
		}
		out.m_eye = Vector3D( static_cast< float >( eye[ 0 ] ), static_cast< float >( eye[ 1 ] ), static_cast< float >( eye[ 2 ] ) );
		if ( !finite3( out.m_eye ) )
			return out;
		out.m_valid = true;

		const double fwd_len = std::sqrt( a[ 2 ][ 0 ] * a[ 2 ][ 0 ] + a[ 2 ][ 1 ] * a[ 2 ][ 1 ] + a[ 2 ][ 2 ] * a[ 2 ][ 2 ] );
		if ( !( fwd_len > 1e-12 ) )
			return out;
		const double fwd[ 3 ]{ a[ 2 ][ 0 ] / fwd_len, a[ 2 ][ 1 ] / fwd_len, a[ 2 ][ 2 ] / fwd_len };
		const auto ndc_z = [ & ]( const double dist ) {
			const double p[ 3 ]{ eye[ 0 ] + fwd[ 0 ] * dist, eye[ 1 ] + fwd[ 1 ] * dist, eye[ 2 ] + fwd[ 2 ] * dist };
			const double z = m[ 2 ][ 0 ] * p[ 0 ] + m[ 2 ][ 1 ] * p[ 1 ] + m[ 2 ][ 2 ] * p[ 2 ] + m[ 2 ][ 3 ];
			const double w = m[ 3 ][ 0 ] * p[ 0 ] + m[ 3 ][ 1 ] * p[ 1 ] + m[ 3 ][ 2 ] * p[ 2 ] + m[ 3 ][ 3 ];
			return z / w;
		};
		const bool reversed = ndc_z( 1000.0 ) < ndc_z( 100.0 );
		double plane[ 4 ]{ };
		for ( int c = 0; c < 4; ++c )
			plane[ c ] = reversed ? m[ 2 ][ c ] : m[ 3 ][ c ] - m[ 2 ][ c ];
		const double n_len = std::sqrt( plane[ 0 ] * plane[ 0 ] + plane[ 1 ] * plane[ 1 ] + plane[ 2 ] * plane[ 2 ] );
		if ( !( n_len > 1e-9 * fwd_len ) )
			return out;
		const double distance = std::fabs( plane[ 0 ] * eye[ 0 ] + plane[ 1 ] * eye[ 1 ] + plane[ 2 ] * eye[ 2 ] + plane[ 3 ] ) / n_len;
		if ( std::isfinite( distance ) && distance > 500.0 && distance < 1.0e6 )
			out.m_far = static_cast< float >( distance );
		return out;
	}

	bool spawn( )
	{
		const api_t& a = api( );
		if ( !a.m_ok )
			return false;
		if ( !n_materials::precache( k_model, 'ldmv' ) )
			return false;

		std::uint32_t handle = k_invalid;
		char* alias          = nullptr;
		const bool called    = seh_spawn( a, k_model, handle, alias );
		/* the factory lookup hands out a tier0 CUtlString. ponytail: the spawner's key values are left to the game ( one small block per dome spawn ) */
		if ( alias )
			a.m_free( alias );
		if ( called && handle == k_invalid )
			return false;
		/* past here an entity may exist: any failure removes what the slot holds and ends spawning for this map */
		const int index      = handle == k_invalid ? -1 : static_cast< int >( handle & 0x7fff );
		C_BaseEntity* entity = nullptr;
		std::uint32_t raw    = k_invalid;
		const bool found     = index >= 0 && seh_slot( a.m_es_global, index, entity, raw );
		if ( !called || !found || !is_prop( entity ) ) {
			if ( found )
				seh_call_remove( a, entity );
			g_dome.m_dead_for_map = true;
			MESSAGE_ERROR( "[vp_sky] sky chams dome lost after spawn ( call %d handle 0x%X slot %d entity %p class %s ): %s, no more domes this map",
			               called, handle, found, static_cast< void* >( entity ), found && is_prop( entity ) ? "prop" : "other",
			               found ? "removed" : "nothing to remove" );
			return false;
		}
		g_dome.m_handle        = raw;
		g_dome.m_entity        = entity;
		g_dome.m_index         = index;
		g_dome.m_native_radius = 0.f;
		g_dome.m_applied_scale = 0.f;
		MESSAGE_INFO( "[vp_sky] sky chams dome spawned: handle 0x%X index %d entity %p", handle, index, static_cast< void* >( entity ) );
		return true;
	}
}

int n_vp_sky::dome_owner( ) { return g_owner.load( std::memory_order_acquire ); }

/* game thread ( on_paint ): create / move / scale / remove */
void n_vp_sky::dome_frame( const bool restore )
{
	if ( restore || g_ctx.m_unloading || !GET_VARIABLE( g_variables.m_vp_sky_chams, bool ) || !n_world::local_pawn( ) ) {
		if ( g_dome.m_entity )
			remove( );
		return;
	}

	C_BaseEntity* entity = live_dome( );
	if ( !entity ) {
		forget( );
		const float now = n_world::now( );
		if ( g_dome.m_dead_for_map || now < g_dome.m_next_attempt )
			return;
		if ( !spawn( ) ) {
			forget( );
			if ( g_dome.m_dead_for_map )
				return;
			++g_dome.m_failures;
			g_dome.m_next_attempt = now + static_cast< float >( std::min( 30u, 1u << std::min( g_dome.m_failures, 5u ) ) );
			if ( g_dome.m_failures <= 3 )
				MESSAGE_ERROR( "[vp_sky] sky chams dome spawn failed ( attempt %u )", g_dome.m_failures );
			return;
		}
		g_dome.m_failures = 0;
		entity            = g_dome.m_entity;
	}

	/* bounds at scale 1, read before the first scale: radius + hemisphere ( base at 0 ) or sphere ( centre in the middle ) */
	if ( g_dome.m_native_radius <= 0.f ) {
		Vector3D mins{ }, maxs{ };
		float radius = 0.f;
		if ( seh_bounds( entity, bounds_offsets( ), mins, maxs ) && finite3( mins ) && finite3( maxs ) ) {
			radius                   = std::max( { std::fabs( mins.x ), std::fabs( mins.y ), std::fabs( maxs.x ), std::fabs( maxs.y ) } );
			g_dome.m_native_min_z    = mins.z;
			g_dome.m_native_max_z    = maxs.z;
			g_dome.m_native_center_z = 0.5f * ( mins.z + maxs.z );
			MESSAGE_INFO( "[vp_sky] sky chams dome bounds mins ( %.0f %.0f %.0f ) maxs ( %.0f %.0f %.0f )", mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z );
		}
		if ( !( radius > 1.f ) || radius > 1.0e6f ) {
			MESSAGE_ERROR( "[vp_sky] sky chams dome bounds unreadable, assuming radius %.0f", k_fallback_radius );
			radius                   = k_fallback_radius;
			g_dome.m_native_min_z    = 0.f;
			g_dome.m_native_max_z    = k_fallback_radius;
			g_dome.m_native_center_z = 0.f;
		}
		g_dome.m_native_radius = radius;
	}

	const bool hemisphere     = g_dome.m_native_min_z > -0.25f * g_dome.m_native_radius;
	const float height_offset = std::isfinite( GET_VARIABLE( g_variables.m_vp_sky_chams_height, float ) )
	                                ? std::clamp( GET_VARIABLE( g_variables.m_vp_sky_chams_height, float ), -10000.f, 10000.f )
	                                : 0.f;
	const float native_height = std::max( g_dome.m_native_max_z - g_dome.m_native_min_z, 1.f );

	/* farthest dome point from the eye for a radius: the top or the base rim */
	const auto farthest = [ & ]( const float radius_units ) {
		const float scale_for = radius_units / g_dome.m_native_radius;
		if ( !hemisphere )
			return std::max( radius_units, 0.5f * native_height * scale_for ) + std::fabs( height_offset );
		const float eye_above_base = 0.15f * radius_units - height_offset;
		return std::max( std::sqrt( radius_units * radius_units + eye_above_base * eye_above_base ), native_height * scale_for - eye_above_base );
	};

	const float configured = GET_VARIABLE( g_variables.m_vp_sky_chams_size, float );
	float size             = std::isfinite( configured ) ? std::clamp( configured, 1000.f, 30000.f ) : 8000.f;
	const float wanted     = size;
	const matrix_camera_t camera = camera_from_matrix( );
	if ( !camera.m_valid )
		return;
	if ( const float far_dist = camera.m_far; far_dist > 0.f ) {
		for ( int pass = 0; pass < 4; ++pass ) {
			const float need = farthest( size );
			if ( need <= far_dist * 0.92f )
				break;
			size = std::max( 1000.f, size * ( far_dist * 0.92f ) / need );
		}
		if ( std::fabs( far_dist - g_dome.m_logged_far ) > 0.05f * far_dist || ( size < wanted ) != g_dome.m_logged_clamped ) {
			g_dome.m_logged_far     = far_dist;
			g_dome.m_logged_clamped = size < wanted;
			MESSAGE_INFO( "[vp_sky] sky chams far plane %.0f u -> size %.0f ( wanted %.0f )", far_dist, size, wanted );
		}
	} else if ( g_dome.m_logged_far >= 0.f ) {
		g_dome.m_logged_far = -1.f;
		MESSAGE_INFO( "[vp_sky] sky chams: no finite far plane in view matrix -> size %.0f", size );
	}

	const float scale     = size / g_dome.m_native_radius;
	const bool set_scale  = std::fabs( scale - g_dome.m_applied_scale ) > 1e-4f * scale;
	/* follows the camera position, never its angles; hemisphere base 15 % of the radius under the eye covers the horizon */
	Vector3D position = camera.m_eye;
	position.z -= hemisphere ? g_dome.m_native_min_z * scale + 0.15f * size : g_dome.m_native_center_z * scale;
	position.z += height_offset;
	if ( !seh_place( api( ), entity, scale, set_scale, position ) ) {
		remove( );
		g_dome.m_dead_for_map = true;
		MESSAGE_ERROR( "[vp_sky] sky chams dome place faulted: removed, no more domes this map" );
		return;
	}
	if ( set_scale )
		g_dome.m_applied_scale = scale;
	g_owner.store( g_dome.m_index, std::memory_order_release );
}

/* the prop sits in the map spawn group: it dies with the map, only forget it */
void n_vp_sky::dome_level_shutdown( )
{
	forget( );
	g_dome.m_failures     = 0;
	g_dome.m_dead_for_map = false;
	g_dome.m_next_attempt = 0.f;
}
