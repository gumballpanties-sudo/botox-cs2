#include "extras.h"
#include "media.h"
#include "../misc/misc.h"

#include <cstring>
#include <format>

/* cs2 has no client clan tag path ( no cl_clanid / SetClanTag, m_szClan is server-set from the GC ): the tag rides the
   player name as "<tag> <name>" through `setinfo name`, like velocity-cs2 */
namespace
{
	/* "name" convar flags ( CConVar +0x30 ): setinfo handler engine2 0x180100fd0 needs USERINFO ( 1 << 9 ), refuses on 1 << 10 */
	constexpr std::uint32_t k_flag_protected = 1u << 5, k_flag_userinfo = 1u << 9, k_flag_restricted = 1u << 10;

	CConVar* s_name_convar = nullptr;
	std::uint32_t s_flags_original = 0;
	bool s_flags_changed           = false;
	double s_flags_restore_at      = 0.0;

	bool s_active = false;
	std::string s_original{ }, s_last_sent{ };
	double s_last_send     = -100.0;
	double s_min_interval  = 0.5;
	bool s_echo_checked    = true;
	int s_misses           = 0;
	bool s_echo_ok_logged  = false;
	std::atomic< bool > s_restore_done{ false };

	int stage                   = 0;
	double last_step            = 0.0;
	std::string last_base{ };
	std::string song_key{ };
	int song_stage              = 0;
	double song_step            = 0.0;

	std::vector< std::string > split( const std::string& text )
	{
		std::vector< std::string > chars;
		for ( size_t i = 0; i < text.size( ); ) {
			size_t n = 1;
			while ( i + n < text.size( ) && ( static_cast< unsigned char >( text[ i + n ] ) & 0xC0 ) == 0x80 )
				n++;
			chars.push_back( text.substr( i, n ) );
			i += n;
		}
		return chars;
	}

	std::string join( const std::vector< std::string >& chars, size_t from, const size_t to )
	{
		std::string out;
		for ( ; from < to; from++ )
			out += chars[ from ];
		return out;
	}

