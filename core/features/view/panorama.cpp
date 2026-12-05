#include "view.h"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

/* panorama hud mods ( csgo scaleform.cpp passes ), all js run in the CSGOHud context, game thread only */
namespace
{
	/* PanoramaUIEngine001 vtable[13] = mov rax,[rcx+28h]; ret ( AccessUIEngine ), CUIEngine vtable[77] = RunScript ( "CUIEngine::RunScript (compile+run)" ) */
	using run_script_fn = void( __fastcall* )( void* engine, void* panel, const char* script, const char* origin, std::uint64_t flags );

	void* g_panorama            = nullptr;
	run_script_fn g_run_script = nullptr;
	void** g_hud_global         = nullptr;
	void** g_menu_global        = nullptr;
	bool g_resolved             = false;
	bool g_ready                = false;

	bool in_module( const void* address, HMODULE module )
	{
		MEMORY_BASIC_INFORMATION info{ };
		return address && VirtualQuery( address, &info, sizeof( info ) ) && info.AllocationBase == module;
	}

	void resolve( )
	{
		if ( g_resolved )
			return;
		g_resolved = true;

		const HMODULE panorama = GetModuleHandleA( "panorama.dll" );
		using create_fn        = void*( __cdecl* )( const char*, int* );
		const auto create      = panorama ? reinterpret_cast< create_fn >( GetProcAddress( panorama, "CreateInterface" ) ) : nullptr;
		g_panorama             = create ? create( "PanoramaUIEngine001", nullptr ) : nullptr;

		if ( std::uint8_t* site = Utils::Memory::SignatureScan( "client.dll", "48 8B 05 ? ? ? ? 48 85 C0 74 71" ) )
			g_hud_global = reinterpret_cast< void** >( Utils::Memory::RelativeAddress( site, 3, 7 ) );
		/* same root type as the hud global ( one dispatch on [rcx+1C0h]: 2 = hud, 3 / 4 = this one ), 1.42.0.1 */
		if ( std::uint8_t* site = Utils::Memory::SignatureScan( "client.dll", "4C 8B 05 ? ? ? ? 83 E9 02" ) )
			g_menu_global = reinterpret_cast< void** >( Utils::Memory::RelativeAddress( site, 3, 7 ) );

		if ( !g_panorama || !g_hud_global ) {
			MESSAGE_ERROR( "[f_view] panorama: engine %p hud global %p, hud mods off", g_panorama, g_hud_global );
			return;
		}

		void** const table      = *static_cast< void*** >( g_panorama );
		const auto* const access = static_cast< const std::uint8_t* >( table[ 13 ] );
		static constexpr std::uint8_t k_access[] = { 0x48, 0x8B, 0x41, 0x28, 0xC3 };
		if ( !in_module( access, panorama ) || std::memcmp( access, k_access, sizeof( k_access ) ) ) {
			MESSAGE_ERROR( "[f_view] panorama: AccessUIEngine slot 13 moved, hud mods off" );
			return;
		}
		g_ready = true;
		MESSAGE_INFO( "[f_view] panorama: engine %p, hud global %p, main menu global %p", g_panorama, g_hud_global, g_menu_global );
	}

	void* ui_engine( )
	{
		void* const engine = *reinterpret_cast< void** >( static_cast< std::uint8_t* >( g_panorama ) + 0x28 );
		if ( !engine )
			return nullptr;

		if ( !g_run_script ) {
			const HMODULE panorama = GetModuleHandleA( "panorama.dll" );
			void* const slot       = ( *static_cast< void*** >( engine ) )[ 77 ];
			/* RunScript prologue on 1.42.0.1: spill r9 r8 rdx, push rbp rbx rsi rdi r12 r14 r15 */
			static constexpr std::uint8_t k_prologue[] = { 0x4C, 0x89, 0x4C, 0x24, 0x20, 0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54,
				                                           0x24, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57 };
			if ( !in_module( slot, panorama ) || std::memcmp( slot, k_prologue, sizeof( k_prologue ) ) ) {
				MESSAGE_ERROR( "[f_view] panorama: RunScript slot 77 moved, hud mods off" );
				g_ready = false;
				return nullptr;
			}
			g_run_script = reinterpret_cast< run_script_fn >( slot );
		}
		return engine;
	}

	/* client hud global +8 = CSGOHud root IUIPanel ( vtable[48] FindChildTraverse at 0x180e78167 ) */
	void* hud_panel( )
	{
		void* const hud = g_hud_global ? *g_hud_global : nullptr;
		if ( !hud )
			return nullptr;
		void* const panel = *reinterpret_cast< void** >( static_cast< std::uint8_t* >( hud ) + 8 );
		return panel && *static_cast< void** >( panel ) ? panel : nullptr;
	}

	/* main menu root, lives the whole session; vtable must sit in a game image ( global not checked live by anything else ) */
	void* menu_panel( )
	{
		void* const root = g_menu_global ? *g_menu_global : nullptr;
		if ( !root )
			return nullptr;
		void* const panel = *reinterpret_cast< void** >( static_cast< std::uint8_t* >( root ) + 8 );
		const void* const vtable = panel ? *static_cast< void** >( panel ) : nullptr;
		if ( !in_module( vtable, GetModuleHandleA( "panorama.dll" ) ) && !in_module( vtable, GetModuleHandleA( "client.dll" ) ) ) {
			static bool logged = false;
			if ( !logged && panel ) {
				logged = true;
				MESSAGE_ERROR( "[f_view] panorama: main menu panel %p vtable %p not in panorama / client, esp preview main menu off", panel, vtable );
			}
			return nullptr;
		}
		return panel;
	}

