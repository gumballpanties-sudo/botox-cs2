#pragma once
/* everything the botox menu pages call outside the menu. phase 1: declarations + stubs ( menu_deps.cpp ); each later
   feature phase replaces its stub body, the menu files stay botox 1:1 */
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../../ext/imgui/imgui.h"
#include "../../ext/imgui/imgui_internal.h"
#include "../config/console.h"
#include "../config/variables.h"
#include "../renderer/render.h"
#include "screen_image_pure.h"

/* ---- context ---- */
namespace n_ctx
{
	struct impl_t {
		float m_width = 0.f, m_height = 0.f;           /* screen px, render thread */
		std::atomic< bool > m_eject_requested{ false }; /* menu eject button; the unload thread watches it */
		std::atomic< bool > m_unloading{ false };
	};
}
inline n_ctx::impl_t g_ctx{ };

namespace n_logger
{
	struct impl_t {
		void print( const char* text ) { g_console.print( text ); }
	};
}
inline n_logger::impl_t g_logger{ };

/* system font list for the fonts tab ( botox globals/fonts ) */
struct font_file_t {
	std::string m_display_name{ };
	std::string m_full_path{ };
};

namespace n_fonts
{
	struct impl_t {
		void on_attach( );
		std::string find_path( const std::string& display_name );

		std::vector< font_file_t > m_font_files{ };
		std::vector< std::string > m_font_file_names{ };
	};
}
inline n_fonts::impl_t g_fonts{ };

namespace n_utilities
{
	struct impl_t {
		int create_thread( unsigned long __stdcall function( void* ), void* parameter );
		std::string truncate_utf8( const std::string& text, size_t max_bytes );
		std::vector< std::string > game_files( const char* sub_dir, const char* ext );
		bool is_player_mdl( const std::string& rel );
	};
}
inline n_utilities::impl_t g_utilities{ };

/* ---- misc ---- */
inline std::atomic< bool > g_image_pick_alive{ false };
inline constexpr int k_precip_clipart = 4;

/* steam datagram relay cluster codes ( SDRClient_ForceRelayCluster ) */
struct force_region_t {
	const char* m_name;
	const char* m_code;
};
inline constexpr force_region_t k_force_regions[] = {
	{ "amsterdam", "ams" },     { "atlanta", "atl" },      { "buenos aires", "eze" },  { "chennai", "maa2" },     { "chicago", "ord" },
	{ "dallas", "dfw" },        { "dubai", "dxb" },        { "frankfurt", "fra" },     { "helsinki", "hel" },     { "hong kong", "hkg" },
	{ "johannesburg", "jnb" },  { "lima", "lim" },         { "london", "lhr" },        { "los angeles", "lax" },  { "madrid", "mad" },
	{ "mumbai", "bom2" },       { "paris", "par" },        { "santiago", "scl" },      { "sao paulo", "gru" },    { "seattle", "sea" },
	{ "seoul", "seo" },         { "singapore", "sgp" },    { "sterling", "iad" },      { "stockholm bromma", "sto2" }, { "stockholm kista", "sto" },
	{ "sydney", "syd" },        { "tokyo", "tyo" },        { "vienna", "vie" },        { "warsaw", "waw" },
};
inline constexpr int k_force_region_count = static_cast< int >( sizeof( k_force_regions ) / sizeof( k_force_regions[ 0 ] ) );

namespace n_misc
{
	struct clantag_frame_t {
		std::string m_text = { };
		float m_hold       = 1.f;
	};
	std::vector< clantag_frame_t > parse_clantag_frames( const std::string& value, float fallback_hold );
	std::string join_clantag_frames( const std::vector< clantag_frame_t >& frames );
	std::string clantag_clean( const std::string& text );
	constexpr size_t k_clantag_bytes = 15;

	std::vector< std::string > split_cvars( const std::string& value, char separator );
	void exec_cvars( );

	std::vector< n_screen_image::image_t >& screen_images( const std::string& text );
	void screen_images_commit( std::string& text );
	bool screen_image_info( const std::string& path, int& width, int& height, int& frames );
	void screen_image_reload( const std::string& path );

	struct world_texture_preset_t {
		const char* m_label;
		const char* m_texture;
	};

