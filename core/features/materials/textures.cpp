#include "materials.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

/* skybox changer, world / prop / flat textures ( material swap in the scene DrawArray ), remove decals, light glow tint */
namespace
{
	/* index = e_skybox_type. cs2 1.42.0.1 materials/skybox vtex of the same sky; "" = that csgo sky is not shipped in cs2 */
	constexpr const char* k_skyboxes[ e_skybox_type::skybox_max ] = {
		"",
		"sky_csgo_cloudy01_cube_pfm_f9a0b177",
		"sky_rain_night_01_exr_8d775aee",
		"",
		"",
		"",
		"",
		"",
		"",
		"cs_italy_s2_skybox_sunset_2_exr_e56cedf6",
		"jungle_cube_pfm_bc16d813",
		"sky_cs_office_45_0_exr_d0152542",
		"sky_cs15_daylight01_hdr_cube_pfm_a4b050d1",
		"",
		"",
		"",
		"",
		"sky_de_nuke_exr_f04e84b2",
		"",
		"",
		"sky_de_vertigo_exr_c70a3937",
		"",
		"sky_dust_cube_pfm_22d042c9",
		"sky_hr_aztec_02_exr_f84f8de9",
		"",
		"",
	};

	/* pak01 skies with no csgo entry, offered as custom ones */
	constexpr const char* k_vpk_skyboxes[] = { "sky_de_mirage_exr_71e5f2a1",     "sky_de_dust2_exr_908a35ba",       "sky_de_annubis_exr_2c5e0b53",
		                                       "sky_de_overpass_01_exr_f8534391", "sky_de_train03_exr_4fdb8a38",    "sky_cbble_sunset_exr_73a3fc34",
		                                       "convoy_sky_001_exr_cd9c7418",     "sky_overcast_01_exr_da4019b1",   "rush_cloudy_01a_exr_ae2e17c0",
		                                       "test/s2_de_inferno_sky01_exr_94895b8b", "tests/src/lightingtest_sky_sunset_light_exr_f7b19a45",
		                                       "tests/src/lightingtest_sky_default_exr_bf118c31" };

	/* index = menu preset ( n_misc::world_texture_presets ), cs2 vmat closest to botox's csgo texture; [ 0 ] off, last = custom.
	   12-05 pak01 check: every entry + its textures exist; all world shaders ( csgo_environment / csgo_lightmappedgeneric ).
	   dropped: pbr_reflectivity_50b / 70b ( csgo_black_unlit = pure black ), hr_metal floor / wall / corrugated ( csgo_complex model shader ) */
	constexpr const char* k_presets[] = { nullptr,
		                                  "materials/dev/dev_measuredesk.vmat",
		                                  "materials/concrete/hr_c/hr_concrete_wall_painted_001_orange.vmat",
		                                  "materials/dev/blockout/tiles_01a.vmat",
		                                  "materials/dev/graygrid.vmat",
		                                  "materials/ground/snow01.vmat",
		                                  "materials/cbble/snow/snow_fresh_1.vmat",
		                                  "materials/cbble/snow/snow_mix_2.vmat",
		                                  "materials/cbble/cobblestone_ground_1/cobblestone_ground_1a.vmat",
		                                  "materials/anubis/sandstone01.vmat",
		                                  "materials/de_ancient/hr_ancient_ground_grass_01_base.vmat",
		                                  "materials/de_cbble/grassfloor01.vmat",
		                                  "materials/de_ancient/hr_ancient_ground_dirt_01_base.vmat",
		                                  "materials/stone/ground/stone_ground_mud_01.vmat",
		                                  "materials/de_dust/hr_dust/hr_dust_ground_sand03.vmat",
		                                  "materials/ground/hr_g/hr_gravel_001.vmat",
		                                  "materials/cbble/rocky_ground_1/rocky_ground_1a.vmat",
		                                  "materials/cs_italy/stone/italy_stone_wall_01.vmat",
		                                  "materials/concrete/concretefloor011a.vmat",
		                                  "materials/concrete/hr_c/hr_concrete_wall_001.vmat",
		                                  "materials/brick/01/brick_clean_02.vmat",
		                                  "materials/cbble/plaster/cbble_plaster_01.vmat",
		                                  "materials/de_dust/hr_dust/hr_dust_mudbrick_bricks_01.vmat",
		                                  "materials/de_inferno/tile/inferno_tile_floor_04.vmat",
		                                  "materials/de_inferno/ground/inferno_herringbone_ground_01.vmat",
		                                  "materials/cbble/roof_tile_1/roof_tile_1a.vmat",
		                                  "materials/de_mirage/marble/marble_01.vmat",
		                                  "materials/asphalt/hr_c/hr_asphalt_001.vmat",
		                                  "materials/wood/woodfloor005a.vmat",
		                                  "materials/cbble/wood/wood_paneling_3.vmat",
		                                  "materials/metal/hr_metal/hr_metal_floor_001_dark.vmat",
		                                  "materials/metal/metalwall031a.vmat",
		                                  "materials/metal/metal_corrugated03a.vmat",
		                                  "materials/carpet/carpet03.vmat",
		                                  "materials/cbble/dev/white_1.vmat",
		                                  nullptr };
	static_assert( std::size( k_presets ) == n_misc::world_texture_preset_count );