	bool seh_run( void* engine, void* panel, const char* script )
	{
		__try {
			g_run_script( engine, panel, script, "", 1 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool run_on( void* panel, const char* script )
	{
		resolve( );
		if ( !g_ready )
			return false;

		void* const engine = ui_engine( );
		if ( !engine || !panel || !g_run_script )
			return false;

		if ( !seh_run( engine, panel, script ) ) {
			MESSAGE_ERROR( "[f_view] panorama: RunScript faulted, hud mods off" );
			g_ready = false;
			return false;
		}

		static bool announced = false;
		if ( !announced ) {
			announced = true;
			MESSAGE_INFO( "[f_view] panorama: first RunScript ok ( panel %p ), look for '[f_view]' $.Msg lines in the game console", panel );
		}
		return true;
	}

	bool run( const std::string& script )
	{
		resolve( );
		return g_ready && run_on( hud_panel( ), script.c_str( ) );
	}

	void replace( std::string& text, const char* key, const std::string& value )
	{
		const std::size_t length = std::strlen( key );
		for ( std::size_t at = text.find( key ); at != std::string::npos; at = text.find( key, at + value.size( ) ) )
			text.replace( at, length, value );
	}

	float real_time( ) { return static_cast< float >( static_cast< double >( GetTickCount64( ) ) / 1000.0 ); }

	std::string hex( const c_color& color )
	{
		char text[ 16 ]{ };
		std::snprintf( text, sizeof( text ), "#%02X%02X%02X%02X", color[ 0 ], color[ 1 ], color[ 2 ], color[ 3 ] );
		return text;
	}

	/* ---- hud colour ( csgo k_hud_color, cs2 wash classes from hud layouts: hud-colorize-wash / --hsv, cl-hud-wash-color ) ---- */
	const char k_hud_color[] = R"js(
(function() { try {
    var cp = $.GetContextPanel();
    var col = ${color}, bg = ${bgcolor}, add = ${addblend};
    if ( typeof BxAddDirty === 'undefined' ) BxAddDirty = false;
    var doblend = add !== null || BxAddDirty;
    var setblend = function( p ) { if ( doblend ) try { p.style.S2MixBlendMode = add; } catch(e) {} };
    var setwash = function( p, value ) {
        if ( value === null ) { try { p.style.washColor = null; } catch(e) {} return; }
        try { p.style.washColorFast = value; } catch(e) { try { p.style.washColor = value; } catch(e2) {} }
    };
    var count = 0;
    var paint = function( cls, prop, value ) {
        for ( var p of cp.FindChildrenWithClassTraverse( cls ) ) { try { p.style[ prop ] = value; } catch(e) {} setblend( p ); ++count; }
    };
    var wash = function( cls, value ) {
        for ( var p of cp.FindChildrenWithClassTraverse( cls ) ) {
            var crit = p.BHasClass( 'hud-HA--critical' ) || p.BHasClass( 'hud-HA-icon--health' ) && p.GetParent() && p.GetParent().BHasClass( 'hud-HA--critical' );
            setwash( p, crit ? null : value ); setblend( p ); ++count;
        }
    };
    paint( 'cl-hud-color', 'color', col );
    paint( 'cl-hud-background-color', 'backgroundColor', col );
    wash( 'cl-hud-wash-color', col );
    wash( 'hud-colorize-wash', col );
    wash( 'hud-colorize-wash--hsv', bg === null ? null : col );
    BxAddDirty = add !== null;
    if ( typeof BxHudColLogged === 'undefined' ) { BxHudColLogged = true; $.Msg( '[f_view] hud colour: ' + count + ' panels' ); }
} catch(e) { $.Msg( '[f_view] hud colour failed: ' + e ); } })();
)js";

	/* css hsv-transform 1:1 ( csgo scaleform hsv_transform, linear space ) */
	float srgb_to_linear( float x )
	{
		x = std::clamp( x, 0.f, 1.f );
		return x <= 0.04045f ? x / 12.92f : std::pow( ( x + 0.055f ) / 1.055f, 2.4f );
	}

	float linear_to_srgb( float x )
	{
		x = std::clamp( x, 0.f, 1.f );
		return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow( x, 1.f / 2.4f ) - 0.055f;
	}

	c_color hsv_transform( const c_color& input, const float saturation_scale, const float value_scale )
	{
		const float r = srgb_to_linear( input[ 0 ] / 255.f ), g = srgb_to_linear( input[ 1 ] / 255.f ), b = srgb_to_linear( input[ 2 ] / 255.f );
		const float high = std::max( r, std::max( g, b ) ), low = std::min( r, std::min( g, b ) );

		float v = high, s = high != 0.f ? ( high - low ) / high : 0.f, h = -1.f;
		if ( s != 0.f ) {
			const float d = high - low;
			h             = ( r == high ? ( g - b ) / d : g == high ? 2.f + ( b - r ) / d : 4.f + ( r - g ) / d ) * 60.f;
			if ( h < 0.f )
				h += 360.f;
		}
		h = std::fmod( h, 360.f );
		if ( h < 0.f )
			h += 360.f;
		s = std::min( s * saturation_scale, 1.f );
		v = std::min( v * value_scale, 1.f );

		float out[ 3 ] = { v, v, v };
		if ( s != 0.f ) {
			const float hue = ( h == 360.f ? 0.f : h ) / 60.f;
			const int i     = static_cast< int >( hue );
			const float f   = hue - static_cast< float >( i );
			const float p = v * ( 1.f - s ), q = v * ( 1.f - s * f ), t = v * ( 1.f - s * ( 1.f - f ) );
			const float table[ 6 ][ 3 ] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
			for ( int k = 0; k < 3; k++ )
				out[ k ] = table[ std::clamp( i, 0, 5 ) ][ k ];
		}
		return c_color( static_cast< int >( linear_to_srgb( out[ 0 ] ) * 255.f ), static_cast< int >( linear_to_srgb( out[ 1 ] ) * 255.f ),
		                static_cast< int >( linear_to_srgb( out[ 2 ] ) * 255.f ), static_cast< int >( input[ 3 ] ) );
	}

	/* movement trail sine wheel, phase snapped to 240 steps */
	c_color hud_rainbow( const float time, const float speed, const int alpha )
	{
		constexpr int k_steps = 240;
		const float turns     = time * speed / 6.2831853f;
		const float t         = std::floor( ( turns - std::floor( turns ) ) * k_steps ) * ( 6.2831853f / k_steps );
		const auto channel    = [ & ]( const float phase ) { return static_cast< int >( ( std::sin( t + phase ) + 1.f ) * 0.5f * 255.f ); };
		return c_color( channel( 0.f ), channel( 2.0943952f ), channel( 4.1887903f ), alpha );
	}

	struct hud_color_state_t {
		bool m_applied = false, m_add = false;
		unsigned int m_to = 0;
		float m_last = 0.f;
	} g_hud_color{ };

	void hud_color( const bool off )
	{
		const bool enabled  = !off && GET_VARIABLE( g_variables.m_panorama_hud_color, bool );
		const bool additive = enabled && GET_VARIABLE( g_variables.m_panorama_hud_color_additive, bool );
		if ( !enabled && !g_hud_color.m_applied )
			return;

		const float now    = real_time( );
		const bool rainbow = enabled && GET_VARIABLE( g_variables.m_panorama_hud_color_rainbow, bool );
		c_color chosen     = GET_VARIABLE( g_variables.m_panorama_hud_color_value, c_color );
		if ( rainbow )
			chosen = hud_rainbow( now, GET_VARIABLE( g_variables.m_panorama_hud_color_rainbow_speed, float ), chosen[ 3 ] );

		const unsigned int wanted = chosen.get_u32( );
		const bool same           = g_hud_color.m_to == wanted && g_hud_color.m_add == additive;
		if ( enabled && g_hud_color.m_applied && now - g_hud_color.m_last < ( same ? 1.f : rainbow ? 0.05f : 0.f ) )
			return;

		std::string js = k_hud_color;
		replace( js, "${color}", enabled ? "'" + hex( chosen ) + "'" : "null" );
		replace( js, "${bgcolor}", enabled ? "'" + hex( hsv_transform( chosen, 0.85f, 0.75f ) ) + "'" : "null" );
		replace( js, "${addblend}", additive ? "'additive'" : "null" );
		if ( !run( js ) )
			return;

		g_hud_color.m_last    = now;
		g_hud_color.m_applied = enabled;
		g_hud_color.m_to      = wanted;
		g_hud_color.m_add     = additive;
	}

	/* ---- hud element removal ( csgo k_hud_removal: geometry only, never visibility, marked so un-hide only touches ours ) ---- */
	const char k_hud_removal[] = R"js(
(function () {
    var cp = $.GetContextPanel();
    var hide = [ ${hide} ], show = [ ${show} ];
    var P = function ( key ) {
        try {
            if ( key.charAt( 0 ) === '.' ) return cp.FindChildrenWithClassTraverse( key.substring( 1 ) ) || [];
            var one = cp.FindChildTraverse( key ); return one ? [ one ] : [];
        } catch ( e ) { return []; }
    };
    var hid = 0;
    for ( var i = 0; i < hide.length; ++i ) {
        for ( var p of P( hide[ i ] ) ) {
            try { p.style.opacity = '0.0'; } catch ( e ) {}
            try { p.style.width = '0px'; } catch ( e ) {}
            try { p.style.height = '0px'; } catch ( e ) {}
            try { p.style.position = '-9999px -9999px 0px'; } catch ( e ) {}
            try { p.SetAttributeString( 'bxrm', '1' ); } catch ( e ) {}
            ++hid;
        }
    }
    for ( var k = 0; k < show.length; ++k ) {
        for ( var q of P( show[ k ] ) ) {
            var ours = false;
            try { ours = q.GetAttributeString( 'bxrm', '' ) === '1'; } catch ( e ) {}
            if ( !ours ) continue;
            try { q.style.opacity = null; } catch ( e ) {}
            try { q.style.width = null; } catch ( e ) {}
            try { q.style.height = null; } catch ( e ) {}
            try { q.style.position = null; } catch ( e ) {}
            try { q.SetAttributeString( 'bxrm', '' ); } catch ( e ) {}
        }
    }
    if ( ${log} ) $.Msg( '[f_view] hud removal: ' + hid + ' panels hidden for [' + hide.join( ',' ) + ']' );
})();
)js";

	struct hud_panel_t {
		int m_element;
		const char* m_key;
	};

	/* cs2 ids / classes from panorama/layout/hud/*.vxml_c ( 1.42.0.1 pak01 ) */
	constexpr hud_panel_t k_hud_panels[] = {
		{ hud_element_health, ".hud-HA-main" },
		{ hud_element_health, "HealthBar" },
		{ hud_element_ammo, ".hud-WPN-main" },
		{ hud_element_weapon_select, "HudWeaponSelection" },
		{ hud_element_killfeed, "HudDeathNotice" },
		{ hud_element_radar, "HudRadar" },
		{ hud_element_money, "HudMoney" },
		{ hud_element_timer, "HudTeamCounter" },
		{ hud_element_chat, "HudChat" },
		{ hud_element_chat, "ChatContainer" },
		{ hud_element_alerts, "HudAlerts" },
		{ hud_element_hint, ".hud-hint" },
		{ hud_element_radio, "HudRadio" },
		{ hud_element_vote, "HudVote" },
		{ hud_element_spectator, "HudSpecplayer__Bg" },
		{ hud_element_spectator, "HudSpectatorVignetting" },
		{ hud_element_freezepanel, "HudDeathPanel" },
		{ hud_element_winpanel, "HudWinPanel" },
		{ hud_element_c4_icon, ".weapon-selection-item--bomb" },
		{ hud_element_health, "ChudHealthPill" },
		{ hud_element_ammo, "ChudAmmoPill" },
		{ hud_element_weapon_select, "ChudWeapons" },
		{ hud_element_killfeed, "ChudKillfeed" },
		{ hud_element_timer, "ChudTimerPill" },
	};

	struct hud_removal_state_t {
		int m_mask    = 0;
		float m_heal  = 0.f;
		void* m_panel = nullptr;
	} g_removal{ };

	void hud_removal( const bool off )
	{
		int mask = 0;
		if ( !off && GET_VARIABLE( g_variables.m_remove_hud_elements, bool ) ) {
			const auto& removed = GET_VARIABLE( g_variables.m_removed_hud_elements, std::vector< bool > );
			for ( int e = 0; e < hud_element_max && e < static_cast< int >( removed.size( ) ); ++e )
				mask |= removed[ e ] ? 1 << e : 0;
		}
		if ( !mask && !g_removal.m_mask )
			return;

		resolve( );
		void* const panel = g_ready ? hud_panel( ) : nullptr;
		const float now   = real_time( );
		const bool change = mask != g_removal.m_mask || panel != g_removal.m_panel;
		if ( !change && ( !mask || now < g_removal.m_heal ) )
			return;

		std::string hide, show;
		for ( const auto& row : k_hud_panels ) {
			std::string& list = ( mask & ( 1 << row.m_element ) ) ? hide : show;
			list += std::string( list.empty( ) ? "'" : ",'" ) + row.m_key + "'";
		}

		std::string js = k_hud_removal;
		replace( js, "${hide}", hide );
		replace( js, "${show}", show );
		replace( js, "${log}", change ? "true" : "false" );
		if ( !run( js ) )
			return;

		g_removal.m_heal  = now + 1.f;
		g_removal.m_mask  = mask;
		g_removal.m_panel = panel;
	}

	/* ---- keep killfeed: own kill rows restamped every 1 s against the 7.5 s lifetime ( cs2 keeps SpawnTime / DeathNotice_Killer ) ---- */
	const char k_keep_killfeed[] = R"js(
try {
    var n = $.GetContextPanel().FindChildrenWithClassTraverse( 'DeathNotice_Killer' );
    for ( var i = 0; i < n.length; ++i ) {
        if ( n[ i ].BHasClass( 'FadeOut' ) || n[ i ].BHasClass( 'Available' ) )
            continue;
        n[ i ].SetAttributeString( 'SpawnTime', '${t}' );
    }
} catch(e) {}
)js";

