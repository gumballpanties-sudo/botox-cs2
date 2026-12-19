#include "../../menu/menu_deps.h"
#include "../../menu/names_pure.h"
#include "../features.h"
#include "misc.h"

#include <winhttp.h>
#pragma comment( lib, "winhttp.lib" )

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <random>
#include <thread>
#include <unordered_map>

/* custom names + bot names + player list: client side CBasePlayerController::m_iszPlayerName ( char[128] ) patched after the
   network update, real name kept per slot. server only re-sends it on change, so a write sticks until then. botox csgo
   patched GetPlayerInfo ( custom ) and the listen server's userinfo table ( bots ); both gone in cs2 */
namespace
{
	constexpr int k_name_size   = 128;
	constexpr size_t k_pool_want = 32;
	constexpr int k_colors       = 5;

	using n_misc_impl::field;

	struct fake_t {
		int m_original = 0, m_written = 0;
		bool m_set     = false;
	};

	enum e_fake { fake_ping, fake_rank, fake_wins, fake_color, fake_count };
	constexpr const char* k_fake_fields[ fake_count ] = { "m_iPing", "m_iCompetitiveRanking", "m_iCompetitiveWins", "m_iCompTeammateColor" };

	struct slot_t {
		CCSPlayerController* m_controller = nullptr;
		std::uint64_t m_xuid             = 0;
		bool m_bot                       = false;
		bool m_hltv                      = false;
		std::string m_real, m_written;

		bool m_assigned          = false;
		bool m_unflagged         = false;
		std::string m_bot_name   = { };
		int m_stats[ fake_count ] = { };
		fake_t m_fakes[ fake_count ];
	};

	slot_t s_slots[ 65 ];
	std::mt19937 s_rng{ std::random_device{ }( ) };
	std::atomic< int > s_generation{ 0 };
	std::string s_signature = "\x01";

	n_names::Cycle s_name_cycle, s_team_cycle, s_enemy_cycle, s_everyone_cycle;
	int s_round_kills = -1;

	/* menu reads, game thread writes */
	std::mutex s_snapshot_mutex;
	std::vector< menu_player_t > s_snapshot;
	std::uint64_t s_snapshot_xuid[ 65 ]{ };

	std::mutex s_saved_mutex;
	std::unordered_map< std::uint64_t, player_list_entry_t > s_saved;
	bool s_saved_loaded = false;

	struct profile_t {
		std::string m_name = { };
		int m_uses         = 0;
	};
	std::mutex s_pool_lock;
	std::vector< profile_t > s_pool;
	bool s_fetch_done = false;
	std::atomic< bool > s_fetching{ false };

	std::filesystem::path player_list_path( ) { return g_config.m_path / "player_list.txt"; }

	/* caller holds s_saved_mutex. "xuid revive ignore only[ custom name]" ( botox format, aim picks unused here ) */
	void saved_load( )
	{
		if ( s_saved_loaded )
			return;
		s_saved_loaded = true;

		FILE* file = nullptr;
		if ( _wfopen_s( &file, player_list_path( ).c_str( ), L"r" ) || !file )
			return;

		char line[ 256 ];
		while ( fgets( line, sizeof( line ), file ) ) {
			unsigned long long xuid = 0;
			int revive = 0, ignore = 0, only = 0, used = 0;
			if ( sscanf_s( line, "%llu %d %d %d%n", &xuid, &revive, &ignore, &only, &used ) != 4 || !xuid )
				continue;

			player_list_entry_t entry{ revive != 0 };
			const char* name = line + used;
			if ( *name == ' ' )
				++name;
			strncpy_s( entry.m_name, name, _TRUNCATE );
			entry.m_name[ strcspn( entry.m_name, "\r\n" ) ] = '\0';
			s_saved[ xuid ] = entry;
		}
		fclose( file );
	}

	int team_of( CCSPlayerController* controller ) { return controller ? reinterpret_cast< C_BaseEntity* >( controller )->GetTeamNum( ) : 0; }

	double now_seconds( ) { return GetTickCount64( ) / 1000.0; }

