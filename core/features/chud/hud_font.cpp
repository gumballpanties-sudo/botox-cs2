#include "chud.h"
#include "../../../ext/minhook/minhook.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

/* botox csgo hacks/misc/hud_font 1:1. default hud font, live: no fonts.conf edit, no restart.
   1. picked font FILE -> FcFreeTypeQuery -> FcFontSetAdd into the application set of the fontconfig config panorama uses
      ( cs2 ships the same libfontconfig-1 / libpango-1.0-0 / libpangoft2-1.0-0 / libfreetype-6 stack, exports checked )
   2. pango_fc_font_map_cache_clear after every add ( fontmap from the pango hooks )
   3. family swap in the pango hooks: leading Stratum2* token -> picked family, fallbacks kept
   4. js walk under CSGOHud pokes text panels after a change ( relayout = new pango request ) + scale / nudge transform
   RULE pango / fontconfig writes only on panorama's text thread ( on_text_thread ), never the game thread */
using namespace n_chud_impl;

namespace
{
	struct fc_api_t {
		void* ( *get_current )( )                                                = nullptr;
		void* ( *get_fonts )( void*, int )                                       = nullptr;
		void* ( *get_blanks )( void* )                                           = nullptr;
		void* ( *freetype_query )( const unsigned char*, unsigned int, void*, int* ) = nullptr;
		int ( *font_set_add )( void*, void* )                                    = nullptr;
		void* ( *pattern_create )( )                                             = nullptr;
		int ( *pattern_add_string )( void*, const char*, const unsigned char* )  = nullptr;
		int ( *config_substitute )( void*, void*, int )                          = nullptr;
		void ( *default_substitute )( void* )                                    = nullptr;
		void* ( *font_match )( void*, void*, int* )                              = nullptr;
		int ( *pattern_get_string )( const void*, const char*, int, unsigned char** ) = nullptr;
		void ( *pattern_destroy )( void* )                                       = nullptr;
		int ( *get_version )( )                                                  = nullptr;
		bool ok                                                                  = false;
	};

	constexpr int k_set_application = 1; /* FcSetApplication */
	constexpr int k_match_pattern   = 0; /* FcMatchPattern */
	constexpr int k_match_scan      = 2; /* FcMatchScan */

	/* every stock hud / menu request starts with one of these ( "Stratum2", "Stratum2 Bold", "Stratum2 Bold Monodigit" ) */
	constexpr const char* k_stock_prefix = "Stratum2";

	struct pango_api_t {
		void* ( *layout_get_context )( void* )   = nullptr;
		void* ( *context_get_font_map )( void* ) = nullptr;
		int ( *version )( )                      = nullptr;
		void ( *fc_cache_clear )( void* )        = nullptr;
	};

	/* filled once in setup ( game thread, before any hook is live ): no lazy static on the text thread */
	pango_api_t g_pango{ };
	fc_api_t g_fc{ };