	bool g_killfeed_reset = false;

	void keep_killfeed( const bool off )
	{
		static float next_refresh = 0.f;

		const bool reset = g_killfeed_reset;
		g_killfeed_reset = false;

		CGlobalVars* const globals = Interfaces::GlobalVars( );
		if ( off || !GET_VARIABLE( g_variables.m_keep_killfeed, bool ) || !globals )
			return;

		const float now = real_time( );
		if ( !reset && now < next_refresh && now > next_refresh - 2.f )
			return;
		next_refresh = now + 1.f;

		char time_text[ 32 ]{ };
		std::snprintf( time_text, sizeof( time_text ), "%.3f", reset ? 0.f : globals->CurTime );
		std::string js = k_keep_killfeed;
		replace( js, "${t}", time_text );
		run( js );
	}

	/* ---- hud aspect: CSGOHud root squeezed to the wanted shape then scaled back out ( csgo k_hud_aspect ) ---- */
	const char k_hud_aspect[] = R"js(
try {
    var cp = $.GetContextPanel();
    cp.style.width = '${pct}%';
    cp.style.horizontalAlign = 'center';
    cp.style.transform = 'scale3d( ${scale}, 1.0, 1.0 )';
    var ids = [ 'VisiblePlayerIDs', 'VisiblePlayerPings' ];
    for ( var i = 0; i < ids.length; ++i ) {
        var p = cp.FindChildTraverse( ids[ i ] );
        if ( p ) { p.style.transformOrigin = '0% 0%'; p.style.transform = 'scale3d( ${inv}, 1.0, 1.0 )'; }
    }
} catch(e) {}
)js";

	const char k_hud_aspect_restore[] = R"js(
