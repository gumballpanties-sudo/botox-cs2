#include "../../menu/menu_deps.h"
#include "../features.h"
#include "misc.h"
#include "team_damage.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	/* (this, slot, command, unrestricted, delay, unknown) engine2 0x1800738d0 = CEngineClient vtable[51], 1.42.0.1 */
	using exec_fn = void( __fastcall* )( void*, int, const char*, bool, double, std::uint64_t );
	exec_fn s_exec = nullptr;

	std::mutex s_queue_mutex;
	std::vector< std::string > s_queue;

	std::string s_map;
	std::atomic< bool > s_restore_done{ false };

	std::unordered_map< CConVar*, uint32_t > s_unlocked;

	int s_auto_buy_tries = 0;

	using n_misc_impl::field;

	/* index = m_auto_buy_primary / _secondary - 1, { t, ct } buy names */
	constexpr const char* auto_buy_primary[][ 2 ] = {
		{ "ak47", "m4a1" },  { "awp", "awp" },       { "ssg08", "ssg08" },   { "sg556", "aug" },   { "galilar", "famas" }, { "g3sg1", "scar20" },
		{ "mac10", "mp9" },  { "mp7", "mp7" },       { "ump45", "ump45" },   { "p90", "p90" },     { "bizon", "bizon" },   { "nova", "nova" },
		{ "xm1014", "xm1014" }, { "sawedoff", "mag7" }, { "m249", "m249" }, { "negev", "negev" },
	};
	constexpr const char* auto_buy_secondary[][ 2 ] = {
		{ "p250", "p250" }, { "deagle", "deagle" }, { "tec9", "fiveseven" }, { "elite", "elite" },
	};
	/* item definition ids ( items_game ): he, flash, smoke, molotov / incendiary, decoy */
	constexpr short auto_buy_grenade_ids[][ 2 ] = { { 44, 44 }, { 43, 43 }, { 45, 45 }, { 46, 48 }, { 47, 47 } };
	constexpr const char* auto_buy_grenade_names[][ 2 ] = {
		{ "hegrenade", "hegrenade" }, { "flashbang", "flashbang" }, { "smokegrenade", "smokegrenade" }, { "molotov", "incgrenade" }, { "decoy", "decoy" },
	};
	constexpr short k_primary_ids[]   = { 7, 8, 9, 10, 11, 13, 14, 16, 17, 19, 23, 24, 25, 26, 27, 28, 29, 33, 34, 35, 38, 39, 40, 60 };
	/* glock / p2000 / usp = spawn pistol, never counts as a pick */
	constexpr short k_secondary_ids[] = { 1, 2, 3, 30, 36, 63, 64 };
	constexpr short k_taser_id        = 31;

	const char* ab_last = nullptr;
	void ab_gate( const char* why, float a = 0.f, float b = 0.f )
	{
		if ( why != ab_last && GET_VARIABLE( g_variables.m_debug_log, bool ) )
			MESSAGE_INFO( "AB: %s %.1f %.1f", why, a, b );
		ab_last = why;
	}

	float real_time( ) { return static_cast< float >( GetTickCount64( ) / 1000.0 ); }

	C_BaseEntity* as_entity( CCSPlayerController* controller ) { return reinterpret_cast< C_BaseEntity* >( controller ); }

	bool local_alive( CCSPlayerController* controller )
	{
		const bool* alive = field< bool >( controller, "CCSPlayerController", "m_bPawnIsAlive" );
		return alive && *alive;
	}

	int local_index( CCSPlayerController* controller )
	{
		for ( int i = 1; controller && i <= 64; i++ )
			if ( n_misc_impl::controller( i ) == controller )
				return i;
		return 0;
	}

	void auto_buy( )
	{
		CCSPlayerController* const controller = CCSPlayerController::GetLocalPlayer( );
		C_CSPlayerPawn* const pawn            = C_CSPlayerPawn::GetLocalPlayer( );
		if ( !controller || !pawn || !local_alive( controller ) || pawn->GetHealth( ) <= 0 ) {
			s_auto_buy_tries = 0;
			return;
		}

		/* buy time = server's call, 3 tries 0.5 s apart per life / round */
		static float next = 0.f;
		const float now   = real_time( );
		if ( !GET_VARIABLE( g_variables.m_auto_buy, bool ) || now < next )
			return;
		const bool* in_buy_zone = field< bool >( pawn, "C_CSPlayerPawn", "m_bInBuyZone" );
		if ( !in_buy_zone || !*in_buy_zone )
			return ab_gate( "not in buy zone" );
		if ( s_auto_buy_tries >= 3 )
			return ab_gate( "3 tries used" );

		const int team = pawn->GetTeamNum( );
		if ( team != 2 && team != 3 )
			return ab_gate( "no team", static_cast< float >( team ) );
		const int side = team == 3;

		/* filled slot = have it: never drop a picked up gun for the selected one */
		bool has_primary = false, has_secondary = false, has_taser = false;
		int has_grenade[ std::size( auto_buy_grenade_ids ) ]{ };

		const auto has = []( const auto& list, short id ) { return std::find( std::begin( list ), std::end( list ), id ) != std::end( list ); };

		CPlayer_WeaponServices* const services = pawn->GetWeaponServices( );
		/* CNetworkUtlVectorBase< CHandle >: int count +0, handle array +8 */
		if ( const auto* weapons = field< std::uint8_t >( services, "CPlayer_WeaponServices", "m_hMyWeapons" ) ) {
			const int count             = *reinterpret_cast< const int* >( weapons );
			const auto* const* handles  = reinterpret_cast< const std::uint32_t* const* >( weapons + 8 );
			for ( int i = 0; *handles && i < count && i < 64; i++ ) {
				C_BaseEntity* const weapon = EntitySystem::GetEntityByHandle( C_BaseHandle( ( *handles )[ i ] ) );
				if ( !weapon )
					continue;

				const short id = static_cast< short >( weapon->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( ) );
				if ( id == k_taser_id )
					has_taser = true;
				else if ( has( k_primary_ids, id ) )
					has_primary = true;
				else if ( has( k_secondary_ids, id ) )
					has_secondary = true;

				/* ponytail: one per grenade entity, 2nd flash ammo count needs the weapon vdata ammo type */
				for ( std::size_t g = 0; g < std::size( auto_buy_grenade_ids ); g++ )
					if ( id == auto_buy_grenade_ids[ g ][ 0 ] || id == auto_buy_grenade_ids[ g ][ 1 ] )
						has_grenade[ g ]++;
			}
		}

		std::string cmd;
		const auto add = [ &cmd ]( const char* item ) {
			cmd += "buy ";
			cmd += item;
			cmd += "; ";
		};

		const int primary = GET_VARIABLE( g_variables.m_auto_buy_primary, int ) - 1;
		if ( !has_primary && primary >= 0 && primary < static_cast< int >( std::size( auto_buy_primary ) ) )
			add( auto_buy_primary[ primary ][ side ] );

		CPlayer_ItemServices* const items = pawn->GetItemServcices( );
		const bool helmet                 = items && items->HasHelmet( );
		const int armor_value             = pawn->GetArmor( );
		const int armor                   = GET_VARIABLE( g_variables.m_auto_buy_armor, int );
		if ( armor == 1 && armor_value < 100 )
			add( "vest" );
		else if ( armor == 2 && ( armor_value < 100 || !helmet ) )
			add( "vesthelm" );

		const int secondary = GET_VARIABLE( g_variables.m_auto_buy_secondary, int ) - 1;
		if ( !has_secondary && secondary >= 0 && secondary < static_cast< int >( std::size( auto_buy_secondary ) ) )
			add( auto_buy_secondary[ secondary ][ side ] );

		/* menu order: he, one flash, two flashes, smoke, molotov, decoy */
		const auto& grenades = GET_VARIABLE( g_variables.m_auto_buy_grenades, std::vector< bool > );
		const auto picked    = [ &grenades ]( std::size_t i ) { return i < grenades.size( ) && grenades[ i ]; };
		const int want[ std::size( auto_buy_grenade_ids ) ] = { picked( 0 ), picked( 2 ) ? 2 : picked( 1 ), picked( 3 ), picked( 4 ), picked( 5 ) };
		for ( std::size_t g = 0; g < std::size( auto_buy_grenade_names ); g++ )
			for ( int n = has_grenade[ g ]; n < want[ g ]; n++ )
				add( auto_buy_grenade_names[ g ][ side ] );

		const bool* defuser = field< bool >( items, "CCSPlayer_ItemServices", "m_bHasDefuser" );
		const auto& extras  = GET_VARIABLE( g_variables.m_auto_buy_extras, std::vector< bool > );
		if ( extras.size( ) > 0 && extras[ 0 ] && side == 1 && defuser && !*defuser )
			add( "defuser" );
		if ( extras.size( ) > 1 && extras[ 1 ] && !has_taser )
			add( "taser" );

		if ( cmd.empty( ) )
			return ab_gate( "have all", static_cast< float >( has_primary ), static_cast< float >( has_secondary ) );

		n_misc_impl::exec_now( cmd.c_str( ) );
		s_auto_buy_tries++;
		next = now + 0.5f;
		if ( GET_VARIABLE( g_variables.m_debug_log, bool ) )
			MESSAGE_INFO( "AB: send try=%d '%s'", s_auto_buy_tries, cmd.c_str( ) );
		ab_last = nullptr;
	}

	/* self revive: dead on a team -> sm_respawn @me, 0.4 s apart, 8 per death ( server without the plugin ) */
	void auto_revive( )
	{
		static int tries  = 0;
		static float next = 0.f;

		CCSPlayerController* const controller = CCSPlayerController::GetLocalPlayer( );
		if ( !controller || local_alive( controller ) ) {
			tries = 0;
			next  = 0.f;
			return;
		}

		if ( !GET_VARIABLE( g_variables.m_auto_revive, bool ) )
			return;

		const int mode = GET_VARIABLE( g_variables.m_auto_revive_mode, int );
		if ( !( mode == 0 || mode == 1 || mode == 3 || ( mode == 2 && n_misc_impl::player_list_revive( local_index( controller ) ) ) ) )
			return;

		const int team  = as_entity( controller )->GetTeamNum( );
		const float now = real_time( );
		if ( ( team != 2 && team != 3 ) || tries >= 8 || now < next )
			return;

		n_misc_impl::exec_now( "sm_respawn @me" );
		tries++;
		next = now + 0.4f;
	}

	/* botox unlocked cheat | devonly | hidden; cheat stays locked here ( scope ). flags restored on eject */
	void unlock_convars( )
	{
		constexpr uint32_t k_mask = FCVAR_DEVELOPMENTONLY | FCVAR_HIDDEN;
		for ( const auto& [ hash, address ] : IEngineCvar::ConvarMap ) {
			auto* const convar = reinterpret_cast< CConVar* >( address );
			if ( !convar || !( convar->nFlags & k_mask ) )
				continue;
			s_unlocked.emplace( convar, convar->nFlags );
			convar->nFlags &= ~k_mask;
		}
		MESSAGE_INFO( "misc: unlocked %zu hidden convars", s_unlocked.size( ) );
	}

	void flush_queue( )
	{
		std::vector< std::string > queue;
		{
			std::scoped_lock lock( s_queue_mutex );
			queue.swap( s_queue );
		}
		for ( const auto& command : queue )
			n_misc_impl::exec_now( command.c_str( ) );
	}
}