	inline constexpr world_texture_preset_t world_texture_presets[] = {
		{ "off", nullptr },
		{ "dev", "dev/dev_measuregeneric01b" },
		{ "dev orange", "dev/dev_measuregeneric01" },
		{ "dev wall", "dev/dev_measurewall01a" },
		{ "grid", "dev/graygrid" },
		{ "snow", "ground/snow01" },
		{ "snow field", "dev/snowfield" },
		{ "ice", "ground/ice01" },
		{ "cobblestone", "cobblestone/hr_c/inferno/cobblestone_a" },
		{ "sandstone", "anubis/sandstone01" },
		{ "grass", "grass/hr_grass/grass_a" },
		{ "grass old", "nature/ground_grass01" },
		{ "dirt", "nature/dirtfloor006a" },
		{ "mud", "hr_massive/mud_ground_1" },
		{ "sand", "nature/sandfloor010a" },
		{ "gravel", "ground/hr_g/hr_gravel_001_color" },
		{ "rock", "nature/rockwall007" },
		{ "stone", "stone/hr_stone/hr_stone_a" },
		{ "concrete floor", "concrete/concretefloor008a" },
		{ "concrete wall", "concrete/concretewall004a" },
		{ "brick", "brick/brickwall008a" },
		{ "plaster", "plaster/plasterwall003a" },
		{ "mudbrick", "de_dust/hr_dust/hr_dust_mudbrick_01_color" },
		{ "tile", "tile/hr_t/inferno/tile_a" },
		{ "herringbone", "tile/hr_t/inferno/herringbone_a" },
		{ "roof tile", "tile/hr_t/inferno/roofing_tile_a" },
		{ "marble", "de_mirage/marble/de_mirage_marble_01" },
		{ "asphalt", "asphalt/hr_c/hr_asphalt_001" },
		{ "wood floor", "wood/woodfloor005a" },
		{ "wood wall", "wood/woodwall009a" },
		{ "metal floor", "metal/metalfloor001a" },
		{ "metal wall", "metal/metalwall001a" },
		{ "metal roof", "metal/metalroof005a" },
		{ "carpet", "carpet/carpet03" },
		{ "white", "vgui/white" },
		{ "custom", nullptr },
	};
	inline constexpr int world_texture_preset_count  = static_cast< int >( std::size( world_texture_presets ) );
	inline constexpr int world_texture_preset_custom = world_texture_preset_count - 1;

	inline constexpr const char* world_texture_categories[] = { "ground", "floors", "walls", "wood", "metal", "roofs / ceilings", "other" };
	inline constexpr int world_texture_category_count = static_cast< int >( std::size( world_texture_categories ) );
}

void bot_names_randomize( );
std::string bot_names_status( );

namespace n_chat_extras
{
	inline constexpr const char* k_language_names = "english\0russian\0german\0french\0spanish\0portuguese\0polish\0turkish\0ukrainian\0"
	                                                "chinese\0japanese\0korean\0italian\0dutch\0swedish\0finnish\0czech\0hungarian\0"
	                                                "greek\0arabic\0hindi\0indonesian\0vietnamese\0romanian\0";
}

/* misc > player list: one row per connected player. phase 1 stub = empty list */
struct menu_player_t {
	int m_index = 0;
	std::string m_name{ };
	int m_team  = 0;
	bool m_bot   = false;
	bool m_local = false;
};
std::vector< menu_player_t > menu_players( );

struct player_list_entry_t {
	bool m_revive = false;
	char m_name[ 64 ]{ };
};
inline player_list_entry_t g_player_list[ 65 ]{ };
void player_list_save( const menu_player_t& player );

namespace n_server_browser
{
	struct server_t {
		std::string m_name, m_map, m_address;
		int m_players = 0, m_max_players = 0, m_bots = 0, m_ping = 0;
		bool m_password = false, m_secure = false, m_cybershoke = false;
	};

	struct status_t {
		bool m_secure_allowed = true;
		bool m_refreshing     = true;
		bool m_no_steam       = false;
	};

	struct impl_t {
		void refresh( ) { m_want_refresh = true; }
		void join( const std::string& address );
		bool snapshot( std::vector< server_t >& out, status_t& status, unsigned& generation );

