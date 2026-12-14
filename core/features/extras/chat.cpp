#include "extras.h"
#include "chat_send_core.h"
#include "../misc/misc.h"

#include "../../../ext/json/json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <deque>
#include <format>
#include <iterator>
#include <thread>

/* core\features\oldhuds\oldhuds.h ( header drags d3d11 + entity system ) */
namespace n_oldhuds
{
	void on_chat( const char* text, int sender, bool html );
}

namespace
{
	constexpr const char* k_language_codes[] = { "en", "ru", "de", "fr", "es", "pt-BR", "pl", "tr", "uk", "zh-CN", "ja", "ko",
		                                         "it", "nl", "sv", "fi", "cs", "hu", "el", "ar", "hi", "id", "vi", "ro" };

	constexpr size_t k_max_jobs  = 16;
	constexpr size_t k_max_lines = 32;

	struct job_t {
		std::string m_name;
		std::string m_text;
		std::string m_language;
		bool m_own               = false; /* typed by you, answer goes to s_outbox */
		bool m_team              = false;
		std::uint64_t m_typed_ms = 0;
	};

	std::mutex s_lock;
	std::deque< job_t > s_jobs;
	std::deque< std::string > s_finished;
	n_chat_send::outbox_t s_outbox; /* your translated lines, under s_lock */
	std::atomic< bool > s_worker_alive{ false };

	/* CHudChatDelegate vtable [11] SayText, [12] SayText2, [13] TextMsg: ( this, const CUserMessage*_t& ) */
	using handler_fn = void( __fastcall* )( void*, const std::uint8_t* );
	handler_fn s_say_text  = nullptr;
	handler_fn s_say_text2 = nullptr;
	handler_fn s_text_msg  = nullptr;

	/* pulled out of ChatPrintf ( client 0x1811a77d0 ): hud element lookup by name, then add line ( chat - 0x20, text, slot, flags ) */
	using find_element_fn = void*( __fastcall* )( const char* );
	using add_line_fn     = void( __fastcall* )( void*, const char*, int, const std::uint8_t* );
	find_element_fn s_find_element = nullptr;
	add_line_fn s_add_line         = nullptr;
	const char* s_chat_name        = nullptr;

	bool s_logged_hit[ 3 ]{ };
	bool s_logged_print = false;

	std::string read_std( const std::uintptr_t string )
	{
		if ( !string )
			return { };
		const std::size_t size     = *reinterpret_cast< const std::size_t* >( string + 0x10 );
		const std::size_t capacity = *reinterpret_cast< const std::size_t* >( string + 0x18 );
		if ( size > 0x10000 || size > capacity )
			return { };
		const char* data = capacity > 15 ? *reinterpret_cast< const char* const* >( string ) : reinterpret_cast< const char* >( string );
		return data ? std::string( data, size ) : std::string( );
	}

	/* protobuf ArenaStringPtr: low 2 bits = tags */
	std::string pb_string( const std::uint8_t* msg, const std::size_t offset )
	{
		return read_std( *reinterpret_cast< const std::uintptr_t* >( msg + offset ) & ~std::uintptr_t( 3 ) );
	}

	/* RepeatedPtrField< std::string >: size +8, rep +0x10 ( elements rep + 8 ) */
	std::vector< std::string > pb_repeated( const std::uint8_t* msg, const std::size_t offset )
	{
		std::vector< std::string > out;
		const int size     = *reinterpret_cast< const int* >( msg + offset + 8 );
		const auto* const rep = *reinterpret_cast< const std::uintptr_t* const* >( msg + offset + 0x10 );
		for ( int i = 0; rep && i < size && i < 16; i++ )
			out.push_back( read_std( rep[ 1 + i ] ) );
		return out;
	}

	std::string html_escape( const std::string& in )
	{
		std::string out;
		out.reserve( in.size( ) );
		for ( const char c : in ) {
			switch ( c ) {
			case '<': out += "&lt;"; break;
			case '>': out += "&gt;"; break;
			case '&': out += "&amp;"; break;
			case '"': out += "&quot;"; break;
			case '\n':
			case '\r': out += ' '; break;
			default: out += c;
			}
		}
		return out;
	}