CCSPlayerController* n_misc_impl::controller( const int index )
{
	if ( index < 1 || index > 64 || !EntitySystem::pEntitySystem )
		return nullptr;

	C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( index );
	if ( !entity )
		return nullptr;

	const CSchemaClassBinding* const binding = entity->GetSchemaClassBinding( );
	return binding && binding->szName && !std::strcmp( binding->szName, "CCSPlayerController" ) ? reinterpret_cast< CCSPlayerController* >( entity ) : nullptr;
}

void n_misc_impl::exec_now( const char* command )
{
	if ( s_exec && Interfaces::pEngineClient && command && *command )
		s_exec( Interfaces::pEngineClient, 0, command, true, 0.0, 0 );
}

/* any thread ( menu = render thread ): queued, game thread runs it next frame */
void n_engine::engine_client_t::client_cmd_unrestricted( const char* command )
{
	if ( !command || !*command )
		return;
	std::scoped_lock lock( s_queue_mutex );
	s_queue.emplace_back( command );
}

void f_misc::setup( )
{
	if ( Interfaces::pEngineClient ) {
		void** const vtable  = *reinterpret_cast< void*** >( Interfaces::pEngineClient );
		const void* in_game  = Utils::Memory::SignatureScan( "engine2.dll", "48 8B 05 ? ? ? ? 48 85 C0 74 ? 80 B8 ? ? ? ? ? 75 ? 83 B8 ? ? ? ? ? 7C" );
		/* slot 39 = IsInGame on 1.42.0.1: a moved vtable must never call a random slot 51 */
		if ( in_game && vtable[ 39 ] == in_game )
			s_exec = reinterpret_cast< exec_fn >( vtable[ 51 ] );
		else
			MESSAGE_ERROR( "misc: engine client vtable moved ( [39] %p, IsInGame %p ), console commands off", vtable[ 39 ], in_game );
	}

	unlock_convars( );
	n_misc_impl::discord_rpc_start( );
}

