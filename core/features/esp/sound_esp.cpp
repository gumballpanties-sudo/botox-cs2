#include "sound_esp.h"
#include "sound_math.h"
#include "../materials/materials.h"
#include "../../config/variables.h"

#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
	/* CSoundOpGameSystem::DoStartSoundEvent ( client 0x1803ae780 ): server messages and the client's own emits both end here.
	   ( this, out guid, ?, guid, event hash, source entity, seed, params, params size, start time ). stack slots passed through whole */
	using fn_start_t = void*( __fastcall* )( void*, void*, void*, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
	                                         std::uint64_t );
	fn_start_t o_start = nullptr;

	struct started_t {
		int m_source;
		std::uint32_t m_hash;
	};
	std::mutex g_mutex;
	std::vector< started_t > g_started{ };
	std::atomic< bool > g_want{ false };

	/* game thread */
	void* g_sound_op = nullptr; // SoundOpSystem001 + 8, the interface the client asks for event fields
	std::unordered_map< std::uint32_t, n_sound_math::event_t > g_events{ };
	std::unordered_map< int, float > g_heard{ }; // pawn index -> time

	/* event field keys = murmur2( name, 0x31415926 ) */
	constexpr std::uint32_t k_volume = 0xbd6054e9; // public.volume
	constexpr std::uint32_t k_curve  = 0xd7da5bc8; // public.distance_volume_mapping_curve

	void* __fastcall hk_start( void* self, void* out, void* a3, const std::uint64_t guid, const std::uint64_t hash, const std::uint64_t source,
	                           const std::uint64_t seed, const std::uint64_t params, const std::uint64_t size, const std::uint64_t start )
	{
		const int index = static_cast< int >( source );
		if ( g_want.load( std::memory_order_relaxed ) && !g_ctx.m_unloading && index > 0 && index < 0x7fff ) {
			std::lock_guard lock( g_mutex );
			if ( g_started.size( ) < 512 )
				g_started.push_back( { index, static_cast< std::uint32_t >( hash ) } );
		}
		return o_start( self, out, a3, guid, hash, source, seed, params, size, start );
	}

	/* the calls the client makes for its radar noise ring ( 0x180c049c9, 0x180c048d9 ): vtable[48] = field count, [52] = pointer to element i.
	   curve element = distance, volume, 4 tangent numbers */
	void seh_event( void* sound_op, const std::uint32_t hash, n_sound_math::event_t* out )
	{
		using fn_count_t = int( __fastcall* )( void*, std::uint32_t, std::uint32_t, bool*, bool );
		using fn_field_t = bool( __fastcall* )( void*, std::uint32_t, std::uint32_t, const float**, int, bool );
		__try {
			void** const vtable = *static_cast< void*** >( sound_op );
			const auto field    = reinterpret_cast< fn_field_t >( vtable[ 52 ] );
			const float* value  = nullptr;
			if ( field( sound_op, hash, k_volume, &value, 0, false ) && value && *value >= 0.f && *value < 16.f )
				out->m_volume = *value;

			bool is_array   = false;
			const int count = reinterpret_cast< fn_count_t >( vtable[ 48 ] )( sound_op, hash, k_curve, &is_array, false );
			for ( int i = 0; is_array && i < count && i < n_sound_math::k_max_points; ++i ) {
				value = nullptr;
				if ( !field( sound_op, hash, k_curve, &value, i, false ) || !value )
					break;
				out->m_distance[ i ] = value[ 0 ];
				out->m_gain[ i ]     = value[ 1 ];
				out->m_points        = i + 1;
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out->m_points = 0;
		}
	}

	const n_sound_math::event_t& event_of( const std::uint32_t hash )
	{
		if ( const auto it = g_events.find( hash ); it != g_events.end( ) )
			return it->second;
		n_sound_math::event_t& event = g_events[ hash ];
		if ( g_sound_op )
			seh_event( g_sound_op, hash, &event );
		static int s_logged = 0;
		if ( s_logged++ < 20 )
			MESSAGE_INFO( "[sound esp] event %08x volume %.2f curve %d points, silent from %.0f", hash, event.m_volume, event.m_points,
			              event.m_points ? event.m_distance[ event.m_points - 1 ] : 0.f );
		return event;
	}

	/* the player himself or the gun in his hands. thrown nades / dropped guns make noise somewhere else */
	C_BaseEntity* player_of( const int source )
	{
		static const std::uint32_t owner_offset = SchemaManager::GetOffset( "C_BaseEntity", "m_hOwnerEntity" );
		C_BaseEntity* const entity              = EntitySystem::GetEntityByIndex( source );
		if ( !entity || entity->IsEntityPlayer( ) || !owner_offset )
			return entity && entity->IsEntityPlayer( ) ? entity : nullptr;
		const C_BaseHandle handle( *reinterpret_cast< const std::uint32_t* >( reinterpret_cast< const std::uint8_t* >( entity ) + owner_offset ) );
		C_BaseEntity* const owner = handle.IsValid( ) ? EntitySystem::GetEntityByHandle( handle ) : nullptr;
		if ( !owner || !owner->IsEntityPlayer( ) )
			return nullptr;
		CPlayer_WeaponServices* const services = reinterpret_cast< C_CSPlayerPawn* >( owner )->GetWeaponServices( );
		return services && services->GetWeaponHandle( ).IsValid( ) && services->GetWeaponHandle( ).GetEntryIndex( ) == source ? owner : nullptr;
	}

	bool gate_on( ) { return GET_VARIABLE( g_variables.m_players, bool ) && GET_VARIABLE( g_variables.m_players_sound_only, bool ); }

	bool chams_on( )
	{
		if ( !GET_VARIABLE( g_variables.m_chams_enable, bool ) )
			return false;
		for ( const int layer : GET_VARIABLE( g_variables.m_chams_sound_layers, std::vector< int > ) )
			if ( layer >= 0 )
				return true;
		return false;
	}
}