	std::string lower( std::string s )
	{
		for ( char& c : s )
			c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
		return s;
	}

	std::string brand( )
	{
		const c_color accent    = GET_VARIABLE( g_variables.m_accent, c_color );
		const std::string label = GET_VARIABLE( g_variables.m_detection_label, std::string );
		return std::format( R"(<font color="#{:02x}{:02x}{:02x}">{}</font><font color="#7d7d7d"> | </font>)", static_cast< unsigned int >( accent.get< 0 >( ) ),
		                    static_cast< unsigned int >( accent.get< 1 >( ) ), static_cast< unsigned int >( accent.get< 2 >( ) ),
		                    html_escape( label.empty( ) ? std::string( "botox" ) : label ) );
	}

	std::string base_code( const std::string& code ) { return lower( code.substr( 0, code.find( '-' ) ) ); }

	std::string strip_controls( const std::string& in )
	{
		std::string out;
		for ( const char c : in )
			if ( static_cast< unsigned char >( c ) >= 0x20 )
				out += c;
		const size_t first = out.find_first_not_of( ' ' );
		return first == std::string::npos ? std::string( ) : out.substr( first, out.find_last_not_of( ' ' ) - first + 1 );
	}

	bool has_letter( const std::string& text )
	{
		return std::any_of( text.begin( ), text.end( ),
		                    []( const char c ) { return static_cast< unsigned char >( c ) >= 0x80 || std::isalpha( static_cast< unsigned char >( c ) ); } );
	}

	bool short_latin( const std::string& text )
	{
		if ( std::any_of( text.begin( ), text.end( ), []( const char c ) { return static_cast< unsigned char >( c ) >= 0x80; } ) )
			return false;
		int words = 0;
		for ( size_t i = 0; i < text.size( ); ++i )
			words += text[ i ] != ' ' && ( i == 0 || text[ i - 1 ] == ' ' );
		return words <= 2;
	}

	const char* http_hint( const unsigned long code )
	{
		switch ( code ) {
		case 0: return "no code ( transport fail, host blocked? )";
		case 403: return "forbidden, region/ip block";
		case 429: return "rate limited";
		default: return "http status";
		}
	}

	void log_skip( const std::string& why, const std::string& text ) { n_extras::log( "TRN: skip %s | '%s'", why.c_str( ), text.substr( 0, 48 ).c_str( ) ); }

	void log_fail( const char* backend, const char* what, const unsigned long code, const std::string& body )
	{
		n_extras::log( "TRN: %s %s %lu (%s) | '%s'", backend, what, code, http_hint( code ), body.substr( 0, 80 ).c_str( ) );
	}

	std::string str_at( const nlohmann::json& j, const size_t i )
	{
		return j.is_array( ) && j.size( ) > i && j[ i ].is_string( ) ? j[ i ].get< std::string >( ) : std::string( );
	}

	bool get_json( const char* backend, const std::string& url, nlohmann::json& root, unsigned long& code )
	{
		std::string body;
		if ( !n_extras::http_get( n_extras::widen( url ), body, nullptr, &code ) ) {
			log_fail( backend, "http fail", code, body );
			return false;
		}
		root = nlohmann::json::parse( body, nullptr, false );
		if ( root.is_discarded( ) ) {
			log_fail( backend, "bad json", code, body );
			return false;
		}
		return true;
	}

	bool google( const job_t& job, std::string& out, std::string& source, double& conf, unsigned long& code )
	{
		nlohmann::json root;
		if ( !get_json( "google",
		                std::format( "https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl={}&dt=t&q={}", job.m_language,
		                             n_extras::url_encode( job.m_text ) ),
		                root, code ) )
			return false;
		if ( !root.is_array( ) || root.empty( ) || !root[ 0 ].is_array( ) ) {
			log_fail( "google", "bad shape", code, root.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ) );
			return false;
		}

		for ( const auto& segment : root[ 0 ] )
			out += str_at( segment, 0 );