	constexpr const char* k_flat = "materials/cbble/dev/white_1.vmat";

	/* ---- botox world_texture_classify rules, 1:1 ---- */
	constexpr const char* k_skip[]   = { "decal",  "overlay", "tools/",  "sign",    "poster", "glass",  "window",    "graffiti",
		                                 "number", "marking", "stripe",  "water/",  "/water", "_water", "liquid",    "skybox",
		                                 "effects/", "vgui/", "sprite",  "fence",   "grate",  "lights/", "chainlink", "foliage",
		                                 "vines" };
	constexpr const char* k_roofs[]  = { "ceiling", "roof", "shingle", "awning" };
	constexpr const char* k_metal[]  = { "metal", "corrugated", "ibeam", "steel", "rollupdoor", "girder", "vent", "pipe", "rust", "tin_", "aluminum" };
	constexpr const char* k_wood[]   = { "wood", "plank", "plywood", "crate", "lumber", "pallet", "bark", "siding" };
	constexpr const char* k_ground_veto[] = { "wall", "wll", "sandstone", "brick", "sandbag" };
	constexpr const char* k_ground[] = { "grass", "dirt", "mud", "sand", "gravel", "snow", "ice0", "beach", "moss", "ground", "nature/", "soil", "hay", "farm" };
	constexpr const char* k_floors_veto[] = { "wall", "wll" };
	constexpr const char* k_floors[] = { "floor",    "flr",    "tile",  "asphalt", "road",    "sidewalk", "blacktop", "street",
		                                 "pavement", "cobble", "cbble", "carpet",  "parking", "stair",    "step",     "curb",
		                                 "pebble",   "herringbone", "marble", "tarmac", "highway" };
	constexpr const char* k_walls[]  = { "wall",   "wll",   "plaster", "brick",    "conc",       "cement",     "cinder", "stone",
		                                 "stucco", "adobe", "rock",    "cliff",    "trim",       "pillar",     "column", "building",
		                                 "facade", "hieroglyph", "heiroglyph", "door", "base" };

	struct rule_t {
		int m_category;
		std::span< const char* const > m_veto, m_match;
	};
	constexpr rule_t k_rules[] = {
		{ 5, { }, k_roofs }, { 4, { }, k_metal }, { 3, { }, k_wood }, { 0, k_ground_veto, k_ground }, { 1, k_floors_veto, k_floors }, { 2, { }, k_walls },
	};

	/* botox lighting_modulation.h is_light_glow_material */
	constexpr const char* k_glow_veto[] = { "wall",           "concrete",       "brick",          "metal",      "wood",   "floor",
		                                    "ceiling",        "roof",           "building",       "structure",  "models/player",
		                                    "models/weapons", "models/inventory_items", "cs_custom_material", "particle/", "vgui/",
		                                    "hud/",           "console/",       "debug/",         "dev/",       "laser",  "physbeam" };
	constexpr const char* k_glow[]      = { "lighteffect", "sprites/glow", "sprites/light", "light_glow", "_glow", "spotlight", "volumetric", "lightbeam" };

	/* cs2 model families that are never props: agents, weapons, arms, gloves, critters */
	constexpr const char* k_not_props[] = { "characters/", "weapons/", "models/player", "models/weapons", "models/chicken", "models/hostage", "gloves/",
		                                    "models/inventory_items", "particle", "effects/" };