	/* fpsoverlay: the timer ticks a list only when it is read */
	const char* from_list( const std::string& fixed, bool cycle, std::uint32_t rows_var, std::uint32_t count_var, n_names::Cycle& c )
	{
		const auto& rows = GET_VARIABLE( rows_var, std::vector< std::string > );
		const int count  = std::clamp( GET_VARIABLE( count_var, int ), 0, ( std::min )( n_names::kMaxNames, static_cast< int >( rows.size( ) ) ) );

		if ( cycle && count > 0 && GET_VARIABLE( g_variables.m_name_trigger, int ) == 0 )
			n_names::Tick( c, count, now_seconds( ), GET_VARIABLE( g_variables.m_name_interval, float ) );

		return n_names::Choose( fixed.c_str( ), cycle, c, count, [ &rows ]( int i ) { return rows[ i ].c_str( ); } );
	}

	/* fpsoverlay GetStreamedPlayerName. nullptr / "" = real name */
	const char* streamed( int index, CCSPlayerController* local, int local_index )
	{
		if ( index == local_index )
			return GET_VARIABLE( g_variables.m_use_custom_username, bool )
			           ? from_list( GET_VARIABLE( g_variables.m_custom_username, std::string ), GET_VARIABLE( g_variables.m_enable_name_cycle, bool ),
			                        g_variables.m_name_cycle, g_variables.m_name_cycle_count, s_name_cycle )
			           : nullptr;

		switch ( GET_VARIABLE( g_variables.m_streamer_mode, int ) ) {
		case 1: {
			if ( local_index < 1 )
				return "player";
			const int local_team = team_of( local ), team = team_of( s_slots[ index ].m_controller );
			if ( local_team == 0 || team == 0 )
				return "player";
			if ( team == local_team )
				return from_list( GET_VARIABLE( g_variables.m_streamer_team_label, std::string ), GET_VARIABLE( g_variables.m_enable_team_label_cycle, bool ),
				                  g_variables.m_team_label_cycle, g_variables.m_team_label_cycle_count, s_team_cycle );
			return from_list( GET_VARIABLE( g_variables.m_streamer_enemy_label, std::string ), GET_VARIABLE( g_variables.m_enable_enemy_label_cycle, bool ),
			                  g_variables.m_enemy_label_cycle, g_variables.m_enemy_label_cycle_count, s_enemy_cycle );
		}
		case 2:
			return from_list( GET_VARIABLE( g_variables.m_streamer_everyone_label, std::string ), GET_VARIABLE( g_variables.m_enable_everyone_label_cycle, bool ),
			                  g_variables.m_everyone_label_cycle, g_variables.m_everyone_label_cycle_count, s_everyone_cycle );
		default:
			return nullptr;
		}
	}

	/* fpsoverlay GetPlayerName_Masked order: player list name, then streamer / custom name. empty = base name */
	std::string resolve( int index, CCSPlayerController* local, int local_index )
	{
		const auto& entry = g_player_list[ index ];
		if ( entry.m_name[ 0 ] )
			return std::string( entry.m_name, strnlen( entry.m_name, sizeof( entry.m_name ) ) );

		if ( !GET_VARIABLE( g_variables.m_use_custom_username, bool ) && GET_VARIABLE( g_variables.m_streamer_mode, int ) == 0 )
			return { };

		const char* name = streamed( index, local, local_index );
		return name ? name : "";
	}

	/* fpsoverlay h_FireEvent on-kill block */
	void on_kill( )
	{
		if ( GET_VARIABLE( g_variables.m_name_trigger, int ) != 1 )
			return;

		const auto count = []( std::uint32_t var ) { return std::clamp( GET_VARIABLE( var, int ), 0, n_names::kMaxNames ); };
		const int mode   = GET_VARIABLE( g_variables.m_streamer_mode, int );

		if ( GET_VARIABLE( g_variables.m_use_custom_username, bool ) && GET_VARIABLE( g_variables.m_enable_name_cycle, bool ) )
			n_names::Step( s_name_cycle, count( g_variables.m_name_cycle_count ) );
		if ( mode == 1 ) {
			if ( GET_VARIABLE( g_variables.m_enable_team_label_cycle, bool ) )
				n_names::Step( s_team_cycle, count( g_variables.m_team_label_cycle_count ) );
			if ( GET_VARIABLE( g_variables.m_enable_enemy_label_cycle, bool ) )
				n_names::Step( s_enemy_cycle, count( g_variables.m_enemy_label_cycle_count ) );
		}
		if ( mode == 2 && GET_VARIABLE( g_variables.m_enable_everyone_label_cycle, bool ) )
			n_names::Step( s_everyone_cycle, count( g_variables.m_everyone_label_cycle_count ) );
	}

