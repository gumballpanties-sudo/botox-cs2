#include "../../menu/menu_deps.h"
#include "../features.h"
#include "misc.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <fstream>

/* misc > servers: steam master list for the running app ( steam.inf appID ) + PatchVersion; every steam call on the game
   thread, menu only reads snapshots. steam_api64 flat exports, 1.42.0.1 */
using n_server_browser::server_t;

namespace
{
	using request_t = void*;

	struct key_value_t {
		char m_key[ 256 ];
		char m_value[ 256 ];
	};

	/* matchmakingtypes.h gameserveritem_t, default packing */
	struct server_item_t {
		std::uint16_t m_connection_port, m_query_port;
		std::uint32_t m_ip;
		int m_ping;
		bool m_had_response, m_do_not_refresh;
		char m_game_dir[ 32 ], m_map[ 32 ], m_description[ 64 ];
		std::uint32_t m_app_id;
		int m_players, m_max_players, m_bots;
		bool m_password, m_secure;
		std::uint32_t m_last_played;
		int m_server_version;
		char m_name[ 64 ];
		char m_tags[ 128 ];
	};
	static_assert( offsetof( server_item_t, m_app_id ) == 144 && offsetof( server_item_t, m_password ) == 160 && offsetof( server_item_t, m_name ) == 172 );

	/* ISteamMatchmakingServerListResponse: vtable order fixed by the steamworks abi */
	struct list_response_t {
		virtual void ServerResponded( request_t request, int index );
		virtual void ServerFailedToRespond( request_t, int ) { }
		virtual void RefreshComplete( request_t, int );
	};

	struct steam_t {
		void* m_servers = nullptr;
		request_t( __cdecl* m_request_internet )( void*, std::uint32_t, key_value_t**, std::uint32_t, list_response_t* ) = nullptr;
		server_item_t*( __cdecl* m_details )( void*, request_t, int )                                                  = nullptr;
		void( __cdecl* m_release )( void*, request_t )                                                                  = nullptr;
	};

	steam_t& steam( )
	{
		static steam_t s{ };
		static bool tried = false;
		if ( tried )
			return s;
		tried = true;

		const HMODULE module = GetModuleHandleA( "steam_api64.dll" );
		if ( !module )
			return s;

		const auto accessor = reinterpret_cast< void*( __cdecl* )( ) >( GetProcAddress( module, "SteamAPI_SteamMatchmakingServers_v002" ) );
		s.m_request_internet = reinterpret_cast< decltype( s.m_request_internet ) >(
			GetProcAddress( module, "SteamAPI_ISteamMatchmakingServers_RequestInternetServerList" ) );
		s.m_details = reinterpret_cast< decltype( s.m_details ) >( GetProcAddress( module, "SteamAPI_ISteamMatchmakingServers_GetServerDetails" ) );
		s.m_release = reinterpret_cast< decltype( s.m_release ) >( GetProcAddress( module, "SteamAPI_ISteamMatchmakingServers_ReleaseRequest" ) );
		if ( accessor && s.m_request_internet && s.m_details && s.m_release )
			s.m_servers = accessor( );
		return s;
	}