	bool any( const char* hay, const std::span< const char* const > needles )
	{
		for ( const char* needle : needles )
			if ( std::strstr( hay, needle ) )
				return true;
		return false;
	}

	/* lowercase, '/' only, "maps/<map>/" cut: the map name must never pick a category */
	void normalize( const char* source, char* out, const std::size_t size )
	{
		std::size_t length = 0;
		for ( ; source && source[ length ] && length + 1 < size; length++ ) {
			const char c  = source[ length ] == '\\' ? '/' : source[ length ];
			out[ length ] = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
		}
		out[ length ] = '\0';
		if ( const char* maps = std::strstr( out, "maps/" ) )
			if ( const char* rest = std::strchr( maps + 5, '/' ) )
				std::memmove( out, rest + 1, std::strlen( rest + 1 ) + 1 );
	}

	enum e_kind : int { kind_none = -1, kind_prop = n_misc::world_texture_category_count, kind_glow, kind_decal, kind_max };

	int classify( const char* raw )
	{
		char name[ 192 ];
		normalize( raw, name, sizeof( name ) );
		if ( !name[ 0 ] )
			return kind_none;

		if ( !any( name, k_glow_veto ) && any( name, k_glow ) )
			return kind_glow;
		if ( any( name, k_not_props ) || std::strstr( name, "sky" ) )
			return kind_none;
		/* botox world_decal_material name rule ( cs2 has no decal texture group / material var to ask ) */
		if ( std::strstr( name, "decal" ) || std::strstr( name, "overlay" ) )
			return kind_decal;
		if ( any( name, k_skip ) )
			return kind_none;
		if ( std::strstr( name, "models/" ) )
			return kind_prop;

		for ( const rule_t& rule : k_rules )
			if ( !any( name, rule.m_veto ) && any( name, rule.m_match ) )
				return rule.m_category;
		return n_misc::world_texture_category_count - 1;
	}

	/* material -> kind, direct mapped: ( pointer << 8 ) | ( kind + 1 ); a miss just classifies again */
	constexpr std::size_t k_cache_size = 8192;
	std::array< std::atomic< std::uint64_t >, k_cache_size > g_cache{ };

	int cached_kind( void* material )
	{
		const auto key        = reinterpret_cast< std::uint64_t >( material );
		std::atomic< std::uint64_t >& slot = g_cache[ ( key >> 4 ) & ( k_cache_size - 1 ) ];
		const std::uint64_t entry = slot.load( std::memory_order_relaxed );
		if ( entry && ( entry >> 8 ) == ( key & 0x00FFFFFFFFFFFFFFull ) )
			return static_cast< int >( entry & 0xff ) - 1;

		const char* name = n_materials::material_name( material );
		const int kind   = name ? classify( name ) : kind_none;
		slot.store( ( ( key & 0x00FFFFFFFFFFFFFFull ) << 8 ) | static_cast< std::uint64_t >( kind + 1 ), std::memory_order_relaxed );
		return kind;
	}

	/* ---- state shared with the render workers ---- */
	struct shared_t {
		std::atomic< bool > m_active{ false };
		std::array< std::atomic< void** >, kind_prop + 1 > m_replace{ };
		std::atomic< bool > m_glow{ false };
		std::atomic< std::uint32_t > m_glow_rgb{ 0 };
		std::atomic< void** > m_sky{ nullptr };
		std::atomic< bool > m_decals{ false };
	};
	shared_t g_shared{ };

	/* ---- game thread state ---- */
	std::string g_sky_path{ };
	std::string g_wanted[ kind_prop + 1 ]{ };
	float g_retry[ kind_prop + 1 ]{ };
	int g_tries[ kind_prop + 1 ]{ };
	bool g_logged_draw = false;

	std::string custom_vmat( std::string text )
	{
		text.erase( std::remove_if( text.begin( ), text.end( ), [ ]( const char c ) { return c == '"' || c == '\'' || c < 0x20; } ), text.end( ) );
		std::replace( text.begin( ), text.end( ), '\\', '/' );
		while ( !text.empty( ) && text.back( ) == ' ' )
			text.pop_back( );
		for ( const char* ext : { ".vmat_c", ".vmat", ".vmt", ".vtf" } )
			if ( text.size( ) > std::strlen( ext ) && text.compare( text.size( ) - std::strlen( ext ), std::strlen( ext ), ext ) == 0 )
				text.resize( text.size( ) - std::strlen( ext ) );
		if ( text.empty( ) )
			return { };
		if ( text.rfind( "materials/", 0 ) != 0 )
			text = "materials/" + text;
		return text + ".vmat";
	}

