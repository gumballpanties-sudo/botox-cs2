#include "world_internal.h"
#include "vp_lights.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

#undef min
#undef max

/* amphs misc/impl/dlight.cpp: own light per player in the engine's keyed dynamic light pool */
namespace
{
	using alloc_fn = std::uintptr_t( __fastcall* )( std::uintptr_t manager, std::uint32_t key, std::uint32_t flag );
	using time_fn  = float*( __fastcall* )( float* out, int split );

	struct addresses_t {
		std::uintptr_t* m_manager_slot = nullptr;
		alloc_fn m_alloc               = nullptr;
		time_fn m_time                 = nullptr;
		bool m_looked = false, m_ok = false;
	} g_addr;

	void look_up( )
	{
		if ( g_addr.m_looked )
			return;
		g_addr.m_looked = true;

		/* call site in the muzzle flash light: mov rcx, [manager]; mov edx, 1; call alloc */
		std::uint8_t* const site = Utils::Memory::SignatureScan( "client.dll", "48 8B D9 45 33 C0 48 8B 0D ? ? ? ? BA 01 00 00 00 E8 ? ? ? ? 8B 0B" );
		g_addr.m_alloc           = site ? reinterpret_cast< alloc_fn >( Utils::Memory::RelativeAddress( site + 18, 1, 5 ) ) : nullptr;
		std::uint8_t* const mgr  = Utils::Memory::SignatureScan( "client.dll", "48 8B 0D ? ? ? ? 48 85 C9 74 08 48 8B D7 E8 ? ? ? ? E8 ? ? ? ? 48 8B 05" );
		g_addr.m_manager_slot    = mgr ? reinterpret_cast< std::uintptr_t* >( Utils::Memory::RelativeAddress( mgr, 3, 7 ) ) : nullptr;
		g_addr.m_time = reinterpret_cast< time_fn >( Utils::Memory::SignatureScan( "client.dll", "40 53 48 83 EC 20 48 8B D9 85 D2 74 1A 48 8B 05 ? ? ? ? F3 0F 10 48 30" ) );
		g_addr.m_ok   = g_addr.m_alloc && g_addr.m_manager_slot && g_addr.m_time;
		if ( g_addr.m_ok )
			MESSAGE_INFO( "[vp_lights] pool: alloc %p, manager slot %p, time %p", reinterpret_cast< void* >( g_addr.m_alloc ),
			              static_cast< void* >( g_addr.m_manager_slot ), reinterpret_cast< void* >( g_addr.m_time ) )
		else
			MESSAGE_ERROR( "[vp_lights] pool: pattern missing ( alloc %p, manager slot %p, time %p ), dynamic light off",
			               reinterpret_cast< void* >( g_addr.m_alloc ), static_cast< void* >( g_addr.m_manager_slot ), reinterpret_cast< void* >( g_addr.m_time ) )
	}

