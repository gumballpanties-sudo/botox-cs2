#include "extras.h"
#include "../misc/misc.h"

#include <array>
#include <cstring>
#include <deque>
#include <format>

namespace
{
	/* tier0 export ( 1.42.0.1 dis ) */
	using con_color_msg_fn = void ( * )( const std::uint32_t&, const char*, ... );
	con_color_msg_fn s_con_color_msg = nullptr;

	std::uint32_t rgba( const int r, const int g, const int b, const int a )
	{
		return static_cast< std::uint32_t >( r & 255 ) | static_cast< std::uint32_t >( g & 255 ) << 8 | static_cast< std::uint32_t >( b & 255 ) << 16 |
		       static_cast< std::uint32_t >( a & 255 ) << 24;
	}

	/* ---- logs ( csgo logger.h + fire_event_intern player_hurt ) ---- */
	struct log_line_t {
		std::string m_text, m_prefix;
		double m_end = 0.0;
	};

	std::mutex s_log_mutex;
	std::deque< log_line_t > s_log_lines;

	void log_print( const std::string& text, const std::string& prefix, const float time = 8.f )
	{
		std::scoped_lock lock( s_log_mutex );
		s_log_lines.push_back( { text, prefix, n_extras::now( ) + time } );
		while ( s_log_lines.size( ) > 16 )
			s_log_lines.pop_front( );
	}