	/* botox csgo misc.cpp update_clantag animations, 1:1 */
	std::string current_tag( const double time )
	{
		std::string base = g_utilities.truncate_utf8( n_misc::clantag_clean( GET_VARIABLE( g_variables.m_clantag_text, std::string ) ), 64 );
		if ( base.empty( ) )
			base = "botox";

		if ( base != last_base ) {
			stage     = 0;
			last_step = 0.0;
			last_base = base;
		}

		const int anim = GET_VARIABLE( g_variables.m_clantag_animation, int );
		float speed    = GET_VARIABLE( g_variables.m_clantag_speed, float );
		if ( speed < 0.1f )
			speed = 0.1f;

		std::string tag;
		const std::string song_title =
			anim == 4 && extras_media_has_media( ) ? g_utilities.truncate_utf8( n_misc::clantag_clean( extras_media_title( ) ), 96 ) : std::string{ };

		if ( anim == 4 && !song_title.empty( ) ) {
			constexpr int k_window_bytes = 14;
			const std::string artist     = g_utilities.truncate_utf8( n_misc::clantag_clean( extras_media_artist( ) ), 96 );

			std::vector< std::string > chars;
			std::vector< std::pair< int, int > > parts;
			const auto push = [ & ]( const std::string& text ) {
				for ( size_t i = 0; i < text.size( ); ) {
					size_t n = 1;
					while ( i + n < text.size( ) && ( static_cast< unsigned char >( text[ i + n ] ) & 0xC0 ) == 0x80 )
						n++;
					chars.push_back( static_cast< unsigned char >( text[ i ] ) < 0x20 ? " " : text.substr( i, n ) );
					i += n;
				}
			};
			const auto push_part = [ & ]( const std::string& text, const char* gap ) {
				const int start = static_cast< int >( chars.size( ) );
				push( text );
				parts.emplace_back( start, static_cast< int >( chars.size( ) ) );
				push( gap );
			};

			push_part( song_title, artist.empty( ) ? "   " : " - " );
			if ( !artist.empty( ) )
				push_part( artist, " - " );

			const int count = static_cast< int >( chars.size( ) );
			int widest      = 0;
			for ( const auto& [ start, end ] : parts )
				widest = ( std::max )( widest, end - start );

			const auto window = [ & ]( const int at ) {
				int length = 0, bytes = 0;
				while ( length < widest && bytes + static_cast< int >( chars[ ( at + length ) % count ].size( ) ) <= k_window_bytes )
					bytes += static_cast< int >( chars[ ( at + length++ ) % count ].size( ) );
				return length;
			};

			const std::string key = song_title + '\n' + artist;
			if ( key != song_key ) {
				song_key   = key;
				song_stage = 0;
				song_step  = time;
			}

			if ( artist.empty( ) && window( 0 ) >= parts[ 0 ].second )
				tag = song_title;
			else {
				song_stage %= count;

				bool pause = false;
				for ( const auto& [ start, end ] : parts ) {
					int at = start;
					while ( at + window( at ) < end )
						at++;
					pause |= at == song_stage;
				}

				if ( time - song_step >= speed + ( pause ? 1.0 : 0.0 ) ) {
					song_step  = time;
					song_stage = ( song_stage + 1 ) % count;
				}

				const int length = window( song_stage );
				for ( int i = 0; i < length; i++ )
					tag += chars[ ( song_stage + i ) % count ];
			}
		} else if ( anim == 4 )
			tag = base;
		else if ( anim == 3 ) {
			auto frames = n_misc::parse_clantag_frames( GET_VARIABLE( g_variables.m_clantag_frames, std::string ), speed );
			std::erase_if( frames, []( const n_misc::clantag_frame_t& frame ) { return frame.m_text.empty( ); } );

			if ( frames.empty( ) )
				tag = base;
			else {
				const int frame_count = static_cast< int >( frames.size( ) );
				stage %= frame_count;
				if ( time - last_step >= frames[ stage ].m_hold ) {
					last_step = time;
					stage     = ( stage + 1 ) % frame_count;
				}
				tag = frames[ stage ].m_text;
			}
		} else if ( anim == 2 ) {
			const auto chars      = split( base );
			const int loop_length = static_cast< int >( chars.size( ) );

			stage %= loop_length;
			if ( time - last_step >= speed ) {
				last_step = time;
				stage     = ( stage + 1 ) % loop_length;
			}
			tag = join( chars, stage, loop_length ) + join( chars, 0, stage );
		} else if ( anim == 1 ) {
			const auto chars           = split( g_utilities.truncate_utf8( base, n_misc::k_clantag_bytes ) );
			const int text_length      = static_cast< int >( chars.size( ) );
			const int typing_end_stage = text_length - 1;
			const int pause_stage      = typing_end_stage + 1;
			const int delete_end_stage = pause_stage + text_length;
			const int empty_stage      = delete_end_stage + 1;
			const int total_stages     = empty_stage + 1;

			float hold = GET_VARIABLE( g_variables.m_clantag_hold, float );
			if ( hold < speed )
				hold = speed;

			const float delay = stage == pause_stage ? hold : speed;
			if ( time - last_step >= delay ) {
				last_step = time;
				if ( ++stage >= total_stages )
					stage = 0;
			}

			if ( stage <= typing_end_stage )
				tag = join( chars, 0, stage + 1 );
			else if ( stage == pause_stage )
				tag = join( chars, 0, text_length );
			else if ( stage <= delete_end_stage ) {
				const int deleted = stage - pause_stage;
				if ( deleted < text_length )
					tag = join( chars, deleted, text_length );
			}
		} else
			tag = base;

		/* 15 bytes, cut on a glyph edge */
		return g_utilities.truncate_utf8( tag, n_misc::k_clantag_bytes );
	}

	std::string unquoted( std::string text )
	{
		std::erase( text, '"' );
		return text;
	}

	void send_name( const std::string& name )
	{
		n_misc_impl::exec_now( std::format( "setinfo name \"{}\"", unquoted( name ) ).c_str( ) );
		s_last_sent    = name;
		s_last_send    = n_extras::now( );
		s_echo_checked = false;
		if ( GET_VARIABLE( g_variables.m_debug_log, bool ) )
			n_extras::log( "clantag: setinfo name '%s'", name.c_str( ) );
	}

	CCSPlayerController* local_controller( ) { return CCSPlayerController::GetLocalPlayer( ); }

	std::string server_name( )
	{
		const char* const* name = n_extras::field< const char* >( local_controller( ), "CCSPlayerController", "m_sSanitizedPlayerName" );
		return name && *name ? std::string( *name, strnlen( *name, 127 ) ) : std::string( );
	}

	bool unlock_name_convar( )
	{
		if ( !s_name_convar && Interfaces::pConVar )
			s_name_convar = Interfaces::pConVar->GetConVar( "name" );
		if ( !s_name_convar )
			return false;
		if ( !s_flags_changed ) {
			s_flags_original = s_name_convar->nFlags;
			s_flags_changed  = true;
			n_extras::log( "clantag: name convar flags %08x", s_flags_original );
		}
		s_name_convar->nFlags = ( s_name_convar->nFlags | k_flag_userinfo ) & ~( k_flag_protected | k_flag_restricted );
		s_flags_restore_at    = 0.0;
		return true;
	}