		source = str_at( root, 2 );
		conf   = root.size( ) > 6 && root[ 6 ].is_number( ) ? root[ 6 ].get< double >( ) : 0.0;
		return true;
	}

	bool clients5( const job_t& job, std::string& out, std::string& source, double&, unsigned long& code )
	{
		nlohmann::json root;
		if ( !get_json( "clients5",
		                std::format( "https://clients5.google.com/translate_a/t?client=dict-chrome-ex&sl=auto&tl={}&q={}", job.m_language,
		                             n_extras::url_encode( job.m_text ) ),
		                root, code ) )
			return false;

		const nlohmann::json& first = root.is_array( ) && !root.empty( ) ? root[ 0 ] : root;
		out    = first.is_string( ) ? first.get< std::string >( ) : str_at( first, 0 );
		source = str_at( first, 1 );
		if ( out.empty( ) ) {
			log_fail( "clients5", "bad shape", code, root.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ) );
			return false;
		}
		return true;
	}

	bool mymemory( const job_t& job, std::string& out, std::string& source, double&, unsigned long& code )
	{
		nlohmann::json root;
		if ( !get_json( "mymemory",
		                std::format( "https://api.mymemory.translated.net/get?q={}&langpair=autodetect%7C{}", n_extras::url_encode( job.m_text ), job.m_language ),
		                root, code ) )
			return false;

		const auto data = root.is_object( ) ? root.find( "responseData" ) : root.end( );
		if ( !root.is_object( ) || data == root.end( ) || !data->is_object( ) ) {
			log_fail( "mymemory", "bad shape", code, root.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ) );
			return false;
		}

		const auto& status_field = root[ "responseStatus" ];
		const int status = status_field.is_number( ) ? status_field.get< int >( ) : status_field.is_string( ) ? std::atoi( status_field.get< std::string >( ).c_str( ) ) : 0;
		const auto& details_field = root[ "responseDetails" ];
		const std::string details = details_field.is_string( ) ? details_field.get< std::string >( ) : std::string( );

		if ( details.find( "DISTINCT" ) != std::string::npos ) {
			out    = job.m_text;
			source = job.m_language;
			return true;
		}
		if ( root[ "quotaFinished" ].is_boolean( ) && root[ "quotaFinished" ].get< bool >( ) ) {
			code = 429;
			log_fail( "mymemory", "quota", code, details );
			return false;
		}
		if ( status != 200 ) {
			code = static_cast< unsigned long >( status );
			log_fail( "mymemory", "status", code, details );
			return false;
		}

		if ( const auto text = data->find( "translatedText" ); text != data->end( ) && text->is_string( ) )
			out = text->get< std::string >( );
		if ( const auto lang = data->find( "detectedLanguage" ); lang != data->end( ) && lang->is_string( ) )
			source = lang->get< std::string >( );
		return !out.empty( );
	}

	struct backend_t {
		const char* m_name;
		bool ( *m_fn )( const job_t&, std::string&, std::string&, double&, unsigned long& );
		std::chrono::steady_clock::time_point m_cool_until{ };
	};

	/* worker thread only, one worker alive at a time */
	backend_t s_backends[] = { { "google", google }, { "clients5", clients5 }, { "mymemory", mymemory } };

	constexpr auto k_cooldown = std::chrono::minutes( 10 );

	bool request( const job_t& job, std::string& out, std::string& source, double& conf )
	{
		for ( auto& backend : s_backends ) {
			const auto now = std::chrono::steady_clock::now( );
			if ( now < backend.m_cool_until || g_ctx.m_unloading )
				continue;

			out.clear( );
			source.clear( );
			conf               = 0.0;
			unsigned long code = 0;
			if ( backend.m_fn( job, out, source, conf, code ) ) {
				n_extras::log( "TRN: %s ok src=%s conf=%.2f", backend.m_name, source.c_str( ), conf );
				return true;
			}
			/* status 0 = winhttp transport error ( csgo: code >= 12000 ) */
			if ( code == 429 || code == 403 || code == 0 ) {
				backend.m_cool_until = now + k_cooldown;
				n_extras::log( "TRN: %s cooling 10 min after %lu", backend.m_name, code );
			}
		}
		return false;
	}

	/* someone else's line: only when it is worth printing */
	bool translate( const job_t& job, std::string& out, std::string& source )
	{
		double conf = 0.0;
		if ( !request( job, out, source, conf ) )
			return false;

		const char* why = out.empty( )                                    ? "empty result"
		                  : base_code( source ) == base_code( job.m_language ) ? "already target lang"
		                  : lower( out ) == lower( job.m_text )            ? "unchanged"
		                  : conf < 0.7 && short_latin( job.m_text )         ? "short low conf"
		                                                                    : nullptr;
		if ( why ) {
			log_skip( std::format( "{} src={} conf={:.2f}", why, source, conf ), job.m_text );
			return false;
		}
		return true;
	}

	void worker( )
	{
		for ( ;; ) {
			job_t job;
			{
				std::lock_guard< std::mutex > lock( s_lock );
				if ( s_jobs.empty( ) || g_ctx.m_unloading ) {
					s_jobs.clear( );
					s_worker_alive = false;
					return;
				}
				job = std::move( s_jobs.front( ) );
				s_jobs.pop_front( );
			}

			std::string translated, source;
			if ( job.m_own ) {
				double conf = 0.0;
				/* no answer: the plain text still goes out */
				const bool ok = request( job, translated, source, conf ) && !translated.empty( );
				n_extras::log( "TRN: own %s -> %s '%s'", ok ? "ok" : "FAILED, sent plain", job.m_language.c_str( ), job.m_text.substr( 0, 48 ).c_str( ) );
				std::lock_guard< std::mutex > lock( s_lock );
				s_outbox.push( ok ? translated : job.m_text, job.m_team, job.m_typed_ms );
				continue;
			}
			if ( translate( job, translated, source ) ) {
				std::lock_guard< std::mutex > lock( s_lock );
				if ( s_finished.size( ) < k_max_lines )
					s_finished.push_back( std::format( R"(<font color="#bdc3c7">{}</font><font color="#7d7d7d"> [{}->{}]: </font><font color="#00ff00">{}</font>)",
					                                   html_escape( job.m_name ), html_escape( lower( source ) ), html_escape( lower( job.m_language ) ),
					                                   html_escape( translated ) ) );
			}
		}
	}

	C_BaseEntity* controller( const int index )
	{
		if ( index < 1 || index > 64 || !EntitySystem::pEntitySystem )
			return nullptr;
		C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( index );
		if ( !entity )
			return nullptr;
		const CSchemaClassBinding* const binding = entity->GetSchemaClassBinding( );
		return binding && binding->szName && !std::strcmp( binding->szName, "CCSPlayerController" ) ? entity : nullptr;
	}

	std::string player_name( const int index )
	{
		const char* const name = n_extras::field< char >( controller( index ), "CBasePlayerController", "m_iszPlayerName" );
		return name ? std::string( name, strnlen( name, 128 ) ) : std::string( );
	}

	bool split_line( const std::string& line, const int ent_idx, std::string& name, std::string& text )
	{
		size_t at = std::string::npos;

		if ( const std::string info = player_name( ent_idx ); !info.empty( ) ) {
			name = strip_controls( info );
			at   = name.empty( ) ? std::string::npos : line.find( name );
			if ( at != std::string::npos )
				at += name.size( );
		}

		if ( at == std::string::npos ) {
			at = line.find( ": " );
			if ( at == std::string::npos )
				return false;
			if ( name.empty( ) )
				name = strip_controls( line.substr( 0, at ) );
		}

		text = line.substr( at );
		text.erase( 0, text.find_first_not_of( " :" ) );
		return !text.empty( );
	}

	/* csgo n_chat_extras::on_chat_message. type 5 = SayText, 6 = SayText2 */
	void on_chat_message( const int type, const int ent_idx, const std::string& say_text, const std::string& msg_name, const std::vector< std::string >& params )
	{
		if ( !GET_VARIABLE( g_variables.m_chat_translator, bool ) )
			return;

		if ( ent_idx <= 0 ) {
			log_skip( std::format( "ent 0 type {}", type ), strip_controls( !say_text.empty( ) ? say_text : params.size( ) > 1 ? params[ 1 ] : msg_name ) );
			return;
		}
		C_BaseEntity* const local = reinterpret_cast< C_BaseEntity* >( CCSPlayerController::GetLocalPlayer( ) );
		if ( local && controller( ent_idx ) == local )
			return;

		std::string name, text;
		const bool token = !msg_name.empty( ) && msg_name[ 0 ] == '#';
		if ( type == 5 ) {
			if ( !split_line( strip_controls( say_text ), ent_idx, name, text ) ) {
				log_skip( "no split saytext", strip_controls( say_text ) );
				return;
			}
		} else if ( msg_name.find( "Chat" ) != std::string::npos || ( !token && params.size( ) >= 2 && !strip_controls( params[ 1 ] ).empty( ) ) ) {
			if ( params.size( ) < 2 ) {
				log_skip( "chat token no params", msg_name );
				return;
			}
			name = strip_controls( params[ 0 ] );
			text = strip_controls( params[ 1 ] );
		} else if ( !token ) {
			if ( !split_line( strip_controls( msg_name ), ent_idx, name, text ) ) {
				log_skip( "no split saytext2", strip_controls( msg_name ) );
				return;
			}
		} else
			return;

		if ( !has_letter( text ) )
			return;

		const int language = std::clamp( GET_VARIABLE( g_variables.m_chat_translator_language, int ), 0, static_cast< int >( std::size( k_language_codes ) ) - 1 );

		std::lock_guard< std::mutex > lock( s_lock );
		if ( s_jobs.size( ) >= k_max_jobs ) {
			log_skip( "queue full", text );
			return;
		}

		s_jobs.push_back( { std::move( name ), std::move( text ), k_language_codes[ language ] } );

		if ( !s_worker_alive.exchange( true ) )
			std::thread( worker ).detach( );
	}

	/* true = your prefixed say, swallowed, translation is sent later */
	bool on_say( const char* command, const char* args )
	{
		const int kind = n_chat_send::say_kind( command );
		if ( !kind || !args || !GET_VARIABLE( g_variables.m_chat_translator, bool ) || !GET_VARIABLE( g_variables.m_chat_translator_own, bool ) ||
		     !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
			return false;

		const int language = std::clamp( GET_VARIABLE( g_variables.m_chat_translator_own_language, int ), 0,
		                                 static_cast< int >( std::size( k_language_codes ) ) - 1 );

		std::lock_guard< std::mutex > lock( s_lock );
		job_t job;
		if ( !s_outbox.take( args, GET_VARIABLE( g_variables.m_chat_translator_own_prefix, std::string ), job.m_text ) )
			return false;

		job.m_language = k_language_codes[ language ];
		job.m_own      = true;
		job.m_team     = kind == 2;
		job.m_typed_ms = GetTickCount64( );
		/* before other players' lines, after your earlier ones */
		s_jobs.insert( std::find_if( s_jobs.begin( ), s_jobs.end( ), []( const job_t& other ) { return !other.m_own; } ), std::move( job ) );

		if ( !s_worker_alive.exchange( true ) )
			std::thread( worker ).detach( );
		return true;
	}

	/* engine2 0x1801c2200, console command executor: every say ends here ( chat box, console, bind ), forwards to the server inside.
	   CCommand: argv0 size +0, ArgS buffer ptr +0x10, argc +0x438, argv +0x440 */
	using execute_fn     = void( __fastcall* )( void*, int, int, std::uint64_t, const std::uint8_t* );
	execute_fn s_execute = nullptr;

	void __fastcall hk_execute( void* self, const int target, const int slot, const std::uint64_t ref, const std::uint8_t* command )
	{
		if ( !g_ctx.m_unloading && command && *reinterpret_cast< const int* >( command + 0x438 ) > 1 ) {
			const int args_at        = *reinterpret_cast< const int* >( command );
			const char* const line   = *reinterpret_cast< const char* const* >( command + 0x10 );
			const char* const* const argv = *reinterpret_cast< const char* const* const* >( command + 0x440 );
			if ( args_at > 0 && line && argv && on_say( argv[ 0 ], line + args_at ) )
				return;
		}
		s_execute( self, target, slot, ref, command );
	}

	/* game thread. flags[ 0 ] = 1: line copied as is ( no color byte formatting ), ChatPrintf passes 0 */
	void print_raw( const std::string& html )
	{
		if ( !s_find_element || !s_add_line || !s_chat_name || html.empty( ) )
			return;
		void* const element = s_find_element( s_chat_name );
		if ( !element )
			return;
		const std::uint8_t flags[ 2 ] = { 1, 0 };
		s_add_line( static_cast< std::uint8_t* >( element ) - 0x20, html.c_str( ), -1, flags );
		if ( !s_logged_print ) {
			s_logged_print = true;
			n_extras::log( "chat: first raw line printed ( element %p ) '%s'", element, html.substr( 0, 80 ).c_str( ) );
		}
	}

	bool has_sm( const std::string& text )
	{
		const std::string head = lower( text.substr( 0, 0x200 ) );
		return head.find( "[sm]" ) != std::string::npos;
	}

	bool hide( const std::vector< std::string >& strings )
	{
		if ( !GET_VARIABLE( g_variables.m_hide_sourcemod, bool ) )
			return false;
		return std::any_of( strings.begin( ), strings.end( ), has_sm );
	}

	void first_hit( const int slot, const char* what, const std::string& detail )
	{
		if ( s_logged_hit[ slot ] )
			return;
		s_logged_hit[ slot ] = true;
		n_extras::log( "chat: %s hook hit, tid %lu, '%s'", what, GetCurrentThreadId( ), detail.substr( 0, 80 ).c_str( ) );
	}

	/* CUserMessageSayText: text +0x48, chat +0x50, playerindex +0x54 */
	void __fastcall hk_say_text( void* self, const std::uint8_t* msg )
	{
		if ( g_ctx.m_unloading || !msg )
			return s_say_text( self, msg );

		const std::string text = pb_string( msg, 0x48 );
		const int player       = *reinterpret_cast< const int* >( msg + 0x54 );
		first_hit( 0, "SayText", std::format( "ent {} text {}", player, text ) );
		if ( hide( { text } ) )
			return;

		n_oldhuds::on_chat( strip_controls( text ).c_str( ), player > 0 ? player : -1, false );
		on_chat_message( 5, player, text, { }, { } );
		s_say_text( self, msg );
	}

	/* CUserMessageSayText2: messagename +0x48, param1..4 +0x50..+0x68, entityindex +0x74 */
	void __fastcall hk_say_text2( void* self, const std::uint8_t* msg )
	{
		if ( g_ctx.m_unloading || !msg )
			return s_say_text2( self, msg );

		const std::string name = pb_string( msg, 0x48 );
		std::vector< std::string > params;
		for ( std::size_t offset = 0x50; offset <= 0x68; offset += 8 )
			params.push_back( pb_string( msg, offset ) );
		const int entity = *reinterpret_cast< const int* >( msg + 0x74 );
		first_hit( 1, "SayText2", std::format( "ent {} name {} p1 {} p2 {}", entity, name, params[ 0 ], params[ 1 ] ) );

		std::vector< std::string > all = params;
		all.push_back( name );
		if ( hide( all ) )
			return;

		/* "#Cstrike_Chat_*" token: param1 = player name, param2 = text; otherwise messagename is the whole line */
		const bool token         = !name.empty( ) && name[ 0 ] == '#';
		const std::string spoken = strip_controls( token ? params[ 1 ] : name );
		if ( !spoken.empty( ) )
			n_oldhuds::on_chat( spoken.c_str( ), entity > 0 ? entity : -1, false );
		on_chat_message( 6, entity, { }, name, params );
		s_say_text2( self, msg );
	}

	/* CUserMessageTextMsg: repeated param +0x48, dest +0x60 */
	void __fastcall hk_text_msg( void* self, const std::uint8_t* msg )
	{
		if ( g_ctx.m_unloading || !msg )
			return s_text_msg( self, msg );

		const std::vector< std::string > params = pb_repeated( msg, 0x48 );
		first_hit( 2, "TextMsg", std::format( "dest {} count {} p0 {}", *reinterpret_cast< const int* >( msg + 0x60 ), params.size( ), params.empty( ) ? "" : params[ 0 ] ) );
		if ( hide( params ) )
			return;

		s_text_msg( self, msg );
	}

	bool resolve_print( )
	{
		std::uint8_t* const printf = Utils::Memory::SignatureScan( "client.dll", "4C 89 44 24 18 4C 89 4C 24 20 53 B8 40 10 00 00 E8 ? ? ? ? 48 2B E0 48 8B 0D ? ? ? ? 8B DA" );
		/* lea rcx, name @ +0xbc; call find @ +0xc3; call add_line @ +0xea ( 1.42.0.1 ) */
		if ( !printf || printf[ 0xbc ] != 0x48 || printf[ 0xbd ] != 0x8D || printf[ 0xbe ] != 0x0D || printf[ 0xc3 ] != 0xE8 || printf[ 0xea ] != 0xE8 ) {
			n_extras::log( "chat: ChatPrintf layout moved ( %p ), translations off", printf );
			return false;
		}
		s_chat_name    = reinterpret_cast< const char* >( Utils::Memory::RelativeAddress( printf + 0xbc, 3, 7 ) );
		s_find_element = reinterpret_cast< find_element_fn >( Utils::Memory::RelativeAddress( printf + 0xc3, 1, 5 ) );
		s_add_line     = reinterpret_cast< add_line_fn >( Utils::Memory::RelativeAddress( printf + 0xea, 1, 5 ) );
		n_extras::log( "chat: ChatPrintf %p element name '%.32s' find %p add %p", printf, s_chat_name, s_find_element, s_add_line );
		return true;
	}
}