	void console_line( const std::string& prefix, const std::string& text )
	{
		if ( !s_con_color_msg )
			return;
		const ImVec4 accent = ImGui::GetCurrentContext( ) ? ImGui::GetStyleColorVec4( ImGuiCol_Accent ) : ImVec4( 1.f, 1.f, 1.f, 1.f );
		const std::uint32_t accent_color =
			rgba( static_cast< int >( accent.x * 255.f ), static_cast< int >( accent.y * 255.f ), static_cast< int >( accent.z * 255.f ), 255 );
		const std::uint32_t text_color = rgba( 180, 180, 180, 255 );
		__try {
			s_con_color_msg( accent_color, "%s ", prefix.c_str( ) );
			s_con_color_msg( text_color, "%s", text.c_str( ) );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* getters copy key+4 too: m_pad must be 0 */
	struct key_symbol_t {
		std::uint32_t m_hash;
		std::uint32_t m_pad;
		const char* m_name;
	};

	/* tier1 MurmurHash2LowerCase, GameEventKeySymbol_t seed ( hud.cpp ) */
	std::uint32_t murmur2_lower( const char* text, const std::uint32_t seed )
	{
		char lower[ 128 ]{ };
		std::uint32_t length = 0;
		for ( ; text[ length ] && length < sizeof( lower ) - 1; ++length ) {
			const char c    = text[ length ];
			lower[ length ] = c >= 'A' && c <= 'Z' ? static_cast< char >( c + 32 ) : c;
		}

		constexpr std::uint32_t m = 0x5bd1e995;
		std::uint32_t h           = seed ^ length;
		const auto* data          = reinterpret_cast< const unsigned char* >( lower );
		while ( length >= 4 ) {
			std::uint32_t k = 0;
			std::memcpy( &k, data, 4 );
			k *= m;
			k ^= k >> 24;
			k *= m;
			h *= m;
			h ^= k;
			data += 4;
			length -= 4;
		}
		switch ( length ) {
		case 3: h ^= static_cast< std::uint32_t >( data[ 2 ] ) << 16; [[fallthrough]];
		case 2: h ^= static_cast< std::uint32_t >( data[ 1 ] ) << 8; [[fallthrough]];
		case 1:
			h ^= data[ 0 ];
			h *= m;
		}
		h ^= h >> 13;
		h *= m;
		h ^= h >> 15;
		return h;
	}

	key_symbol_t symbol( const char* key ) { return { murmur2_lower( key, 0x31415926 ), 0u, key }; }

	/* CGameEvent vtable 7 GetInt ( offsets.md ), 10 GetString ( dis: KV3 lookup, returns char* / default ), 18 pawn handle ( hud.cpp ) */
	int event_int( void* event, const char* key, const int fallback = 0 )
	{
		const key_symbol_t sym = symbol( key );
		__try {
			return reinterpret_cast< int ( * )( void*, const key_symbol_t*, int ) >( ( *static_cast< void*** >( event ) )[ 7 ] )( event, &sym, fallback );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return fallback;
		}
	}

	const char* event_string( void* event, const char* key )
	{
		const key_symbol_t sym = symbol( key );
		__try {
			return reinterpret_cast< const char* ( * )( void*, const key_symbol_t*, const char* ) >( ( *static_cast< void*** >( event ) )[ 10 ] )( event, &sym,
			                                                                                                                                       "" );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return "";
		}
	}

	C_BaseEntity* event_pawn( void* event, const char* key )
	{
		const key_symbol_t sym = symbol( key );
		std::uint32_t handle   = 0xFFFFFFFFu;
		__try {
			reinterpret_cast< std::uint32_t* ( * )( void*, std::uint32_t*, const key_symbol_t* ) >( ( *static_cast< void*** >( event ) )[ 18 ] )( event, &handle,
			                                                                                                                                  &sym );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			handle = 0xFFFFFFFFu;
		}
		return handle != 0xFFFFFFFFu && EntitySystem::pEntitySystem ? EntitySystem::GetEntityByHandle( C_BaseHandle( handle ) ) : nullptr;
	}

	std::string pawn_name( C_BaseEntity* pawn )
	{
		const std::uint32_t* handle = n_extras::field< std::uint32_t >( pawn, "C_BasePlayerPawn", "m_hController" );
		C_BaseEntity* const controller =
			handle && *handle != 0xFFFFFFFFu && EntitySystem::pEntitySystem ? EntitySystem::GetEntityByHandle( C_BaseHandle( *handle ) ) : nullptr;
		const char* const name = n_extras::field< char >( controller, "CBasePlayerController", "m_iszPlayerName" );
		return name ? std::string( name, strnlen( name, 128 ) ).substr( 0, 24 ) : std::string( "unknown" );
	}

	/* cs2 HitGroup_t ( client schema strings ): 8 neck, 10 gear */
	constexpr std::array< const char*, 9 > k_hit_groups = { "body", "head", "chest", "stomach", "left arm", "right arm", "left leg", "right leg", "unknown" };
	constexpr int k_hitgroup_neck = 8, k_hitgroup_gear = 10;

	void player_hurt( void* event )
	{
		const auto& types = GET_VARIABLE( g_variables.m_log_types, std::vector< bool > );
		if ( types.size( ) <= log_type_hit_enemy || !types[ log_type_hit_enemy ] )
			return;

		C_BaseEntity* const local    = C_CSPlayerPawn::GetLocalPlayer( );
		C_BaseEntity* const attacker = event_pawn( event, "attacker" );
		C_BaseEntity* const victim   = event_pawn( event, "userid" );
		if ( !local || !attacker || !victim )
			return;

		int group        = event_int( event, "hitgroup" );
		const int damage = event_int( event, "dmg_health" );
		const int health = event_int( event, "health" );

		static bool said = false;
		if ( !std::exchange( said, true ) )
			n_extras::log( "logs: first player_hurt hg=%d dmg=%d hp=%d weapon='%s'", group, damage, health, event_string( event, "weapon" ) );

		if ( victim == local && attacker != victim ) {
			const char* const raw = event_string( event, "weapon" );
			const std::string gun = raw && *raw ? raw : "unknown";
			std::string part      = group == k_hitgroup_neck ? "neck" : k_hit_groups[ group >= 0 && group < 8 ? group : 8 ];
			if ( group == 3 && std::rand( ) % 10 == 0 )
				part = "dih";
			const std::string name = pawn_name( attacker );
			log_print( std::format( "{} hit you with {} for {} in the {}\n", name, gun, damage, part ), "[hurt]" );
			console_line( "[hurt]", std::format( "{} hit you | weapon: {} | dmg: {} hp | hitgroup: {} | {} health remaining\n", name, gun, damage, part, health ) );
			return;
		}

		if ( attacker != local || victim == local || group == k_hitgroup_gear )
			return;
		if ( group < 0 || group > 8 )
			group = 0;
		const std::string part = group == k_hitgroup_neck ? "neck" : k_hit_groups[ group < 8 ? group : 8 ];
		const std::string name = pawn_name( victim );
		log_print( std::format( "hit {} for {} in the {}\n", name, damage, part ), "[damage]" );
		console_line( "[damage]", std::format( "hit {} | dealt: {} hp | hitgroup: {} | {} health remaining\n", name, damage, part, health ) );
	}

	/* ---- performance ( csgo misc.cpp performance( ) ): only the knobs cs2 still has ---- */
	struct knob_t {
		const char* m_name;
		bool* m_variable;
		int m_value;
		bool m_captured = false;
		std::string m_stored{ };
	};

	std::string convar_text( CConVar* convar )
	{
		CConVar* const ref = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( "viewmodel_fov" ) : nullptr;
		if ( ref && convar->nType == ref->nType )
			return std::format( "{}", convar->value.fl );
		return std::format( "{}", convar->value.i32 );
	}

	void performance( const bool restore )
	{
		const bool enabled = !restore && GET_VARIABLE( g_variables.m_performance, bool );

		/* engine sleeps while unfocused ( recording tabbed out ); csgo's cl_threaded_bone_setup / cl_forcepreload / mat_queue_mode are gone */
		static knob_t knobs[] = { { "engine_no_focus_sleep", &GET_VARIABLE( g_variables.m_performance_no_focus_sleep, bool ), 0 } };

		for ( knob_t& knob : knobs ) {
			CConVar* const convar = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( knob.m_name ) : nullptr;
			if ( !convar )
				continue;
			if ( !enabled || !*knob.m_variable ) {
				if ( knob.m_captured ) {
					n_misc_impl::exec_now( std::format( "{} {}", knob.m_name, knob.m_stored ).c_str( ) );
					knob.m_captured = false;
				}
				continue;
			}
			if ( !knob.m_captured ) {
				knob.m_stored   = convar_text( convar );
				knob.m_captured = true;
				n_extras::log( "performance: %s was %s ( type %u ), setting %d", knob.m_name, knob.m_stored.c_str( ), convar->nType, knob.m_value );
				n_misc_impl::exec_now( std::format( "{} {}", knob.m_name, knob.m_value ).c_str( ) );
			}
		}

		/* stream / recorder hook in Present: high priority can starve its encoder process */
		static bool capture             = false;
		static double capture_next      = 0.0;
		if ( const double now = n_extras::now( ); now >= capture_next ) {
			capture_next   = now + 1.0;
			const bool was = capture;
			capture        = GetModuleHandleA( "DiscordHook64.dll" ) || GetModuleHandleA( "graphics-hook64.dll" ) || GetModuleHandleA( "nvspcap64.dll" );
			if ( capture != was )
				n_extras::log( "PERF: capture hook %s", capture ? "loaded ( high priority held off )" : "gone" );
		}

		const HANDLE process      = GetCurrentProcess( );
		static DWORD stored_class = 0;
		if ( enabled && GET_VARIABLE( g_variables.m_performance_high_priority, bool ) && !capture ) {
			if ( !stored_class && ( stored_class = GetPriorityClass( process ) ) != 0 )
				SetPriorityClass( process, HIGH_PRIORITY_CLASS );
		} else if ( stored_class ) {
			SetPriorityClass( process, stored_class );
			stored_class = 0;
		}

		static bool fast_cores = false;
		if ( const bool want = enabled && GET_VARIABLE( g_variables.m_performance_fast_cores, bool ); want != fast_cores ) {
			PROCESS_POWER_THROTTLING_STATE state{ };
			state.Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
			state.ControlMask = want ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION : 0;
			if ( !SetProcessInformation( process, ProcessPowerThrottling, &state, sizeof( state ) ) && want ) {
				state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
				SetProcessInformation( process, ProcessPowerThrottling, &state, sizeof( state ) );
			}
			fast_cores = want;
		}
	}

	std::atomic< bool > s_restore_done{ false };
}

void n_extras_system::setup( )
{
	if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) )
		s_con_color_msg = reinterpret_cast< con_color_msg_fn >( GetProcAddress( tier0, "?ConColorMsg@@YAXAEBVColor@@PEBDZZ" ) );
	n_extras::log( "system: ConColorMsg %s", s_con_color_msg ? "ok" : "missing" );
}