		std::atomic< bool > m_want_refresh{ false };
	};
}
inline n_server_browser::impl_t g_server_browser{ };

namespace n_botox_net
{
	struct impl_t {
		std::atomic< int > m_users{ 0 };
	};
}
inline n_botox_net::impl_t g_botox_net{ };

namespace n_engine
{
	struct engine_client_t {
		void client_cmd_unrestricted( const char* command );
	};

	struct interfaces_t {
		engine_client_t* m_engine_client = nullptr;
	};
}
inline n_engine::engine_client_t g_menu_engine_client{ };
inline n_engine::interfaces_t g_interfaces{ &g_menu_engine_client };

/* ---- hud ---- */
namespace n_scaleform
{
	struct uiengine_t {
		void run_script( void* panel, const char* script, const char* context, int a, int b, bool c, bool d );
	};

	struct impl_t {
		bool m_should_force_reload = false, m_should_force_update = false;
		uiengine_t* m_uiengine     = nullptr;
		void *m_hud_panel = nullptr, *m_menu_panel = nullptr;
	};
}
inline n_scaleform::impl_t g_scaleform{ };

namespace n_chud
{
	struct impl_t {
		void reapply_font( );
		void restore_fonts_conf( );
		bool m_should_force_update = false;
	};
}
inline n_chud::impl_t g_chud{ };

namespace n_hud_font
{
	struct impl_t {
		void apply_now( );
	};
}
inline n_hud_font::impl_t g_hud_font{ };

namespace n_cod4_hud { void draw_options( ); }
namespace n_urt_hud { void draw_options( ); }
namespace n_gta_hud { void draw_options( ); }

/* ---- visuals ---- */
namespace n_resolution_spoof
{
	struct impl_t {
		int m_screen_width = 0, m_screen_height = 0;
	};
}
inline n_resolution_spoof::impl_t g_resolution_spoof{ };

namespace n_edicts
{
	struct impl_t {
		void scan_custom_skyboxes( );
		std::vector< std::string > m_custom_skyboxes{ };
	};
}
inline n_edicts::impl_t g_edicts{ };

namespace n_old_mods
{
	inline constexpr int k_max_packs = 5;

	enum e_state : int { state_idle, state_downloading, state_ready, state_failed };

	struct pack_state_t {
		std::atomic< int > m_state{ state_idle };
		std::atomic< unsigned long long > m_bytes_done{ 0 };
		std::atomic< int > m_missing{ 0 };
	};

	struct impl_t {
		static int count( );
		static const char* label( int pack );
		float progress( int pack ) const;

		pack_state_t m_packs[ k_max_packs ]{ };
	};
}
inline n_old_mods::impl_t g_old_mods{ };

namespace n_custom_crosshair
{
	void draw_preview( ImDrawList* list, const ImVec2& min, const ImVec2& max, float test_speed );
	void draw_preview_scene( ImDrawList* list, const ImVec2& p0, float side );
	bool blend_combo( const char* id, int* mode );
}

void Web_PlaceAtCrosshair( );
void Web_Navigate( const char* url );
void Web_Unplace( );
void Web_ClearCache( );
void Web_ClearMemory( );
const char* Web_Status( );

/* ---- inventory ---- */
namespace n_skins
{
	struct paint_kit_entry_t {
		int m_id;
		std::string m_name;
	};

	constexpr int GLOVE_PALETTE = 8;

	struct paint_colors_t {
		float m_rgb[ GLOVE_PALETTE ][ 3 ];
	};

#include "agent_names.inc"
	constexpr int AGENT_NAME_COUNT = sizeof( AGENT_NAMES ) / sizeof( AGENT_NAMES[ 0 ] );

	bool knife_anims_fit( int anim_index, int knife_index, bool model_changer );
	bool get_actual_colors( int paint_kit, paint_colors_t& out );

	struct impl_t {
		void init_parser( );

		bool m_forcing_update = false;
		bool m_full_update    = false;

		std::vector< paint_kit_entry_t > m_parser_skins    = { };
		std::vector< paint_kit_entry_t > m_parser_gloves   = { };
		std::vector< paint_kit_entry_t > m_parser_stickers = { };
		bool m_parser_done                                 = false;
	};
}
inline n_skins::impl_t g_skins{ };