void n_extras_chat::setup( )
{
	resolve_print( );
	HooksManager::CreateHook( "ExecuteConsoleCommand", "engine2.dll",
	                          "48 89 5C 24 10 4C 89 4C 24 20 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 4C 8B B5", false,
	                          &s_execute, reinterpret_cast< void* >( &hk_execute ) );
	HooksManager::CreateHook( "CHudChatDelegate::SayText", "client.dll", "48 83 EC 58 8B 42 54 83 F8 FF 74 04 FF C8 EB 05 B8 FF FF FF FF 4C 8B 4A 48", false,
	                          &s_say_text, reinterpret_cast< void* >( &hk_say_text ) );
	HooksManager::CreateHook( "CHudChatDelegate::SayText2", "client.dll",
	                          "48 89 4C 24 08 55 41 56 48 8D AC 24 68 F3 FF FF 48 81 EC 98 0D 00 00 48 8B 0D ? ? ? ? 4C 8B F2", false, &s_say_text2,
	                          reinterpret_cast< void* >( &hk_say_text2 ) );
	HooksManager::CreateHook( "CHudChatDelegate::TextMsg", "client.dll", "48 89 4C 24 08 55 41 55 41 56 48 8D AC 24 30 E8 FF FF B8 D0 18 00 00", false,
	                          &s_text_msg, reinterpret_cast< void* >( &hk_text_msg ) );
}