	/* game\csgo\steam.inf next to bin\win64\client.dll's game dir */
	std::string steam_inf( const char* key )
	{
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) )
			return { };

		std::string dir = path;
		for ( int up = 0; up < 3; up++ )
			dir.erase( dir.find_last_of( "\\/" ) );

		const std::string prefix = std::string( key ) + "=";
		std::ifstream file( dir + "\\steam.inf" );
		for ( std::string line; std::getline( file, line ); ) {
			if ( line.rfind( prefix, 0 ) != 0 )
				continue;
			line.erase( 0, prefix.size( ) );
			line.erase( line.find_last_not_of( " \t\r" ) + 1 );
			return line;
		}
		return { };
	}

	/* -insecure is mandatory ( entry gate ): vac servers never joinable */
	bool secure_allowed( ) { return !std::strstr( GetCommandLineA( ), "-insecure" ); }

	bool is_cybershoke( std::string name )
	{
		std::transform( name.begin( ), name.end( ), name.begin( ), []( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		return name.find( "cybershoke" ) != std::string::npos;
	}

	std::mutex s_mutex;
	std::vector< server_t > s_servers;
	n_server_browser::status_t s_status;
	unsigned s_generation = 1;
	int s_pending         = 0;
	std::string s_join;
	std::atomic< bool > s_finished{ false };
	std::vector< request_t > s_requests; /* game thread only */

	void add( const server_t& server )
	{
		std::scoped_lock lock( s_mutex );
		s_servers.push_back( server );
		s_generation++;
	}

	void finished( )
	{
		std::scoped_lock lock( s_mutex );
		if ( s_pending > 0 && --s_pending == 0 ) {
			s_status.m_refreshing = false;
			s_finished            = true;
		}
		s_generation++;
	}

	void list_response_t::ServerResponded( request_t request, int index )
	{
		const steam_t& api              = steam( );
		const server_item_t* const item = api.m_servers ? api.m_details( api.m_servers, request, index ) : nullptr;
		if ( !item )
			return;

		server_t server;
		server.m_address = std::format( "{}.{}.{}.{}:{}", item->m_ip >> 24, item->m_ip >> 16 & 0xFF, item->m_ip >> 8 & 0xFF, item->m_ip & 0xFF,
		                                item->m_connection_port );

		/* cybershoke pads hostnames with tabs */
		const std::string name( item->m_name, strnlen( item->m_name, sizeof( item->m_name ) ) );
		const std::size_t first = name.find_first_not_of( " \t\r\n" );
		server.m_name = first == std::string::npos ? server.m_address : name.substr( first, name.find_last_not_of( " \t\r\n" ) - first + 1 );

		server.m_map         = std::string( item->m_map, strnlen( item->m_map, sizeof( item->m_map ) ) );
		server.m_players     = item->m_players;
		server.m_max_players = item->m_max_players;
		server.m_bots        = item->m_bots;
		server.m_ping        = item->m_ping;
		server.m_password    = item->m_password;
		server.m_secure      = item->m_secure;
		server.m_cybershoke  = is_cybershoke( server.m_name );
		add( server );
	}

	void list_response_t::RefreshComplete( request_t, int ) { finished( ); }

	list_response_t s_response;

	void release( )
	{
		if ( s_requests.empty( ) )
			return;

		const steam_t& api = steam( );
		for ( request_t request : s_requests )
			if ( api.m_servers )
				api.m_release( api.m_servers, request ); /* also cancels a running refresh, no more callbacks after */
		s_requests.clear( );

		std::scoped_lock lock( s_mutex );
		s_pending = 0;
		if ( s_status.m_refreshing ) {
			s_status.m_refreshing = false;
			s_generation++;
		}
	}

	void start( )
	{
		release( );
		s_finished = false;

		const steam_t& api        = steam( );
		const std::string app     = steam_inf( "appID" );
		const std::uint32_t app_id = static_cast< std::uint32_t >( std::strtoul( app.c_str( ), nullptr, 10 ) );

		n_server_browser::status_t status;
		status.m_secure_allowed = secure_allowed( );
		status.m_no_steam       = !api.m_servers || !app_id;
		status.m_refreshing     = !status.m_no_steam;

		{
			std::scoped_lock lock( s_mutex );
			s_servers.clear( );
			s_status  = status;
			s_pending = status.m_no_steam ? 0 : 1;
			s_generation++;
		}
		if ( status.m_no_steam )
			return;

		/* ponytail: one internet list, no paging; a steam cap on huge lists drops servers past it */
		const std::string version = steam_inf( "PatchVersion" );
		std::vector< key_value_t > filters;
		if ( !version.empty( ) ) {
			key_value_t& filter = filters.emplace_back( );
			strncpy_s( filter.m_key, "version_match", _TRUNCATE );
			strncpy_s( filter.m_value, version.c_str( ), _TRUNCATE );
		}

		/* steam wants &pointer to one contiguous array */
		key_value_t* list = filters.data( );
		if ( request_t request = api.m_request_internet( api.m_servers, app_id, &list, static_cast< std::uint32_t >( filters.size( ) ), &s_response ) )
			s_requests.push_back( request );
		else {
			finished( );
			std::scoped_lock lock( s_mutex );
			s_status.m_no_steam = true;
			s_generation++;
		}
	}
}

void n_misc_impl::server_browser_frame( )
{
	if ( g_server_browser.m_want_refresh.exchange( false ) )
		start( );
	else if ( !s_requests.empty( ) && s_finished.exchange( false ) )
		release( );

	const bool allowed = secure_allowed( );
	std::string join;
	{
		std::scoped_lock lock( s_mutex );
		join.swap( s_join );
		if ( allowed != s_status.m_secure_allowed ) {
			s_status.m_secure_allowed = allowed;
			s_generation++;
		}
	}
	if ( !join.empty( ) )
		n_misc_impl::exec_now( ( "connect " + join ).c_str( ) );
}

void n_misc_impl::server_browser_release( )
{
	g_server_browser.m_want_refresh = false;
	release( );
}

void n_server_browser::impl_t::join( const std::string& address )
{
	std::scoped_lock lock( s_mutex );
	s_join = address;
}

bool n_server_browser::impl_t::snapshot( std::vector< server_t >& out, status_t& status, unsigned& generation )
{
	std::scoped_lock lock( s_mutex );
	if ( generation == s_generation )
		return false;

	out        = s_servers;
	status     = s_status;
	generation = s_generation;
	return true;
}