	std::uintptr_t read_ptr( const std::uintptr_t address )
	{
		__try {
			return *reinterpret_cast< const std::uintptr_t* >( address );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	std::uint32_t read_u32( const std::uintptr_t address )
	{
		__try {
			return *reinterpret_cast< const std::uint32_t* >( address );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	/* no SEH: alloc holds the manager spin lock, a swallowed fault would deadlock the next engine alloc */
	std::uintptr_t call_alloc( const std::uintptr_t manager, const std::uint32_t key )
	{
		return g_addr.m_alloc( manager, key, 0 );
	}

	bool write_entry( const std::uintptr_t entry, const float* pos, const float radius, const std::uint32_t packed, const float die )
	{
		__try {
			auto* const p = reinterpret_cast< std::uint8_t* >( entry );
			std::memcpy( p + 0x04, pos, sizeof( float ) * 3 );
			*reinterpret_cast< float* >( p + 0x10 )         = radius;
			*reinterpret_cast< std::uint32_t* >( p + 0x14 ) = packed;
			*reinterpret_cast< float* >( p + 0x18 )         = die;
			*reinterpret_cast< float* >( p + 0x1c )         = 0.f;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void write_color( const std::uintptr_t object, const float* rgb )
	{
		__try {
			std::memcpy( reinterpret_cast< std::uint8_t* >( object ) + 0xe4, rgb, sizeof( float ) * 3 );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* ---- player dlight ---- */

	constexpr std::size_t k_slot_count = 16;
	constexpr float k_entry_lifetime   = 5.f;
	constexpr float k_rgb_scale        = 1.f / 255.f;
	/* 4 printable bytes: a null in the key would collapse every slot onto one entry if read as a string */
	constexpr char k_slot_suffix[] = "0123456789ABCDEF";

	std::uint32_t slot_key( const std::size_t slot )
	{
		return 0x564C4900u | static_cast< std::uint32_t >( static_cast< std::uint8_t >( k_slot_suffix[ slot & 0x0Fu ] ) );
	}

	struct group_t {
		bool m_enabled         = false;
		std::uint32_t m_packed = 0;
		float m_radius = 1.f, m_z = 0.f;
	};

	struct slot_t {
		std::uintptr_t m_pawn = 0, m_entry = 0;
		std::atomic< std::uintptr_t > m_object{ 0 };
		std::atomic< std::uint32_t > m_packed{ 0 };
		std::atomic< float > m_scale{ 0.f };
		bool m_used = false, m_logged_submit = false, m_logged_scene = false;
	};

	std::array< slot_t, k_slot_count > g_slots;
	std::uintptr_t g_manager = 0;
	bool g_unload_done       = false;
	std::chrono::steady_clock::time_point g_next_log{ };

	std::uint32_t pack_color( const c_color& c, const int exponent )
	{
		return static_cast< std::uint32_t >( c[ 0 ] ) | static_cast< std::uint32_t >( c[ 1 ] ) << 8 | static_cast< std::uint32_t >( c[ 2 ] ) << 16 |
		       static_cast< std::uint32_t >( static_cast< std::uint8_t >( static_cast< std::int8_t >( exponent ) ) ) << 24;
	}

	void reset_slot( const std::size_t i )
	{
		auto& s  = g_slots[ i ];
		s.m_pawn = s.m_entry = 0;
		s.m_object.store( 0, std::memory_order_release );
		s.m_packed.store( 0, std::memory_order_relaxed );
		s.m_scale.store( 0.f, std::memory_order_relaxed );
		s.m_used = s.m_logged_submit = s.m_logged_scene = false;
	}

	void retire_slot( const std::size_t i )
	{
		n_vp_lights::pool_t pool{ g_manager, g_manager != 0 };
		n_vp_lights::retire( pool, g_slots[ i ].m_entry, slot_key( i ) );
		reset_slot( i );
	}

	void retire_all( )
	{
		for ( std::size_t i = 0; i < k_slot_count; ++i ) {
			if ( g_slots[ i ].m_entry )
				retire_slot( i );
			else
				reset_slot( i );
		}
	}

	std::size_t acquire_remote_slot( const std::uintptr_t pawn )
	{
		for ( std::size_t i = 1; i < k_slot_count; ++i )
			if ( g_slots[ i ].m_pawn == pawn && g_slots[ i ].m_entry )
				return i;
		for ( std::size_t i = 1; i < k_slot_count; ++i )
			if ( !g_slots[ i ].m_entry && !g_slots[ i ].m_used )
				return i;
		return 0;
	}

	bool submit_slot( const std::size_t i, const std::uintptr_t pawn, const Vector3D& origin, const group_t& cfg, const n_vp_lights::pool_t& pool, const float curtime )
	{
		auto& s        = g_slots[ i ];
		const auto key = slot_key( i );

		if ( !n_vp_lights::owns( s.m_entry, key ) ) {
			s.m_object.store( 0, std::memory_order_release );
			s.m_packed.store( 0, std::memory_order_relaxed );
			s.m_scale.store( 0.f, std::memory_order_relaxed );
			s.m_entry = n_vp_lights::alloc( pool, key );
		}
		if ( !n_vp_lights::valid_ptr( s.m_entry ) ) {
			s.m_entry = 0;
			return false;
		}

		const float pos[ 3 ]{ origin.x, origin.y, origin.z + cfg.m_z };
		if ( !n_vp_lights::write( s.m_entry, pos, cfg.m_radius, cfg.m_packed, curtime + k_entry_lifetime ) ) {
			reset_slot( i );
			return false;
		}

		s.m_pawn = pawn;
		s.m_used = true;
		s.m_packed.store( cfg.m_packed, std::memory_order_relaxed );
		s.m_scale.store( cfg.m_radius, std::memory_order_relaxed );
		const std::uintptr_t object = n_vp_lights::scene_object( s.m_entry );
		s.m_object.store( object, std::memory_order_release );

		if ( !s.m_logged_submit ) {
			MESSAGE_INFO( "[vp_lights] dlight slot %zu submitted: entry %p pawn %p origin ( %.1f %.1f %.1f ) r %.0f", i, reinterpret_cast< void* >( s.m_entry ),
			              reinterpret_cast< void* >( pawn ), pos[ 0 ], pos[ 1 ], pos[ 2 ], cfg.m_radius )
			s.m_logged_submit = true;
		}
		if ( !s.m_logged_scene && object ) {
			MESSAGE_INFO( "[vp_lights] dlight slot %zu scene object active", i )
			s.m_logged_scene = true;
		}
		return true;
	}

	bool origin_of( C_BaseEntity* pawn, Vector3D& out )
	{
		CGameSceneNode* const node = pawn ? pawn->GetSceneNode( ) : nullptr;
		if ( !n_vp_lights::valid_ptr( reinterpret_cast< std::uintptr_t >( node ) ) )
			return false;
		out = node->GetAbsOrigin( );
		return std::isfinite( out.x ) && std::isfinite( out.y ) && std::isfinite( out.z );
	}

	void dlight_frame( )
	{
		const int exponent = std::clamp( GET_VARIABLE( g_variables.m_dlight_brightness, int ), 0, 10 );
		const bool master  = GET_VARIABLE( g_variables.m_dlight, bool );
		group_t self{ }, enemies{ }, mates{ };
		self.m_enabled = master && GET_VARIABLE( g_variables.m_dlight_local, bool );
		self.m_packed  = pack_color( GET_VARIABLE( g_variables.m_dlight_local_color, c_color ), exponent );
		self.m_radius  = std::max( GET_VARIABLE( g_variables.m_dlight_radius, float ), 1.f );
		self.m_z       = GET_VARIABLE( g_variables.m_vp_lights_dlight_local_z, float );
		/* gated on the master: their rows live in the master's popup */
		enemies.m_enabled = master && GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies, bool );
		enemies.m_packed  = pack_color( GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies_color, c_color ), exponent );
		enemies.m_radius  = std::max( GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies_radius, float ), 1.f );
		enemies.m_z       = GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies_z, float );
		mates.m_enabled   = master && GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates, bool );
		mates.m_packed    = pack_color( GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates_color, c_color ), exponent );
		mates.m_radius    = std::max( GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates_radius, float ), 1.f );
		mates.m_z         = GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates_z, float );

		const bool any = self.m_enabled || enemies.m_enabled || mates.m_enabled;
		if ( !any && !g_manager )
			return;
		n_vp_lights::pool_t pool{ };
		if ( !n_vp_lights::pool( pool ) || !any ) {
			if ( pool.m_manager == g_manager )
				retire_all( );
			else
				for ( std::size_t i = 0; i < k_slot_count; ++i )
					reset_slot( i );
			g_manager = 0;
			return;
		}

		if ( pool.m_manager != g_manager ) {
			for ( std::size_t i = 0; i < k_slot_count; ++i )
				reset_slot( i );
			g_manager = pool.m_manager;
		}
		for ( auto& s : g_slots )
			s.m_used = false;

		const float now = n_vp_lights::curtime( );

		if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) ) {
			retire_all( );
			return;
		}
		C_CSPlayerPawn* const local          = C_CSPlayerPawn::GetLocalPlayer( );
		CCSPlayerController* const local_ctl = CCSPlayerController::GetLocalPlayer( );
		const int local_team                 = local_ctl ? reinterpret_cast< C_BaseEntity* >( local_ctl )->GetTeamNum( ) : 0;

		Vector3D origin{ };
		if ( self.m_enabled && local && local->GetHealth( ) > 0 && origin_of( local, origin ) )
			submit_slot( 0, reinterpret_cast< std::uintptr_t >( local ), origin, self, pool, now );

		static const std::uint32_t alive_offset = SchemaManager::FindOffsetIn( "CCSPlayerController", "m_bPawnIsAlive" );
		if ( ( enemies.m_enabled || mates.m_enabled ) && local_ctl && EntitySystem::pEntitySystem ) {
			for ( int index = 1; index <= 64; ++index ) {
				auto* const controller = reinterpret_cast< CCSPlayerController* >( EntitySystem::GetEntityByIndex( index ) );
				if ( !controller || controller == local_ctl )
					continue;
				if ( alive_offset && !*reinterpret_cast< const bool* >( reinterpret_cast< std::uintptr_t >( controller ) + alive_offset ) )
					continue;
				C_BaseEntity* const pawn = EntitySystem::GetEntityByHandle( controller->GetPawnHandle( ) );
				if ( !n_vp_lights::valid_ptr( reinterpret_cast< std::uintptr_t >( pawn ) ) || pawn == local || pawn->GetHealth( ) <= 0 )
					continue;
				const int team = pawn->GetTeamNum( );
				if ( team < 2 )
					continue;
				/* spectator / unassigned local: everyone counts as an enemy */
				const bool is_enemy  = local_team < 2 || team != local_team;
				const group_t& group = is_enemy ? enemies : mates;
				if ( !group.m_enabled || !origin_of( pawn, origin ) )
					continue;
				const std::size_t slot = acquire_remote_slot( reinterpret_cast< std::uintptr_t >( pawn ) );
				if ( slot )
					submit_slot( slot, reinterpret_cast< std::uintptr_t >( pawn ), origin, group, pool, now );
			}
		}

		for ( std::size_t i = 0; i < k_slot_count; ++i )
			if ( !g_slots[ i ].m_used && g_slots[ i ].m_entry )
				retire_slot( i );

		if ( const auto t = std::chrono::steady_clock::now( ); t >= g_next_log ) {
			g_next_log     = t + std::chrono::seconds( 5 );
			int with_entry = 0, with_scene = 0;
			for ( const auto& s : g_slots ) {
				with_entry += s.m_entry != 0;
				with_scene += s.m_object.load( std::memory_order_relaxed ) != 0;
			}
			if ( with_entry )
				MESSAGE_INFO( "[vp_lights] dlight active entries %d, with scene object %d", with_entry, with_scene )
		}
	}

	void dlight_apply( const std::uintptr_t object )
	{
		for ( const auto& s : g_slots ) {
			if ( s.m_object.load( std::memory_order_acquire ) != object )
				continue;
			const std::uint32_t packed = s.m_packed.load( std::memory_order_relaxed );
			const float scale          = std::ldexp( 1.f, static_cast< std::int8_t >( packed >> 24 ) ) * s.m_scale.load( std::memory_order_relaxed ) * k_rgb_scale;
			const float rgb[ 3 ]{ static_cast< float >( packed & 0xFFu ) * scale, static_cast< float >( ( packed >> 8 ) & 0xFFu ) * scale,
			                      static_cast< float >( ( packed >> 16 ) & 0xFFu ) * scale };
			write_color( object, rgb );
			return;
		}
	}
}

