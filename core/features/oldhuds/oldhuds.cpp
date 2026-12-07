#include "oldhuds.h"
#include "air_wings_mesh.h"
#include "../misc/misc.h"
#include "../view/view.h"
#include "../skins/skins_econ.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../../valve/structs/c_view_setup.h"

#include <wincodec.h>
#include <winhttp.h>
#include <shlwapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#pragma comment( lib, "windowscodecs.lib" )
#pragma comment( lib, "winhttp.lib" )
#pragma comment( lib, "shlwapi.lib" )

namespace
{
	const auto k_start = std::chrono::steady_clock::now( );

	std::mutex g_view_lock;
	n_oldhuds::view_t g_view{ };
	std::string g_map{ };
	std::atomic< int > g_workers{ 0 };
	std::atomic< std::uint64_t > g_buttons{ 0 };

	/* ---- seh guarded raw reads ---- */
	const char* seh_class_name( const void* entity )
	{
		__try {
			CSchemaClassBinding* const binding = const_cast< CEntityInstance* >( static_cast< const CEntityInstance* >( entity ) )->GetSchemaClassBinding( );
			return binding && binding->szName ? binding->szName : "";
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return "";
		}
	}

	bool seh_read( const void* from, void* to, const std::size_t size )
	{
		__try {
			std::memcpy( to, from, size );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	template< class T >
	bool read( const void* base, const std::uint32_t off, T& out )
	{
		return base && off && seh_read( reinterpret_cast< const char* >( base ) + off, &out, sizeof( T ) );
	}

	/* IGameEvent ( client CGameEvent vtable: 6 GetBool, 7 GetInt, 10 GetString, 18 pawn handle via out ptr ) */
	struct key_symbol_t {
		std::uint32_t m_hash;
		std::uint32_t m_pad;
		const char* m_name;
	};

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

	int seh_event_int( void* event, const key_symbol_t* key, const int fallback )
	{
		__try {
			return reinterpret_cast< int ( * )( void*, const key_symbol_t*, int ) >( ( *static_cast< void*** >( event ) )[ 7 ] )( event, key, fallback );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return fallback;
		}
	}

	bool seh_event_bool( void* event, const key_symbol_t* key, const bool fallback )
	{
		__try {
			return reinterpret_cast< bool ( * )( void*, const key_symbol_t*, bool ) >( ( *static_cast< void*** >( event ) )[ 6 ] )( event, key, fallback );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return fallback;
		}
	}

	bool seh_event_string( void* event, const key_symbol_t* key, char* out, const std::size_t size )
	{
		__try {
			const char* s = reinterpret_cast< const char* ( * )( void*, const key_symbol_t*, const char* ) >( ( *static_cast< void*** >( event ) )[ 10 ] )( event, key, "" );
			std::size_t i = 0;
			for ( ; s && s[ i ] && i + 1 < size; ++i )
				out[ i ] = s[ i ];
			out[ i ] = 0;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out[ 0 ] = 0;
			return false;
		}
	}

	std::uint32_t seh_event_pawn( void* event, const key_symbol_t* key )
	{
		std::uint32_t handle = 0xFFFFFFFFu;
		__try {
			reinterpret_cast< std::uint32_t* ( * )( void*, std::uint32_t*, const key_symbol_t* ) >( ( *static_cast< void*** >( event ) )[ 18 ] )( event, &handle, key );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			handle = 0xFFFFFFFFu;
		}
		return handle;
	}

	bool seh_trace( const Vector3D& start, const Vector3D& end, const std::uint64_t mask, CGameTrace* trace )
	{
		__try {
			CRay ray{ };
			CTraceFilter filter{ C_CSPlayerPawn::GetLocalPlayer( ), mask, 3, 15 };
			return TraceManager::TraceShape( start, end, &ray, &filter, trace );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	struct def_t {
		int m_def;
		const char* m_class;
		const char* m_token;
	};
	/* items_game ( 1.42.0.1 pak01 scripts/items/items_game.txt ): def, classname, item_name */
	constexpr def_t k_defs[] = {
		{ 1, "weapon_deagle", "#SFUI_WPNHUD_DesertEagle" },
		{ 2, "weapon_elite", "#SFUI_WPNHUD_Elites" },
		{ 3, "weapon_fiveseven", "#SFUI_WPNHUD_FiveSeven" },
		{ 4, "weapon_glock", "#SFUI_WPNHUD_Glock18" },
		{ 7, "weapon_ak47", "#SFUI_WPNHUD_AK47" },
		{ 8, "weapon_aug", "#SFUI_WPNHUD_Aug" },
		{ 9, "weapon_awp", "#SFUI_WPNHUD_AWP" },
		{ 10, "weapon_famas", "#SFUI_WPNHUD_Famas" },
		{ 11, "weapon_g3sg1", "#SFUI_WPNHUD_G3SG1" },
		{ 13, "weapon_galilar", "#SFUI_WPNHUD_GalilAR" },
		{ 14, "weapon_m249", "#SFUI_WPNHUD_M249" },
		{ 16, "weapon_m4a1", "#SFUI_WPNHUD_M4A1" },
		{ 17, "weapon_mac10", "#SFUI_WPNHUD_MAC10" },
		{ 19, "weapon_p90", "#SFUI_WPNHUD_P90" },
		{ 23, "weapon_mp5sd", "#SFUI_WPNHUD_MP5SD" },
		{ 24, "weapon_ump45", "#SFUI_WPNHUD_UMP45" },
		{ 25, "weapon_xm1014", "#SFUI_WPNHUD_xm1014" },
		{ 26, "weapon_bizon", "#SFUI_WPNHUD_Bizon" },
		{ 27, "weapon_mag7", "#SFUI_WPNHUD_Mag7" },
		{ 28, "weapon_negev", "#SFUI_WPNHUD_Negev" },
		{ 29, "weapon_sawedoff", "#SFUI_WPNHUD_Sawedoff" },
		{ 30, "weapon_tec9", "#SFUI_WPNHUD_Tec9" },
		{ 31, "weapon_taser", "#SFUI_WPNHUD_Taser" },
		{ 32, "weapon_hkp2000", "#SFUI_WPNHUD_HKP2000" },
		{ 33, "weapon_mp7", "#SFUI_WPNHUD_MP7" },
		{ 34, "weapon_mp9", "#SFUI_WPNHUD_MP9" },
		{ 35, "weapon_nova", "#SFUI_WPNHUD_Nova" },
		{ 36, "weapon_p250", "#SFUI_WPNHUD_P250" },
		{ 38, "weapon_scar20", "#SFUI_WPNHUD_SCAR20" },
		{ 39, "weapon_sg556", "#SFUI_WPNHUD_SG556" },
		{ 40, "weapon_ssg08", "#SFUI_WPNHUD_SSG08" },
		{ 41, "weapon_knifegg", "#SFUI_WPNHUD_Knife" },
		{ 42, "weapon_knife", "#SFUI_WPNHUD_Knife" },
		{ 43, "weapon_flashbang", "#SFUI_WPNHUD_FLASHBANG" },
		{ 44, "weapon_hegrenade", "#SFUI_WPNHUD_HE_Grenade" },
		{ 45, "weapon_smokegrenade", "#SFUI_WPNHUD_Smoke_Grenade" },
		{ 46, "weapon_molotov", "#SFUI_WPNHUD_MOLOTOV" },
		{ 47, "weapon_decoy", "#SFUI_WPNHUD_DECOY" },
		{ 48, "weapon_incgrenade", "#SFUI_WPNHUD_IncGrenade" },
		{ 49, "weapon_c4", "#SFUI_WPNHUD_C4" },
		{ 57, "weapon_healthshot", "#SFUI_WPNHUD_Healthshot" },
		{ 59, "weapon_knife_t", "#SFUI_WPNHUD_Knife_T" },
		{ 60, "weapon_m4a1_silencer", "#SFUI_WPNHUD_M4_SILENCER" },
		{ 61, "weapon_usp_silencer", "#SFUI_WPNHUD_USP_SILENCER" },
		{ 63, "weapon_cz75a", "#SFUI_WPNHUD_CZ75" },
		{ 64, "weapon_revolver", "#SFUI_WPNHUD_REVOLVER" },
		{ 500, "weapon_bayonet", "#SFUI_WPNHUD_KnifeBayonet" },
		{ 503, "weapon_knife_css", "#SFUI_WPNHUD_KnifeCSS" },
		{ 505, "weapon_knife_flip", "#SFUI_WPNHUD_KnifeFlip" },
		{ 506, "weapon_knife_gut", "#SFUI_WPNHUD_KnifeGut" },
		{ 507, "weapon_knife_karambit", "#SFUI_WPNHUD_KnifeKaram" },
		{ 508, "weapon_knife_m9_bayonet", "#SFUI_WPNHUD_KnifeM9" },
		{ 509, "weapon_knife_tactical", "#SFUI_WPNHUD_KnifeTactical" },
		{ 512, "weapon_knife_falchion", "#SFUI_WPNHUD_knife_falchion_advanced" },
		{ 514, "weapon_knife_survival_bowie", "#SFUI_WPNHUD_knife_survival_bowie" },
		{ 515, "weapon_knife_butterfly", "#SFUI_WPNHUD_Knife_Butterfly" },
		{ 516, "weapon_knife_push", "#SFUI_WPNHUD_knife_push" },
		{ 517, "weapon_knife_cord", "#SFUI_WPNHUD_knife_cord" },
		{ 518, "weapon_knife_canis", "#SFUI_WPNHUD_knife_canis" },
		{ 519, "weapon_knife_ursus", "#SFUI_WPNHUD_knife_ursus" },
		{ 520, "weapon_knife_gypsy_jackknife", "#SFUI_WPNHUD_knife_gypsy_jackknife" },
		{ 521, "weapon_knife_outdoor", "#SFUI_WPNHUD_knife_outdoor" },
		{ 522, "weapon_knife_stiletto", "#SFUI_WPNHUD_knife_stiletto" },
		{ 523, "weapon_knife_widowmaker", "#SFUI_WPNHUD_knife_widowmaker" },
		{ 525, "weapon_knife_skeleton", "#SFUI_WPNHUD_knife_skeleton" },
		{ 526, "weapon_knife_kukri", "#SFUI_WPNHUD_knife_kukri" },
	};

	/* ---- per paint entity scan: game rules, teams, player resource ---- */
	struct world_t {
		int m_frame = -1;
		void* m_rules = nullptr;
		void* m_resource = nullptr;
		int m_scores[ 4 ]{ };
		n_oldhuds::bomb_t m_bomb{ };
	} g_world{ };
	int g_paint_frame = 0;

	void scan_world( )
	{
		if ( g_world.m_frame == g_paint_frame )
			return;
		g_world       = { };
		g_world.m_frame = g_paint_frame;
		if ( !EntitySystem::pEntitySystem )
			return;
		const int highest = std::min( EntitySystem::GetHighestEntityIndex( ), 8192 );
		for ( int i = 65; i <= highest; ++i ) {
			C_BaseEntity* const e = EntitySystem::GetEntityByIndex( i );
			if ( !e )
				continue;
			const char* const cls = seh_class_name( e );
			if ( !std::strcmp( cls, "C_CSGameRulesProxy" ) ) {
				void* rules = nullptr;
				if ( read( e, n_oldhuds::offset( "C_CSGameRulesProxy", "m_pGameRules" ), rules ) )
					g_world.m_rules = rules;
			}
			else if ( !std::strcmp( cls, "C_CSPlayerResource" ) )
				g_world.m_resource = e;
			else if ( !std::strcmp( cls, "C_PlantedC4" ) && !n_oldhuds::dormant( e ) ) {
				bool ticking = false;
				if ( read( e, n_oldhuds::offset( "C_PlantedC4", "m_bBombTicking" ), ticking ) && ticking && n_oldhuds::origin( e, g_world.m_bomb.m_pos ) ) {
					n_oldhuds::bomb_t& b = g_world.m_bomb;
					b.m_have = b.m_planted = true;
					b.m_owner              = nullptr;
					read( e, n_oldhuds::offset( "C_PlantedC4", "m_flC4Blow" ), b.m_blow );
					read( e, n_oldhuds::offset( "C_PlantedC4", "m_flDefuseCountDown" ), b.m_defuse_end );
					read( e, n_oldhuds::offset( "C_PlantedC4", "m_flDefuseLength" ), b.m_defuse_length );
					read( e, n_oldhuds::offset( "C_PlantedC4", "m_bBeingDefused" ), b.m_being_defused );
				}
			}
			else if ( !std::strcmp( cls, "C_C4" ) && !g_world.m_bomb.m_planted ) {
				std::uint32_t owner_handle = 0;
				read( e, n_oldhuds::offset( "C_BaseEntity", "m_hOwnerEntity" ), owner_handle );
				C_BaseEntity* const owner = n_oldhuds::from_handle( owner_handle );
				n_oldhuds::bomb_t b{ };
				b.m_owner = owner;
				b.m_have  = owner ? n_oldhuds::origin( owner, b.m_pos ) : !n_oldhuds::dormant( e ) && n_oldhuds::origin( e, b.m_pos );
				if ( b.m_have )
					g_world.m_bomb = b;
			}
			else if ( !std::strcmp( cls, "C_CSTeam" ) ) {
				const int t = n_oldhuds::team( e );
				int score   = 0;
				if ( t >= 0 && t < 4 && read( e, n_oldhuds::offset( "C_Team", "m_iScore" ), score ) )
					g_world.m_scores[ t ] = score;
			}
		}
	}

	/* ---- stock hud: cs2 panorama panels ( f_view k_hud_panels ids ), chat + vote stay ---- */
	const char k_hide_js[] = R"js(
(function () {
    var cp = $.GetContextPanel();
    var keys = [ '.hud-HA-main', 'HealthBar', '.hud-WPN-main', 'HudWeaponSelection', 'HudDeathNotice', 'HudRadar', 'HudMoney', 'HudTeamCounter',
                 'HudAlerts', '.hud-hint', 'HudRadio', 'HudSpecplayer__Bg', 'HudDeathPanel', 'HudWinPanel' ];
    var hide = ${hide};
    for ( var i = 0; i < keys.length; ++i ) {
        var list = [];
        try {
            if ( keys[ i ].charAt( 0 ) === '.' ) list = cp.FindChildrenWithClassTraverse( keys[ i ].substring( 1 ) ) || [];
            else { var one = cp.FindChildTraverse( keys[ i ] ); if ( one ) list = [ one ]; }
        } catch ( e ) {}
        for ( var p of list ) {
            var ours = false;
            try { ours = p.GetAttributeString( 'bxoh', '' ) === '1'; } catch ( e ) {}
            if ( hide ) {
                try { p.style.opacity = '0.0'; } catch ( e ) {}
                try { p.SetAttributeString( 'bxoh', '1' ); } catch ( e ) {}
            } else if ( ours ) {
                var other = false;
                try { other = p.GetAttributeString( 'bxrm', '' ) === '1'; } catch ( e ) {}
                if ( !other ) { try { p.style.opacity = null; } catch ( e ) {} }
                try { p.SetAttributeString( 'bxoh', '' ); } catch ( e ) {}
            }
        }
    }
})();
)js";

	struct stock_t {
		bool m_hidden       = false;
		bool m_cross_owned  = false;
		bool m_cross_saved  = true;
		int m_heal          = 0;
		int m_restore_frame = -1;
	} g_stock{ };

	bool crosshair_convar( )
	{
		CConVar* const convar = Interfaces::pConVar ? Interfaces::pConVar->FindVar( "crosshair" ) : nullptr;
		if ( !convar )
			return true;
		return convar->nType == 0 ? convar->value.i1 : convar->value.i32 != 0;
	}

	void hud_script( const bool hide )
	{
		std::string js = k_hide_js;
		const std::size_t at = js.find( "${hide}" );
		js.replace( at, 7, hide ? "true" : "false" );
		n_view::run_hud_script( js.c_str( ) );
	}

	/* ---- overview loader ( worker ) ---- */
	struct overview_state_t {
		std::mutex m_lock{ };
		n_oldhuds::overview_t m_info{ };
		std::vector< std::uint8_t > m_bgra{ };
		int m_w = 0, m_h = 0;
		int m_generation = 0;
		std::string m_requested{ };
	} g_overview{ };

	std::string game_dir( )
	{
		HMODULE client = GetModuleHandleA( "client.dll" );
		char path[ MAX_PATH ]{ };
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) )
			return { };
		/* game\csgo\bin\win64\client.dll -> game\csgo */
		return std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( ).string( );
	}

	struct vpk_entry_t {
		int m_archive = -1;
		std::uint32_t m_offset = 0, m_length = 0;
		std::vector< std::uint8_t > m_preload{ };
		std::size_t m_data_base = 0;
	};

	/* vpk v1 / v2 directory tree, wanted = full paths */
	bool vpk_find( const std::vector< std::uint8_t >& d, const std::vector< std::string >& wanted, std::vector< vpk_entry_t >& out )
	{
		out.assign( wanted.size( ), { } );
		if ( d.size( ) < 12 )
			return false;
		std::uint32_t sig = 0, version = 0, tree = 0;
		std::memcpy( &sig, d.data( ), 4 );
		std::memcpy( &version, d.data( ) + 4, 4 );
		std::memcpy( &tree, d.data( ) + 8, 4 );
		if ( sig != 0x55aa1234u || ( version != 1 && version != 2 ) )
			return false;
		const std::size_t header = version == 1 ? 12 : 28;
		const std::size_t end    = std::min( d.size( ), header + static_cast< std::size_t >( tree ) );
		std::size_t p            = header;
		const auto cstr          = [ & ]( std::string& s ) {
            const std::size_t e = std::find( d.begin( ) + static_cast< std::ptrdiff_t >( p ), d.begin( ) + static_cast< std::ptrdiff_t >( end ), 0 ) - d.begin( );
            if ( e >= end )
                return false;
            s.assign( reinterpret_cast< const char* >( d.data( ) + p ), e - p );
            p = e + 1;
            return true;
		};
		std::string ext, folder, name;
		while ( p < end && cstr( ext ) && !ext.empty( ) ) {
			while ( cstr( folder ) && !folder.empty( ) ) {
				while ( cstr( name ) && !name.empty( ) ) {
					if ( p + 18 > end )
						return false;
					std::uint16_t preload = 0, archive = 0;
					std::uint32_t offset = 0, length = 0;
					std::memcpy( &preload, d.data( ) + p + 4, 2 );
					std::memcpy( &archive, d.data( ) + p + 6, 2 );
					std::memcpy( &offset, d.data( ) + p + 8, 4 );
					std::memcpy( &length, d.data( ) + p + 12, 4 );
					p += 18;
					const std::string full = ( folder == " " ? std::string( ) : folder + "/" ) + name + ( ext == " " ? std::string( ) : "." + ext );
					for ( std::size_t w = 0; w < wanted.size( ); ++w )
						if ( full == wanted[ w ] ) {
							out[ w ].m_archive   = archive;
							out[ w ].m_offset    = offset;
							out[ w ].m_length    = length;
							out[ w ].m_data_base = header + tree;
							out[ w ].m_preload.assign( d.begin( ) + static_cast< std::ptrdiff_t >( p ),
							                           d.begin( ) + static_cast< std::ptrdiff_t >( std::min( end, p + preload ) ) );
						}
					p += preload;
				}
			}
		}
		return true;
	}

	bool vpk_read( const std::string& dir_path, const std::vector< std::uint8_t >& dir, const vpk_entry_t& e, std::vector< std::uint8_t >& out )
	{
		out = e.m_preload;
		if ( !e.m_length )
			return !out.empty( );
		if ( e.m_archive == 0x7fff ) {
			const std::size_t at = e.m_data_base + e.m_offset;
			if ( at + e.m_length > dir.size( ) )
				return false;
			out.insert( out.end( ), dir.begin( ) + static_cast< std::ptrdiff_t >( at ), dir.begin( ) + static_cast< std::ptrdiff_t >( at + e.m_length ) );
			return true;
		}
		char suffix[ 16 ]{ };
		sprintf_s( suffix, "_%03d.vpk", e.m_archive );
		const std::string archive = dir_path.substr( 0, dir_path.size( ) - std::strlen( "_dir.vpk" ) ) + suffix;
		std::ifstream f( archive, std::ios::binary );
		if ( !f )
			return false;
		f.seekg( e.m_offset );
		const std::size_t had = out.size( );
		out.resize( had + e.m_length );
		return static_cast< bool >( f.read( reinterpret_cast< char* >( out.data( ) + had ), e.m_length ) );
	}

	/* lz4 block, exact output size */
	bool lz4_block( const std::uint8_t* src, const std::size_t size, std::uint8_t* dst, const std::size_t out_size )
	{
		std::size_t i = 0, o = 0;
		while ( i < size ) {
			const std::uint8_t token = src[ i++ ];
			std::size_t literal      = token >> 4;
			if ( literal == 15 )
				for ( std::uint8_t b = 255; b == 255 && i < size; ) {
					b = src[ i++ ];
					literal += b;
				}
			if ( i + literal > size || o + literal > out_size )
				return false;
			std::memcpy( dst + o, src + i, literal );
			i += literal, o += literal;
			if ( i >= size )
				break;
			if ( i + 2 > size )
				return false;
			const std::size_t back = src[ i ] | static_cast< std::size_t >( src[ i + 1 ] ) << 8;
			i += 2;
			std::size_t match = token & 15;
			if ( match == 15 )
				for ( std::uint8_t b = 255; b == 255 && i < size; ) {
					b = src[ i++ ];
					match += b;
				}
			match += 4;
			if ( !back || back > o || o + match > out_size )
				return false;
			for ( std::size_t k = 0; k < match; ++k, ++o )
				dst[ o ] = dst[ o - back ];
		}
		return o == out_size;
	}

	/* vtex_c: DATA block texture header, mips smallest first after the resource header, COMPRESSED_MIP_SIZE ( extra 4 ) = lz4 */
	bool decode_vtex( const std::vector< std::uint8_t >& d, int& w, int& h, std::vector< std::uint8_t >& bgra )
	{
		const auto u16 = [ & ]( std::size_t at ) { std::uint16_t v = 0; if ( at + 2 <= d.size( ) ) std::memcpy( &v, d.data( ) + at, 2 ); return v; };
		const auto u32 = [ & ]( std::size_t at ) { std::uint32_t v = 0; if ( at + 4 <= d.size( ) ) std::memcpy( &v, d.data( ) + at, 4 ); return v; };
		if ( d.size( ) < 16 )
			return false;
		const std::size_t header = u32( 0 );
		const std::size_t blocks = 8 + u32( 8 );
		const std::uint32_t count = u32( 12 );
		std::size_t data          = 0;
		for ( std::uint32_t b = 0; b < count && b < 16; ++b ) {
			const std::size_t at = blocks + b * 12;
			if ( at + 12 > d.size( ) )
				return false;
			if ( !std::memcmp( d.data( ) + at, "DATA", 4 ) )
				data = at + 4 + u32( at + 4 );
		}
		if ( !data || data + 40 > d.size( ) )
			return false;
		w                    = u16( data + 20 );
		h                    = u16( data + 22 );
		const int format     = d[ data + 26 ];
		const int mips       = std::max< int >( 1, d[ data + 27 ] );
		const std::size_t eo = data + 32 + u32( data + 32 );
		const std::uint32_t extra_count = u32( data + 36 );
		std::vector< std::uint32_t > compressed{ };
		for ( std::uint32_t k = 0; k < extra_count && k < 16; ++k ) {
			const std::size_t at = eo + k * 12;
			if ( u32( at ) != 4 )
				continue;
			const std::size_t body   = at + 4 + u32( at + 4 );
			const std::uint32_t mipc = u32( body + 8 );
			for ( std::uint32_t m = 0; m < mipc && m < 16; ++m )
				compressed.push_back( u32( body + 12 + m * 4 ) );
		}
		if ( ( format != 28 && format != 4 ) || w <= 0 || h <= 0 || w > 4096 || h > 4096 ) {
			n_oldhuds::log( "overview vtex format %d %dx%d not decoded", format, w, h );
			return false;
		}
		std::size_t pos = header;
		for ( int m = mips - 1; m > 0; --m )
			pos += compressed.size( ) > static_cast< std::size_t >( m ) ? compressed[ m ]
			                                                          : static_cast< std::size_t >( std::max( 1, w >> m ) ) * std::max( 1, h >> m ) * 4;
		const std::size_t raw = static_cast< std::size_t >( w ) * h * 4;
		bgra.assign( raw, 0 );
		if ( !compressed.empty( ) ) {
			if ( pos + compressed[ 0 ] > d.size( ) || !lz4_block( d.data( ) + pos, compressed[ 0 ], bgra.data( ), raw ) )
				return false;
		}
		else {
			if ( pos + raw > d.size( ) )
				return false;
			std::memcpy( bgra.data( ), d.data( ) + pos, raw );
		}
		if ( format == 4 )
			for ( std::size_t i = 0; i < raw; i += 4 )
				std::swap( bgra[ i ], bgra[ i + 2 ] );
		return true;
	}

	float kv_value( const std::string& txt, const char* key, const float fallback )
	{
		const std::string k = std::string( "\"" ) + key + "\"";
		const std::size_t at = txt.find( k );
		if ( at == std::string::npos )
			return fallback;
		const std::size_t q = txt.find( '"', at + k.size( ) );
		return q == std::string::npos ? fallback : static_cast< float >( std::atof( txt.c_str( ) + q + 1 ) );
	}

	void overview_worker( const std::string map )
	{
		n_oldhuds::overview_t info{ };
		info.m_map = map;
		std::vector< std::uint8_t > pixels{ };
		int w = 0, h = 0;
		const std::string base = game_dir( );
		const std::vector< std::string > wanted = { "resource/overviews/" + map + ".txt", "panorama/images/overheadmaps/" + map + "_radar_psd.vtex_c",
			                                        "panorama/images/overheadmaps/" + map + "_radar_tga.vtex_c" };
		std::vector< std::uint8_t > txt{ }, tex{ };
		for ( const std::string& vpk : { base + "\\maps\\" + map + ".vpk", base + "\\pak01_dir.vpk" } ) {
			if ( g_ctx.m_unloading )
				break;
			std::vector< std::uint8_t > dir{ };
			if ( !n_oldhuds::read_file( vpk, dir ) )
				continue;
			std::vector< vpk_entry_t > found{ };
			if ( !vpk_find( dir, wanted, found ) )
				continue;
			if ( txt.empty( ) && found[ 0 ].m_archive >= 0 )
				vpk_read( vpk, dir, found[ 0 ], txt );
			for ( int k = 1; k < 3 && tex.empty( ); ++k )
				if ( found[ k ].m_archive >= 0 )
					vpk_read( vpk, dir, found[ k ], tex );
			if ( !txt.empty( ) && !tex.empty( ) )
				break;
		}
		if ( !txt.empty( ) ) {
			const std::string t( txt.begin( ), txt.end( ) );
			info.m_pos_x = kv_value( t, "pos_x", 0.f );
			info.m_pos_y = kv_value( t, "pos_y", 0.f );
			info.m_scale = kv_value( t, "scale", 0.f );
			info.m_bomb[ 0 ][ 0 ] = kv_value( t, "bombA_x", -1.f ), info.m_bomb[ 0 ][ 1 ] = kv_value( t, "bombA_y", -1.f );
			info.m_bomb[ 1 ][ 0 ] = kv_value( t, "bombB_x", -1.f ), info.m_bomb[ 1 ][ 1 ] = kv_value( t, "bombB_y", -1.f );
			info.m_have = info.m_scale > 0.f;
		}
		const bool decoded = !tex.empty( ) && decode_vtex( tex, w, h, pixels );
		n_oldhuds::log( "overview %s: txt %zu bytes pos %.0f %.0f scale %.2f, radar %zu bytes -> %dx%d %s", map.c_str( ), txt.size( ), info.m_pos_x, info.m_pos_y,
		                info.m_scale, tex.size( ), w, h, decoded ? "ok" : "none" );
		{
			std::lock_guard lock( g_overview.m_lock );
			if ( g_overview.m_requested == map ) {
				g_overview.m_info = info;
				g_overview.m_bgra = decoded ? std::move( pixels ) : std::vector< std::uint8_t >{ };
				g_overview.m_w = w, g_overview.m_h = h;
				++g_overview.m_generation;
			}
		}
		--g_workers;
	}

	void request_overview( const std::string& map )
	{
		{
			std::lock_guard lock( g_overview.m_lock );
			if ( g_overview.m_requested == map )
				return;
			g_overview.m_requested = map;
			g_overview.m_info      = { };
			g_overview.m_bgra.clear( );
			++g_overview.m_generation;
		}
		if ( map.empty( ) )
			return;
		++g_workers;
		std::thread( overview_worker, map ).detach( );
	}

	/* render thread */
	ID3D11ShaderResourceView* g_overview_srv = nullptr;
	int g_overview_srv_generation           = -1;
	ID3D11BlendState* g_blend[ 4 ]{ };
	ID3D11SamplerState* g_sampler[ 3 ]{ };
	std::atomic< bool > g_release_requested{ false }, g_released{ false };

	void release_render( )
	{
		if ( g_overview_srv )
			g_overview_srv->Release( );
		g_overview_srv = nullptr;
		for ( ID3D11BlendState*& b : g_blend )
			if ( b )
				b->Release( ), b = nullptr;
		for ( ID3D11SamplerState*& s : g_sampler )
			if ( s )
				s->Release( ), s = nullptr;
	}

	/* ---- http ---- */
	bool http_get( const std::string& url, std::vector< std::uint8_t >& out )
	{
		out.clear( );
		const std::wstring wide( url.begin( ), url.end( ) );
		URL_COMPONENTS parts{ };
		parts.dwStructSize = sizeof( parts );
		wchar_t host[ 256 ]{ }, path[ 1024 ]{ };
		parts.lpszHostName     = host;
		parts.dwHostNameLength = 256;
		parts.lpszUrlPath      = path;
		parts.dwUrlPathLength  = 1024;
		if ( !WinHttpCrackUrl( wide.c_str( ), 0, 0, &parts ) )
			return false;
		HINTERNET session = WinHttpOpen( L"botox", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
		if ( !session )
			return false;
		WinHttpSetTimeouts( session, 5000, 5000, 10000, 10000 );
		HINTERNET connection = WinHttpConnect( session, host, parts.nPort, 0 );
		HINTERNET request    = connection ? WinHttpOpenRequest( connection, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		                                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 )
		                                  : nullptr;
		DWORD status = 0, status_size = sizeof( status );
		bool ok      = false;
		if ( request && WinHttpSendRequest( request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0 ) &&
		     WinHttpReceiveResponse( request, nullptr ) &&
		     WinHttpQueryHeaders( request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
		                          WINHTTP_NO_HEADER_INDEX ) &&
		     status == 200 ) {
			char buffer[ 16384 ];
			DWORD got = 0;
			ok        = true;
			while ( WinHttpReadData( request, buffer, sizeof( buffer ), &got ) && got ) {
				out.insert( out.end( ), buffer, buffer + got );
				if ( out.size( ) > ( 64u << 20 ) || g_ctx.m_unloading ) {
					ok = false;
					break;
				}
			}
		}
		if ( request )
			WinHttpCloseHandle( request );
		if ( connection )
			WinHttpCloseHandle( connection );
		WinHttpCloseHandle( session );
		return ok && !out.empty( );
	}
}

/* ---- shared ---- */

int n_oldhuds::now_ms( )
{
	return static_cast< int >( std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - k_start ).count( ) );
}

void n_oldhuds::log( const char* fmt, ... )
{
	char buffer[ 512 ]{ };
	va_list args;
	va_start( args, fmt );
	vsnprintf( buffer, sizeof( buffer ), fmt, args );
	va_end( args );
	MESSAGE_INFO( "[f_oldhuds] %s", buffer );
}

n_oldhuds::view_t n_oldhuds::view( )
{
	std::lock_guard lock( g_view_lock );
	return g_view;
}

std::string n_oldhuds::map( )
{
	std::lock_guard lock( g_view_lock );
	return g_map;
}

bool n_oldhuds::in_game( ) { return Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && EntitySystem::pEntitySystem; }

float n_oldhuds::curtime( )
{
	CGlobalVars* const globals = Interfaces::GlobalVars( );
	return globals ? globals->CurTime : 0.f;
}

bool n_oldhuds::window_focused( )
{
	DWORD process = 0;
	GetWindowThreadProcessId( GetForegroundWindow( ), &process );
	return process == GetCurrentProcessId( );
}

std::uint32_t n_oldhuds::offset( const char* cls, const char* field ) { return SchemaManager::GetOffset( cls, field ); }

C_BaseEntity* n_oldhuds::from_handle( const std::uint32_t handle )
{
	return handle && handle != 0xFFFFFFFFu && EntitySystem::pEntitySystem ? EntitySystem::GetEntityByHandle( C_BaseHandle( handle ) ) : nullptr;
}

const char* n_oldhuds::class_name( const void* entity ) { return entity ? seh_class_name( entity ) : ""; }

CCSPlayerController* n_oldhuds::controller( const int index )
{
	C_BaseEntity* const e = index > 0 && index <= 64 && EntitySystem::pEntitySystem ? EntitySystem::GetEntityByIndex( index ) : nullptr;
	return e && !std::strcmp( class_name( e ), "CCSPlayerController" ) ? reinterpret_cast< CCSPlayerController* >( e ) : nullptr;
}

int n_oldhuds::controller_index( const void* c )
{
	for ( int i = 1; c && i <= 64; ++i )
		if ( EntitySystem::GetEntityByIndex( i ) == c )
			return i;
	return 0;
}

C_BaseEntity* n_oldhuds::player_pawn( const void* c )
{
	std::uint32_t handle = 0;
	return read( c, offset( "CCSPlayerController", "m_hPlayerPawn" ), handle ) ? from_handle( handle ) : nullptr;
}

void* n_oldhuds::pawn_controller( const void* pawn )
{
	std::uint32_t handle = 0;
	C_BaseEntity* const c = read( pawn, offset( "C_BasePlayerPawn", "m_hController" ), handle ) ? from_handle( handle ) : nullptr;
	return c && !std::strcmp( class_name( c ), "CCSPlayerController" ) ? c : nullptr;
}

int n_oldhuds::team( const void* entity )
{
	std::uint8_t t = 0;
	return read( entity, offset( "C_BaseEntity", "m_iTeamNum" ), t ) ? t : 0;
}

bool n_oldhuds::dormant( C_BaseEntity* entity )
{
	void* node = nullptr;
	bool d     = false;
	return !read( entity, offset( "C_BaseEntity", "m_pGameSceneNode" ), node ) || !node || ( read( node, offset( "CGameSceneNode", "m_bDormant" ), d ) && d );
}

bool n_oldhuds::origin( C_BaseEntity* entity, float out[ 3 ] )
{
	void* node = nullptr;
	if ( !read( entity, offset( "C_BaseEntity", "m_pGameSceneNode" ), node ) || !node )
		return false;
	return read( node, offset( "CGameSceneNode", "m_vecAbsOrigin" ), *reinterpret_cast< float( * )[ 3 ] >( out ) );
}

float n_oldhuds::eye_yaw( const void* pawn )
{
	float angles[ 3 ]{ };
	return read( pawn, offset( "C_CSPlayerPawn", "m_angEyeAngles" ), angles ) ? angles[ 1 ] : 0.f;
}

std::string n_oldhuds::name( const void* c )
{
	const char* p = nullptr;
	if ( !read( c, offset( "CCSPlayerController", "m_sSanitizedPlayerName" ), p ) || !p || IsBadStringPtrA( p, 128 ) )
		return { };
	return std::string( p, strnlen( p, 127 ) );
}

std::string n_oldhuds::place( const void* pawn )
{
	char token[ 18 ]{ };
	if ( !read( pawn, offset( "C_CSPlayerPawn", "m_szLastPlaceName" ), token ) )
		return { };
	token[ 17 ] = 0;
	if ( !token[ 0 ] )
		return { };
	const char* const localized = n_skins_econ::localize( token );
	return localized && *localized && *localized != '#' ? std::string( localized ) : std::string( token );
}

bool n_oldhuds::subject( subject_t& out )
{
	out = { };
	if ( !in_game( ) )
		return false;
	out.m_local_controller = CCSPlayerController::GetLocalPlayer( );
	if ( !out.m_local_controller )
		return false;
	out.m_local_index = controller_index( out.m_local_controller );
	out.m_local_pawn  = player_pawn( out.m_local_controller );
	bool alive        = false;
	read( out.m_local_controller, offset( "CCSPlayerController", "m_bPawnIsAlive" ), alive );
	out.m_local_alive = alive && out.m_local_pawn && out.m_local_pawn->GetHealth( ) > 0;
	out.m_pawn        = out.m_local_pawn;
	out.m_controller  = out.m_local_controller;
	out.m_index       = out.m_local_index;
	if ( out.m_local_alive )
		return out.m_pawn != nullptr;

	/* dead: m_hPawn = observer pawn, its observer services say who is watched ( cs2 ObserverMode_t none fixed in_eye chase roaming directed ) */
	C_BaseEntity* const observer = reinterpret_cast< C_BaseEntity* >( C_CSPlayerPawn::GetLocalPlayer( ) );
	void* services               = nullptr;
	std::uint8_t mode            = 0;
	std::uint32_t target_handle  = 0;
	if ( read( observer, offset( "C_BasePlayerPawn", "m_pObserverServices" ), services ) && services ) {
		read( services, offset( "CPlayer_ObserverServices", "m_iObserverMode" ), mode );
		read( services, offset( "CPlayer_ObserverServices", "m_hObserverTarget" ), target_handle );
	}
	static constexpr int k_modes[ 6 ] = { obs_none, obs_fixed, obs_in_eye, obs_chase, obs_roaming, obs_in_eye };
	out.m_obs_mode       = mode < 6 ? k_modes[ mode ] : obs_none;
	C_BaseEntity* target = from_handle( target_handle );
	if ( ( out.m_obs_mode == obs_in_eye || out.m_obs_mode == obs_chase ) && target && target != out.m_local_pawn &&
	     !std::strcmp( class_name( target ), "C_CSPlayerPawn" ) && target->GetHealth( ) > 0 ) {
		out.m_pawn       = target;
		out.m_controller = pawn_controller( target );
		out.m_index      = controller_index( out.m_controller );
		out.m_following  = true;
	}
	return out.m_pawn != nullptr;
}

std::vector< n_oldhuds::weapon_t > n_oldhuds::weapons( C_BaseEntity* pawn, std::uint32_t& active_handle )
{
	std::vector< weapon_t > out{ };
	active_handle  = 0;
	void* services = nullptr;
	if ( !read( pawn, offset( "C_BasePlayerPawn", "m_pWeaponServices" ), services ) || !services )
		return out;
	read( services, offset( "CPlayer_WeaponServices", "m_hActiveWeapon" ), active_handle );

	/* CNetworkUtlVectorBase< CHandle >: int count +0, handle array +8 */
	const std::uint32_t list = offset( "CPlayer_WeaponServices", "m_hMyWeapons" );
	int count                = 0;
	const std::uint32_t* handles = nullptr;
	if ( !read( services, list, count ) || !read( services, list + 8, handles ) || !handles )
		return out;

	const std::uint32_t subclass = offset( "C_BaseEntity", "m_nSubclassID" );
	for ( int i = 0; i < count && i < 64; ++i ) {
		std::uint32_t handle = 0;
		if ( !seh_read( handles + i, &handle, sizeof( handle ) ) )
			break;
		C_BaseEntity* const e = from_handle( handle );
		if ( !e )
			continue;
		weapon_t w{ };
		w.m_entity = e;
		w.m_handle = handle;
		std::uint16_t def = 0;
		read( e, offset( "C_EconEntity", "m_AttributeManager" ) + offset( "C_AttributeContainer", "m_Item" ) + offset( "C_EconItemView", "m_iItemDefinitionIndex" ),
		      def );
		w.m_def = def;
		read( e, offset( "C_BasePlayerWeapon", "m_iClip1" ), w.m_clip );
		read( e, offset( "C_BasePlayerWeapon", "m_pReserveAmmo" ), w.m_reserve );
		read( e, offset( "C_CSWeaponBase", "m_fAccuracyPenalty" ), w.m_accuracy_penalty );
		read( e, offset( "C_CSWeaponBase", "m_bBurstMode" ), w.m_burst );

		/* VData* = entity + m_nSubclassID + 8 ( UpdateSubClass client 0x1802089a0 stores it at +0x388 ) */
		void* vdata = nullptr;
		if ( subclass && read( e, subclass + 8, vdata ) && vdata ) {
			std::int8_t ammo_type = -1;
			float pair[ 2 ]{ };
			w.m_vdata = read( vdata, offset( "CBasePlayerWeaponVData", "m_iMaxClip1" ), w.m_clip_max );
			read( vdata, offset( "CCSWeaponBaseVData", "m_nPrimaryReserveAmmoMax" ), w.m_reserve_max );
			read( vdata, offset( "CCSWeaponBaseVData", "m_bIsFullAuto" ), w.m_full_auto );
			if ( read( vdata, offset( "CBasePlayerWeaponVData", "m_nPrimaryAmmoType" ), ammo_type ) )
				w.m_ammo_type = ammo_type;
			if ( read( vdata, offset( "CCSWeaponBaseVData", "m_flMaxSpeed" ), pair ) )
				w.m_max_speed = pair[ 0 ];
			if ( read( vdata, offset( "CCSWeaponBaseVData", "m_flInaccuracyStand" ), pair ) )
				w.m_inaccuracy_stand = pair[ 0 ];
		}
		out.push_back( w );
	}

	static bool s_logged = false;
	if ( !s_logged && !out.empty( ) ) {
		s_logged = true;
		for ( const weapon_t& w : out )
			log( "weapon def %d clip %d/%d reserve %d/%d ammo type %d auto %d speed %.0f stand %.4f vdata %d", w.m_def, w.m_clip, w.m_clip_max, w.m_reserve,
			     w.m_reserve_max, w.m_ammo_type, w.m_full_auto ? 1 : 0, w.m_max_speed, w.m_inaccuracy_stand, w.m_vdata ? 1 : 0 );
	}
	return out;
}

int n_oldhuds::ammo( C_BaseEntity* pawn, const int ammo_type )
{
	void* services = nullptr;
	std::uint16_t count = 0;
	if ( ammo_type < 0 || ammo_type >= 32 || !read( pawn, offset( "C_BasePlayerPawn", "m_pWeaponServices" ), services ) || !services ||
	     !read( services, offset( "CPlayer_WeaponServices", "m_iAmmo" ) + static_cast< std::uint32_t >( ammo_type ) * 2, count ) )
		return -1;
	return count;
}

const char* n_oldhuds::weapon_class( const int def )
{
	for ( const def_t& d : k_defs )
		if ( d.m_def == def )
			return d.m_class;
	return "";
}

std::string n_oldhuds::weapon_hud_name( const int def )
{
	for ( const def_t& d : k_defs )
		if ( d.m_def == def ) {
			const char* const localized = n_skins_econ::localize( d.m_token );
			if ( localized && *localized && *localized != '#' )
				return localized;
			return std::string( d.m_class ).substr( 7 );
		}
	return { };
}

int n_oldhuds::weapon_def( std::string name )
{
	if ( name.rfind( "weapon_", 0 ) != 0 )
		name = "weapon_" + name;
	for ( const def_t& d : k_defs )
		if ( name == d.m_class )
			return d.m_def;
	return 0;
}

/* botox icon font: 0xE000 + def, csgo get_weapon_icon table */
std::uint32_t n_oldhuds::weapon_icon( const int def )
{
	if ( def == 41 )
		return 0xE03B;
	if ( ( def >= 1 && def <= 64 && def != 5 && def != 6 && def != 12 && def != 15 && def != 18 && def != 20 && def != 21 && def != 22 && def != 37 &&
	       !( def >= 50 && def <= 56 ) && def != 58 && def != 62 ) ||
	     ( def >= 500 && def <= 525 ) )
		return 0xE000u + static_cast< std::uint32_t >( def );
	return 0;
}

bool n_oldhuds::is_knife( const int def ) { return def == 41 || def == 42 || def == 59 || ( def >= 500 && def < 600 ); }
bool n_oldhuds::is_grenade( const int def ) { return def >= 43 && def <= 48; }
bool n_oldhuds::is_sniper( const int def ) { return def == 9 || def == 11 || def == 38 || def == 40; }

n_oldhuds::rules_t n_oldhuds::rules( )
{
	scan_world( );
	rules_t r{ };
	void* const g = g_world.m_rules;
	if ( !g )
		return r;
	r.m_valid = read( g, offset( "C_CSGameRules", "m_iRoundTime" ), r.m_round_time ) && read( g, offset( "C_CSGameRules", "m_fRoundStartTime" ), r.m_round_start );
	read( g, offset( "C_CSGameRules", "m_bWarmupPeriod" ), r.m_warmup );
	read( g, offset( "C_CSGameRules", "m_fWarmupPeriodEnd" ), r.m_warmup_end );
	read( g, offset( "C_CSGameRules", "m_bFreezePeriod" ), r.m_freeze );
	read( g, offset( "C_CSGameRules", "m_totalRoundsPlayed" ), r.m_rounds_played );
	return r;
}

int n_oldhuds::convar_int( const char* name, const int fallback )
{
	CConVar* const v = Interfaces::pConVar ? Interfaces::pConVar->FindVar( name ) : nullptr;
	if ( !v )
		return fallback;
	/* EConVarType ( lua_api cvar_* ): 0 bool, 1 int16, 2 uint16, 3 int32, 4 uint32, 7 float32 */
	switch ( v->nType ) {
	case 0: return v->value.i1 ? 1 : 0;
	case 1: return v->value.i16;
	case 2: return v->value.u16;
	case 3: return v->value.i32;
	case 4: return static_cast< int >( v->value.u32 );
	case 7: return static_cast< int >( v->value.fl );
	default: return fallback;
	}
}

float n_oldhuds::convar_float( const char* name, const float fallback )
{
	CConVar* const v = Interfaces::pConVar ? Interfaces::pConVar->FindVar( name ) : nullptr;
	if ( !v )
		return fallback;
	if ( v->nType == 7 )
		return v->value.fl;
	if ( v->nType == 8 )
		return static_cast< float >( v->value.db );
	return static_cast< float >( convar_int( name, static_cast< int >( fallback ) ) );
}

void n_oldhuds::team_scores( int out[ 4 ] )
{
	scan_world( );
	std::memcpy( out, g_world.m_scores, sizeof( g_world.m_scores ) );
}

bool n_oldhuds::bombsites( float a[ 3 ], float b[ 3 ] )
{
	scan_world( );
	void* const r = g_world.m_resource;
	return r && read( r, offset( "C_CSPlayerResource", "m_bombsiteCenterA" ), *reinterpret_cast< float( * )[ 3 ] >( a ) ) &&
	       read( r, offset( "C_CSPlayerResource", "m_bombsiteCenterB" ), *reinterpret_cast< float( * )[ 3 ] >( b ) ) && ( a[ 0 ] != 0.f || a[ 1 ] != 0.f );
}

n_oldhuds::bomb_t n_oldhuds::bomb( )
{
	scan_world( );
	return g_world.m_bomb;
}

int n_oldhuds::event_int( void* event, const char* key, const int fallback )
{
	const key_symbol_t s{ murmur2_lower( key, 0x31415926 ), 0u, key };
	return event ? seh_event_int( event, &s, fallback ) : fallback;
}

bool n_oldhuds::event_bool( void* event, const char* key, const bool fallback )
{
	const key_symbol_t s{ murmur2_lower( key, 0x31415926 ), 0u, key };
	return event ? seh_event_bool( event, &s, fallback ) : fallback;
}

std::string n_oldhuds::event_string( void* event, const char* key )
{
	const key_symbol_t s{ murmur2_lower( key, 0x31415926 ), 0u, key };
	char buffer[ 128 ]{ };
	if ( event )
		seh_event_string( event, &s, buffer, sizeof( buffer ) );
	return buffer;
}

C_BaseEntity* n_oldhuds::event_pawn( void* event, const char* key )
{
	const key_symbol_t s{ murmur2_lower( key, 0x31415926 ), 0u, key };
	return event ? from_handle( seh_event_pawn( event, &s ) ) : nullptr;
}

bool n_oldhuds::trace( const float from[ 3 ], const float to[ 3 ], const std::uint64_t mask, trace_t& out )
{
	out = { };
	CGameTrace t{ };
	if ( !seh_trace( Vector3D( from[ 0 ], from[ 1 ], from[ 2 ] ), Vector3D( to[ 0 ], to[ 1 ], to[ 2 ] ), mask, &t ) )
		return false;
	out.m_fraction = t.Fraction;
	out.m_end[ 0 ] = t.Position.x, out.m_end[ 1 ] = t.Position.y, out.m_end[ 2 ] = t.Position.z;
	out.m_entity = t.Entity;
	return true;
}

bool n_oldhuds::key_pressed( const int vk, bool& was_down )
{
	const bool down = vk > 0 && vk < 256 && window_focused( ) && ( GetAsyncKeyState( vk ) & 0x8000 ) != 0;
	const bool edge = down && !was_down && !g_menu.m_opened;
	was_down        = down;
	return edge;
}

n_oldhuds::overview_t n_oldhuds::overview( )
{
	std::lock_guard lock( g_overview.m_lock );
	return g_overview.m_info;
}

ID3D11ShaderResourceView* n_oldhuds::overview_texture( )
{
	std::lock_guard lock( g_overview.m_lock );
	if ( g_overview_srv_generation != g_overview.m_generation ) {
		g_overview_srv_generation = g_overview.m_generation;
		if ( g_overview_srv )
			g_overview_srv->Release( );
		g_overview_srv = g_overview.m_bgra.empty( ) ? nullptr : make_texture( g_overview.m_w, g_overview.m_h, g_overview.m_bgra.data( ) );
	}
	return g_overview_srv;
}

/* game thread ( on_paint ): panorama hide re-applied every 1 s ( hud panels get rebuilt ), crosshair convar held off */
void n_oldhuds::stock_hud( bool want )
{
	want = want && !g_ctx.m_unloading;
	const int now = now_ms( );
	if ( want ) {
		if ( !g_stock.m_hidden || now >= g_stock.m_heal ) {
			if ( in_game( ) )
				hud_script( true );
			if ( !g_stock.m_hidden )
				log( "stock hud hidden ( panorama panels + crosshair 0 )" );
			g_stock.m_hidden = true;
			g_stock.m_heal   = now + 1000;
		}
		if ( crosshair_convar( ) ) {
			if ( !g_stock.m_cross_owned )
				g_stock.m_cross_saved = true;
			g_stock.m_cross_owned = true;
			n_misc_impl::exec_now( "crosshair 0" );
		}
		else if ( !g_stock.m_cross_owned ) {
			g_stock.m_cross_owned = true;
			g_stock.m_cross_saved = false;
		}
		return;
	}
	if ( g_stock.m_hidden ) {
		hud_script( false );
		g_stock.m_hidden        = false;
		g_stock.m_restore_frame = g_paint_frame;
		log( "stock hud restored" );
	}
	if ( g_stock.m_cross_owned ) {
		/* f_hud custom crosshair holds the convar itself */
		if ( g_stock.m_cross_saved && !( ( GET_VARIABLE( g_variables.m_custom_crosshair, bool ) || GET_VARIABLE( g_variables.m_csgo_crosshair, bool ) ) && !g_ctx.m_unloading ) )
			n_misc_impl::exec_now( "crosshair 1" );
		g_stock.m_cross_owned = false;
	}
}

/* ---- render thread ---- */

ID3D11Device* n_oldhuds::device( )
{
	void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
	return backend ? static_cast< ID3D11Device** >( backend )[ 0 ] : nullptr;
}

ID3D11DeviceContext* n_oldhuds::context( )
{
	void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
	return backend ? reinterpret_cast< ID3D11DeviceContext** >( backend )[ 1 ] : nullptr;
}

ID3D11ShaderResourceView* n_oldhuds::make_texture( const int w, const int h, const void* bgra )
{
	ID3D11Device* const dev = device( );
	if ( !dev || w <= 0 || h <= 0 || !bgra )
		return nullptr;
	D3D11_TEXTURE2D_DESC desc{ };
	desc.Width            = static_cast< UINT >( w );
	desc.Height           = static_cast< UINT >( h );
	desc.MipLevels        = 1;
	desc.ArraySize        = 1;
	desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage            = D3D11_USAGE_DEFAULT;
	desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
	const D3D11_SUBRESOURCE_DATA data{ bgra, static_cast< UINT >( w ) * 4, 0 };
	ID3D11Texture2D* texture = nullptr;
	ID3D11ShaderResourceView* view = nullptr;
	if ( FAILED( dev->CreateTexture2D( &desc, &data, &texture ) ) || !texture )
		return nullptr;
	if ( FAILED( dev->CreateShaderResourceView( texture, nullptr, &view ) ) )
		view = nullptr;
	texture->Release( );
	return view;
}

bool n_oldhuds::decode_image( const std::vector< std::uint8_t >& file, int& w, int& h, std::vector< std::uint8_t >& bgra )
{
	w = h = 0;
	bgra.clear( );
	if ( file.empty( ) )
		return false;
	/* render thread may already be in a com apartment: changed mode = usable, nothing to undo */
	const HRESULT init = CoInitializeEx( nullptr, COINIT_MULTITHREADED );
	bool ok            = false;
	IWICImagingFactory* factory = nullptr;
	IStream* stream             = SHCreateMemStream( file.data( ), static_cast< UINT >( file.size( ) ) );
	IWICBitmapDecoder* decoder  = nullptr;
	IWICBitmapFrameDecode* frame = nullptr;
	IWICBitmapSource* converted  = nullptr;
	UINT uw = 0, uh = 0;
	if ( stream && SUCCEEDED( CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) ) ) &&
	     SUCCEEDED( factory->CreateDecoderFromStream( stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder ) ) && SUCCEEDED( decoder->GetFrame( 0, &frame ) ) &&
	     SUCCEEDED( WICConvertBitmapSource( GUID_WICPixelFormat32bppBGRA, frame, &converted ) ) && SUCCEEDED( converted->GetSize( &uw, &uh ) ) && uw && uh &&
	     uw <= 8192 && uh <= 8192 ) {
		bgra.resize( static_cast< std::size_t >( uw ) * uh * 4 );
		ok = SUCCEEDED( converted->CopyPixels( nullptr, uw * 4, static_cast< UINT >( bgra.size( ) ), bgra.data( ) ) );
	}
	if ( converted )
		converted->Release( );
	if ( frame )
		frame->Release( );
	if ( decoder )
		decoder->Release( );
	if ( factory )
		factory->Release( );
	if ( stream )
		stream->Release( );
	if ( SUCCEEDED( init ) )
		CoUninitialize( );
	if ( !ok ) {
		bgra.clear( );
		return false;
	}
	w = static_cast< int >( uw ), h = static_cast< int >( uh );
	return true;
}