	/* botox fired this on player_death attacker == you; cs2: your round kill counter going up */
	void watch_kills( CCSPlayerController* local )
	{
		void** services  = field< void* >( local, "CCSPlayerController", "m_pActionTrackingServices" );
		void* tracking   = services ? *services : nullptr;
		const int* kills = field< int >( tracking, "CCSPlayerController_ActionTrackingServices", "m_iNumRoundKills" );
		if ( !kills ) {
			s_round_kills = -1;
			return;
		}
		if ( s_round_kills >= 0 && *kills > s_round_kills )
			on_kill( );
		s_round_kills = *kills;
	}

	bool http_get_text( const wchar_t* host, const std::wstring& path, std::string& out )
	{
		out.clear( );
		bool ok         = false;
		HINTERNET session = WinHttpOpen( L"botox", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
		if ( !session )
			return false;
		WinHttpSetTimeouts( session, 3000, 3000, 3000, 3000 );

		HINTERNET connection = WinHttpConnect( session, host, INTERNET_DEFAULT_HTTPS_PORT, 0 );
		HINTERNET request    = connection ? WinHttpOpenRequest( connection, L"GET", path.c_str( ), nullptr, WINHTTP_NO_REFERER,
		                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE )
		                                  : nullptr;
		if ( request && WinHttpSendRequest( request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0 ) &&
		     WinHttpReceiveResponse( request, nullptr ) ) {
			char buffer[ 4096 ];
			DWORD read = 0;
			while ( out.size( ) < 512 * 1024 && WinHttpReadData( request, buffer, sizeof( buffer ), &read ) && read )
				out.append( buffer, read );
			ok = !out.empty( );
		}
		if ( request )
			WinHttpCloseHandle( request );
		if ( connection )
			WinHttpCloseHandle( connection );
		WinHttpCloseHandle( session );
		return ok;
	}

	void fetch_worker( )
	{
		constexpr std::uint64_t k_steam_id_base = 76561197960265728ull;
		std::mt19937 rng{ std::random_device{ }( ) };
		std::uniform_int_distribution< std::uint32_t > account( 20'000'000u, 420'000'000u );

		int failures = 0;
		for ( size_t attempt = 0; attempt < k_pool_want * 10 && failures < 6 && !g_ctx.m_unloading; ++attempt ) {
			{
				std::lock_guard< std::mutex > lock( s_pool_lock );
				if ( s_pool.size( ) >= k_pool_want )
					break;
			}

			const std::uint64_t xuid = k_steam_id_base + account( rng );
			std::string body;
			if ( !http_get_text( L"steamcommunity.com", std::format( L"/profiles/{}/?xml=1", xuid ), body ) ) {
				++failures;
				continue;
			}
			failures = 0;

			constexpr std::string_view tag = "<steamID><![CDATA[";
			const size_t begin             = body.find( tag );
			if ( begin == std::string::npos )
				continue;

			const size_t name_at = begin + tag.size( );
			const size_t end     = body.find( "]]>", name_at );
			if ( end == std::string::npos || end == name_at )
				continue;

			constexpr std::string_view default_avatar = "fef49e7fa7e1997310d705b2a6158ff8dc1cdfeb";
			const size_t icon_at                      = body.find( "<avatarIcon>" );
			if ( icon_at == std::string::npos || body.find( default_avatar, icon_at ) < body.find( "</avatarIcon>", icon_at ) )
				continue;

			std::lock_guard< std::mutex > lock( s_pool_lock );
			s_pool.push_back( { body.substr( name_at, ( std::min< size_t > )( end - name_at, k_name_size - 1 ) ) } );
		}

		{
			std::lock_guard< std::mutex > lock( s_pool_lock );
			s_fetch_done = true;
		}
		s_fetching = false;
	}

	void start_fetch( )
	{
		{
			std::lock_guard< std::mutex > lock( s_pool_lock );
			if ( s_fetch_done || s_pool.size( ) >= k_pool_want )
				return;
		}
		if ( g_ctx.m_unloading || s_fetching.exchange( true ) )
			return;
		std::thread( fetch_worker ).detach( );
	}

	/* false = nothing to hand out yet ( steam pool warming ) */
	bool make_name( std::string& out )
	{
		switch ( GET_VARIABLE( g_variables.m_bot_names_mode, int ) ) {
		case 1:
			out = GET_VARIABLE( g_variables.m_bot_names_same, std::string ).substr( 0, k_name_size - 1 );
			return true;
		case 2: {
			static constexpr char k_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
			std::uniform_int_distribution< int > pick( 0, static_cast< int >( sizeof( k_chars ) ) - 2 );
			const int length = std::clamp( GET_VARIABLE( g_variables.m_bot_names_length, int ), 1, 32 );
			out.clear( );
			for ( int i = 0; i < length; ++i )
				out += k_chars[ pick( s_rng ) ];
			return true;
		}
		case 3: {
			std::lock_guard< std::mutex > lock( s_pool_lock );
			profile_t* best = nullptr;
			for ( auto& entry : s_pool )
				if ( !best || entry.m_uses < best->m_uses )
					best = &entry;
			/* reuse a name only once nothing fresh is still coming */
			if ( !best || ( best->m_uses && !s_fetch_done ) )
				return false;
			++best->m_uses;
			out = best->m_name;
			return true;
		}
		default:
			out.clear( );
			return true;
		}
	}

	void roll_stats( slot_t& slot )
	{
		const auto pick = []( int low, int high ) { return std::uniform_int_distribution< int >( low, high )( s_rng ); };
		slot.m_stats[ fake_ping ]  = pick( 17, 155 );
		slot.m_stats[ fake_rank ]  = pick( 1, 18 );
		slot.m_stats[ fake_wins ]  = pick( 10, 600 );
		slot.m_stats[ fake_color ] = pick( 0, k_colors - 1 );
	}

	/* true = the field changed ( the ui needs a refresh ) */
	bool fake_int( int* value, fake_t& fake, bool on, int want )
	{
		if ( !value )
			return false;
		const int before = *value;
		if ( !on ) {
			if ( fake.m_set && *value == fake.m_written )
				*value = fake.m_original;
			fake.m_set = false;
			return *value != before;
		}
		if ( !fake.m_set || *value != fake.m_written )
			fake.m_original = *value;
		*value         = want;
		fake.m_written = want;
		fake.m_set     = true;
		return want != before;
	}

	/* clan getter ( client 0x18088a210 ) shows "#SFUI_scoreboard_lbl_bot" when controller m_fFlags has bit 8 ( cs2 FL_FAKECLIENT,
	   not structs.h 1 << 9 ) = the "BOT" before bot names in scoreboard / killfeed. csgo cleared userinfo fakeplayer the same way */
	constexpr std::uint32_t k_fake_client = 1u << 8;

	bool fake_flag( slot_t& slot, bool on )
	{
		std::uint32_t* flags = field< std::uint32_t >( slot.m_controller, "C_BaseEntity", "m_fFlags" );
		if ( !flags )
			return false;
		if ( on && ( *flags & k_fake_client ) ) {
			*flags &= ~k_fake_client;
			slot.m_unflagged = true;
			return true;
		}
		if ( !on && slot.m_unflagged ) {
			slot.m_unflagged = false;
			if ( !( *flags & k_fake_client ) ) {
				*flags |= k_fake_client;
				return true;
			}
		}
		return false;
	}

	char* name_field( CCSPlayerController* controller ) { return field< char >( controller, "CBasePlayerController", "m_iszPlayerName" ); }

	/* controller name rebuild ( client 0x18089f020 ): m_iszPlayerName -> sanitize -> m_sSanitizedPlayerName ( what scoreboard,
	   killfeed, nametags show ) + m_bIsPlayerNameDirty ( ui refresh ). the game runs it on a network name change and in its
	   refresh-all loop ( 0x18089ea67 ), so a bare m_iszPlayerName write never reached the screen */
	using fn_rebuild_t = void( __fastcall* )( void* );

	fn_rebuild_t rebuild_fn( )
	{
		static const auto fn = [ ] {
			const auto found = reinterpret_cast< fn_rebuild_t >( Utils::Memory::SignatureScan(
				"client.dll", "48 89 5C 24 18 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 30 FB FF FF 48 81 EC D0 05 00 00 44 8B A9 F4 03 00 00" ) );
			MESSAGE_INFO( "[f_misc] names: rebuild %p ( null = names stay network only )", reinterpret_cast< void* >( found ) );
			return found;
		}( );
		return fn;
	}

	void seh_rebuild( const fn_rebuild_t fn, void* controller )
	{
		__try {
			fn( controller );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* ui event "player_name" ( client 0x180dba130, ( unused, slot ) ): what the controller's OnDataChanged ( vtable[11] 0x1808a0c30 )
	   fires when m_bIsPlayerNameDirty is set. without it the scoreboard kept old names / pings / ranks until that bot's next network
	   update ( = it killed you ) */
	using fn_notify_t = void( __fastcall* )( void*, int );

	fn_notify_t notify_fn( )
	{
		static const auto fn = [ ] {
			const auto found = reinterpret_cast< fn_notify_t >( Utils::Memory::SignatureScan(
				"client.dll", "40 53 48 83 EC 30 48 8B 0D ? ? ? ? 8B DA 48 8B 01 FF 90 98 00 00 00 44 8B C3 48 8D 54 24 20 48 8B 08 C7 44 24 20 1D FD 03 17" ) );
			MESSAGE_INFO( "[f_misc] names: player_name notify %p", reinterpret_cast< void* >( found ) );
			return found;
		}( );
		return fn;
	}

	void seh_notify( const fn_notify_t fn, const int slot )
	{
		__try {
			fn( nullptr, slot );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void write_name( CCSPlayerController* controller, char* name, const std::string& text )
	{
		std::memset( name, 0, k_name_size );
		std::memcpy( name, text.data( ), ( std::min )( text.size( ), static_cast< size_t >( k_name_size - 1 ) ) );
		if ( const fn_rebuild_t fn = rebuild_fn( ) )
			seh_rebuild( fn, controller );
	}

	void restore_slot( int index )
	{
		slot_t& slot = s_slots[ index ];
		if ( slot.m_controller && n_misc_impl::controller( index ) == slot.m_controller ) {
			if ( char* name = name_field( slot.m_controller ); name && slot.m_written == name && slot.m_written != slot.m_real )
				write_name( slot.m_controller, name, slot.m_real );
			for ( int f = 0; f < fake_count; f++ )
				fake_int( field< int >( slot.m_controller, "CCSPlayerController", k_fake_fields[ f ] ), slot.m_fakes[ f ], false, 0 );
			fake_flag( slot, false );
			n_misc_impl::player_ui_refresh( index - 1 );
		}
		slot = { };
	}
}

void n_misc_impl::names_frame( )
{
	/* demo: never your custom name on the player you watch */
	CCSPlayerController* const local = C_CSPlayerPawn::DemoWatchMode( ) ? nullptr : CCSPlayerController::GetLocalPlayer( );
	int local_index                  = 0;

	const bool bot_names = GET_VARIABLE( g_variables.m_bot_names, bool );
	if ( bot_names && GET_VARIABLE( g_variables.m_bot_names_mode, int ) == 3 )
		start_fetch( );

	const std::string signature = std::format( "{}|{}|{}|{}", GET_VARIABLE( g_variables.m_bot_names_mode, int ),
	                                           GET_VARIABLE( g_variables.m_bot_names_same, std::string ),
	                                           GET_VARIABLE( g_variables.m_bot_names_length, int ), s_generation.load( ) );
	const bool reroll = signature != s_signature;
	s_signature       = signature;

	/* pass 1: identity, real names, saved picks */
	for ( int i = 1; i <= 64; i++ ) {
		CCSPlayerController* const ctrl = controller( i );
		slot_t& slot                    = s_slots[ i ];
		if ( !ctrl ) {
			if ( slot.m_controller ) {
				slot               = { };
				g_player_list[ i ] = { };
			}
			continue;
		}

		const std::uint64_t* xuid = field< std::uint64_t >( ctrl, "CBasePlayerController", "m_steamID" );
		const bool* hltv          = field< bool >( ctrl, "CBasePlayerController", "m_bIsHLTV" );
		const std::uint64_t id    = xuid ? *xuid : 0;
		if ( ctrl != slot.m_controller || id != slot.m_xuid ) {
			slot              = { };
			slot.m_controller = ctrl;
			slot.m_xuid       = id;
			slot.m_hltv       = hltv && *hltv;
			slot.m_bot        = !id && !slot.m_hltv;
			roll_stats( slot );

			player_list_entry_t entry{ };
			if ( id ) {
				std::lock_guard lock( s_saved_mutex );
				saved_load( );
				if ( const auto it = s_saved.find( id ); it != s_saved.end( ) )
					entry = it->second;
			}
			g_player_list[ i ] = entry;
		}
		if ( reroll )
			slot.m_assigned = false;
		if ( ctrl == local )
			local_index = i;

		if ( const char* name = name_field( ctrl ) ) {
			const std::string current( name, strnlen( name, k_name_size ) );
			if ( current != slot.m_written )
				slot.m_real = current;
		}
	}

	watch_kills( local );

	const bool want_ping    = bot_names && GET_VARIABLE( g_variables.m_bot_names_ping, bool );
	const bool want_profile = bot_names && GET_VARIABLE( g_variables.m_bot_names_profile, bool );
	const bool want_color   = bot_names && GET_VARIABLE( g_variables.m_bot_names_colors, bool );
	const bool want_unbot   = bot_names && GET_VARIABLE( g_variables.m_bot_names_no_prefix, bool );

	std::vector< menu_player_t > snapshot;
	std::uint64_t snapshot_xuid[ 65 ]{ };
	bool ui_dirty[ 65 ]{ };

	/* pass 2: names + bot stats */
	for ( int i = 1; i <= 64; i++ ) {
		slot_t& slot = s_slots[ i ];
		if ( !slot.m_controller )
			continue;

		if ( slot.m_bot && bot_names && !slot.m_assigned )
			slot.m_assigned = make_name( slot.m_bot_name );

		const std::string base = slot.m_bot && bot_names && slot.m_assigned && !slot.m_bot_name.empty( ) ? slot.m_bot_name : slot.m_real;
		const std::string custom = resolve( i, local, local_index );
		const std::string& want  = custom.empty( ) ? base : custom;

		if ( char* name = name_field( slot.m_controller ) ) {
			if ( want != std::string( name, strnlen( name, k_name_size ) ) ) {
				write_name( slot.m_controller, name, want );
				ui_dirty[ i ] = true;
			}
			slot.m_written = want.substr( 0, k_name_size - 1 );
		}

		for ( int f = 0; f < fake_count; f++ ) {
			if ( f == fake_color )
				continue;
			const bool on = slot.m_bot && ( f == fake_ping ? want_ping : want_profile );
			ui_dirty[ i ] |= fake_int( field< int >( slot.m_controller, "CCSPlayerController", k_fake_fields[ f ] ), slot.m_fakes[ f ], on, slot.m_stats[ f ] );
		}
		ui_dirty[ i ] |= fake_flag( slot, slot.m_bot && want_unbot );

		if ( slot.m_hltv )
			continue;
		const int team = team_of( slot.m_controller );
		snapshot.push_back( { i, base, team, slot.m_bot, i == local_index } );
		snapshot_xuid[ i ] = slot.m_xuid;
	}

	/* value = bot's rolled preference; first free color on its team from there, humans keep theirs. lower slots resolve first */
	for ( int i = 1; i <= 64; i++ ) {
		slot_t& slot = s_slots[ i ];
		int* color   = field< int >( slot.m_controller, "CCSPlayerController", "m_iCompTeammateColor" );
		if ( !slot.m_controller || !color )
			continue;
		if ( !slot.m_bot || !want_color ) {
			ui_dirty[ i ] |= fake_int( color, slot.m_fakes[ fake_color ], false, 0 );
			continue;
		}

		const int team        = team_of( slot.m_controller );
		bool used[ k_colors ] = { };
		for ( int other = 1; other <= 64; other++ ) {
			const slot_t& them = s_slots[ other ];
			if ( other == i || !them.m_controller || team_of( them.m_controller ) != team || ( other > i && them.m_bot ) )
				continue;
			if ( const int* value = field< int >( them.m_controller, "CCSPlayerController", "m_iCompTeammateColor" ); value && *value >= 0 && *value < k_colors )
				used[ *value ] = true;
		}

		int pick = -1;
		for ( int step = 0; step < k_colors && pick < 0; ++step )
			if ( const int c = ( slot.m_stats[ fake_color ] + step ) % k_colors; !used[ c ] )
				pick = c;
		ui_dirty[ i ] |= fake_int( color, slot.m_fakes[ fake_color ], true, pick );
	}

	if ( const fn_notify_t notify = notify_fn( ) )
		for ( int i = 1; i <= 64; i++ )
			if ( ui_dirty[ i ] )
				seh_notify( notify, i - 1 );

	std::scoped_lock lock( s_snapshot_mutex );
	s_snapshot.swap( snapshot );
	std::memcpy( s_snapshot_xuid, snapshot_xuid, sizeof( s_snapshot_xuid ) );
}

void n_misc_impl::player_ui_refresh( const int slot )
{
	if ( const fn_notify_t notify = notify_fn( ); notify && slot >= 0 && slot < 64 )
		seh_notify( notify, slot );
}

void n_misc_impl::names_restore( )
{
	for ( int i = 1; i <= 64; i++ )
		restore_slot( i );
	std::scoped_lock lock( s_snapshot_mutex );
	s_snapshot.clear( );
}

void n_misc_impl::names_shutdown( )
{
	/* fetch thread runs our code: never unmap under it ( one request <= ~12 s ) */
	while ( s_fetching )
		Sleep( 20 );
}

bool n_misc_impl::player_list_revive( const int index )
{
	return index >= 1 && index <= 64 && s_slots[ index ].m_controller && g_player_list[ index ].m_revive;
}

std::vector< menu_player_t > menu_players( )
{
	std::scoped_lock lock( s_snapshot_mutex );
	return s_snapshot;
}

/* render thread ( menu ): bots have no xuid = not saved */
void player_list_save( const menu_player_t& player )
{
	const int index = player.m_index;
	if ( index < 1 || index > 64 )
		return;

	std::uint64_t xuid = 0;
	{
		std::scoped_lock lock( s_snapshot_mutex );
		xuid = s_snapshot_xuid[ index ];
	}
	if ( !xuid )
		return;

	std::lock_guard lock( s_saved_mutex );
	saved_load( );

	const auto& entry = g_player_list[ index ];
	if ( entry.m_revive || entry.m_name[ 0 ] )
		s_saved[ xuid ] = entry;
	else
		s_saved.erase( xuid );

	std::error_code error;
	std::filesystem::create_directories( g_config.m_path, error );

	FILE* file = nullptr;
	if ( _wfopen_s( &file, player_list_path( ).c_str( ), L"w" ) || !file )
		return;
	for ( const auto& [ id, picks ] : s_saved )
		fprintf( file, "%llu %d 0 0 %s\n", static_cast< unsigned long long >( id ), picks.m_revive ? 1 : 0, picks.m_name );
	fclose( file );
}

void bot_names_randomize( )
{
	++s_generation;

	if ( GET_VARIABLE( g_variables.m_bot_names_mode, int ) == 3 && !s_fetching ) {
		std::lock_guard< std::mutex > lock( s_pool_lock );
		s_pool.clear( );
		s_fetch_done = false;
	}
}

std::string bot_names_status( )
{
	std::lock_guard< std::mutex > lock( s_pool_lock );
	if ( s_fetching )
		return std::format( "fetching steam names... {}/{}", s_pool.size( ), k_pool_want );
	if ( s_fetch_done && s_pool.empty( ) )
		return "steam unreachable, randomize to retry";
	return std::format( "{} steam names", s_pool.size( ) );
}