try {
    var cp = $.GetContextPanel();
    cp.style.width = '100%';
    cp.style.horizontalAlign = 'left';
    cp.style.transform = 'none';
    var ids = [ 'VisiblePlayerIDs', 'VisiblePlayerPings' ];
    for ( var i = 0; i < ids.length; ++i ) {
        var p = cp.FindChildTraverse( ids[ i ] );
        if ( p ) { p.style.transformOrigin = null; p.style.transform = null; }
    }
} catch(e) {}
)js";

	struct hud_aspect_state_t {
		float m_applied = 0.f;
		void* m_panel   = nullptr;
	} g_aspect{ };

	void hud_aspect( const bool off )
	{
		const bool enabled = !off && n_view::aspect_hud( );
		if ( !enabled && g_aspect.m_applied == 0.f )
			return;

		const float screen_width = static_cast< float >( n_view::g_screen_width.load( ) );
		const float screen_height = static_cast< float >( n_view::g_screen_height.load( ) );
		if ( screen_width <= 0.f || screen_height <= 0.f )
			return;

		resolve( );
		void* const panel = g_ready ? hud_panel( ) : nullptr;
		if ( panel != g_aspect.m_panel ) {
			g_aspect.m_panel   = panel;
			g_aspect.m_applied = 0.f;
			if ( !enabled )
				return;
		}

		const float wanted = enabled ? n_view::aspect_wanted( ) : 0.f;
		if ( g_aspect.m_applied == wanted )
			return;

		if ( !enabled ) {
			if ( run( k_hud_aspect_restore ) )
				g_aspect.m_applied = 0.f;
			return;
		}

		const float screen = screen_width / screen_height;
		const float ratio  = std::clamp( wanted, 0.1f, screen );
		char pct[ 32 ]{ }, scale[ 32 ]{ }, inv[ 32 ]{ };
		std::snprintf( pct, sizeof( pct ), "%.4f", ratio / screen * 100.f );
		std::snprintf( scale, sizeof( scale ), "%.4f", screen / ratio );
		std::snprintf( inv, sizeof( inv ), "%.6f", ratio / screen );

		std::string js = k_hud_aspect;
		replace( js, "${pct}", pct );
		replace( js, "${scale}", scale );
		replace( js, "${inv}", inv );
		if ( run( js ) )
			g_aspect.m_applied = wanted;
	}

	bool g_restored = false;
}