	void restore_flags( )
	{
		if ( s_flags_changed && s_name_convar )
			s_name_convar->nFlags = s_flags_original;
		s_flags_changed    = false;
		s_flags_restore_at = 0.0;
	}

	void deactivate( const bool can_send )
	{
		if ( s_active && can_send && !s_original.empty( ) && s_last_sent != s_original ) {
			send_name( s_original );
			n_extras::log( "clantag: restored name '%s'", s_original.c_str( ) );
		}
		s_active = false;
		s_last_sent.clear( );
		s_echo_checked = true;
		s_misses       = 0;
		s_min_interval = 0.5;
		/* setinfo can run a frame later: keep the convar open a moment */
		if ( s_flags_changed && s_flags_restore_at == 0.0 )
			s_flags_restore_at = n_extras::now( ) + 1.0;
	}

	/* server echo ( sanitized name, case-insensitive ): 3 misses in a row = the server is limiting, back off */
	void check_echo( const double now )
	{
		if ( s_echo_checked || now - s_last_send < 2.0 )
			return;
		s_echo_checked = true;

		const std::string echo = server_name( );
		const char* const raw  = n_extras::field< char >( local_controller( ), "CBasePlayerController", "m_iszPlayerName" );
		const bool raw_match   = raw && !_strnicmp( raw, s_last_sent.c_str( ), 127 );
		if ( raw_match || ( !echo.empty( ) && !_stricmp( echo.c_str( ), s_last_sent.c_str( ) ) ) ) {
			s_misses = 0;
			if ( !std::exchange( s_echo_ok_logged, true ) )
				n_extras::log( "clantag: server applied '%s'", echo.c_str( ) );
			return;
		}

		if ( ++s_misses >= 3 ) {
			s_misses       = 0;
			s_min_interval = ( std::min )( s_min_interval * 2.0, 8.0 );
			n_extras::log( "clantag: server not applying names ( shows '%s', sent '%s' ), limited? next sends %.1f s apart", echo.c_str( ),
			               s_last_sent.c_str( ), s_min_interval );
		}
	}
}

void n_extras_clantag::setup( ) { }

void n_extras_clantag::shutdown( )
{
	for ( int i = 0; i < 100 && !s_restore_done; i++ )
		Sleep( 10 );
	/* restore setinfo was queued on the game thread: let it run before the convar locks again */
	if ( s_flags_changed )
		Sleep( 500 );
	restore_flags( );
}

void n_extras_clantag::on_frame_stage( int ) { }
void n_extras_clantag::on_override_view( CViewSetup* ) { }

void n_extras_clantag::on_paint( )
{
	const bool in_game = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && !Interfaces::pEngineClient->IsPlayingDemo( ) &&
	                     local_controller( );

	if ( g_ctx.m_unloading ) {
		if ( !s_restore_done ) {
			deactivate( in_game );
			s_restore_done = true;
		}
		return;
	}

	const double now = n_extras::now( );
	if ( s_flags_restore_at != 0.0 && now >= s_flags_restore_at && !s_active )
		restore_flags( );

	const bool want = GET_VARIABLE( g_variables.m_clantag, bool ) && !GET_VARIABLE( g_variables.m_safe_mode, bool );
	if ( !want ) {
		deactivate( in_game );
		return;
	}
	if ( !in_game )
		return;

	if ( !s_active ) {
		/* keep the first real name across maps ( controller is recreated, our tagged name would come back ) */
		if ( s_original.empty( ) )
			s_original = server_name( );
		if ( s_original.empty( ) || !unlock_name_convar( ) )
			return;
		s_active = true;
		n_extras::log( "clantag: original name '%s'", s_original.c_str( ) );
	}

	check_echo( now );

	const std::string tag  = current_tag( now );
	const std::string name = tag.empty( ) ? s_original : tag + ' ' + s_original;

	const bool changed = name != s_last_sent;
	/* engine / server can drop ours ( reconnect, changelevel ): resend while the echo differs */
	const bool resend = !changed && s_echo_checked && s_misses > 0;
	if ( ( changed || resend ) && now - s_last_send >= s_min_interval ) {
		unlock_name_convar( );
		send_name( name );
	}
}

void n_extras_clantag::on_render( ImDrawList* ) { }
void n_extras_clantag::on_create_move( CUserCmd* ) { }
void n_extras_clantag::on_event( void*, const char* ) { }
void n_extras_clantag::on_level_init( const char* ) { s_last_sent.clear( ); }
void n_extras_clantag::on_level_shutdown( ) { }
