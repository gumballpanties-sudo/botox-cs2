#include "net.h"

/* botox network transport ( voice-message carrier ) is BLOCKED on CS2: this project exposes no net channel
   ( CEngineClient has only IsInGame/IsConnected ), no SendNetMsg / CNetMessagePB construct, and the two
   hooks it needs ( incoming svc_VoiceData, outgoing SendNetMsg ) live in core/hooks ( lead-owned, absent ).
   See offsets_f_extras.md + report. So m_users stays 0 and no peer typing is ever received. */

namespace
{
	/* g_region_lock: paint thread vs eject thread. "?" = unknown ( a reinject after a connected eject ): first offline frame writes */
	std::mutex g_region_lock;
	std::string g_region_applied{ "?" }, g_region_logged{ };
	double g_region_retry = 0.0;
	bool g_region_stopped = false;

	/* steamnetworkingsockets.dll ISteamNetworkingUtils vt[16] SetConfigValue ( vt[17] GetConfigValue ), RE'd 12-06.
	   29 = SDRClient_ForceRelayCluster, scope 1 = global, type 4 = string. SteamDatagramClientThinker::Think diffs the value
	   against its last applied copy and re-applies relays itself */
	bool set_relay_cluster( const char* code )
	{
		using get_utils_fn  = void* ( * )( );
		using set_config_fn = bool( __fastcall* )( void*, int, int, std::intptr_t, int, const void* );
		const HMODULE module = GetModuleHandleA( "steamnetworkingsockets.dll" );
		const auto get_utils = module ? reinterpret_cast< get_utils_fn >( GetProcAddress( module, "SteamNetworkingUtils_LibV4" ) ) : nullptr;
		if ( !get_utils )
			return false;
		__try {
			void* const utils = get_utils( );
			return utils && ( *reinterpret_cast< set_config_fn** >( utils ) )[ 16 ]( utils, 29, 1, 0, 4, code );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool connected( ) { return Interfaces::pEngineClient && Interfaces::pEngineClient->IsConnected( ); }

	/* a relay switch under a live connection could drop it: only while not connected */
	void region_frame( )
	{
		const int index  = GET_VARIABLE( g_variables.m_force_region_index, int );
		const char* want = GET_VARIABLE( g_variables.m_force_region, bool ) && index >= 0 && index < k_force_region_count ? k_force_regions[ index ].m_code : "";
		std::lock_guard lock( g_region_lock );
		if ( g_region_stopped || g_region_applied == want || connected( ) || n_extras::now( ) < g_region_retry )
			return;
		g_region_retry = n_extras::now( ) + 1.0;
		const bool ok  = set_relay_cluster( want );
		const std::string line = std::string( *want ? want : "default" ) + ( ok ? " set" : " FAILED ( SetConfigValue )" );
		if ( line != g_region_logged ) {
			g_region_logged = line;
			n_extras::log( "force region %s", line.c_str( ) );
		}
		if ( ok )
			g_region_applied = want;
	}
}

void n_extras_net::setup( )
{
	n_extras::log( "botox network transport unavailable on CS2 ( no net channel / send path ) - feature off, see report" );
	g_botox_net.m_users.store( 0, std::memory_order_relaxed );
}

void n_extras_net::shutdown( )
{
	bubbles_reset( );
	g_botox_net.m_users.store( 0, std::memory_order_relaxed );
	std::lock_guard lock( g_region_lock );
	g_region_stopped = true;
	if ( g_region_applied.empty( ) || g_region_applied == "?" )
		return;
	if ( connected( ) )
		n_extras::log( "force region %s left on: connected at eject, next inject clears it once offline", g_region_applied.c_str( ) );
	else if ( set_relay_cluster( "" ) )
		g_region_applied.clear( );
}

void n_extras_net::on_frame_stage( int ) { }
void n_extras_net::on_override_view( CViewSetup* ) { }

void n_extras_net::on_paint( )
{
	if ( g_ctx.m_unloading )
		return;
	region_frame( );
	bubbles_paint( );
}

void n_extras_net::on_render( ImDrawList* list ) { bubbles_render( list ); }
void n_extras_net::on_create_move( CUserCmd* ) { }
void n_extras_net::on_event( void*, const char* ) { }
void n_extras_net::on_level_init( const char* ) { }
void n_extras_net::on_level_shutdown( ) { bubbles_reset( ); }

bool n_extras_net::local_typing( )
{
	/* BLOCKED: csgo read the messagemode keybind ( engine key-binding lookup ) + cl_mouseenable; neither is
	   wired in this project and there is no verified CS2 chat-open signal. No guessing -> always off. */
	return false;
}

bool botox_net_typing( int )
{
	/* no transport -> no peer ever reports typing */
	return false;
}