void n_oldhuds::cb_blend( const ImDrawList*, const ImDrawCmd* cmd )
{
	ID3D11Device* const dev        = device( );
	ID3D11DeviceContext* const ctx = context( );
	const int mode                 = static_cast< int >( reinterpret_cast< std::uintptr_t >( cmd->UserCallbackData ) );
	if ( !dev || !ctx || mode < 1 || mode > 3 )
		return;
	if ( !g_blend[ mode ] ) {
		D3D11_BLEND_DESC desc{ };
		auto& rt                 = desc.RenderTarget[ 0 ];
		rt.BlendEnable           = mode != 3;
		rt.SrcBlend              = mode == 1 ? D3D11_BLEND_DEST_COLOR : D3D11_BLEND_SRC_ALPHA;
		rt.DestBlend             = mode == 1 ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
		rt.BlendOp               = D3D11_BLEND_OP_ADD;
		rt.SrcBlendAlpha         = D3D11_BLEND_ONE;
		rt.DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
		rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		if ( FAILED( dev->CreateBlendState( &desc, &g_blend[ mode ] ) ) )
			g_blend[ mode ] = nullptr;
	}
	const float factor[ 4 ]{ };
	if ( g_blend[ mode ] )
		ctx->OMSetBlendState( g_blend[ mode ], factor, 0xffffffff );
}

