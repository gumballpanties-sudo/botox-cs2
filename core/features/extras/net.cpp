#include "net.h"

/* botox network transport ( voice-message carrier ) is BLOCKED on CS2: this project exposes no net channel
   ( CEngineClient has only IsInGame/IsConnected ), no SendNetMsg / CNetMessagePB construct, and the two
   hooks it needs ( incoming svc_VoiceData, outgoing SendNetMsg ) live in core/hooks ( lead-owned, absent ).
   See offsets_f_extras.md + report. So m_users stays 0 and no peer typing is ever received. */

void n_extras_net::setup( )
{
	n_extras::log( "botox network transport unavailable on CS2 ( no net channel / send path ) - feature off, see report" );
	g_botox_net.m_users.store( 0, std::memory_order_relaxed );
}

void n_extras_net::shutdown( )
{
	bubbles_reset( );
	g_botox_net.m_users.store( 0, std::memory_order_relaxed );
}

void n_extras_net::on_frame_stage( int ) { }
void n_extras_net::on_override_view( CViewSetup* ) { }

void n_extras_net::on_paint( )
{
	if ( g_ctx.m_unloading )
		return;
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