	std::string preset_vmat( const int preset, const std::string& custom )
	{
		if ( preset == n_misc::world_texture_preset_custom )
			return custom_vmat( custom );
		if ( preset > 0 && preset < n_misc::world_texture_preset_count && k_presets[ preset ] )
			return k_presets[ preset ];
		return { };
	}

	std::filesystem::path csgo_dir( )
	{
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) )
			return { };
		/* game\csgo\bin\win64\client.dll */
		return std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( );
	}

	bool safe_sky_name( const std::string& name )
	{
		if ( name.empty( ) || name.size( ) > 200 )
			return false;
		return std::all_of( name.begin( ), name.end( ), [ ]( const char c ) { return c >= 0x20 && c != '"' && c != '\'' && c != '\\'; } );
	}

	void sky_frame( )
	{
		const int type  = GET_VARIABLE( g_variables.m_skybox, int );
		std::string name = type == e_skybox_type::skybox_custom                       ? GET_VARIABLE( g_variables.m_skybox_custom, std::string )
		                   : type > e_skybox_type::skybox_off && type < e_skybox_type::skybox_custom ? std::string( k_skyboxes[ type ] )
		                                                                                               : std::string( );

		if ( type > e_skybox_type::skybox_off && type < e_skybox_type::skybox_max && name.empty( ) ) {
			MESSAGE_INFO( "[f_materials] skybox %d is not shipped in cs2, changer set back to off", type );
			GET_VARIABLE( g_variables.m_skybox, int ) = e_skybox_type::skybox_off;
		}

		const std::string path = safe_sky_name( name ) ? "materials/skybox/" + name + ".vtex" : std::string( );
		if ( path == g_sky_path )
			return;
		g_sky_path = path;

		if ( path.empty( ) ) {
			g_shared.m_sky = nullptr;
			return;
		}

		n_materials::precache( path.c_str( ), 'xetv' );
		const std::string kv3 = "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n"
		                        "{\n\tShader = \"sky.vfx\"\n\tg_flBrightnessExposureBias = 0.0\n\tg_flRenderOnlyExposureBias = 0.0\n\tSkyTexture = resource:\"" +
		                        path + "\"\n\tg_tSkyTexture = resource:\"" + path + "\"\n}\n";
		const std::string material = "materials/botox/sky_" + std::to_string( std::hash< std::string >{ }( path ) & 0xffffffffu ) + ".vmat";
		g_shared.m_sky             = n_materials::create_material( material.c_str( ), kv3.c_str( ) );
		g_logged_draw              = false;
	}

	void world_frame( )
	{
		const bool world    = GET_VARIABLE( g_variables.m_world_texture, bool );
		const bool flat     = GET_VARIABLE( g_variables.m_flat_textures, bool );
		const auto& presets = GET_VARIABLE( g_variables.m_world_texture_preset, std::vector< int > );
		const auto& customs = GET_VARIABLE( g_variables.m_world_texture_custom, std::vector< std::string > );

		bool any_set = false;
		for ( int kind = 0; kind <= kind_prop; kind++ ) {
			std::string want;
			if ( kind < kind_prop ) {
				/* flat textures win over the world presets; props keep theirs */
				if ( flat )
					want = k_flat;
				else if ( world && kind < static_cast< int >( presets.size( ) ) )
					want = preset_vmat( presets[ kind ], kind < static_cast< int >( customs.size( ) ) ? customs[ kind ] : std::string( ) );
			} else if ( GET_VARIABLE( g_variables.m_prop_texture, bool ) )
				want = preset_vmat( GET_VARIABLE( g_variables.m_prop_texture_preset, int ), GET_VARIABLE( g_variables.m_prop_texture_custom, std::string ) );

			/* precache first ( the load alone hands back the error material until the vmat is resident ), retry once a second */
			const bool retry = !want.empty( ) && !g_shared.m_replace[ kind ].load( ) && n_materials::now( ) >= g_retry[ kind ];
			if ( want != g_wanted[ kind ] || retry ) {
				if ( want != g_wanted[ kind ] )
					g_tries[ kind ] = 0;
				g_wanted[ kind ] = want;
				if ( !want.empty( ) )
					n_materials::precache( want.c_str( ), 'tamv' );
				g_shared.m_replace[ kind ] = want.empty( ) ? nullptr : n_materials::load_material( want.c_str( ) );
				g_retry[ kind ]            = n_materials::now( ) + 1.f;
				if ( !want.empty( ) && !g_shared.m_replace[ kind ].load( ) && ++g_tries[ kind ] == 10 )
					MESSAGE_INFO( "[f_materials] world texture %d still not resident after 10 s: %s", kind, want.c_str( ) );
				g_logged_draw = false;
			}
			any_set = any_set || g_shared.m_replace[ kind ].load( ) != nullptr;
		}

		const bool glow = GET_VARIABLE( g_variables.m_lighting_modulation, bool ) && GET_VARIABLE( g_variables.m_lighting_modulation_glows, bool );
		if ( glow ) {
			c_color color       = GET_VARIABLE( g_variables.m_lighting_modulation_color, c_color );
			const float scale   = std::clamp( GET_VARIABLE( g_variables.m_lighting_modulation_glow_brightness, float ) * 0.01f, 0.f, 4.f );
			const auto channel  = [ & ]( const int i ) { return static_cast< std::uint32_t >( std::clamp( color[ i ] * scale, 0.f, 255.f ) ); };
			g_shared.m_glow_rgb = channel( 0 ) | channel( 1 ) << 8 | channel( 2 ) << 16;
		}
		g_shared.m_glow   = glow;
		g_shared.m_decals = world && GET_VARIABLE( g_variables.m_world_texture_remove_decals, bool );
		g_shared.m_active = any_set || glow;
	}

	/* RenderDecals ( client 0x1811d7300, "Decals Translucent Depth" pass ): both callers ignore the result and skip it themselves */
	using fn_render_decals_t = std::uintptr_t( __fastcall* )( void*, void*, bool, bool );
	fn_render_decals_t o_render_decals = nullptr;

	std::uintptr_t __fastcall hk_render_decals( void* context, void* view, const bool a, const bool b )
	{
		if ( !g_ctx.m_unloading && g_shared.m_decals )
			return 0;
		return o_render_decals( context, view, a, b );
	}

	void seh_tint( n_materials::draw_primitive_t* prims, const int count )
	{
		const bool glow         = g_shared.m_glow;
		const std::uint32_t rgb = g_shared.m_glow_rgb;
		void** replace[ kind_prop + 1 ];
		for ( int kind = 0; kind <= kind_prop; kind++ )
			replace[ kind ] = g_shared.m_replace[ kind ];

		int swapped = 0;
		__try {
			for ( int i = 0; i < count; i++ ) {
				void* material = prims[ i ].m_material;
				if ( !material )
					continue;
				const int kind = cached_kind( material );
				if ( kind == kind_glow ) {
					if ( glow )
						std::memcpy( prims[ i ].m_rgba, &rgb, 3 );
					continue;
				}
				if ( kind < 0 || kind > kind_prop || !replace[ kind ] )
					continue;
				void* const with = *replace[ kind ];
				if ( with && n_materials::sane( reinterpret_cast< std::uintptr_t >( with ) ) ) {
					prims[ i ].m_material = with;
					swapped++;
				}
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return;
		}

		if ( swapped && !g_logged_draw ) {
			g_logged_draw = true;
			MESSAGE_INFO( "[f_materials] draw array: first swap %d of %d prims", swapped, count );
		}
	}

	void** seh_sky( void* prims, const int count, void* with, void*& original )
	{
		__try {
			const std::uintptr_t object = *reinterpret_cast< std::uintptr_t* >( static_cast< std::uint8_t* >( prims ) + ( count - 1 ) * 0x70 + 0x18 );
			if ( !n_materials::sane( object ) )
				return nullptr;
			void** binding = *reinterpret_cast< void*** >( object + 0xd0 );
			if ( !n_materials::sane( reinterpret_cast< std::uintptr_t >( binding ) ) || !n_materials::sane( reinterpret_cast< std::uintptr_t >( *binding ) ) )
				return nullptr;
			original = *binding;
			*binding = with;
			return binding;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}
}

int n_materials::material_group( void* material )
{
	if ( !material )
		return -1;
	const int kind = cached_kind( material );
	return kind == kind_prop ? 1 : kind >= 0 && kind < n_misc::world_texture_category_count ? 0 : -1;
}

bool n_materials::decals_hidden( ) { return !g_ctx.m_unloading && g_shared.m_decals.load( std::memory_order_relaxed ); }

bool n_materials::hide_decal( void* material ) { return material && decals_hidden( ) && cached_kind( material ) == kind_decal; }

void n_materials::on_draw_array( draw_primitive_t* prims, const int count )
{
	if ( g_ctx.m_unloading || !g_shared.m_active || !prims || count <= 0 || count > ( 1 << 20 ) )
		return;
	seh_tint( prims, count );
}

/* DrawSkyboxArray ( scenesystem 0x180154fb0 ): sky object = prim[ count - 1 ] +0x18, its material slot +0xd0 ( ZOPA, offsets.md ) */
void** n_materials::sky_swap( void* prims, const int count, void*& original )
{
	void** sky = g_shared.m_sky;
	if ( g_ctx.m_unloading || !sky || !prims || count <= 0 || count > 65536 )
		return nullptr;
	void* const with = handle_material( sky );
	return with ? seh_sky( prims, count, with, original ) : nullptr;
}

void n_materials::textures_setup( )
{
	HooksManager::CreateHook( "RenderDecals", "client.dll", "44 88 4C 24 20 55 53 41 54 41 55 48 8D 6C 24 ? 48 81 EC ? ? ? ? 4C 8B 15 ? ? ? ? 4C 8B EA 4C 8B E1",
	                          false, &o_render_decals, reinterpret_cast< void* >( hk_render_decals ) );
}

void n_materials::textures_frame( const bool restore )
{
	if ( restore ) {
		g_shared.m_active = false;
		g_shared.m_decals = false;
		g_shared.m_sky    = nullptr;
		return;
	}
	if ( !local_pawn( ) )
		return;
	sky_frame( );
	world_frame( );
}

/* material addresses get reused by the next map. loaded vmat handles die with the map ( 12-08 dump: snow01 handle slot reused by a
   rendersystemdx11 object, swap during next map load = purecall ): drop them, world_frame loads fresh once the new pawn is in */
void n_materials::textures_level_shutdown( )
{
	for ( auto& slot : g_cache )
		slot.store( 0, std::memory_order_relaxed );
	g_shared.m_active = false;
	for ( auto& replace : g_shared.m_replace )
		replace = nullptr;
	for ( auto& wanted : g_wanted )
		wanted.clear( );
	g_logged_draw = false;
}

/* built in names, then pak01 skies cs2 ships without a csgo entry, then loose csgo\materials\skybox\*.vtex_c */
void n_edicts::impl_t::scan_custom_skyboxes( )
{
	m_custom_skyboxes.clear( );
	for ( const char* name : k_vpk_skyboxes )
		m_custom_skyboxes.emplace_back( name );

	const std::filesystem::path dir = csgo_dir( ) / "materials" / "skybox";
	std::error_code error;
	if ( dir.empty( ) || !std::filesystem::is_directory( dir, error ) )
		return;

	for ( const auto& file : std::filesystem::directory_iterator( dir, std::filesystem::directory_options::skip_permission_denied, error ) ) {
		const std::string filename = file.path( ).filename( ).string( );
		if ( filename.size( ) < 8 || filename.compare( filename.size( ) - 7, 7, ".vtex_c" ) != 0 )
			continue;
		const std::string base = filename.substr( 0, filename.size( ) - 7 );
		if ( base.find( "_fog" ) != std::string::npos || base.find( "_lighting" ) != std::string::npos )
			continue;
		const bool known = std::any_of( std::begin( k_skyboxes ), std::end( k_skyboxes ), [ & ]( const char* n ) { return base == n; } ) ||
		                   std::find( m_custom_skyboxes.begin( ), m_custom_skyboxes.end( ), base ) != m_custom_skyboxes.end( );
		if ( !known )
			m_custom_skyboxes.push_back( base );
	}
}