void n_oldhuds::cb_sampler( const ImDrawList*, const ImDrawCmd* cmd )
{
	ID3D11Device* const dev        = device( );
	ID3D11DeviceContext* const ctx = context( );
	const int mode                 = static_cast< int >( reinterpret_cast< std::uintptr_t >( cmd->UserCallbackData ) );
	if ( !dev || !ctx || mode < 0 || mode > 2 )
		return;
	if ( !g_sampler[ mode ] ) {
		D3D11_SAMPLER_DESC desc{ };
		desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		desc.AddressU = desc.AddressV = desc.AddressW = mode == 0 ? D3D11_TEXTURE_ADDRESS_WRAP : mode == 1 ? D3D11_TEXTURE_ADDRESS_BORDER : D3D11_TEXTURE_ADDRESS_CLAMP;
		desc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
		desc.MaxLOD         = D3D11_FLOAT32_MAX;
		if ( FAILED( dev->CreateSamplerState( &desc, &g_sampler[ mode ] ) ) )
			g_sampler[ mode ] = nullptr;
	}
	if ( g_sampler[ mode ] )
		ctx->PSSetSamplers( 0, 1, &g_sampler[ mode ] );
}

/* ---- assets ---- */

bool n_oldhuds::download( const std::string& url, const std::string& path )
{
	std::vector< std::uint8_t > body{ };
	if ( !http_get( url, body ) )
		return false;
	make_dirs( path );
	const std::string part = path + ".part";
	{
		std::ofstream f( part, std::ios::binary | std::ios::trunc );
		if ( !f.write( reinterpret_cast< const char* >( body.data( ) ), static_cast< std::streamsize >( body.size( ) ) ) )
			return false;
	}
	return MoveFileExA( part.c_str( ), path.c_str( ), MOVEFILE_REPLACE_EXISTING ) != 0;
}