	void load_apis( )
	{
		if ( const HMODULE core = GetModuleHandleA( "libpango-1.0-0.dll" ) ) {
			g_pango.layout_get_context   = reinterpret_cast< decltype( g_pango.layout_get_context ) >( GetProcAddress( core, "pango_layout_get_context" ) );
			g_pango.context_get_font_map = reinterpret_cast< decltype( g_pango.context_get_font_map ) >( GetProcAddress( core, "pango_context_get_font_map" ) );
			g_pango.version              = reinterpret_cast< decltype( g_pango.version ) >( GetProcAddress( core, "pango_version" ) );
		}
		if ( const HMODULE ft2 = GetModuleHandleA( "libpangoft2-1.0-0.dll" ) )
			g_pango.fc_cache_clear = reinterpret_cast< decltype( g_pango.fc_cache_clear ) >( GetProcAddress( ft2, "pango_fc_font_map_cache_clear" ) );
		MESSAGE_INFO( "[f_chud] HUDFONT: pango %d cache_clear %p", g_pango.version ? g_pango.version( ) : -1, g_pango.fc_cache_clear );

		const HMODULE mod = GetModuleHandleA( "libfontconfig-1.dll" );
		if ( !mod ) {
			MESSAGE_ERROR( "[f_chud] HUDFONT: libfontconfig-1.dll not loaded" );
			return;
		}
		const auto get = [ & ]( auto& fn, const char* name ) {
			fn = reinterpret_cast< std::remove_reference_t< decltype( fn ) > >( GetProcAddress( mod, name ) );
			if ( !fn )
				MESSAGE_ERROR( "[f_chud] HUDFONT: export %s missing", name );
			return fn != nullptr;
		};
		g_fc.ok = get( g_fc.get_current, "FcConfigGetCurrent" ) & get( g_fc.get_fonts, "FcConfigGetFonts" ) & get( g_fc.get_blanks, "FcConfigGetBlanks" ) &
		          get( g_fc.freetype_query, "FcFreeTypeQuery" ) & get( g_fc.font_set_add, "FcFontSetAdd" ) & get( g_fc.pattern_create, "FcPatternCreate" ) &
		          get( g_fc.pattern_add_string, "FcPatternAddString" ) & get( g_fc.config_substitute, "FcConfigSubstitute" ) &
		          get( g_fc.default_substitute, "FcDefaultSubstitute" ) & get( g_fc.font_match, "FcFontMatch" ) &
		          get( g_fc.pattern_get_string, "FcPatternGetString" ) & get( g_fc.pattern_destroy, "FcPatternDestroy" );
		get( g_fc.get_version, "FcGetVersion" );
		MESSAGE_INFO( "[f_chud] HUDFONT: fontconfig %d ok %d", g_fc.get_version ? g_fc.get_version( ) : -1, g_fc.ok );
	}