namespace n_sticker_import
{
	std::string status( const std::string& path );
}

/* ---- movement ---- */
enum route_point_type_t : int {
	route_pt_ground = 0,
	route_pt_pixelsurf,
	route_pt_edgebug,
	route_pt_headbang,
	route_pt_texturebug,
	route_pt_pixeljump,
	route_pt_headbounce,
	route_pt_count,
};
const char* route_point_type_name( int type );

void movement_add_window( int type, const std::string& text );

namespace n_route
{
	enum style_t : int {
		style_jump = 0,
		style_minijump,
		style_longjump,
		style_jumpbug,
		style_walk_off,
		style_count,
	};
	inline constexpr unsigned int k_all_styles   = ( 1u << style_count ) - 1u;
	inline constexpr unsigned int k_pt_duck_jump  = 1u << style_count;
	inline constexpr unsigned int k_pt_delay_hop  = 1u << ( style_count + 1 );
	inline constexpr unsigned int k_pt_delay_mj   = 1u << ( style_count + 2 );
	inline constexpr unsigned int k_pt_delay_lj   = 1u << ( style_count + 3 );
	inline constexpr unsigned int k_pt_delay_duck = 1u << ( style_count + 4 );
	inline constexpr const char* const k_style_names[ style_count ] = { "jump", "minijump", "longjump", "jumpbug", "walk off" };

	enum move_t : int {
		move_jump = 0,
		move_minijump,
		move_longjump,
		move_hop,
		move_mj_hop,
		move_lj_hop,
		move_crouch_hop,
		move_delay_hop,
		move_jumpbug,
		move_walk_off,
		move_delay_mj,
		move_delay_lj,
		move_delay_crouch,
		move_count,
	};
	inline constexpr const char* const k_move_names[ move_count ] = { "jump",   "minijump",   "longjump",  "hop",      "mj hop",   "lj hop",
		                                                              "crouch hop", "delay hop", "jumpbug", "walk off", "delay mj", "delay lj",
		                                                              "delay hop (ducked)" };

	inline std::recursive_mutex g_route_lock;

	struct point_pos_t {
		float m_x = 0.f, m_y = 0.f, m_z = 0.f;
	};

	struct point_t {
		int type             = route_pt_ground;
		int snap_type        = -1;
		point_pos_t pos      = { };
		bool enabled         = true;
		bool has_measured    = false;
		unsigned int styles  = k_all_styles;
		bool allow_stand     = true;
		bool allow_duck      = true;
	};

	struct data_t {
		std::vector< point_t > points{ };
		int selected_row = 0;

		void clear( );
		void drop_solutions( );
	};
}

namespace n_movement
{
	struct impl_t {
		n_route::data_t m_route_calc_data{ };
	};
}
inline n_movement::impl_t g_movement{ };

namespace n_movement_recorder
{
	struct frame_t { };

	struct clip_t {
		std::vector< frame_t > frames{ };
		int tickrate = 64;
		std::string name{ };
		std::string label( ) const { return name; }
	};

	struct buffered_clip_t {
		std::vector< frame_t > frames{ };
		bool rolled = false;
		std::string saved_as{ };
	};

	enum e_action : unsigned {
		action_start_rec  = 1u << 0,
		action_stop_rec   = 1u << 1,
		action_save       = 1u << 2,
		action_start_play = 1u << 3,
		action_stop_play  = 1u << 4,
		action_clear      = 1u << 5,
		action_clip       = 1u << 6,
	};

	struct impl_t {
		void request( e_action action );
		void refresh_clips( );
		void open_clip_editor( std::size_t index );
		void delete_clip( std::size_t index );
		void save_buffered( std::size_t index );
		void clear_clip_history( );
		int server_tickrate( ) const;

		std::mutex m_clips_mutex;
		std::vector< clip_t > m_clips{ };
		std::vector< buffered_clip_t > m_clip_history{ };
		std::string m_current_map{ };
		int m_selected_clip = -1, m_clip_selected = -1;
		bool m_clip_active = false;
		bool m_editor_open = false;
	};
}
inline n_movement_recorder::impl_t g_movement_recorder{ };