namespace
{
	std::mutex g_queue_lock;
	std::vector< std::string > g_queue{ };
}

/* ---- esp preview agent: hidden MapPlayerPreviewPanel ( ZOPA model_preview.cpp ), game draws the agent into a composition layer,
        GetResourceView hands us that layer's srv when panorama samples it. second panel = occluded twin ( occluded chams / glow ) ---- */
namespace n_esp
{
	std::uint32_t preview_paired_gen( );
	std::uint32_t preview_twin_serial( );
}

namespace
{
	const char k_esp_preview_ensure[] = R"js(
(function() { try {
    var root = $.GetContextPanel();
    if ( !root ) return;
    var c = root.FindChildTraverse( 'BotoxEspPreviewRoot' );
    var p = c && c.IsValid() ? c.FindChildTraverse( 'BotoxEspPreview' ) : null;
    var seq = 't_main_menu_rifle_awp_lookat';
    var make = function( id, tex ) {
        var q = $.CreatePanel( 'MapPlayerPreviewPanel', c, id, {
            map: 'ui/buy_menu',
            camera: 'cam_loadoutmenu_ct',
            'require-composition-layer': true,
            'composition-layer-texture-name': tex,
            playermodel: 'agents/models/tm_professional/tm_professional_varj.vmdl',
            playername: 'vanity_character',
            animgraphcharactermode: 'main-menu',
            pose_sequence: seq,
            player: true,
            mouse_rotate: false,
            sync_spawn_addons: true,
            'transparent-background': true,
            'pin-fov': 'vertical',
            csm_split_plane0_distance_override: '120.0',
            hittest: false,
            style: 'width: 100%; height: 100%;'
        } );
        if ( !q ) return null;
        try { if ( q.EquipPlayerWithItem && typeof BigInt === 'function' ) q.EquipPlayerWithItem( BigInt( '0xF000000000000000' ) | BigInt( 40 ) ); } catch(e) {}
        var flip = false;
        var keep = function() { try { if ( !q || !q.IsValid() ) return; flip = !flip; q.style.opacity = flip ? '1.0' : '0.999'; $.Schedule( 0.5, keep ); } catch(e) {} };
        $.Schedule( 0.5, keep );
        $.Msg( '[f_view] esp preview panel created ( ' + tex + ' )' );
        return q;
    };
    if ( ${fresh} || !p || !p.IsValid() ) {
        if ( c && c.IsValid() ) { try { c.DeleteAsync( 0.0 ); } catch(e) {} }
        c = $.CreatePanel( 'Panel', root, 'BotoxEspPreviewRoot', {
            hittest: false,
            style: 'width: 1024px; height: 1024px; opacity: 0.01; brightness: 0.0; wash-color: #00000000; position: 0px 0px 0px; z-index: -99999;'
        } );
        if ( !c ) return;
        p = make( 'BotoxEspPreview', '${tex}' );
        if ( !p ) return;
        var box = c;
        var replay = function() { try {
            if ( !box || !box.IsValid() ) return;
            [ 'BotoxEspPreview', 'BotoxEspPreviewOccluded' ].forEach( function( id ) {
                var q = box.FindChildTraverse( id );
                if ( q && q.IsValid() && q.PlaySequence ) q.PlaySequence( seq );
            } );
            $.Schedule( 8.0, replay );
        } catch(e) {} };
        $.Schedule( 0.2, replay );
    }
    var o = c.FindChildTraverse( 'BotoxEspPreviewOccluded' );
    if ( ( !o || !o.IsValid() ) && ${occ} ) o = make( 'BotoxEspPreviewOccluded', '${tex_occ}' );
    if ( p.SetReadyForDisplay ) p.SetReadyForDisplay( true );
    if ( o && o.IsValid() && o.SetReadyForDisplay ) o.SetReadyForDisplay( true );
} catch(e) { $.Msg( '[f_view] esp preview ensure: ' + e ); } })();
)js";

	const char k_esp_preview_pause[] = R"js(