bool n_oldhuds::read_file( const std::string& path, std::vector< std::uint8_t >& out )
{
	out.clear( );
	std::ifstream file( path, std::ios::binary | std::ios::ate );
	const std::streamoff size = file ? static_cast< std::streamoff >( file.tellg( ) ) : -1;
	if ( size <= 0 || size > ( 64 << 20 ) )
		return false;
	try {
		out.resize( static_cast< std::size_t >( size ) );
	} catch ( const std::bad_alloc& ) {
		return false;
	}
	file.seekg( 0 );
	if ( !file.read( reinterpret_cast< char* >( out.data( ) ), size ) )
		out.clear( );
	return !out.empty( );
}

void n_oldhuds::make_dirs( const std::string& file_path )
{
	std::error_code ec{ };
	std::filesystem::create_directories( std::filesystem::path( file_path ).parent_path( ), ec );
}

std::atomic< int >& n_oldhuds::workers( ) { return g_workers; }

void n_oldhuds::draw_air_wings( ImDrawList* list, const float x, const float y, const float size, const ImU32 fill, const ImU32 outline, const float thickness )
{
	if ( !list || size <= 0.f )
		return;
	using namespace n_air_wings;
	ImVec2 pts[ std::size( k_outline ) ];
	for ( std::size_t i = 0; i < std::size( k_outline ); ++i )
		pts[ i ] = ImVec2( x + k_outline[ i ].x * size, y + k_outline[ i ].y * size );
	const ImDrawListFlags old = list->Flags;
	list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
	for ( std::size_t i = 0; i + 2 < std::size( k_tris ); i += 3 )
		list->AddTriangleFilled( pts[ k_tris[ i ] ], pts[ k_tris[ i + 1 ] ], pts[ k_tris[ i + 2 ] ], fill );
	list->Flags = old;
	if ( outline & IM_COL32_A_MASK )
		list->AddPolyline( pts, static_cast< int >( std::size( pts ) ), outline, ImDrawFlags_Closed, thickness );
}