void n_extras_chat::shutdown( )
{
	/* worker runs dll code: never unmap under it ( one request in flight, winhttp timeouts bound it ) */
	for ( int i = 0; s_worker_alive && i < 4000; i++ )
		Sleep( 10 );
	if ( s_worker_alive )
		n_extras::log( "chat: translator worker still alive at unload" );
	std::lock_guard< std::mutex > lock( s_lock );
	s_jobs.clear( );
	s_finished.clear( );
}

void n_extras_chat::on_frame_stage( int )
{
	if ( g_ctx.m_unloading )
		return;

	std::deque< std::string > ready;
	std::string command;
	{
		std::lock_guard< std::mutex > lock( s_lock );
		ready.swap( s_finished );
		if ( Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) )
			command = s_outbox.pop( GetTickCount64( ) );
	}
	if ( !command.empty( ) )
		n_misc_impl::exec_now( command.c_str( ) );
	for ( const auto& html : ready )
		print_raw( brand( ) + html );
}

void n_extras_chat::on_override_view( CViewSetup* ) { }
void n_extras_chat::on_paint( ) { }
void n_extras_chat::on_render( ImDrawList* ) { }
void n_extras_chat::on_create_move( CUserCmd* ) { }
void n_extras_chat::on_event( void*, const char* ) { }
void n_extras_chat::on_level_init( const char* ) { }
void n_extras_chat::on_level_shutdown( ) { }