(function() { try {
    var root = $.GetContextPanel();
    [ 'BotoxEspPreview', 'BotoxEspPreviewOccluded' ].forEach( function( id ) {
        var p = root.FindChildTraverse( id );
        if ( p && p.IsValid() && p.SetReadyForDisplay ) p.SetReadyForDisplay( false );
    } );
} catch(e) {} })();
)js";

	/* twin agent just spawned: restart both on the same frame, again once the twin's animgraph is up */
	const char k_esp_preview_sync[] = R"js(
(function() { try {
    var sync = function() { try {
        var c = $.GetContextPanel().FindChildTraverse( 'BotoxEspPreviewRoot' );
        if ( !c || !c.IsValid() ) return;
        [ 'BotoxEspPreview', 'BotoxEspPreviewOccluded' ].forEach( function( id ) {
            var q = c.FindChildTraverse( id );
            if ( q && q.IsValid() && q.PlaySequence ) q.PlaySequence( 't_main_menu_rifle_awp_lookat' );
        } );
    } catch(e) {} };
    sync();
    $.Schedule( 0.5, sync );
} catch(e) {} })();
)js";

	const char k_esp_preview_delete[] = R"js(
(function() { try {
    var c = $.GetContextPanel().FindChildTraverse( 'BotoxEspPreviewRoot' );
    if ( c && c.IsValid() ) c.DeleteAsync( 0.0 );
} catch(e) {} })();
)js";

	/* [ visible, occluded twin ][ root kind ]; no name may contain another ( hook matches with strstr ) */
	constexpr const char* k_esp_preview_tex[ 2 ][ 2 ] = { { "botox_esp_preview_menu", "botox_esp_preview_hud" },
		                                                  { "botox_esp_occluded_menu", "botox_esp_occluded_hud" } };
	constexpr std::uint64_t k_esp_preview_want_ms  = 400;
	constexpr std::uint64_t k_esp_preview_fresh_ms = 2000;

	/* render thread stamps it every frame the preview window draws */
	std::atomic< std::uint64_t > g_esp_preview_wanted{ 0 };
	/* game thread: 0 = main menu root, 1 = hud root; hook takes only the live root's layer so a second panel can't flip-flop */
	std::atomic< int > g_esp_preview_root_kind{ 0 };
	std::atomic< std::uint64_t > g_esp_preview_seen[ 2 ]{ };
	/* bumped per fresh panel set: esp drops its agent pairing ( esp.cpp update_preview ) */
	std::atomic< std::uint32_t > g_esp_preview_gen{ 0 };

	/* game thread */
	struct esp_preview_state_t {
		void* m_root          = nullptr;
		std::uint64_t m_next  = 0;
		bool m_shown          = false;
		bool m_cleaned        = false;
		bool m_occ_asked      = false;
		std::uint32_t m_synced_twin = 0;
	} g_esp_preview{ };

	/* srv refs we own; replaced views retire ( render thread may still have them in this frame's draw data ), freed on unload */
	std::mutex g_esp_srv_lock;
	ID3D11ShaderResourceView* g_esp_srv[ 2 ]{ };
	std::vector< ID3D11ShaderResourceView* > g_esp_srv_retired{ };
	bool g_esp_srv_dead = false;

	/* rendersystemdx11 CTextureManagerDx11::GetResourceView ( this, handle, dimension, srgb, parameter name ), 1.42.0.1 0x1800187c0;
	   handle[0] = texture data ( +0x10 linear srv, +0x18 srgb srv ), *handle[1] = texture name */
	using get_resource_view_fn = ID3D11ShaderResourceView*( __fastcall* )( void*, void**, char, char, const char* );
	get_resource_view_fn o_get_resource_view = nullptr;

	bool seh_preview_view( void** handle, const char* wanted, ID3D11ShaderResourceView*& view )
	{
		__try {
			const char* const* const name_slot = static_cast< const char* const* >( handle[ 1 ] );
			const char* const name             = name_slot ? *name_slot : nullptr;
			if ( !name || !std::strstr( name, wanted ) )
				return false;
			/* original's residency gate ( handle+0x20 > 0 ) before handle[0]: torn-down layer keeps a stale data pointer */
			if ( *reinterpret_cast< const int* >( reinterpret_cast< const std::uint8_t* >( handle ) + 0x20 ) <= 0 )
				return false;
			const auto* const data = static_cast< const std::uint8_t* >( handle[ 0 ] );
			view = data ? *reinterpret_cast< ID3D11ShaderResourceView* const* >( data + 0x10 ) : nullptr;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void esp_preview_store( ID3D11ShaderResourceView* view, const int which )
	{
		g_esp_preview_seen[ which ].store( GetTickCount64( ), std::memory_order_relaxed );
		{
			std::lock_guard lock( g_esp_srv_lock );
			if ( g_esp_srv_dead || view == g_esp_srv[ which ] )
				return;
			view->AddRef( );
			if ( g_esp_srv[ which ] )
				g_esp_srv_retired.push_back( g_esp_srv[ which ] );
			g_esp_srv[ which ] = view;
			while ( g_esp_srv_retired.size( ) > 64 ) {
				g_esp_srv_retired.front( )->Release( );
				g_esp_srv_retired.erase( g_esp_srv_retired.begin( ) );
			}
		}

		/* a flip-flop between two matching layers would log every call */
		static std::atomic< int > s_logged{ 0 };
		if ( s_logged.fetch_add( 1 ) >= 8 )
			return;
		D3D11_TEXTURE2D_DESC desc{ };
		ID3D11Resource* resource = nullptr;
		view->GetResource( &resource );
		if ( resource ) {
			ID3D11Texture2D* texture = nullptr;
			if ( SUCCEEDED( resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) ) ) && texture ) {
				texture->GetDesc( &desc );
				texture->Release( );
			}
			resource->Release( );
		}
		MESSAGE_INFO( "[f_view] esp preview: agent layer srv %p %ux%u fmt %d ( %s )", view, desc.Width, desc.Height, static_cast< int >( desc.Format ),
		              k_esp_preview_tex[ which ][ g_esp_preview_root_kind.load( ) ] );
	}

	ID3D11ShaderResourceView* __fastcall hk_get_resource_view( void* manager, void** handle, const char dimension, const char srgb, const char* parameter )
	{
		ID3D11ShaderResourceView* const srv = o_get_resource_view( manager, handle, dimension, srgb, parameter );
		if ( !srv || !handle || g_ctx.m_unloading ||
		     GetTickCount64( ) - g_esp_preview_wanted.load( std::memory_order_relaxed ) > k_esp_preview_want_ms )
			return srv;

		const int kind = g_esp_preview_root_kind.load( std::memory_order_relaxed );
		for ( int which = 0; which < 2; ++which ) {
			ID3D11ShaderResourceView* view = nullptr;
			if ( seh_preview_view( handle, k_esp_preview_tex[ which ][ kind ], view ) ) {
				esp_preview_store( view ? view : srv, which );
				break;
			}
		}
		return srv;
	}

	/* game thread, every paint ( main menu too ) */
	void esp_preview_frame( const bool off )
	{
		resolve( );
		if ( !g_ready )
			return;

		const bool in_game = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );

		if ( off ) {
			if ( !g_esp_preview.m_cleaned ) {
				g_esp_preview.m_cleaned = true;
				if ( void* const menu = menu_panel( ) )
					run_on( menu, k_esp_preview_delete );
				if ( void* const hud = in_game ? hud_panel( ) : nullptr )
					run_on( hud, k_esp_preview_delete );
			}
			return;
		}

		void* const root          = in_game ? hud_panel( ) : menu_panel( );
		const std::uint64_t now   = GetTickCount64( );
		const bool wanted         = now - g_esp_preview_wanted.load( std::memory_order_relaxed ) < k_esp_preview_want_ms;

		if ( !wanted || !root ) {
			if ( g_esp_preview.m_shown && root && root == g_esp_preview.m_root )
				run_on( root, k_esp_preview_pause );
			g_esp_preview.m_shown = false;
			return;
		}

		/* occluded twin spawns only once esp has paired the visible agent, so the next new agent is the twin */
		const bool root_changed = root != g_esp_preview.m_root;
		const bool occ          = !root_changed && n_esp::preview_paired_gen( ) == g_esp_preview_gen.load( std::memory_order_relaxed );

		const std::uint32_t twin = n_esp::preview_twin_serial( );
		if ( !root_changed && twin != g_esp_preview.m_synced_twin ) {
			g_esp_preview.m_synced_twin = twin;
			const bool synced = run_on( root, k_esp_preview_sync );
			MESSAGE_INFO( "[f_view] esp preview: twin %u paired, anim resync %s", twin, synced ? "ok" : "FAILED" );
		}
		if ( !root_changed && g_esp_preview.m_shown && now < g_esp_preview.m_next && occ == g_esp_preview.m_occ_asked )
			return;

		/* esc menu in game is the main menu root: drop its copy ( its paused agents would confuse the pairing ), hud one renders */
		if ( root_changed ) {
			if ( in_game )
				if ( void* const menu = menu_panel( ) )
					run_on( menu, k_esp_preview_delete );
			g_esp_preview_gen.fetch_add( 1, std::memory_order_relaxed );
		}

		const int kind = in_game ? 1 : 0;
		g_esp_preview_root_kind.store( kind );
		std::string js = k_esp_preview_ensure;
		replace( js, "${tex}", k_esp_preview_tex[ 0 ][ kind ] );
		replace( js, "${tex_occ}", k_esp_preview_tex[ 1 ][ kind ] );
		replace( js, "${occ}", occ ? "true" : "false" );
		replace( js, "${fresh}", root_changed ? "true" : "false" );
		const bool ok = run_on( root, js.c_str( ) );
		if ( root_changed )
			MESSAGE_INFO( "[f_view] esp preview: ensure on %s root %p %s", in_game ? "hud" : "main menu", root, ok ? "ok" : "FAILED" );

		g_esp_preview.m_root      = root;
		g_esp_preview.m_shown     = ok;
		g_esp_preview.m_occ_asked = occ;
		g_esp_preview.m_next      = now + 2000;
	}
}

