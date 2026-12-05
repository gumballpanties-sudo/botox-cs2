#include "extras.h"
#include "media.h"
#include "../misc/misc.h"

#include <cstring>

/* cs2 clan tag = CCSPlayerController::m_szClan ( CUtlSymbolLarge, a const char* ). the server fills it from the GC
   ( CMsgGCCStrike15_v2_SetClanId: steam group tags only ), so typed text never reaches other players: this tag is drawn on your
   screen ( scoreboard / killfeed / nametags, what a frag video records ). the game's clan rebuild ( client 0x18089f520 ) turns
   m_szClan into m_sSanitizedClanTag + m_bIsPlayerNameDirty ( ui refresh ); m_szClan is pointed at our buffer, then rebuilt.
   the server's symbol comes back on its next network update: seen next paint and written over again */
namespace
{
	char s_buffer[ 64 ]{ };
	CCSPlayerController* s_controller = nullptr;
	const char* s_server_clan         = nullptr;
	std::string s_written{ };
	bool s_logged                     = false;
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

	using fn_rebuild_t = void( __fastcall* )( void* );

	fn_rebuild_t rebuild_fn( )
	{
		static const auto fn = [ ] {
			const auto found = reinterpret_cast< fn_rebuild_t >( Utils::Memory::SignatureScan(
				"client.dll", "48 89 5C 24 10 48 89 74 24 18 55 57 41 56 48 8D AC 24 40 FC FF FF 48 81 EC C0 04 00 00 48 8B 81 ? ? ? ? 48 8D 3D" ) );
			n_extras::log( "clantag: clan rebuild %p ( null = clantag off )", reinterpret_cast< void* >( found ) );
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

	const char** clan_field( CCSPlayerController* controller ) { return n_extras::field< const char* >( controller, "CCSPlayerController", "m_szClan" ); }

	/* puts the server's symbol back while the controller still is the one we wrote */
	void restore( )
	{
		CCSPlayerController* const local = CCSPlayerController::GetLocalPlayer( );
		if ( s_controller && local == s_controller ) {
			const char** field = clan_field( s_controller );
			if ( field && *field == s_buffer ) {
				*field = s_server_clan;
				if ( const fn_rebuild_t fn = rebuild_fn( ) )
					seh_rebuild( fn, s_controller );
				n_misc_impl::player_ui_refresh( EntitySystem::GetEntityIndex( reinterpret_cast< C_BaseEntity* >( s_controller ) ) - 1 );
			}
		}
		s_controller  = nullptr;
		s_server_clan = nullptr;
		s_written.clear( );
	}
}

void n_extras_clantag::setup( ) { }

void n_extras_clantag::shutdown( )
{
	for ( int i = 0; i < 100 && !s_restore_done; i++ )
		Sleep( 10 );
}

void n_extras_clantag::on_frame_stage( int ) { }
void n_extras_clantag::on_override_view( CViewSetup* ) { }

/* game thread: m_szClan is only read by the rebuild, which runs here and on network updates */
void n_extras_clantag::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( !s_restore_done ) {
			restore( );
			s_restore_done = true;
		}
		return;
	}

	const bool want = GET_VARIABLE( g_variables.m_clantag, bool ) && !GET_VARIABLE( g_variables.m_safe_mode, bool );
	CCSPlayerController* const local = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) ? CCSPlayerController::GetLocalPlayer( ) : nullptr;
	if ( !want || !local ) {
		if ( s_controller )
			restore( );
		return;
	}

	const fn_rebuild_t fn = rebuild_fn( );
	const char** field    = clan_field( local );
	if ( !fn || !field )
		return;

	/* new controller ( map change, reconnect ): the old one is gone, never touch it */
	if ( local != s_controller ) {
		s_controller  = local;
		s_server_clan = nullptr;
		s_written.clear( );
	}

	const std::string tag = current_tag( n_extras::now( ) );
	const bool server_wrote = *field != s_buffer;
	if ( server_wrote )
		s_server_clan = *field;
	if ( !server_wrote && tag == s_written )
		return;

	strncpy_s( s_buffer, tag.c_str( ), _TRUNCATE );
	*field    = s_buffer;
	s_written = tag;
	seh_rebuild( fn, local );
	n_misc_impl::player_ui_refresh( EntitySystem::GetEntityIndex( reinterpret_cast< C_BaseEntity* >( local ) ) - 1 );

	if ( !std::exchange( s_logged, true ) ) {
		const char* const* shown = n_extras::field< const char* >( local, "CCSPlayerController", "m_sSanitizedClanTag" );
		n_extras::log( "clantag: m_szClan was '%s', shows '%s'", s_server_clan ? s_server_clan : "", shown && *shown ? *shown : "" );
	}
}

void n_extras_clantag::on_render( ImDrawList* ) { }
void n_extras_clantag::on_create_move( CUserCmd* ) { }
void n_extras_clantag::on_event( void*, const char* ) { }
void n_extras_clantag::on_level_init( const char* ) { s_controller = nullptr; }
void n_extras_clantag::on_level_shutdown( ) { s_controller = nullptr; }