void n_oldhuds::on_chat( const char* text, const int sender, const bool html )
{
	cod4::chat( text, sender, html );
	gta::chat( text, sender, html );
	urt::chat( text, sender, html );
}

/* ---- module ---- */

void f_oldhuds::setup( ) { }

void f_oldhuds::shutdown( )
{
	/* on_paint runs the restore once m_unloading is set ( panorama script queued, drained by f_view the same paint ) */
	for ( int i = 0; i < 100 && ( g_stock.m_hidden || g_stock.m_cross_owned || ( g_stock.m_restore_frame >= 0 && g_paint_frame < g_stock.m_restore_frame + 2 ) );
	      ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	g_release_requested = true;
	for ( int i = 0; i < 50 && !g_released; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	for ( int i = 0; i < 2000 && g_workers > 0; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	if ( g_workers > 0 )
		n_oldhuds::log( "shutdown: %d asset workers still running", g_workers.load( ) );
}

void f_oldhuds::on_frame_stage( int ) { }

void f_oldhuds::on_override_view( CViewSetup* setup )
{
	if ( !setup )
		return;
	std::lock_guard lock( g_view_lock );
	g_view.m_angles[ 0 ] = setup->Angles.x, g_view.m_angles[ 1 ] = setup->Angles.y, g_view.m_angles[ 2 ] = setup->Angles.z;
	g_view.m_origin[ 0 ] = setup->Origin.x, g_view.m_origin[ 1 ] = setup->Origin.y, g_view.m_origin[ 2 ] = setup->Origin.z;
	g_view.m_fov   = setup->Fov;
	g_view.m_valid = true;
}

void f_oldhuds::on_paint( )
{
	++g_paint_frame;
	const bool any = n_oldhuds::cod4::enabled( ) || n_oldhuds::gta::enabled( ) || n_oldhuds::urt::enabled( );
	if ( any && !g_ctx.m_unloading ) {
		const std::string map = n_oldhuds::map( );
		static bool s_warned  = false;
		if ( map.empty( ) && !s_warned && n_oldhuds::in_game( ) ) {
			s_warned = true;
			n_oldhuds::log( "no map name yet ( injected mid map ): radar / minimap start after the next map load" );
		}
		request_overview( map );
	}

	n_oldhuds::cod4::paint( );
	n_oldhuds::gta::paint( );
	n_oldhuds::urt::paint( );

	n_oldhuds::stock_hud( n_oldhuds::cod4::enabled( ) || n_oldhuds::gta::ready( ) || n_oldhuds::urt::enabled( ) );
}

void f_oldhuds::on_render( ImDrawList* )
{
	if ( g_release_requested ) {
		if ( !g_released ) {
			n_oldhuds::cod4::release( );
			n_oldhuds::gta::release( );
			n_oldhuds::urt::release( );
			release_render( );
		}
		g_released = true;
		return;
	}
	n_oldhuds::cod4::render( );
	n_oldhuds::gta::render( );
	n_oldhuds::urt::render( );
}

void f_oldhuds::on_create_move( CUserCmd* cmd )
{
	if ( cmd )
		g_buttons = cmd->ButtonState.Value;
}

std::uint64_t n_oldhuds::buttons( ) { return g_buttons; }

void f_oldhuds::on_event( void* event, const char* name )
{
	if ( !event || !name || g_ctx.m_unloading )
		return;
	if ( !std::strcmp( name, "game_newmap" ) ) {
		on_level_init( n_oldhuds::event_string( event, "mapname" ).c_str( ) );
		return;
	}
	n_oldhuds::cod4::event( event, name );
	n_oldhuds::gta::event( event, name );
	n_oldhuds::urt::event( event, name );
}

void f_oldhuds::on_level_init( const char* map )
{
	std::string m = map ? map : "";
	const std::size_t slash = m.find_last_of( "/\\" );
	if ( slash != std::string::npos )
		m.erase( 0, slash + 1 );
	if ( const std::size_t dot = m.find( '.' ); dot != std::string::npos )
		m.erase( dot );
	{
		std::lock_guard lock( g_view_lock );
		if ( g_map == m )
			return;
		g_map = m;
	}
	n_oldhuds::log( "map %s", m.c_str( ) );
	n_oldhuds::cod4::level( );
	n_oldhuds::gta::level( );
	n_oldhuds::urt::level( );
}

void f_oldhuds::on_level_shutdown( )
{
	n_oldhuds::cod4::level( );
	n_oldhuds::gta::level( );
	n_oldhuds::urt::level( );
}