void n_sound_esp::setup( )
{
	using fn_interface_t = void*( * )( const char*, int* );
	const HMODULE sound  = GetModuleHandleA( "soundsystem.dll" );
	const auto get       = sound ? reinterpret_cast< fn_interface_t >( GetProcAddress( sound, "CreateInterface" ) ) : nullptr;
	void* const base     = get ? get( "SoundOpSystem001", nullptr ) : nullptr;
	g_sound_op           = base ? static_cast< std::uint8_t* >( base ) + 8 : nullptr;
	MESSAGE_INFO( "[sound esp] sound op system %p", base );
	HooksManager::CreateHook( "StartSoundEvent", "client.dll", "48 8B C4 55 53 56 57 41 54 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 44 8B A5", false, &o_start,
	                          reinterpret_cast< void* >( hk_start ) );
}

void n_sound_esp::frame( )
{
	const bool want = gate_on( ) || chams_on( );
	g_want.store( want, std::memory_order_relaxed );

	static std::vector< started_t > s_started;
	s_started.clear( );
	{
		std::lock_guard lock( g_mutex );
		s_started.swap( g_started );
	}
	C_CSPlayerPawn* const local = n_materials::local_pawn( );
	if ( !want ) {
		g_heard.clear( );
		return;
	}
	if ( !local || s_started.empty( ) )
		return;

	const Vector3D ear       = local->GetEyePosition( );
	const int team           = local->GetTeamNum( );
	const float min_volume   = GET_VARIABLE( g_variables.m_sound_esp_min_volume, float );
	const float max_distance = GET_VARIABLE( g_variables.m_sound_esp_max_distance, float );
	for ( const started_t& sound : s_started ) {
		C_BaseEntity* const pawn = player_of( sound.m_source );
		if ( !pawn || pawn == local || pawn->GetTeamNum( ) == team || !pawn->GetSceneNode( ) )
			continue;
		const float distance = ( pawn->GetSceneNode( )->GetAbsOrigin( ) - ear ).Length( );
		if ( !n_sound_math::heard( event_of( sound.m_hash ), distance, min_volume, max_distance ) )
			continue;
		const int index  = EntitySystem::GetEntityIndex( pawn );
		g_heard[ index ] = n_materials::now( );

		static int s_logged = 0;
		if ( s_logged++ < 20 )
			MESSAGE_INFO( "[sound esp] heard pawn %d ( source %d ) event %08x at %.0f u", index, sound.m_source, sound.m_hash, distance );
	}
}

void n_sound_esp::reset( )
{
	g_want.store( false, std::memory_order_relaxed );
	{
		std::lock_guard lock( g_mutex );
		g_started.clear( );
	}
	g_heard.clear( );
	g_events.clear( );
}

float n_sound_esp::alpha( const int index, const float duration, const bool fade )
{
	const auto it = g_heard.find( index );
	return it == g_heard.end( ) ? 0.f : n_sound_math::alpha( n_materials::now( ) - it->second, duration, fade );
}

float n_sound_esp::player_gate( const int index )
{
	if ( !gate_on( ) || !o_start )
		return 1.f;
	C_BaseEntity* const pawn    = EntitySystem::GetEntityByIndex( index );
	C_CSPlayerPawn* const local = n_materials::local_pawn( );
	if ( !pawn || !local || pawn == local || pawn->GetTeamNum( ) == local->GetTeamNum( ) )
		return 1.f;
	return alpha( index, GET_VARIABLE( g_variables.m_players_sound_duration, float ), GET_VARIABLE( g_variables.m_players_sound_fade, bool ) );
}