bool n_vp_lights::valid_ptr( const std::uintptr_t p )
{
	return p >= 0x10000000ull && p <= 0x7FFFFFFFFFFFull;
}

bool n_vp_lights::pool( pool_t& out )
{
	look_up( );
	out = { };
	if ( !g_addr.m_ok )
		return false;
	out.m_manager = read_ptr( reinterpret_cast< std::uintptr_t >( g_addr.m_manager_slot ) );
	out.m_ok      = valid_ptr( out.m_manager );
	return out.m_ok;
}

std::uintptr_t n_vp_lights::alloc( const pool_t& pool, const std::uint32_t key )
{
	if ( !pool.m_ok || !g_addr.m_alloc )
		return 0;
	return call_alloc( pool.m_manager, key );
}

bool n_vp_lights::owns( const std::uintptr_t entry, const std::uint32_t key )
{
	return valid_ptr( entry ) && read_u32( entry + 0x24 ) == key;
}

void n_vp_lights::retire( const pool_t& pool, const std::uintptr_t entry, const std::uint32_t key )
{
	if ( valid_ptr( pool.m_manager ) && owns( entry, key ) && g_addr.m_alloc )
		call_alloc( pool.m_manager, key );
}

bool n_vp_lights::write( const std::uintptr_t entry, const float pos[ 3 ], const float radius, const std::uint32_t packed, const float die )
{
	return valid_ptr( entry ) && write_entry( entry, pos, radius, packed, die );
}

std::uintptr_t n_vp_lights::scene_object( const std::uintptr_t entry )
{
	return valid_ptr( entry ) ? read_ptr( entry + 0x48 ) : 0;
}

float n_vp_lights::curtime( )
{
	float out = 0.f;
	if ( g_addr.m_time )
		g_addr.m_time( &out, 0 );
	return out;
}

void n_vp_lights::on_frame_stage( const int stage )
{
	if ( g_ctx.m_unloading ) {
		if ( !g_unload_done ) {
			g_unload_done = true;
			retire_all( );
			g_manager = 0;
		}
		return;
	}
	/* the engine copies light entries into scene objects in this stage: publish first */
	if ( stage != 6 )
		return;
	dlight_frame( );
}

void n_vp_lights::on_draw_light( const std::uintptr_t object )
{
	if ( !object || g_ctx.m_unloading )
		return;
	dlight_apply( object );
}

/* nothing per map, kept for the world.cpp call */
void n_vp_lights::on_level_init( const char* ) { }

/* the scene system is still alive here: an entry kept across teardown leaves its scene object on a dead parent */
void n_vp_lights::on_level_shutdown( )
{
	retire_all( );
	g_manager = 0;
}