void n_extras_system::shutdown( )
{
	/* game thread restores convars on its next on_paint; render-thread-free state restored here */
	for ( int i = 0; i < 100 && !s_restore_done; i++ )
		Sleep( 10 );
	std::scoped_lock lock( s_log_mutex );
	s_log_lines.clear( );
}

void n_extras_system::on_frame_stage( int ) { }
void n_extras_system::on_override_view( CViewSetup* ) { }

void n_extras_system::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( !s_restore_done ) {
			performance( true );
			s_restore_done = true;
		}
		return;
	}
	performance( false );
}

void n_extras_system::on_render( ImDrawList* list )
{
	ImFont* const bold    = g_render.m_fonts[ e_font_names::font_name_tahoma_bd_12 ];
	ImFont* const regular = g_render.m_fonts[ e_font_names::font_name_tahoma_12 ];
	if ( !list || !bold || !regular )
		return;

	std::scoped_lock lock( s_log_mutex );
	const double now = n_extras::now( );
	while ( !s_log_lines.empty( ) && s_log_lines.front( ).m_end <= now )
		s_log_lines.pop_front( );

	/* ponytail: starts at y 5, csgo stacked under the spectator list ( g_ctx.m_last_spectators_y lives in f_hud's shim ) */
	const float x = 10.f, size = 15.f;
	float y        = 5.f;
	const ImVec4 accent = ImGui::GetStyleColorVec4( ImGuiCol_Accent );
	const auto block    = g_render.begin_stretch_block( list );
	for ( std::size_t i = 0; i < s_log_lines.size( ); i++ ) {
		const log_line_t& line = s_log_lines[ i ];
		float alpha            = 1.f;
		if ( const float left = static_cast< float >( line.m_end - now ); left < 0.5f ) {
			alpha = std::clamp( left, 0.f, 0.5f ) / 0.5f;
			if ( i == 0 && alpha < 0.2f )
				y -= size * ( 1.f - alpha / 0.2f );
		}

		const ImU32 shadow = ImGui::GetColorU32( ImVec4( 0.f, 0.f, 0.f, alpha ) );
		const ImU32 prefix = ImGui::GetColorU32( ImVec4( accent.x, accent.y, accent.z, alpha ) );
		const ImU32 text   = ImGui::GetColorU32( ImVec4( 1.f, 1.f, 1.f, alpha ) );

		list->AddText( bold, bold->FontSize, ImVec2( x + 1.f, y + 1.f ), shadow, line.m_prefix.c_str( ) );
		list->AddText( bold, bold->FontSize, ImVec2( x, y ), prefix, line.m_prefix.c_str( ) );
		const float width = bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, line.m_prefix.c_str( ) ).x;
		list->AddText( regular, regular->FontSize, ImVec2( x + width + 3.f + 1.f, y + 1.f ), shadow, line.m_text.c_str( ) );
		list->AddText( regular, regular->FontSize, ImVec2( x + width + 3.f, y ), text, line.m_text.c_str( ) );
		y += size;
	}
	g_render.end_stretch_block( block );
}

void n_extras_system::on_create_move( CUserCmd* ) { }

void n_extras_system::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !event || !name )
		return;
	if ( !std::strcmp( name, "player_hurt" ) )
		player_hurt( event );
}

void n_extras_system::on_level_init( const char* ) { }
void n_extras_system::on_level_shutdown( ) { }