void n_view::esp_preview_setup( )
{
	/* unique: GetResourceViewForMipLevel ( +0x540 ) shares the prologue, splits at cmp r8b,-1 ( mip one loads r9 first ) */
	if ( !HooksManager::CreateHook( "f_view GetResourceView", "rendersystemdx11.dll",
	                                "48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 48 89 4C 24 ? 55 41 54 41 55 41 56 41 57 48 8D 6C 24 ? 48 81 EC ? ? ? ? "
	                                "33 FF 4D 0F BE F8 89 7D ? 45 0F B6 E1 4C 8B 2D ? ? ? ? 48 8B DA 48 85 D2 0F 84 ? ? ? ? 8B 42 20 85 C0 7E ? 4C 8B 32 "
	                                "4D 85 F6 75 ? 48 85 D2 0F 84 ? ? ? ? 48 8D 35 ? ? ? ? 48 89 7D ? 48 8B D6 48 8D 4D ? FF 15 ? ? ? ? 48 8B 43 08 "
	                                "48 8D 4C 24 ? 89 7C 24 ? 48 89 7C 24 ? C7 44 24 ? C8 00 00 C0 48 89 7D ? 48 89 7D ? 48 85 C0 0F 85 ? ? ? ? "
	                                "E8 ? ? ? ? E9 ? ? ? ? 41 80 FF FF",
	                                false, &o_get_resource_view, reinterpret_cast< void* >( hk_get_resource_view ) ) )
		MESSAGE_ERROR( "[f_view] esp preview: GetResourceView hook failed, preview keeps the outline figure" );
}