void f_misc::shutdown( )
{
	/* game thread restores names + releases steam requests on its next on_paint */
	for ( int i = 0; i < 100 && !s_restore_done; i++ )
		Sleep( 10 );
	if ( !s_restore_done )
		n_misc_impl::server_browser_release( );

	for ( const auto& [ convar, flags ] : s_unlocked )
		convar->nFlags = flags;
	s_unlocked.clear( );

	n_misc_impl::discord_rpc_stop( );
	n_misc_impl::names_shutdown( );
}

void f_misc::on_frame_stage( int ) { }
void f_misc::on_override_view( CViewSetup* ) { }

void f_misc::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( !s_restore_done ) {
			n_misc_impl::names_restore( );
			n_misc_impl::server_browser_release( );
			s_restore_done = true;
		}
		return;
	}

	static bool was_in_game = false;
	const bool in_game      = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );
	if ( in_game != was_in_game ) {
		was_in_game = in_game;
		if ( in_game )
			n_misc::exec_cvars( );
	}

	flush_queue( );

	n_misc_impl::names_frame( );
	n_misc_impl::server_browser_frame( );
	n_misc_impl::discord_rpc_frame( in_game ? s_map : std::string( ) );
	if ( GET_VARIABLE( g_variables.m_team_damage_popup, bool ) )
		n_misc_impl::team_damage::on_paint( );
}

void f_misc::on_render( ImDrawList* )
{
	if ( !g_ctx.m_unloading )
		n_misc_impl::team_damage_render( );
}

void f_misc::on_create_move( CUserCmd* )
{
	auto_buy( );
	auto_revive( );
}

void f_misc::on_event( void* event, const char* name )
{
	if ( name && !std::strcmp( name, "round_prestart" ) )
		s_auto_buy_tries = 0;
	if ( !g_ctx.m_unloading )
		n_misc_impl::team_damage::on_event( event, name );
}

void f_misc::on_level_init( const char* map )
{
	std::string name = map ? map : "";
	if ( const auto slash = name.find_last_of( "/\\" ); slash != std::string::npos )
		name.erase( 0, slash + 1 );
	if ( const auto dot = name.rfind( '.' ); dot != std::string::npos )
		name.erase( dot );
	s_map = name;
	n_misc_impl::team_damage::reset( );
}

void f_misc::on_level_shutdown( ) { s_map.clear( ); }