	std::string lower( std::string s )
	{
		std::transform( s.begin( ), s.end( ), s.begin( ), []( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		return s;
	}

	std::string pattern_string( void* pattern, const char* object )
	{
		unsigned char* value = nullptr;
		if ( g_fc.pattern_get_string( pattern, object, 0, &value ) != 0 || !value ) /* FcResultMatch = 0 */
			return { };
		return reinterpret_cast< const char* >( value );
	}

	std::string match_family( void* config, const std::string& family, std::string* file )
	{
		void* pattern = g_fc.pattern_create( );
		if ( !pattern )
			return { };
		g_fc.pattern_add_string( pattern, "family", reinterpret_cast< const unsigned char* >( family.c_str( ) ) );
		g_fc.config_substitute( config, pattern, k_match_pattern );
		g_fc.default_substitute( pattern );

		int result  = 0;
		void* match = g_fc.font_match( config, pattern, &result );
		std::string got;
		if ( match ) {
			got = pattern_string( match, "family" );
			if ( file )
				*file = pattern_string( match, "file" );
			g_fc.pattern_destroy( match );
		}
		g_fc.pattern_destroy( pattern );
		return got;
	}

	/* ${mode} 'poke' = every text panel: letter-spacing on + off ( relayout -> fresh pango request -> swapped family ) + transform;
	   'tick' = transform on rows made since; 'off' = transform null, tags cleared. ${report} = counts to the console ( $.Msg ) */
	const char* k_walk = R"js(
(function () {
    var mode = ${mode};
    var xf = ${xf};
    var total = 0, text = 0, wrote = 0, cleaned = 0, skipped = 0, err = '';
    var overflows = function ( p ) {
        try {
            var lw = p.actuallayoutwidth, lh = p.actuallayoutheight, cw = p.contentwidth, ch = p.contentheight;
            if ( typeof lw !== 'number' || typeof cw !== 'number' ) return false;
            return cw > lw + 1 || ( typeof lh === 'number' && typeof ch === 'number' && ch > lh + 1 );
        } catch ( x ) { return false; }
    };
    var leftover = function ( p ) {
        try {
            var f = p.style.font;
            if ( typeof f !== 'string' ) return false;
            var parts = f.split( ' ' );
            return parts.length > 3 && parts[ 2 ] === '0.0' && parts.slice( 3 ).join( ' ' ).indexOf( 'Stratum2' ) !== 0;
        } catch ( x ) { return false; }
    };
    var poke = function ( p ) {
        try { p.style.letterSpacing = '0.01px'; p.style.letterSpacing = null; } catch ( x ) { if ( !err ) err = 'poke:' + x; }
    };
    var walk = function ( p ) {
        ++total;
        var t = '';
        try { t = p.paneltype; } catch ( x ) {}
        var isText = t === 'Label' || t === 'TextEntry';
        if ( !isText ) { try { isText = typeof p.text === 'string'; } catch ( x ) {} }
        if ( isText ) {
            ++text;
            try {
                var tag = p.GetAttributeString( 'bxfont', '' );
                if ( mode === 'off' ) {
                    if ( tag !== '' ) {
                        p.style.transform = null;
                        p.SetAttributeString( 'bxfont', '' );
                    }
                    if ( leftover( p ) ) { p.style.font = null; ++cleaned; }
                    poke( p );
                    ++wrote;
                } else if ( mode === 'poke' || tag !== xf ) {
                    if ( mode === 'poke' ) {
                        if ( leftover( p ) ) { p.style.font = null; ++cleaned; }
                        poke( p );
                    }
                    if ( xf !== '' && overflows( p ) ) { if ( tag !== '' ) p.style.transform = null; ++skipped; }
                    else p.style.transform = xf === '' ? null : xf;
                    p.SetAttributeString( 'bxfont', xf );
                    ++wrote;
                }
            } catch ( x ) { if ( !err ) err = '' + x; }
        }
        var n = 0;
        try { if ( typeof p.GetChildCount === 'function' ) n = p.GetChildCount(); } catch ( x ) { if ( !err ) err = '' + x; }
        for ( var i = 0; i < n; ++i ) {
            var c = null;
            try { c = p.GetChild( i ); } catch ( x ) {}
            if ( c ) walk( c );
        }
    };
    var root = $.GetContextPanel();
    try { walk( root ); } catch ( x ) { if ( !err ) err = '' + x; }
    if ( ${report} )
        $.Msg( '[f_chud] HUDFONT js mode=' + mode + ' panels=' + total + ' text=' + text + ' wrote=' + wrote + ' cleaned=' + cleaned + ' skip=' + skipped + ( err ? ' err=' + err : '' ) );
})();
)js";

	/* hook side ( panorama text thread ) vs game thread */
	std::atomic< void* > g_fontmap{ nullptr };
	std::atomic< int > g_list_calls{ 0 };

	std::mutex g_job_mutex;
	std::atomic< bool > g_job_queued{ false };
	std::vector< void* > g_job_patterns{ };
	std::string g_job_family{ };
	bool g_job_clear = false;
	std::string g_job_warning{ };

	std::mutex g_hook_mutex;
	std::string g_hook_family{ };
	std::string g_hook_out{ };
	std::vector< std::string > g_seen_requests{ };
	std::atomic< float > g_hook_scale{ 1.f };
	std::atomic< int > g_hook_quality{ 0 };

	/* game thread */
	struct state_t {
		std::string m_added{ }, m_family{ }, m_applied{ }, m_pending{ }, m_xf{ };
		bool m_apply_at_once = false, m_xf_dirty = false, m_quality_dirty = false;
		float m_pending_since = 0.f, m_next_walk = 0.f, m_poke_at = 0.f, m_scale_dirty_at = 0.f;
		std::vector< std::string > m_in_set{ };
	} g{ };
	std::atomic< bool > g_apply_now{ false };

	void queue_cache_clear( )
	{
		std::lock_guard< std::mutex > lock( g_job_mutex );
		g_job_clear  = true;
		g_job_queued = true;
	}

	/* FcFreeTypeQuery faces -> job queue ( once per path ) -> family */
	std::string queue_path( const std::string& path )
	{
		void* config = g_fc.ok ? g_fc.get_current( ) : nullptr;
		if ( !config || !g_fc.get_fonts( config, k_set_application ) ) {
			MESSAGE_ERROR( "[f_chud] HUDFONT: no application font set ( config %p )", config );
			return { };
		}

		std::string family;
		if ( std::find( g.m_in_set.begin( ), g.m_in_set.end( ), path ) == g.m_in_set.end( ) ) {
			std::vector< void* > faces;
			int count = 1;
			for ( int id = 0; id < count; ++id ) { /* .ttc = several faces */
				void* pattern = g_fc.freetype_query( reinterpret_cast< const unsigned char* >( path.c_str( ) ), id, g_fc.get_blanks( config ), &count );
				if ( !pattern ) {
					MESSAGE_ERROR( "[f_chud] HUDFONT: FcFreeTypeQuery %s face %d failed", path.c_str( ), id );
					break;
				}
				g_fc.config_substitute( config, pattern, k_match_scan );
				const std::string got = pattern_string( pattern, "family" );
				if ( family.empty( ) )
					family = got;
				MESSAGE_INFO( "[f_chud] HUDFONT: queue %s face %d/%d \"%s\" %s", path.c_str( ), id, count, got.c_str( ), pattern_string( pattern, "style" ).c_str( ) );
				faces.push_back( pattern );
			}

			if ( family.empty( ) ) {
				for ( void* pattern : faces )
					g_fc.pattern_destroy( pattern );
			}
			else {
				g.m_in_set.push_back( path );
				std::lock_guard< std::mutex > lock( g_job_mutex );
				g_job_patterns.insert( g_job_patterns.end( ), faces.begin( ), faces.end( ) );
				g_job_clear  = true;
				g_job_queued = true;
			}
		}

		if ( family.empty( ) ) {
			int count     = 0;
			void* pattern = g_fc.freetype_query( reinterpret_cast< const unsigned char* >( path.c_str( ) ), 0, g_fc.get_blanks( config ), &count );
			if ( pattern ) {
				family = pattern_string( pattern, "family" );
				g_fc.pattern_destroy( pattern );
			}
		}
		return family;
	}

	std::string add_file( const std::string& display_name )
	{
		if ( !g_fc.ok )
			return { };

		const std::string path = g_fonts.find_path( display_name );
		std::string family;
		/* not a file we know: typed a family name ( shipped 'Noto Mono', 'Stratum2 Bold' ... ), hand it on as is */
		if ( path.empty( ) || GetFileAttributesA( path.c_str( ) ) == INVALID_FILE_ATTRIBUTES ) {
			MESSAGE_INFO( "[f_chud] HUDFONT: \"%s\" is no file ( %s ), using as family", display_name.c_str( ), path.c_str( ) );
			family = display_name;
		}
		else
			family = queue_path( path );

		if ( family.empty( ) ) {
			g_logger.print( ( "[hud font] \"" + display_name + "\" could not be read (" + path + ")\n" ).c_str( ) );
			return { };
		}

		std::lock_guard< std::mutex > lock( g_job_mutex );
		g_job_family = family;
		g_job_queued = true;
		return family;
	}

	void note_layout( void* layout )
	{
		if ( g_fontmap.load( std::memory_order_relaxed ) || !layout || !g_pango.layout_get_context || !g_pango.context_get_font_map )
			return;
		void* context = g_pango.layout_get_context( layout );
		void* fontmap = context ? g_pango.context_get_font_map( context ) : nullptr;
		if ( fontmap )
			g_fontmap.exchange( fontmap );
	}

	/* panorama_text_pango's layout build ( inside its text mutex ): the only place pango / fontconfig state is written */
	void on_text_thread( void* layout )
	{
		if ( layout )
			note_layout( layout );
		if ( !g_job_queued.load( std::memory_order_acquire ) )
			return;

		std::vector< void* > patterns;
		std::string family;
		bool clear    = false;
		void* fontmap = g_fontmap.load( );
		{
			std::lock_guard< std::mutex > lock( g_job_mutex );
			patterns.swap( g_job_patterns );
			family.swap( g_job_family );
			if ( g_job_clear && ( fontmap || !g_pango.fc_cache_clear ) ) {
				clear       = g_pango.fc_cache_clear != nullptr;
				g_job_clear = false;
			}
			g_job_queued = g_job_clear;
		}

		void* config = g_fc.ok ? g_fc.get_current( ) : nullptr;
		void* set    = config ? g_fc.get_fonts( config, k_set_application ) : nullptr;
		for ( void* pattern : patterns ) {
			const int added = set ? g_fc.font_set_add( set, pattern ) : 0; /* set owns the pattern now */
			if ( !added )
				g_fc.pattern_destroy( pattern );
		}

		if ( !family.empty( ) && config ) {
			std::string file;
			const std::string got = match_family( config, family, &file );
			if ( lower( got ) != lower( family ) ) {
				std::lock_guard< std::mutex > lock( g_job_mutex );
				g_job_warning = "[hud font] \"" + family + "\" added but fontconfig still picks \"" + got + "\"\n";
			}
		}

		if ( clear )
			g_pango.fc_cache_clear( fontmap );
	}

	const char* rewrite_request( const char* str )
	{
		if ( !str )
			return str;
		std::lock_guard< std::mutex > lock( g_hook_mutex );

		if ( g_seen_requests.size( ) < 96 && std::find( g_seen_requests.begin( ), g_seen_requests.end( ), str ) == g_seen_requests.end( ) )
			g_seen_requests.emplace_back( str );

		if ( g_hook_family.empty( ) )
			return str;
		const std::size_t prefix = std::strlen( k_stock_prefix );
		if ( std::strncmp( str, k_stock_prefix, prefix ) != 0 )
			return str;

		const char* rest = std::strchr( str, ',' );
		g_hook_out       = g_hook_family + ( rest ? rest : "" );
		return g_hook_out.c_str( );
	}

	int scale_size( const int size )
	{
		const float scale = g_hook_scale.load( std::memory_order_relaxed );
		if ( size <= 0 || std::fabs( scale - 1.f ) < 0.005f )
			return size;
		return static_cast< int >( size * scale + 0.5f );
	}

	/* FT_Load_Glyph flags -> m_def_hud_font_quality: 0 stock, 1 sharp ( full hinting ), 2 smooth ( light ), 3 unhinted */
	int glyph_flags( const int load_flags )
	{
		constexpr int k_no_hinting = 1 << 1, k_force_autohint = 1 << 5, k_target_mask = 0xF0000, k_target_light = 1 << 16;
		switch ( g_hook_quality.load( std::memory_order_relaxed ) ) {
		case 1: return load_flags & ~( k_no_hinting | k_force_autohint | k_target_mask );
		case 2: return ( load_flags & ~( k_no_hinting | k_target_mask ) ) | k_target_light;
		case 3: return load_flags | k_no_hinting;
		default: return load_flags;
		}
	}

	/* panorama_text_pango range: only its call sites sit inside its global text mutex ( csgo pe scan; cs2 imports the same
	   pango calls from that dll ) */
	std::uintptr_t g_text_lo = 0, g_text_hi = 0;

	bool from_panorama_text( const void* ret )
	{
		const auto at = reinterpret_cast< std::uintptr_t >( ret );
		return at >= g_text_lo && at < g_text_hi;
	}

	/* ---- detours ( pango / freetype exports, x64 = one calling convention ) ---- */
	using list_families_fn  = void ( * )( void*, void***, int* );
	using set_font_desc_fn  = void ( * )( void*, const void* );
	using desc_from_str_fn  = void* ( * )( const char* );
	using attr_family_fn    = void* ( * )( const char* );
	using desc_set_size_fn  = void ( * )( void*, int );
	using attr_size_fn      = void* ( * )( int );
	using ft_load_glyph_fn  = int ( * )( void*, unsigned int, int );

	list_families_fn o_list_families = nullptr;
	set_font_desc_fn o_set_font_desc = nullptr;
	desc_from_str_fn o_desc_from_str = nullptr;
	attr_family_fn o_attr_family     = nullptr;
	desc_set_size_fn o_desc_set_size = nullptr;
	attr_size_fn o_attr_size         = nullptr;
	ft_load_glyph_fn o_ft_load_glyph = nullptr;

	void hk_list_families( void* fontmap, void*** families, int* n_families )
	{
		o_list_families( fontmap, families, n_families );
		if ( g_ctx.m_unloading || !fontmap )
			return;
		g_fontmap.exchange( fontmap );
		++g_list_calls;
	}

	void hk_set_font_desc( void* layout, const void* desc )
	{
		if ( !g_ctx.m_unloading && from_panorama_text( _ReturnAddress( ) ) )
			on_text_thread( layout );
		o_set_font_desc( layout, desc );
	}

	void* hk_desc_from_str( const char* str )
	{
		if ( g_ctx.m_unloading )
			return o_desc_from_str( str );
		return o_desc_from_str( rewrite_request( str ) );
	}

	void* hk_attr_family( const char* family )
	{
		if ( g_ctx.m_unloading )
			return o_attr_family( family );
		if ( from_panorama_text( _ReturnAddress( ) ) )
			on_text_thread( nullptr );
		return o_attr_family( rewrite_request( family ) );
	}

	void hk_desc_set_size( void* desc, int size )
	{
		if ( g_ctx.m_unloading )
			return o_desc_set_size( desc, size );
		o_desc_set_size( desc, scale_size( size ) );
	}

	void* hk_attr_size( int size )
	{
		if ( g_ctx.m_unloading )
			return o_attr_size( size );
		return o_attr_size( scale_size( size ) );
	}

	int hk_ft_load_glyph( void* face, unsigned int glyph_index, int load_flags )
	{
		if ( g_ctx.m_unloading )
			return o_ft_load_glyph( face, glyph_index, load_flags );
		return o_ft_load_glyph( face, glyph_index, glyph_flags( load_flags ) );
	}

	std::vector< void* > g_targets{ };

	template< class T >
	void hook_export( const char* module, const char* name, void* detour, T* original )
	{
		const HMODULE mod   = GetModuleHandleA( module );
		void* const target  = mod ? reinterpret_cast< void* >( GetProcAddress( mod, name ) ) : nullptr;
		if ( !target || MH_CreateHook( target, detour, reinterpret_cast< void** >( original ) ) != MH_OK || MH_EnableHook( target ) != MH_OK ) {
			MESSAGE_ERROR( "[f_chud] HUDFONT: hook %s!%s failed ( %p )", module, name, target );
			return;
		}
		g_targets.push_back( target );
		MESSAGE_INFO( "[f_chud] HUDFONT: hooked %s!%s %p", module, name, target );
	}

	/* nudge only, visual: translate3d leaves layout alone */
	std::string transform_js( )
	{
		const float x = GET_VARIABLE( g_variables.m_def_hud_font_nudge_x, float );
		const float y = GET_VARIABLE( g_variables.m_def_hud_font_nudge_y, float );
		if ( std::fabs( x ) < 0.5f && std::fabs( y ) < 0.5f )
			return "''";
		char buffer[ 96 ]{ };
		std::snprintf( buffer, sizeof( buffer ), "'translate3d(%.0fpx, %.0fpx, 0px)'", x, y );
		return buffer;
	}

	void walk( const char* mode, const bool report )
	{
		std::string js = k_walk;
		replace_all( js, "${mode}", std::string( "'" ) + mode + "'" );
		replace_all( js, "${xf}", g.m_xf );
		replace_all( js, "${report}", report ? "true" : "false" );
		run( js );
	}
}

void n_chud_impl::hud_font_setup( )
{
	load_apis( );

	if ( const HMODULE text = GetModuleHandleA( "panorama_text_pango.dll" ) ) {
		const auto base = reinterpret_cast< std::uintptr_t >( text );
		const auto* nt  = reinterpret_cast< const IMAGE_NT_HEADERS* >( base + reinterpret_cast< const IMAGE_DOS_HEADER* >( base )->e_lfanew );
		g_text_lo       = base;
		g_text_hi       = base + nt->OptionalHeader.SizeOfImage;
	}
	else
		MESSAGE_ERROR( "[f_chud] HUDFONT: panorama_text_pango.dll not loaded, font swap queue never runs" );

	hook_export( "libpango-1.0-0.dll", "pango_font_map_list_families", reinterpret_cast< void* >( hk_list_families ), &o_list_families );
	hook_export( "libpango-1.0-0.dll", "pango_layout_set_font_description", reinterpret_cast< void* >( hk_set_font_desc ), &o_set_font_desc );
	hook_export( "libpango-1.0-0.dll", "pango_font_description_from_string", reinterpret_cast< void* >( hk_desc_from_str ), &o_desc_from_str );
	hook_export( "libpango-1.0-0.dll", "pango_attr_family_new", reinterpret_cast< void* >( hk_attr_family ), &o_attr_family );
	hook_export( "libpango-1.0-0.dll", "pango_font_description_set_size", reinterpret_cast< void* >( hk_desc_set_size ), &o_desc_set_size );
	hook_export( "libpango-1.0-0.dll", "pango_attr_size_new", reinterpret_cast< void* >( hk_attr_size ), &o_attr_size );
	hook_export( "libfreetype-6.dll", "FT_Load_Glyph", reinterpret_cast< void* >( hk_ft_load_glyph ), &o_ft_load_glyph );
}

void n_chud_impl::hud_font_shutdown( )
{
	for ( void* target : g_targets )
		MH_DisableHook( target );
	g_targets.clear( );
}

std::string n_chud_impl::hud_font_add_file( const std::string& path )
{
	const std::string family = queue_path( path );
	if ( !family.empty( ) ) {
		std::lock_guard< std::mutex > lock( g_job_mutex );
		g_job_family = family;
		g_job_queued = true;
	}
	return family;
}

/* game thread ( OnPaint ). off = eject pass: swap table cleared + poke */
void n_chud_impl::hud_font_frame( const bool off )
{
	const float now = real_time( );

	std::string warning;
	{
		std::lock_guard< std::mutex > lock( g_job_mutex );
		warning.swap( g_job_warning );
	}
	if ( !warning.empty( ) )
		g_logger.print( warning.c_str( ) );

	if ( g_apply_now.exchange( false ) ) {
		g.m_added.clear( );
		g.m_applied.clear( );
		g.m_pending.clear( );
		g.m_apply_at_once = true;
	}

	/* first distinct pango requests: what panorama really asks for ( once, after 20 calls ) */
	static bool requests_logged = false;
	if ( !requests_logged && g_list_calls.load( ) > 0 ) {
		std::lock_guard< std::mutex > lock( g_hook_mutex );
		if ( g_seen_requests.size( ) >= 6 ) {
			requests_logged = true;
			std::string all;
			for ( const auto& request : g_seen_requests )
				all += "\"" + request + "\" ";
			MESSAGE_INFO( "[f_chud] HUDFONT: pango requests %s( fontmap %p )", all.c_str( ), g_fontmap.load( ) );
		}
	}

	std::string name = off ? std::string( ) : GET_VARIABLE( g_variables.m_def_hud_font, std::string );

	/* typing in the menu: wait until the name sat still 0.5 s. a list click / apply button skips the wait */
	if ( name != g.m_pending ) {
		g.m_pending       = name;
		g.m_pending_since = g.m_apply_at_once ? now - 1.f : now;
		g.m_apply_at_once = false;
	}
	if ( !name.empty( ) && now - g.m_pending_since < 0.5f )
		name = g.m_added;

	const std::string xf = transform_js( );
	if ( xf != g.m_xf ) {
		g.m_xf_dirty = !g.m_xf.empty( );
		g.m_xf       = xf;
	}

	const float scale = name.empty( ) ? 1.f : GET_VARIABLE( g_variables.m_def_hud_font_scale, float ) / 100.f;
	if ( std::fabs( scale - g_hook_scale.load( std::memory_order_relaxed ) ) > 0.0005f ) {
		g_hook_scale       = scale;
		g.m_scale_dirty_at = now + 0.15f;
	}

	const bool ready = in_game( );

	const int quality = off ? 0 : GET_VARIABLE( g_variables.m_def_hud_font_quality, int );
	if ( quality != g_hook_quality.load( std::memory_order_relaxed ) ) {
		g_hook_quality     = quality;
		g.m_quality_dirty  = true;
		g.m_scale_dirty_at = off ? now : now + 0.15f;
	}
	if ( g.m_quality_dirty && g.m_scale_dirty_at > 0.f && now >= g.m_scale_dirty_at && ready ) {
		g.m_quality_dirty = false;
		queue_cache_clear( );
		MESSAGE_INFO( "[f_chud] HUDFONT: quality %d, poke", quality );
		walk( name.empty( ) ? "off" : "poke", false );
		g.m_scale_dirty_at = 0.f;
		g.m_next_walk      = now + 1.f;
	}

	if ( name.empty( ) ) {
		{
			std::lock_guard< std::mutex > lock( g_hook_mutex );
			g_hook_family.clear( );
		}
		if ( !g.m_applied.empty( ) && ready ) {
			walk( "off", true );
			MESSAGE_INFO( "[f_chud] HUDFONT: off" );
		}
		g.m_applied.clear( );
		g.m_added.clear( );
		g.m_family.clear( );
		g.m_poke_at  = 0.f;
		g.m_xf_dirty = false;
		if ( !g.m_quality_dirty )
			g.m_scale_dirty_at = 0.f;
		return;
	}

	if ( !ready )
		return;

	if ( name != g.m_added ) {
		g.m_added  = name;
		g.m_family = add_file( name );
	}
	if ( g.m_family.empty( ) )
		return;

	if ( g.m_family != g.m_applied ) {
		{
			std::lock_guard< std::mutex > lock( g_hook_mutex );
			g_hook_family = g.m_family;
		}
		MESSAGE_INFO( "[f_chud] HUDFONT: swap Stratum2* -> \"%s\", poke", g.m_family.c_str( ) );
		walk( "poke", true );
		g.m_applied   = g.m_family;
		g.m_poke_at   = now + 0.5f; /* labels mid-animation / re-created right after: once more */
		g.m_next_walk = now + 1.f;
		return;
	}

	if ( g.m_poke_at > 0.f && now >= g.m_poke_at ) {
		g.m_poke_at = 0.f;
		walk( "poke", false );
		g.m_next_walk = now + 1.f;
		return;
	}

	if ( g.m_xf_dirty ) {
		g.m_xf_dirty = false;
		walk( "poke", false );
		g.m_next_walk = now + 1.f;
		return;
	}

	if ( g.m_scale_dirty_at > 0.f && now >= g.m_scale_dirty_at ) {
		g.m_scale_dirty_at = 0.f;
		MESSAGE_INFO( "[f_chud] HUDFONT: scale %.2f, poke", g_hook_scale.load( ) );
		walk( "poke", false );
		g.m_next_walk = now + 1.f;
		return;
	}

	if ( now >= g.m_next_walk ) {
		walk( "tick", false );
		g.m_next_walk = now + 1.f;
	}
}

/* menu: re-add + re-poke even if nothing changed ( render thread -> game thread flag ) */
void n_hud_font::impl_t::apply_now( ) { g_apply_now = true; }