/* render thread ( menu ): marks the preview wanted, nullptr until the agent layer is live */
ID3D11ShaderResourceView* n_view::esp_preview_texture( const int which )
{
	const std::uint64_t now = GetTickCount64( );
	g_esp_preview_wanted.store( now, std::memory_order_relaxed );
	if ( now - g_esp_preview_seen[ which ].load( std::memory_order_relaxed ) > k_esp_preview_fresh_ms )
		return nullptr;
	std::lock_guard lock( g_esp_srv_lock );
	return g_esp_srv_dead ? nullptr : g_esp_srv[ which ];
}

std::uint32_t n_view::esp_preview_generation( ) { return g_esp_preview_gen.load( std::memory_order_relaxed ); }

/* render thread while unloading: last reader of the srvs is this thread, so freeing here can't pull one out of queued draw data */
void n_view::esp_preview_release( )
{
	std::lock_guard lock( g_esp_srv_lock );
	if ( g_esp_srv_dead )
		return;
	g_esp_srv_dead = true;
	for ( ID3D11ShaderResourceView*& view : g_esp_srv ) {
		if ( view )
			view->Release( );
		view = nullptr;
	}
	for ( ID3D11ShaderResourceView* const view : g_esp_srv_retired )
		view->Release( );
	g_esp_srv_retired.clear( );
}

/* any thread ( menu = render thread ): panorama is game thread only, queued for the next panorama_frame */
void n_view::run_hud_script( const char* script )
{
	if ( !script || !*script )
		return;
	std::lock_guard lock( g_queue_lock );
	g_queue.emplace_back( script );
}

void n_view::panorama_level_change( )
{
	g_hud_color.m_applied = false;
	g_removal             = { };
	g_aspect              = { };
}

void n_view::panorama_on_death( const bool )
{
	/* cs2 shows its own in-air kill icon ( huddeathnotice: .attackerinair #AttackerInAir, inairkill.vsvg ) */
}

bool n_view::panorama_restored( ) { return g_restored; }

/* engine + RunScript resolved and no fault so far ( resolved on the first queued script ) */
bool n_view::hud_script_ready( ) { return g_ready && g_run_script; }

void n_view::panorama_frame( )
{
	const bool off = ejecting( );

	if ( g_scaleform.m_should_force_update ) {
		g_scaleform.m_should_force_update = false;
		g_scaleform.m_should_force_reload = false;
		panorama_level_change( );
	}

	std::vector< std::string > queued;
	{
		std::lock_guard lock( g_queue_lock );
		queued.swap( g_queue );
	}

	const bool in_game = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );
	if ( in_game ) {
		for ( const std::string& script : queued )
			run( script );
		hud_color( off );
		hud_removal( off );
		keep_killfeed( off );
		hud_aspect( off );
	}
	esp_preview_frame( off );

	if ( off )
		g_restored = true;
}

/* round start: rows expire on their own lifetime again */
void n_view::panorama_round_reset( ) { g_killfeed_reset = true; }

/* menu debug button ( menu_deps stub replacement ): the context panel argument is ignored, cs2 hud root only */
void n_scaleform::uiengine_t::run_script( void*, const char* script, const char*, int, int, bool, bool )
{
	n_view::run_hud_script( script );
}
