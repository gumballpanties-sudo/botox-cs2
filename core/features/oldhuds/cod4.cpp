#include "oldhuds.h"
#include "cod4_expr.h"
#include "cod4_iwd.h"
#include "cod4_logic.h"
#include "../view/view.h"
#include "../../../valve/structs/c_user_cmd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <memory>
#include <string_view>
#include <thread>
#include <unordered_map>

/* call of duty 4 (1.7) multiplayer hud, botox csgo cod4_hud 1:1: stock ui_mp/hud.txt menus item for item (cod4_data.h), menu
   expressions evaluated live (cod4_expr.h), ownerdraws off the decompiled iw3mp.exe (cod4_logic.h). art = botox-assets cod4/images
   ( iwi ), cached under C:\botox-cs2\cod4\images. game thread (on_paint / events) fills snapshot + queues, render thread draws */
using namespace n_cod4;
using n_cod4_expr::value_t;

namespace
{
	using n_oldhuds::now_ms;

	struct actor_t {
		int m_index = 0;
		float m_pos[ 2 ]{ };
		float m_yaw = 0.f;
	};

	struct snapshot_t {
		bool m_in_game = false, m_alive = false, m_scoped = false, m_sniper = false, m_flashed = false;
		int m_team   = 0; // 2 T = axis, 3 CT = allies
		int m_health = 0, m_max_health = 100, m_armor = 0;
		float m_origin[ 3 ]{ };
		float m_yaw = 0.f, m_tan_half_fov_y = 1.f;

		int m_weapon                 = -1; // k_weapons index
		std::uint32_t m_weapon_handle = 0;
		bool m_knife                 = false;
		int m_clip = 0, m_clip_max = 0, m_reserve = 0, m_reserve_max = 0;
		float m_spread_scale = 0.f;
		float m_spread_min = 0.f, m_spread_max = 0.f;
		bool m_ducked = false;
		std::string m_weapon_name{ };

		int m_frag_weapon = -1, m_frag_count = 0;
		int m_smoke_weapon = -1, m_smoke_count = 0;
		bool m_has_c4 = false;
		std::uint32_t m_frag_glyph = 0, m_smoke_glyph = 0, m_c4_glyph = 0;

		int m_team_score = 0, m_enemy_score = 0, m_ct_score = 0, m_t_score = 0;
		int m_player_score = 0, m_score_rank1 = 0, m_score_rank2 = 0;
		int m_score_limit = 0;

		bool m_warmup    = false;
		float m_timeleft = -1.f;

		/* teammates only: the stock radar never shows enemies through walls */
		std::vector< actor_t > m_actors{ };
		std::string m_map{ };
	};

	std::mutex g_lock{ };
	snapshot_t g_snapshot{ };

	/* _hardpoints.gsc: radar_mp 3, airstrike_mp 5, helicopter_mp 7 kills without dying */
	constexpr float k_north_yaw = 90.f;
	constexpr int k_streaks[]                  = { 3, 5, 7 };
	constexpr const char* k_hardpoints[]       = { "radar_mp", "airstrike_mp", "helicopter_mp" };
	constexpr const char* k_hardpoint_hints[]  = { "MP_EARNED_RADAR", "MP_EARNED_AIRSTRIKE", "MP_EARNED_HELICOPTER" };

	/* ---- events: game thread writes, render thread drains ( both under g_lock ) ---- */
	struct queued_line_t {
		int m_window;
		std::string m_text;
		int m_time;
	};

	struct notify_t {
		std::string m_title{ }, m_text{ };
		int m_start = 0, m_duration = 0;
	};

	struct events_t {
		std::vector< queued_line_t > m_lines{ };
		std::string m_center{ };
		int m_center_time = 0;
		int m_hit_time    = -100000;
		int m_xp_total = 0, m_xp_shown = 0, m_xp_time = -100000;
		std::vector< float > m_damage_yaws{ };
		std::array< int, 65 > m_fire_time{ };
		int m_streak    = 0;
		int m_hardpoint = -1;
		std::deque< notify_t > m_notifies{ };
		int m_radar_until   = 0;
		int m_weapon_switch = -100000;
		std::uint32_t m_last_weapon = 0;
	} s_ev{ };
	events_t s_rv{ };
	std::deque< notify_t > s_notifies{ };

	/* ---- render thread state ---- */
	dvars_t s_dv{ };
	std::string s_dv_text{ "\x01" };
	msg_window_t s_windows[ 2 ]{ };
	health_overlay_t s_health{ };
	snapshot_t s_s{ };

	struct damage_slot_t {
		int m_time = -100000, m_duration = 0;
		float m_yaw = 0.f;
	};
	damage_slot_t s_damage[ 8 ]{ };

	struct actor_state_t {
		int m_fire_time = 0;
	};
	actor_state_t s_actor_state[ 65 ]{ };
	float s_sweep  = 0.f;
	int s_sweep_last = 0;

	/* ---- assets ---- */
	struct texture_t {
		ID3D11ShaderResourceView* m_texture = nullptr;
		int m_w = 0, m_h = 0;
		bool m_tried = false;
	};

	std::atomic< int > s_load_state{ 0 }; // 0 idle, 1 loading, 2 ready, 3 failed
	std::atomic< int > s_missing{ 0 };
	std::vector< texture_t > s_textures{ };

	const std::string k_cache_dir = std::string( n_oldhuds::k_cache_root ) + "cod4\\images\\";

	bool load_image( const material_t& m, n_cod4_iwd::image_t& out )
	{
		if ( m.m_image[ 0 ] == '$' ) {
			out.m_w = out.m_h = 1;
			out.m_bgra        = { 255, 255, 255, 255 };
			return true;
		}
		try {
			std::vector< std::uint8_t > file{ };
			return n_oldhuds::read_file( k_cache_dir + n_cod4_iwd::lower( m.m_image ) + ".iwi", file ) && n_cod4_iwd::decode_iwi( file, out );
		} catch ( const std::bad_alloc& ) {
			out = { };
			return false;
		}
	}

	void load_worker( )
	{
		std::vector< std::string > names{ };
		for ( const material_t& m : k_materials )
			if ( m.m_image[ 0 ] != '$' )
				names.push_back( n_cod4_iwd::lower( m.m_image ) );
		std::sort( names.begin( ), names.end( ) );
		names.erase( std::unique( names.begin( ), names.end( ) ), names.end( ) );

		std::atomic< std::size_t > next{ 0 };
		std::vector< std::thread > pool{ };
		for ( int t = 0; t < 8; ++t )
			pool.emplace_back( [ & ] {
				std::error_code ec{ };
				for ( std::size_t i; !g_ctx.m_unloading && ( i = next++ ) < names.size( ); ) {
					const std::string path = k_cache_dir + names[ i ] + ".iwi";
					if ( !std::filesystem::exists( path, ec ) &&
					     !n_oldhuds::download( std::string( n_oldhuds::k_assets_url ) + "cod4/images/" + names[ i ] + ".iwi", path ) )
						n_oldhuds::log( "cod4: download failed %s.iwi", names[ i ].c_str( ) );
				}
			} );
		for ( std::thread& t : pool )
			t.join( );

		int missing = 0, wanted = 0;
		for ( const material_t& m : k_materials ) {
			if ( m.m_image[ 0 ] == '$' )
				continue;
			++wanted;
			n_cod4_iwd::image_t check{ };
			if ( !load_image( m, check ) ) {
				DeleteFileA( ( k_cache_dir + n_cod4_iwd::lower( m.m_image ) + ".iwi" ).c_str( ) );
				++missing;
			}
		}
		n_oldhuds::log( "cod4: %zu materials, %d missing (%s)", std::size( k_materials ), missing, k_cache_dir.c_str( ) );
		s_missing    = missing;
		s_load_state = missing == wanted ? 3 : 2;
		--n_oldhuds::workers( );
	}

	const texture_t* texture( const int material )
	{
		if ( material < 0 || material >= static_cast< int >( std::size( k_materials ) ) || s_load_state != 2 )
			return nullptr;
		if ( s_textures.size( ) != std::size( k_materials ) )
			s_textures.resize( std::size( k_materials ) );
		texture_t& t = s_textures[ material ];
		if ( !t.m_tried ) {
			t.m_tried = true;
			n_cod4_iwd::image_t image{ };
			load_image( k_materials[ material ], image );
			t.m_texture = image.m_bgra.empty( ) ? nullptr : n_oldhuds::make_texture( image.m_w, image.m_h, image.m_bgra.data( ) );
			t.m_w = image.m_w, t.m_h = image.m_h;
		}
		return t.m_texture ? &t : nullptr;
	}

	int mat( std::string_view name )
	{
		static std::unordered_map< std::string, int > cache{ };
		const auto it = cache.find( std::string( name ) );
		if ( it != cache.end( ) )
			return it->second;
		const int i                  = material_index( name );
		cache[ std::string( name ) ] = i;
		return i;
	}

	std::uint32_t icon_for_event_weapon( const std::string& name )
	{
		if ( const std::uint32_t cp = n_oldhuds::weapon_icon( n_oldhuds::weapon_def( name ) ) )
			return cp;
		if ( name.rfind( "knife", 0 ) == 0 || name == "bayonet" )
			return n_oldhuds::weapon_icon( 42 );
		return 0;
	}

	/* ---- draw primitives ( real pixels ) ---- */
	ImDrawList* s_list = nullptr;
	scr_t s_scr{ };

	ImU32 col( const float c[ 4 ], const float alpha_mul = 1.f )
	{
		const auto b = []( float v ) { return static_cast< int >( std::clamp( v, 0.f, 1.f ) * 255.f + 0.5f ); };
		return IM_COL32( b( c[ 0 ] ), b( c[ 1 ] ), b( c[ 2 ] ), b( c[ 3 ] * alpha_mul ) );
	}

	struct blend_scope_t {
		bool m_on;
		explicit blend_scope_t( const int material ) : m_on( material >= 0 && k_materials[ material ].m_additive )
		{
			if ( m_on )
				s_list->AddCallback( n_oldhuds::cb_blend, n_oldhuds::cb_data( 2 ) );
		}
		~blend_scope_t( )
		{
			if ( m_on )
				s_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
		}
	};

	/* flip world mirrors the frame before this hud draws: world tied pieces mirror their own verts about cx */
	struct mirror_scope_t {
		float m_cx;
		int m_from;
		mirror_scope_t( const float cx, const bool on ) : m_cx( cx ), m_from( on && n_view::g_mirroring ? s_list->VtxBuffer.Size : -1 ) { }
		~mirror_scope_t( )
		{
			for ( int v = m_from; m_from >= 0 && v < s_list->VtxBuffer.Size; ++v )
				s_list->VtxBuffer[ v ].pos.x = 2.f * m_cx - s_list->VtxBuffer[ v ].pos.x;
		}
	};

	void pic( const int material, const float x, const float y, const float w, const float h, const float color[ 4 ], const float s0 = 0.f, const float t0 = 0.f,
	          const float s1 = 1.f, const float t1 = 1.f )
	{
		const texture_t* t = texture( material );
		if ( !t || color[ 3 ] <= 0.f )
			return;
		blend_scope_t blend( material );
		s_list->AddImageQuad( t->m_texture, ImVec2( x, y ), ImVec2( x + w, y ), ImVec2( x + w, y + h ), ImVec2( x, y + h ), ImVec2( s0, t0 ), ImVec2( s1, t0 ),
		                      ImVec2( s1, t1 ), ImVec2( s0, t1 ), col( color ) );
	}

	void rotated_pic( const int material, const float x, const float y, const float w, const float h, const float angle, const float color[ 4 ] )
	{
		const texture_t* t = texture( material );
		if ( !t || color[ 3 ] <= 0.f )
			return;
		const float c = std::cos( angle * 0.0174532924f ), s = std::sin( angle * 0.0174532924f );
		const float cx = x + w * 0.5f, cy = y + h * 0.5f;
		const auto at  = [ & ]( float dx, float dy ) { return ImVec2( cx + dx * c - dy * s, cy + dx * s + dy * c ); };
		blend_scope_t blend( material );
		s_list->AddImageQuad( t->m_texture, at( -w * 0.5f, -h * 0.5f ), at( w * 0.5f, -h * 0.5f ), at( w * 0.5f, h * 0.5f ), at( -w * 0.5f, h * 0.5f ), ImVec2( 0, 0 ),
		                      ImVec2( 1, 0 ), ImVec2( 1, 1 ), ImVec2( 0, 1 ), col( color ) );
	}

	/* csgo icon glyph in an icon box: em 0.9 x box height, centered, black outline all round. returns the advance */
	float weapon_glyph( const std::uint32_t cp, const float x, const float box_top, const float box_h, const float alpha, const bool draw )
	{
		ImFont* const font = g_render.m_fonts[ e_font_names::font_name_cod4_weapon_icon_48 ];
		if ( !font || !cp || font->FontSize <= 0.f )
			return 0.f;
		const ImFontGlyph* g = font->FindGlyph( static_cast< ImWchar >( cp ) );
		if ( !g || g->Codepoint != cp )
			return 0.f;
		const float k = box_h * 0.9f / font->FontSize;
		const float t = std::max( 1.f, std::round( box_h / 22.f ) );
		const float w = ( g->X1 - g->X0 ) * k, h = ( g->Y1 - g->Y0 ) * k;
		const float gx = x + t, gy = box_top + ( box_h - h ) * 0.5f;
		if ( draw && alpha > 0.f ) {
			const ImTextureID tex = font->ContainerAtlas->TexID;
			const int a           = static_cast< int >( std::clamp( alpha, 0.f, 1.f ) * 255.f );
			for ( int dy = -1; dy <= 1; ++dy )
				for ( int dx = -1; dx <= 1; ++dx )
					if ( dx || dy )
						s_list->AddImage( tex, ImVec2( gx + dx * t, gy + dy * t ), ImVec2( gx + dx * t + w, gy + dy * t + h ), ImVec2( g->U0, g->V0 ), ImVec2( g->U1, g->V1 ),
						                  IM_COL32( 0, 0, 0, a ) );
			s_list->AddImage( tex, ImVec2( gx, gy ), ImVec2( gx + w, gy + h ), ImVec2( g->U0, g->V0 ), ImVec2( g->U1, g->V1 ), IM_COL32( 255, 255, 255, a ) );
		}
		return w + 2.f * t;
	}

	/* ---- text: R_AddCmdDrawText -> RB text (0x5f3730): glyph quads, ^0-^9, ^\x01|\x02 icons, shadow ---- */
	void color_code( const char c, const float base[ 4 ], float out[ 4 ] )
	{
		static constexpr std::uint32_t k_table[ 8 ] = { 0x000000, 0xFF5C5C, 0x00FF00, 0xFFFF00, 0x0000FF, 0x00FFFF, 0xFF5CFF, 0xFFFFFF };
		int i = c - '0';
		if ( i < 0 || i > 9 )
			i = 7;
		if ( i < 8 ) {
			out[ 0 ] = ( k_table[ i ] >> 16 & 255 ) / 255.f, out[ 1 ] = ( k_table[ i ] >> 8 & 255 ) / 255.f, out[ 2 ] = ( k_table[ i ] & 255 ) / 255.f;
		}
		else {
			/* ^8 = the local player's faction color, ^9 the other one (0x5f3020, g_TeamColor_Allies / Axis) */
			const bool axis = s_s.m_team == 2;
			const float* c8 = s_dv.color( ( i == 8 ) == axis ? "g_TeamColor_Axis" : "g_TeamColor_Allies" );
			out[ 0 ] = c8[ 0 ], out[ 1 ] = c8[ 1 ], out[ 2 ] = c8[ 2 ];
		}
		out[ 3 ] = base[ 3 ];
	}

	float text( const int font, std::string_view s, const float x, const float y, const float kx, const float ky, const float color[ 4 ], const int style,
	            const float* glow = nullptr )
	{
		const font_t& f        = k_fonts[ font ];
		const texture_t* atlas = texture( mat( f.m_material ) );
		if ( !atlas || color[ 3 ] <= 0.f )
			return 0.f;
		const ImTextureID id = atlas->m_texture;
		const float shadow   = style == 3 || style == 6 ? ( style == 6 ? 2.f : 1.f ) : 0.f;

		for ( int pass = shadow > 0.f ? 0 : 1; pass < 2; ++pass ) {
			float pen = x;
			float c[ 4 ]{ color[ 0 ], color[ 1 ], color[ 2 ], color[ 3 ] };
			const float off = pass == 0 ? shadow : 0.f;
			for ( std::size_t i = 0; i < s.size( ); ) {
				const unsigned char ch = static_cast< unsigned char >( s[ i ] );
				if ( ch == '^' && i + 1 < s.size( ) ) {
					const char n = s[ i + 1 ];
					if ( n != '^' && n >= '0' && n <= '9' ) {
						color_code( n, color, c );
						i += 2;
						continue;
					}
					if ( ( n == 1 || n == 2 ) && i + 8 <= s.size( ) ) {
						const int wpx = icon_pixels( static_cast< unsigned char >( s[ i + 2 ] ), f.m_pixel_height );
						const int hpx = icon_pixels( static_cast< unsigned char >( s[ i + 3 ] ), f.m_pixel_height );
						int material  = -1;
						std::memcpy( &material, s.data( ) + i + 4, 4 );
						const float w = wpx * kx, h = hpx * ky;
						const float top = y - ( f.m_pixel_height * ky + h ) * 0.5f;
						if ( material == k_air_wings_material ) {
							if ( pass == 1 ) {
								const int a    = static_cast< int >( std::clamp( color[ 3 ], 0.f, 1.f ) * 255.f );
								const float sz = h * 0.85f;
								n_oldhuds::draw_air_wings( s_list, pen + ( w - sz ) * 0.5f, top + ( h - sz ) * 0.5f, sz, IM_COL32( 255, 255, 255, a ), IM_COL32( 0, 0, 0, a ),
								                           std::max( 1.f, std::round( h / 22.f ) ) );
							}
							pen += w;
							i += 8;
							continue;
						}
						if ( material < 0 ) {
							pen += weapon_glyph( static_cast< std::uint32_t >( -material ), pen, top, h, color[ 3 ], pass == 1 );
							i += 8;
							continue;
						}
						if ( pass == 1 ) {
							const float white[ 4 ]{ 1.f, 1.f, 1.f, color[ 3 ] };
							if ( n == 1 )
								pic( material, pen, top, w, h, white );
							else
								pic( material, pen, top, w, h, white, 1.f, 0.f, 0.f, 1.f );
						}
						pen += w;
						i += 8;
						continue;
					}
				}
				const glyph_t* g = glyph( font, ch );
				if ( g->m_w && g->m_h ) {
					const float gx = pen + g->m_x0 * kx + off, gy = y + g->m_y0 * ky + off;
					const float sh[ 4 ]{ 0.f, 0.f, 0.f, color[ 3 ] };
					s_list->AddImage( id, ImVec2( gx, gy ), ImVec2( gx + g->m_w * kx, gy + g->m_h * ky ), ImVec2( g->m_s0, g->m_t0 ), ImVec2( g->m_s1, g->m_t1 ),
					                  col( pass == 0 ? sh : c ) );
				}
				pen += g->m_dx * kx;
				++i;
			}
			if ( pass == 1 && !glow )
				return pen - x;
			if ( pass == 1 ) {
				/* glow pass: glow material additive, glyph 1.75 x 1.125 from (-0.375 w, -0.0625 h), four copies at +-2 font px */
				const texture_t* g_atlas = texture( mat( f.m_glow_material ) );
				if ( g_atlas ) {
					s_list->AddCallback( n_oldhuds::cb_blend, n_oldhuds::cb_data( 2 ) );
					float gpen = x;
					const float gc[ 4 ]{ glow[ 0 ], glow[ 1 ], glow[ 2 ], glow[ 3 ] * color[ 3 ] };
					static constexpr float k_offsets[ 4 ][ 2 ] = { { -1.f, -1.f }, { -1.f, 1.f }, { 1.f, -1.f }, { 1.f, 1.f } };
					for ( std::size_t i = 0; i < s.size( ); ) {
						if ( s[ i ] == '^' && i + 1 < s.size( ) && s[ i + 1 ] >= '0' && s[ i + 1 ] <= '9' ) {
							i += 2;
							continue;
						}
						const glyph_t* g = glyph( font, static_cast< unsigned char >( s[ i ] ) );
						if ( g->m_w && g->m_h ) {
							const float bx = gpen + g->m_x0 * kx - g->m_w * kx * 0.375f, by = y + g->m_y0 * ky - g->m_h * ky * 0.0625f;
							for ( const auto& o : k_offsets ) {
								const float gx = bx + 2.f * o[ 0 ] * kx, gy = by + 2.f * o[ 1 ] * ky;
								s_list->AddImage( g_atlas->m_texture, ImVec2( gx, gy ), ImVec2( gx + g->m_w * kx * 1.75f, gy + g->m_h * ky * 1.125f ), ImVec2( g->m_s0, g->m_t0 ),
								                  ImVec2( g->m_s1, g->m_t1 ), col( gc ) );
							}
						}
						gpen += g->m_dx * kx;
						++i;
					}
					s_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
				}
				return pen - x;
			}
		}
		return 0.f;
	}

	/* UI_DrawText (0x53d650): virtual x/y + aligns, text scale -> font pixels, positions snapped to whole pixels */
	float ui_text( std::string_view s, const float vx, const float vy, const int ha, const int va, const int font_enum, const float scale, const float color[ 4 ],
	               const int style, const float* glow = nullptr )
	{
		const int font = pick_font( font_enum, scale, s_scr.m_sy, s_dv );
		const float k  = scale * 48.f / static_cast< float >( k_fonts[ font ].m_pixel_height );
		const float x = std::floor( s_scr.x( vx, ha ) + 0.5f ), y = std::floor( s_scr.y( vy, va ) + 0.5f );
		return text( font, s, x, y, s_scr.w( k, ha ), s_scr.h( k, va ), color, style, glow );
	}

	float ui_text_width( std::string_view s, const int font_enum, const float scale )
	{
		const int font = pick_font( font_enum, scale, s_scr.m_sy, s_dv );
		return static_cast< float >( text_width( s, font ) ) * scale * 48.f / static_cast< float >( k_fonts[ font ].m_pixel_height );
	}

	/* ---- menu expression context ---- */
	struct ctx_t : n_cod4_expr::context_t {
		const snapshot_t* m_s = nullptr;
		int m_now     = 0;
		bool m_vitals = false; // scorebars menu: team score = health, other team = armor

		std::string team_name( ) const
		{
			if ( m_s->m_team == 3 )
				return "TEAM_ALLIES";
			if ( m_s->m_team == 2 )
				return "TEAM_AXIS";
			return "TEAM_SPECTATOR";
		}

		value_t call( std::string_view n, const std::vector< value_t >& a ) override
		{
			const auto arg       = [ & ]( std::size_t i ) { return i < a.size( ) ? a[ i ] : value_t::num( 0 ); };
			const auto num       = []( double v ) { return value_t::num( v ); };
			const std::string s0 = arg( 0 ).text( );

			if ( n == "dvarint" || n == "dvarbool" || n == "dvarfloat" ) {
				if ( s0 == "wideScreen" )
					return num( s_scr.m_w / s_scr.m_h > 4.f / 3.f + 0.01f ? 1 : 0 );
				if ( s0 == "ui_scorelimit" )
					return num( m_vitals ? std::max( { 100, m_s->m_health, m_s->m_armor } ) : m_s->m_score_limit );
				if ( s0 == "ui_timelimit" )
					return num( m_s->m_timeleft >= 0.f ? 1 : 0 );
				if ( s0 == "ui_bomb_timer" )
					return num( 0 );
				if ( s0 == "ui_uav_allies" || s0 == "ui_uav_axis" || s0 == "ui_uav_client" )
					return num( m_now < s_rv.m_radar_until ? 1 : 0 );
				return num( n == "dvarint" ? s_dv.i( s0 ) : s_dv.f( s0 ) );
			}
			if ( n == "dvarstring" ) {
				if ( s0 == "g_TeamIcon_Allies" || s0 == "g_TeamIcon_Axis" ) {
					const std::string faction = s_dv.s( s0 == "g_TeamIcon_Allies" ? "scr_allies" : "scr_axis" );
					for ( const faction_t& f : k_factions )
						if ( faction == f.m_name )
							return value_t::str( f.m_icon );
				}
				return value_t::str( s_dv.s( s0 ) );
			}
			if ( n == "team" ) {
				if ( s0 == "name" )
					return value_t::str( team_name( ) );
				return num( m_vitals ? m_s->m_health : m_s->m_team_score );
			}
			if ( n == "otherteam" )
				return num( m_vitals ? m_s->m_armor : m_s->m_enemy_score );
			if ( n == "marinesfield" )
				return num( m_s->m_ct_score );
			if ( n == "opforfield" )
				return num( m_s->m_t_score );
			if ( n == "player" )
				return num( m_s->m_player_score );
			if ( n == "scoreatrank" )
				return num( arg( 0 ).number( ) <= 1 ? m_s->m_score_rank1 : m_s->m_score_rank2 );
			if ( n == "localvarstring" )
				return value_t::str( m_s->m_team == 2 ? "opfor" : "marines" );
			if ( n == "timeleft" )
				return num( m_s->m_timeleft < 0.f ? -1.0 : std::ceil( m_s->m_timeleft ) );
			if ( n == "secondsascountdown" ) {
				const int t = std::max( 0, static_cast< int >( arg( 0 ).number( ) ) );
				char b[ 16 ];
				sprintf_s( b, "%d:%02d", t / 60, t % 60 );
				return value_t::str( b );
			}
			if ( n == "stat" ) {
				const int xp = GET_VARIABLE( g_variables.m_cod4_hud_xp, int );
				int lo = 0, hi = 0;
				rank_bounds( xp, lo, hi );
				const int id = static_cast< int >( arg( 0 ).number( ) );
				return num( id == 2301 ? xp : id == 2351 ? lo : id == 2352 ? hi : 0 );
			}
			if ( n == "locstring" ) {
				std::initializer_list< std::string > none{ };
				if ( a.size( ) >= 3 )
					return value_t::str( localize( s0, { a[ 1 ].text( ), a[ 2 ].text( ) } ) );
				if ( a.size( ) == 2 )
					return value_t::str( localize( s0, { a[ 1 ].text( ) } ) );
				return value_t::str( localize( s0, none ) );
			}
			if ( n == "max" )
				return num( std::max( arg( 0 ).number( ), arg( 1 ).number( ) ) );
			if ( n == "min" )
				return num( std::min( arg( 0 ).number( ), arg( 1 ).number( ) ) );
			if ( n == "int" )
				return num( std::trunc( arg( 0 ).number( ) ) );
			if ( n == "milliseconds" ) {
				const float left = std::max( m_s->m_timeleft, 0.f );
				return num( ( 9 - static_cast< int >( ( left - std::floor( left ) ) * 10.f ) ) * 100 );
			}
			if ( n == "flashbanged" )
				return num( m_s->m_flashed ? 1 : 0 );
			if ( n == "ui_active" )
				return num( g_menu.m_opened ? 1 : 0 );
			if ( n == "spectatingclient" )
				return num( m_s->m_alive ? 0 : 1 );
			if ( n == "scoped" )
				return num( m_s->m_scoped && m_s->m_sniper ? 1 : 0 );
			if ( n == "actionslotusable" ) {
				const int slot = static_cast< int >( arg( 0 ).number( ) );
				return num( ( slot == 3 && m_s->m_has_c4 ) || ( slot == 4 && s_rv.m_hardpoint >= 0 ) ? 1 : 0 );
			}
			if ( n == "keybinding" ) {
				if ( s0.find( "actionslot 4" ) != std::string::npos ) {
					const int vk = GET_VARIABLE( g_variables.m_cod4_hud_hardpoint_key, key_bind_t ).m_key;
					char name[ 32 ]{ };
					if ( vk > 0 && GetKeyNameTextA( static_cast< LONG >( MapVirtualKeyA( static_cast< UINT >( vk ), MAPVK_VK_TO_VSC ) << 16 ), name, sizeof( name ) ) )
						return value_t::str( name );
				}
				if ( s0.find( "actionslot 3" ) != std::string::npos )
					return value_t::str( "5" );
				return value_t::str( "" );
			}
			if ( n == "hudfade" )
				return num( 1 );
			return num( 0 );
		}
	};

	struct compiled_t {
		std::unordered_map< const char*, std::unique_ptr< n_cod4_expr::node_t > > m_nodes{ };
		const n_cod4_expr::node_t* get( const char* src )
		{
			if ( !src )
				return nullptr;
			auto it = m_nodes.find( src );
			if ( it == m_nodes.end( ) )
				it = m_nodes.emplace( src, n_cod4_expr::parser_t::parse( src ) ).first;
			return it->second.get( );
		}
	} s_compiled{ };

	value_t evaluate( const char* src, ctx_t& ctx, const value_t fallback )
	{
		const n_cod4_expr::node_t* n = s_compiled.get( src );
		return n ? n_cod4_expr::eval( *n, ctx ) : fallback;
	}

	bool visible( const char* src, ctx_t& ctx ) { return !src || std::strcmp( src, "1" ) == 0 || evaluate( src, ctx, value_t::num( 1 ) ).truth( ); }

	/* vitals scorebars: health stays the top bar, the losing-score swap is cut out of the rect expressions */
	const char* vitals_expr( const char* src )
	{
		constexpr std::string_view k_swap = "(team(\"score\") < otherteam(\"score\"))";
		static std::unordered_map< const char*, std::string > s_fixed{ };
		if ( !src || !std::strstr( src, "< otherteam(" ) )
			return src;
		auto it = s_fixed.find( src );
		if ( it == s_fixed.end( ) ) {
			std::string e = src;
			for ( std::size_t p; ( p = e.find( k_swap ) ) != std::string::npos; )
				e.replace( p, k_swap.size( ), "0" );
			it = s_fixed.emplace( src, std::move( e ) ).first;
		}
		return it->second.c_str( );
	}

	/* ---- ownerdraws ---- */
	struct od_t {
		float m_x, m_y, m_w, m_h;
		int m_ha, m_va;
		float m_color[ 4 ];
		int m_material;
		float m_scale;
		int m_font, m_style;
	};

	void real_rect( const od_t& o, float r[ 4 ] )
	{
		r[ 0 ] = s_scr.x( o.m_x, o.m_ha ), r[ 1 ] = s_scr.y( o.m_y, o.m_va ), r[ 2 ] = s_scr.w( o.m_w, o.m_ha ), r[ 3 ] = s_scr.h( o.m_h, o.m_va );
	}

	void compass_rect( const od_t& o, float r[ 4 ] )
	{
		od_t c = o;
		c.m_w *= s_dv.f( "compassSize" ), c.m_h *= s_dv.f( "compassSize" );
		real_rect( c, r );
	}

	void compass_basis( const snapshot_t& s, float north[ 2 ] )
	{
		const float yaw = ( s_dv.b( "compassRotation" ) ? s.m_yaw : k_north_yaw ) * 0.0174532924f;
		north[ 0 ] = std::cos( yaw ), north[ 1 ] = std::sin( yaw );
	}

	void od_compass_map( const od_t& o, const snapshot_t& s )
	{
		float r[ 4 ];
		compass_rect( o, r );
		const float white[ 4 ]{ 1.f, 1.f, 1.f, o.m_color[ 3 ] };
		const n_oldhuds::overview_t ov = n_oldhuds::overview( );
		ID3D11ShaderResourceView* const map = ov.m_have && ov.m_map == s.m_map ? n_oldhuds::overview_texture( ) : nullptr;
		if ( !map ) {
			pic( o.m_material, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], white );
			return;
		}

		/* 0x425a80 + R_AddCmdDrawStretchPicRotateST: centre = player in map st, radius = maxRange / 2, turned by the view */
		const float span = 1024.f * ov.m_scale;
		const float cu = ( s.m_origin[ 0 ] - ov.m_pos_x ) / span, cv = ( ov.m_pos_y - s.m_origin[ 1 ] ) / span;
		const float radius = s_dv.f( "compassMaxRange" ) * 0.5f / span;
		const float rot    = s_dv.b( "compassRotation" ) ? -( s.m_yaw - k_north_yaw ) : 0.f;
		const float c = std::cos( rot * 0.0174532924f ), sn = std::sin( rot * 0.0174532924f );
		const auto st = [ & ]( float dx, float dy ) { return ImVec2( cu + ( dx * c - dy * sn ) * radius, cv + ( dx * sn + dy * c ) * radius ); };

		s_list->AddCallback( n_oldhuds::cb_sampler, n_oldhuds::cb_data( 1 ) );
		s_list->AddImageQuad( map, ImVec2( r[ 0 ], r[ 1 ] ), ImVec2( r[ 0 ] + r[ 2 ], r[ 1 ] ), ImVec2( r[ 0 ] + r[ 2 ], r[ 1 ] + r[ 3 ] ), ImVec2( r[ 0 ], r[ 1 ] + r[ 3 ] ),
		                      st( -1, -1 ), st( 1, -1 ), st( 1, 1 ), st( -1, 1 ), col( white ) );
		s_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
	}

	/* 0x426890: tickertape u = yaw / 360 +- stretch / 2, texture wraps */
	void od_ticker( const od_t& o, const snapshot_t& s )
	{
		float r[ 4 ];
		compass_rect( o, r );
		const texture_t* t = texture( o.m_material );
		if ( !t )
			return;
		const float rot = ( n_view::g_mirroring ? 1.f : -1.f ) * ( s.m_yaw - k_north_yaw ), half = s_dv.f( "compassTickertapeStretch" ) * 0.5f;
		const float u0 = rot / 360.f - half, u1 = rot / 360.f + half;
		s_list->AddCallback( n_oldhuds::cb_sampler, n_oldhuds::cb_data( 0 ) );
		s_list->AddImage( t->m_texture, ImVec2( r[ 0 ], r[ 1 ] ), ImVec2( r[ 0 ] + r[ 2 ], r[ 1 ] + r[ 3 ] ), ImVec2( u0, 0.f ), ImVec2( u1, 1.f ), col( o.m_color ) );
		s_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
	}

	/* 0x426160 compass player arrow: rotation only when compassRotation off */
	void od_compass_player( const od_t& o, const snapshot_t& s )
	{
		float r[ 4 ];
		compass_rect( o, r );
		const float w     = s_scr.w( s_dv.f( "compassPlayerWidth" ) * s_dv.f( "compassSize" ), o.m_ha );
		const float h     = s_scr.h( s_dv.f( "compassPlayerHeight" ) * s_dv.f( "compassSize" ), o.m_va );
		const float angle = s_dv.b( "compassRotation" ) ? 0.f : angle_delta( k_north_yaw, s.m_yaw );
		rotated_pic( o.m_material, r[ 0 ] + r[ 2 ] * 0.5f - w * 0.5f, r[ 1 ] + r[ 3 ] * 0.5f - h * 0.5f, w, h, angle, o.m_color );
	}

	/* 0x427e00 friendlies ( enemies 0x4284d0 = radar sweep / sound pings through walls: not ported ) */
	void od_compass_friendlies( const od_t& o, const snapshot_t& s, const int now )
	{
		float r[ 4 ];
		compass_rect( o, r );
		float north[ 2 ];
		compass_basis( s, north );
		const float me[ 2 ]{ s.m_origin[ 0 ], s.m_origin[ 1 ] };
		const float cx = r[ 0 ] + r[ 2 ] * 0.5f, cy = r[ 1 ] + r[ 3 ] * 0.5f;
		const float w = s_scr.w( s_dv.f( "compassFriendlyWidth" ) * s_dv.f( "compassSize" ), o.m_ha );
		const float h = s_scr.h( s_dv.f( "compassFriendlyHeight" ) * s_dv.f( "compassSize" ), o.m_va );
		const float sound_fade = s_dv.f( "compassSoundPingFadeTime" ) * 1000.f;

		for ( const actor_t& a : s.m_actors ) {
			const actor_state_t& st = s_actor_state[ std::clamp( a.m_index, 0, 64 ) ];
			float p[ 2 ];
			const float local_rect[ 4 ]{ 0.f, 0.f, r[ 2 ], r[ 3 ] };
			if ( world_to_compass( local_rect, s_dv.f( "compassMaxRange" ), north, me, a.m_pos, p ) && !s_dv.b( "compassClampIcons" ) )
				continue;
			const float x = cx + p[ 0 ] - w * 0.5f, y = cy + p[ 1 ] - h * 0.5f;
			const float angle = angle_normalize_360( ( s_dv.b( "compassRotation" ) ? s.m_yaw : k_north_yaw ) - a.m_yaw );
			/* firing (0x73ab3c): compassping_friendlyfiring_mp over the base icon, 1 -> 0 over compassSoundPingFadeTime */
			float firing_a = 0.f;
			if ( st.m_fire_time && static_cast< float >( now ) < static_cast< float >( st.m_fire_time ) + sound_fade )
				firing_a = st.m_fire_time < now ? 1.f - static_cast< float >( now - st.m_fire_time ) / sound_fade : 1.f;
			firing_a = std::min( firing_a, o.m_color[ 3 ] );
			if ( firing_a != 1.f )
				rotated_pic( mat( "compassping_friendly_mp" ), x, y, w, h, angle, o.m_color );
			if ( firing_a > 0.f ) {
				const float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], firing_a };
				rotated_pic( mat( "compassping_friendlyfiring_mp" ), x, y, w, h, angle, c );
			}
		}
	}

	/* 0x428930 radar line while a UAV is up, 0x427a20 sweep timing */
	void od_radar_line( const od_t& o, const int now )
	{
		if ( now >= s_rv.m_radar_until )
			return;
		float r[ 4 ];
		compass_rect( o, r );
		const float thick = s_dv.f( "compassRadarLineThickness" );
		if ( thick <= 0.f )
			return;
		const float u      = 0.5f - s_sweep / thick;
		const texture_t* t = texture( mat( "compass_radarline" ) );
		if ( !t )
			return;
		const float white[ 4 ]{ 1.f, 1.f, 1.f, o.m_color[ 3 ] };
		blend_scope_t blend( mat( "compass_radarline" ) );
		s_list->AddCallback( n_oldhuds::cb_sampler, n_oldhuds::cb_data( 1 ) );
		s_list->AddImage( t->m_texture, ImVec2( r[ 0 ], r[ 1 ] ), ImVec2( r[ 0 ] + r[ 2 ], r[ 1 ] + r[ 3 ] ), ImVec2( u, 0.f ), ImVec2( u + 1.f / thick, 1.f ), col( white ) );
		if ( !blend.m_on )
			s_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
	}

	/* 0x426d60 objectives: bomb sites from the overview txt, edge-clamped like cod4's waypoints */
	void od_compass_objectives( const od_t& o, const snapshot_t& s )
	{
		const n_oldhuds::overview_t ov = n_oldhuds::overview( );
		if ( !s_dv.b( "ui_hud_showobjicons" ) || !ov.m_have || ov.m_map != s.m_map || ov.m_bomb[ 0 ][ 0 ] < 0.f || ov.m_bomb[ 1 ][ 0 ] < 0.f )
			return;
		const float span = 1024.f * ov.m_scale;
		float sites[ 2 ][ 2 ]{};
		for ( int i = 0; i < 2; ++i ) {
			sites[ i ][ 0 ] = ov.m_pos_x + ov.m_bomb[ i ][ 0 ] * span;
			sites[ i ][ 1 ] = ov.m_pos_y - ov.m_bomb[ i ][ 1 ] * span;
		}

		float r[ 4 ];
		compass_rect( o, r );
		float north[ 2 ];
		compass_basis( s, north );
		const float me[ 2 ]{ s.m_origin[ 0 ], s.m_origin[ 1 ] };
		const float w      = s_scr.w( s_dv.f( "compassObjectiveWidth" ) * s_dv.f( "compassSize" ), o.m_ha );
		const float h      = s_scr.h( s_dv.f( "compassObjectiveHeight" ) * s_dv.f( "compassSize" ), o.m_va );
		const bool attack  = s.m_team == 2;
		for ( int i = 0; i < 2; ++i ) {
			float p[ 2 ];
			const float local_rect[ 4 ]{ 0.f, 0.f, r[ 2 ], r[ 3 ] };
			world_to_compass( local_rect, s_dv.f( "compassMaxRange" ), north, me, sites[ i ], p );
			const char* name = attack ? ( i ? "compass_waypoint_target_b" : "compass_waypoint_target_a" ) : ( i ? "compass_waypoint_defend_b" : "compass_waypoint_defend_a" );
			const float dx = sites[ i ][ 0 ] - me[ 0 ], dy = sites[ i ][ 1 ] - me[ 1 ];
			const float dist = std::sqrt( dx * dx + dy * dy ), maxr = s_dv.f( "compassMaxRange" ), objr = s_dv.f( "compassObjectiveMaxRange" );
			float a = 1.f;
			if ( dist > maxr )
				a = dist >= objr ? s_dv.f( "compassObjectiveMinAlpha" ) : 1.f - ( dist - maxr ) / std::max( 1.f, objr - maxr ) * ( 1.f - s_dv.f( "compassObjectiveMinAlpha" ) );
			const float c[ 4 ]{ 1.f, 1.f, 1.f, std::min( a, o.m_color[ 3 ] ) };
			pic( mat( name ), r[ 0 ] + r[ 2 ] * 0.5f + p[ 0 ] - w * 0.5f, r[ 1 ] + r[ 3 ] * 0.5f + p[ 1 ] - h * 0.5f, w, h, c );
		}
	}

	void low_ammo_color( float c[ 4 ], const int now )
	{
		const float f = 0.5f + 0.5f * std::sin( static_cast< float >( now ) * 0.00628318544f * s_dv.f( "lowAmmoWarningPulseFreq" ) );
		c[ 0 ] += f * ( 1.f - c[ 0 ] );
		c[ 1 ] += f * ( 0.3f - c[ 1 ] );
		c[ 2 ] += f * ( 0.3f - c[ 2 ] );
	}

	/* 0x4221c0 -> 0x421680: bullets right to left from the rect origin, spent rounds 0.3 grey */
	void od_clip_graphic( const od_t& o, const snapshot_t& s, const int now )
	{
		if ( s.m_weapon < 0 || s.m_clip_max <= 0 )
			return;
		const weapon_t& w = k_weapons[ s.m_weapon ];
		struct clip_t {
			const char* m_material;
			float m_dims[ 4 ];
		};
		static constexpr clip_t k_clips[] = { { nullptr, { } },
			                                  { "ammo_counter_bullet", { 4.f, 8.f, 4.f, 4.f } },
			                                  { "ammo_counter_riflebullet", { 32.f, 8.f, 40.f, 32.f } },
			                                  { "ammo_counter_shotgunshell", { 16.f, 8.f, 20.f, 16.f } },
			                                  { "ammo_counter_rocket", { 64.f, 16.f, 72.f, 64.f } } };
		int type = w.m_clip;
		if ( type == 6 || type == 0 )
			type = 1;

		const bool low = static_cast< float >( s.m_clip ) <= w.m_low_ammo * static_cast< float >( s.m_clip_max );
		float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], o.m_color[ 3 ] };
		if ( low )
			low_ammo_color( c, now );

		const int count = std::min( s.m_clip_max, 200 );
		if ( type == 5 ) {
			const int m = mat( "ammo_counter_beltbullet" );
			float step = 8.f, x = o.m_x, y = 4.f * 0.25f * static_cast< float >( count / 20 ) + o.m_y;
			for ( int i = 0; i < count; ++i ) {
				if ( i == s.m_clip )
					c[ 0 ] = 0.3f, c[ 1 ] = 0.3f, c[ 2 ] = 0.3f;
				if ( i % 20 == 0 ) {
					step = -step;
					y += -2.f;
					x += step;
				}
				pic( m, s_scr.x( x, o.m_ha ), s_scr.y( y, o.m_va ), s_scr.w( 8.f, o.m_ha ), s_scr.h( 4.f, o.m_va ), c );
				x += step;
			}
			return;
		}

		const clip_t& k = k_clips[ std::clamp( type, 1, 4 ) ];
		const int m     = mat( k.m_material );
		float x         = o.m_x - k.m_dims[ 3 ];
		const float y   = type == 4 ? o.m_y - k.m_dims[ 1 ] * 0.5f : type == 3 ? o.m_y - k.m_dims[ 1 ] * 0.5f : o.m_y - 4.f;
		for ( int i = 0; i < count; ++i ) {
			if ( i == s.m_clip )
				c[ 0 ] = 0.3f, c[ 1 ] = 0.3f, c[ 2 ] = 0.3f;
			pic( m, s_scr.x( x, o.m_ha ), s_scr.y( y, o.m_va ), s_scr.w( k.m_dims[ 0 ], o.m_ha ), s_scr.h( k.m_dims[ 1 ], o.m_va ), c );
			x -= k.m_dims[ 2 ];
		}
	}

	/* 0x421760 ammo stock: reserve count, red when low (0x43e060: reserve <= 20% of max) */
	void od_ammo_stock( const od_t& o, const snapshot_t& s )
	{
		if ( s.m_weapon < 0 || s.m_clip_max <= 0 )
			return;
		float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], o.m_color[ 3 ] };
		if ( static_cast< double >( std::min( s.m_reserve_max, 999 ) ) * 0.2 >= static_cast< double >( std::min( s.m_reserve, 999 ) ) )
			c[ 0 ] = 1.f, c[ 1 ] = 0.3f, c[ 2 ] = 0.3f;
		ui_text( std::to_string( std::min( s.m_reserve, 999 ) ), o.m_x, o.m_y, o.m_ha, o.m_va, o.m_font, o.m_scale, c, o.m_style );
	}

	/* 0x43e7f0 weapon name: 1800 ms after a switch, last 700 fading, right aligned 28 left of the rect */
	void od_weapon_name( const od_t& o, const snapshot_t& s, const int now )
	{
		const int since = now - s_rv.m_weapon_switch;
		if ( since >= 1800 || s.m_weapon_name.empty( ) )
			return;
		const int left = 1800 - since;
		float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], left < 700 ? static_cast< float >( left ) / 700.f : 1.f };
		const float w = ui_text_width( s.m_weapon_name, o.m_font, o.m_scale );
		ui_text( s.m_weapon_name, o.m_x + o.m_w - w - 28.f, o.m_y, o.m_ha, o.m_va, o.m_font, o.m_scale, c, o.m_style );
	}

	/* 0x456c10 offhand icon, 0x456fd0 count, red (0.89, 0.18, 0.01) at 0 */
	void od_offhand( const od_t& o, const snapshot_t& s, const bool frag, const bool count )
	{
		const int weapon = frag ? s.m_frag_weapon : s.m_smoke_weapon;
		const int n      = frag ? s.m_frag_count : s.m_smoke_count;
		if ( weapon < 0 )
			return;
		if ( !count ) {
			float r[ 4 ];
			real_rect( o, r );
			const std::uint32_t cp = frag ? s.m_frag_glyph : s.m_smoke_glyph;
			if ( const float w = weapon_glyph( cp, 0.f, 0.f, r[ 3 ], 0.f, false ); w > 0.f ) {
				weapon_glyph( cp, r[ 0 ] + ( r[ 2 ] - w ) * 0.5f, r[ 1 ], r[ 3 ], o.m_color[ 3 ], true );
				return;
			}
			pic( mat( k_weapons[ weapon ].m_hud_icon ? k_weapons[ weapon ].m_hud_icon : "" ), r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], o.m_color );
			return;
		}
		float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], o.m_color[ 3 ] };
		if ( !n )
			c[ 0 ] = 0.89f, c[ 1 ] = 0.18f, c[ 2 ] = 0.01f;
		ui_text( std::to_string( n ), o.m_x, o.m_y, o.m_ha, o.m_va, o.m_font, o.m_scale, c, o.m_style );
	}

	/* 0x421d90 dpad: slot 3 = c4, slot 4 = held hardpoint (dpadIcon) */
	void od_dpad( const od_t& o, const snapshot_t& s, const int slot )
	{
		const char* icon = nullptr;
		if ( slot == 3 && s.m_has_c4 )
			icon = "hud_icon_c4";
		if ( slot == 4 && s_rv.m_hardpoint >= 0 )
			if ( const weapon_t* w = weapon_for( k_hardpoints[ s_rv.m_hardpoint ] ) )
				icon = w->m_dpad_icon;
		if ( !icon )
			return;
		float r[ 4 ];
		real_rect( o, r );
		if ( slot == 3 )
			if ( const float w = weapon_glyph( s.m_c4_glyph, 0.f, 0.f, r[ 3 ], 0.f, false ); w > 0.f ) {
				weapon_glyph( s.m_c4_glyph, r[ 0 ] + ( r[ 2 ] - w ) * 0.5f, r[ 1 ], r[ 3 ], o.m_color[ 3 ], true );
				return;
			}
		pic( mat( icon ), r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], o.m_color );
	}

	/* 0x43fef0 low health overlay */
	void od_low_health( const od_t& o, const snapshot_t& s, const int now )
	{
		if ( !s.m_alive || s.m_health <= 0 || s.m_max_health <= 0 )
			return;
		s_health.update( std::clamp( static_cast< float >( s.m_health ) / static_cast< float >( s.m_max_health ), 0.f, 1.f ), now, s_dv );
		const float a = s_health.alpha( now );
		if ( a <= 0.f )
			return;
		float r[ 4 ];
		real_rect( o, r );
		const float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], a };
		pic( o.m_material, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], c );
	}

	/* 0x42ba70 center print: cg_centertime, last 100 ms fading, centered */
	void od_center_print( const od_t& o, const int now )
	{
		const std::string msg = s_rv.m_center;
		const int start       = s_rv.m_center_time;
		if ( msg.empty( ) || now < start )
			return;
		const int dur = static_cast< int >( s_dv.f( "cg_centertime" ) * 1000.f );
		if ( now - start >= dur )
			return;
		const int left = dur - ( now - start );
		const float c[ 4 ]{ o.m_color[ 0 ], o.m_color[ 1 ], o.m_color[ 2 ], o.m_color[ 3 ] * ( left < 100 ? static_cast< float >( left ) / 100.f : 1.f ) };
		const float w = ui_text_width( msg, 0, o.m_scale );
		ui_text( msg, o.m_x - std::floor( w * 0.5f + 0.5f ), o.m_y, o.m_ha, o.m_va, 0, o.m_scale, c, o.m_style );
	}

	/* holdbreathhint ownerdraw 71: scoped sniper, PLATFORM_HOLD_BREATH with the walk key */
	void od_hold_breath( const od_t& o, const snapshot_t& s )
	{
		if ( !s.m_scoped || !s.m_sniper || !s_dv.b( "cg_drawBreathHint" ) )
			return;
		const std::string hint = localize( "PLATFORM_HOLD_BREATH", { "SHIFT" } );
		const float w          = ui_text_width( hint, 0, o.m_scale );
		const float c[ 4 ]{ 1.f, 1.f, 1.f, 1.f };
		ui_text( hint, o.m_x - w * 0.5f, o.m_y, o.m_ha, o.m_va, 0, o.m_scale, c, o.m_style );
	}

	void ownerdraw( const int id, const od_t& o, const snapshot_t& s, const int now )
	{
		const bool world = id == 150 || id == 152 || id == 158 || id == 159 || id == 170;
		float cr[ 4 ]{ };
		if ( world )
			compass_rect( o, cr );
		mirror_scope_t mirror( cr[ 0 ] + cr[ 2 ] * 0.5f, world );

		switch ( id ) {
		case 71: return od_hold_breath( o, s );
		case 81: return od_weapon_name( o, s, now );
		case 90: return od_center_print( o, now );
		case 103: return od_offhand( o, s, true, false );
		case 104: return od_offhand( o, s, false, false );
		case 105: return od_offhand( o, s, true, true );
		case 106: return od_offhand( o, s, false, true );
		case 112: return od_low_health( o, s, now );
		case 117: return od_clip_graphic( o, s, now );
		case 119: return od_ammo_stock( o, s );
		case 146: return od_ticker( o, s );
		case 150: return od_compass_player( o, s );
		case 151: {
			float r[ 4 ];
			compass_rect( o, r );
			const float white[ 4 ]{ 1.f, 1.f, 1.f, o.m_color[ 3 ] };
			return pic( o.m_material, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], white );
		}
		case 152: return od_compass_objectives( o, s );
		case 158: return od_compass_friendlies( o, s, now );
		case 159:
			od_compass_map( o, s );
			return od_radar_line( o, now );
		case 168: return od_dpad( o, s, 3 );
		case 169: return od_dpad( o, s, 4 );
		default: return; // 166 night vision, 170 enemies, 20 stance, 155/156 aircraft, 193-196 / 266 voice
		}
	}

	/* ---- menus (Menu_Paint for the hud list) ---- */
	void paint_menus( ctx_t& ctx, const snapshot_t& s, const int now, const int from, const int to )
	{
		for ( int mi = from; mi < to; ++mi ) {
			const menu_t& m = k_menus[ mi ];
			if ( ( s.m_warmup && !std::strcmp( m.m_name, "scorebar" ) ) || !visible( m.m_visible, ctx ) )
				continue;
			ctx.m_vitals   = !std::strcmp( m.m_name, "scorebars" );
			const float my = m.m_exp_y ? static_cast< float >( evaluate( m.m_exp_y, ctx, value_t::num( m.m_rect[ 1 ] ) ).number( ) ) : m.m_rect[ 1 ];

			for ( int ii = m.m_first; ii < m.m_first + m.m_count; ++ii ) {
				const menu_item_t& it = k_items[ ii ];
				if ( !visible( it.m_visible, ctx ) )
					continue;

				float rect[ 4 ]{ it.m_rect[ 0 ], it.m_rect[ 1 ], it.m_rect[ 2 ], it.m_rect[ 3 ] };
				const char* exps[ 4 ] = { it.m_exp_x, it.m_exp_y, it.m_exp_w, it.m_exp_h };
				for ( int k = 0; k < 4; ++k )
					if ( exps[ k ] )
						rect[ k ] = static_cast< float >( evaluate( ctx.m_vitals ? vitals_expr( exps[ k ] ) : exps[ k ], ctx, value_t::num( rect[ k ] ) ).number( ) );

				od_t o{ };
				o.m_x = m.m_rect[ 0 ] + rect[ 0 ], o.m_y = my + rect[ 1 ], o.m_w = rect[ 2 ], o.m_h = rect[ 3 ];
				o.m_ha = it.m_horz_align ? it.m_horz_align : m.m_horz_align;
				o.m_va = it.m_vert_align ? it.m_vert_align : m.m_vert_align;
				std::memcpy( o.m_color, it.m_forecolor, sizeof( o.m_color ) );
				if ( it.m_exp_alpha )
					o.m_color[ 3 ] = static_cast< float >( evaluate( it.m_exp_alpha, ctx, value_t::num( o.m_color[ 3 ] ) ).number( ) );
				o.m_material = it.m_background ? mat( it.m_background ) : -1;
				if ( it.m_exp_material )
					o.m_material = mat( evaluate( it.m_exp_material, ctx, value_t::str( "" ) ).text( ) );
				o.m_scale = it.m_text_scale, o.m_font = it.m_text_font, o.m_style = it.m_text_style;

				if ( it.m_type == 8 ) {
					ownerdraw( it.m_ownerdraw, o, s, now );
					continue;
				}
				if ( it.m_type == 19 ) {
					/* game message window (0x45d740), mode 1 = newest at the bottom stacking up */
					msg_window_t& w     = s_windows[ std::clamp( it.m_window_index, 0, 1 ) ];
					const std::string p = "con_gameMsgWindow" + std::to_string( std::clamp( it.m_window_index, 0, 1 ) );
					const int lh        = msg_line_height( it.m_text_scale );
					w.expire( now );
					const int font = pick_font( it.m_text_font, it.m_text_scale, s_scr.m_sy, s_dv );
					const float k  = static_cast< float >( lh ) / static_cast< float >( k_fonts[ font ].m_pixel_height );
					for ( const auto& row : w.rows_up( now, static_cast< int >( o.m_y ), lh, static_cast< int >( s_dv.f( ( p + "ScrollTime" ).c_str( ) ) * 1000.f ),
					                                   static_cast< int >( s_dv.f( ( p + "FadeInTime" ).c_str( ) ) * 1000.f ),
					                                   static_cast< int >( s_dv.f( ( p + "FadeOutTime" ).c_str( ) ) * 1000.f ) ) ) {
						const float white[ 4 ]{ 1.f, 1.f, 1.f, row.m_alpha };
						float x = o.m_x;
						if ( it.m_text_align == 1 )
							x -= static_cast< float >( text_width( row.m_line->m_text, font ) ) * k * 0.5f;
						else if ( it.m_text_align == 2 )
							x -= static_cast< float >( text_width( row.m_line->m_text, font ) ) * k;
						text( font, row.m_line->m_text, std::floor( s_scr.x( x, o.m_ha ) + 0.5f ), std::floor( s_scr.y( static_cast< float >( row.m_y ), o.m_va ) + 0.5f ),
						      s_scr.w( k, o.m_ha ), s_scr.h( k, o.m_va ), white, it.m_text_style );
					}
					continue;
				}

				if ( it.m_style == 3 && o.m_material >= 0 && o.m_w > 0.f && o.m_h != 0.f ) {
					float r[ 4 ];
					real_rect( o, r );
					pic( o.m_material, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], o.m_color );
				}

				const char* src   = it.m_exp_text;
				std::string label = src ? evaluate( src, ctx, value_t::str( "" ) ).text( ) : it.m_text ? localize( it.m_text ) : std::string( );
				if ( !label.empty( ) ) {
					float x       = o.m_x;
					const float w = ui_text_width( label, it.m_text_font, it.m_text_scale );
					if ( it.m_text_align == 1 )
						x += ( o.m_w - w ) * 0.5f;
					else if ( it.m_text_align == 2 )
						x += o.m_w - w;
					ui_text( label, x, o.m_y, o.m_ha, o.m_va, it.m_text_font, it.m_text_scale, o.m_color, it.m_text_style );
				}
			}
		}
	}

	/* ---- code drawn parts ---- */
	/* CG_DrawCrosshair (0x42f6e0): reticleCenter + 4 reticleSide pieces pushed out by the spread */
	void draw_crosshair( const snapshot_t& s )
	{
		if ( !s_dv.b( "cg_drawCrosshair" ) || !s.m_alive || s.m_scoped || s.m_weapon < 0 )
			return;
		const weapon_t& w      = k_weapons[ s.m_weapon ];
		const float spread_deg = s.m_spread_min + ( s.m_spread_max - s.m_spread_min ) * s.m_spread_scale / 255.f;

		float c[ 4 ]{ 1.f, 1.f, 1.f, 1.f };
		c[ 3 ] = reticle_alpha( s_dv.f( "cg_crosshairAlpha" ), 1.f, s.m_spread_scale, s_dv.f( "cg_crosshairAlphaMin" ) );
		if ( c[ 3 ] < 0.01f )
			return;

		const float cx = s_scr.m_w * 0.5f, cy = s_scr.m_h * 0.5f;
		if ( w.m_reticle_center ) {
			const float size = s_scr.w( static_cast< float >( w.m_reticle_center_size ), 2 );
			pic( mat( w.m_reticle_center ), cx - size * 0.5f, cy - size * 0.5f, size, size, c );
		}
		if ( !w.m_reticle_side )
			return;
		const float ofs = reticle_offset( spread_deg, s.m_tan_half_fov_y, w.m_reticle_min_ofs );
		const float sz = static_cast< float >( w.m_reticle_side_size ), n = 0.125f * sz;
		const int m    = mat( w.m_reticle_side );
		const auto at  = [ & ]( float vx, float vy, float angle ) { rotated_pic( m, s_scr.x( vx, 2 ), s_scr.y( vy, 2 ), s_scr.w( sz, 2 ), s_scr.h( sz, 2 ), angle, c ); };
		at( -0.5f * sz, -sz - ofs - n, 0.f );
		at( ofs, -0.5f * sz, 90.f );
		at( -0.5f * sz - n, ofs, 180.f );
		at( -sz - ofs - n, -0.5f * sz - n, 270.f );
	}

	/* ads overlay: adsOverlayShader at adsOverlayWidth x adsOverlayHeight centred, black past its edges */
	void draw_scope( const snapshot_t& s )
	{
		if ( !s.m_scoped || s.m_weapon < 0 || !k_weapons[ s.m_weapon ].m_ads_overlay )
			return;
		const weapon_t& w = k_weapons[ s.m_weapon ];
		const float x0    = std::floor( s_scr.x( -0.5f * static_cast< float >( w.m_ads_overlay_w ), 2 ) );
		const float y0    = std::floor( s_scr.y( -0.5f * static_cast< float >( w.m_ads_overlay_h ), 2 ) );
		const float x1    = std::ceil( s_scr.x( 0.5f * static_cast< float >( w.m_ads_overlay_w ), 2 ) );
		const float y1    = std::ceil( s_scr.y( 0.5f * static_cast< float >( w.m_ads_overlay_h ), 2 ) );
		const ImU32 black = IM_COL32( 0, 0, 0, 255 );
		s_list->AddRectFilled( ImVec2( 0.f, 0.f ), ImVec2( x0, s_scr.m_h ), black );
		s_list->AddRectFilled( ImVec2( x1, 0.f ), ImVec2( s_scr.m_w, s_scr.m_h ), black );
		s_list->AddRectFilled( ImVec2( x0, 0.f ), ImVec2( x1, y0 ), black );
		s_list->AddRectFilled( ImVec2( x0, y1 ), ImVec2( x1, s_scr.m_h ), black );
		const float white[ 4 ]{ 1.f, 1.f, 1.f, 1.f };
		pic( mat( w.m_ads_overlay ), x0, y0, x1 - x0, y1 - y0, white );
	}

	/* CG_DrawDamageDirectionIndicators (0x42ac90): hit_direction below center turned toward the hit, 2 - 2 t / time alpha */
	void draw_damage( const snapshot_t& s, const int now )
	{
		if ( s.m_scoped && !s_dv.b( "cg_hudDamageIconInScope" ) )
			return;
		const int m = mat( "hit_direction" );
		const float w = s_scr.w( s_dv.f( "cg_hudDamageIconWidth" ), 2 ), h = s_scr.h( s_dv.f( "cg_hudDamageIconHeight" ), 2 );
		const float ofs    = s_scr.h( s_dv.f( "cg_hudDamageIconOffset" ), 2 );
		const texture_t* t = texture( m );
		if ( !t )
			return;
		const float cx = s_scr.m_w * 0.5f, cy = s_scr.m_h * 0.5f;
		mirror_scope_t mirror( cx, true );
		for ( const damage_slot_t& d : s_damage ) {
			const int t0 = now - d.m_time;
			if ( t0 <= 0 || t0 >= d.m_duration )
				continue;
			const float a   = std::min( 1.f, 2.f - 2.f * static_cast< float >( t0 ) / static_cast< float >( d.m_duration ) );
			const float ang = ( s.m_yaw - d.m_yaw ) * 0.0174532924f, c = std::cos( ang ), sn = std::sin( ang );
			const auto p    = [ & ]( float x, float y ) { return ImVec2( cx + x * c - y * sn, cy + x * sn + y * c ); };
			const float col4[ 4 ]{ 1.f, 1.f, 1.f, a };
			s_list->AddImageQuad( t->m_texture, p( -w * 0.5f, ofs ), p( w * 0.5f, ofs ), p( w * 0.5f, ofs + h ), p( -w * 0.5f, ofs + h ), ImVec2( 0, 0 ), ImVec2( 1, 0 ),
			                      ImVec2( 1, 1 ), ImVec2( 0, 1 ), col( col4 ) );
		}
	}

	/* _damagefeedback.gsc: damage_feedback 24x48 at center -12 -12, alpha 1 fading over 1 s */
	void draw_hit_marker( const int now )
	{
		const int since = now - s_rv.m_hit_time;
		if ( since < 0 || since >= 1000 )
			return;
		const float c[ 4 ]{ 1.f, 1.f, 1.f, 1.f - static_cast< float >( since ) / 1000.f };
		pic( mat( "damage_feedback" ), s_scr.x( -12.f, 2 ), s_scr.y( -12.f, 2 ), s_scr.w( 24.f, 2 ), s_scr.h( 48.f, 2 ), c );
	}

	/* _rank.gsc updateRankScoreHUD: "+N" at y -60, fontscale 2.0, (1, 1, .5) or red, alpha .85, 1 s then .75 s fade; fontPulse */
	void draw_xp( const int now )
	{
		const int since = now - s_rv.m_xp_time;
		if ( since < 0 || since >= 1750 || !s_rv.m_xp_shown || !s_dv.b( "onlinegame" ) )
			return;
		float alpha = 0.85f;
		if ( since > 1000 )
			alpha *= 1.f - static_cast< float >( since - 1000 ) / 750.f;
		const int frame = since / 50;
		float pulse     = 1.f;
		if ( frame < 3 )
			pulse = 1.f + static_cast< float >( frame + 1 ) / 3.f;
		else if ( frame < 8 )
			pulse = 2.f - static_cast< float >( frame - 2 ) / 5.f;
		const float scale       = 2.f * pulse * 12.f / 48.f;
		const bool neg          = s_rv.m_xp_shown < 0;
		const std::string label = ( neg ? std::string( ) : localize( "MP_PLUS" ) ) + std::to_string( s_rv.m_xp_shown );
		const float c[ 4 ]{ 1.f, neg ? 0.f : 1.f, neg ? 0.f : 0.5f, alpha };
		const float w = ui_text_width( label, 0, scale );
		ui_text( label, -w * 0.5f, -60.f + 12.f * 2.f * pulse * 0.5f, 2, 2, 0, scale, c, 3 );
	}

	/* _hud_message.gsc notifyMessage: objective font, title 2.5 / text 1.75 fontscale, glow (0.3, 0.6, 0.3), held then 1 s decay */
	void draw_notify( const int now )
	{
		if ( s_notifies.empty( ) )
			return;
		notify_t& n = s_notifies.front( );
		if ( !n.m_start )
			n.m_start = now;
		const int since = now - n.m_start;
		if ( since >= n.m_duration + 1000 ) {
			s_notifies.pop_front( );
			return;
		}
		float a = 1.f;
		if ( since > n.m_duration )
			a = 1.f - static_cast< float >( since - n.m_duration ) / 1000.f;
		/* ponytail: setPulseFX(100, ...) types one letter per 100 ms; the random decode glyphs while typing are not drawn */
		const auto typed = [ & ]( const std::string& t ) { return t.substr( 0, std::min( t.size( ), static_cast< std::size_t >( since / 100 + 1 ) ) ); };
		const float glow[ 4 ]{ 0.3f, 0.6f, 0.3f, 1.f }, white[ 4 ]{ 1.f, 1.f, 1.f, a };
		const float title_h = 2.5f * 12.f, text_h = 1.75f * 12.f;
		ui_text( typed( n.m_title ), -ui_text_width( n.m_title, 6, title_h / 48.f ) * 0.5f, 30.f + title_h, 2, 1, 6, title_h / 48.f, white, 0, glow );
		ui_text( typed( n.m_text ), -ui_text_width( n.m_text, 6, text_h / 48.f ) * 0.5f, 30.f + title_h + text_h, 2, 1, 6, text_h / 48.f, white, 0, glow );
	}

	/* ---- options ---- */
	constexpr const char* k_user_dvars[] = { "cg_drawCrosshair", "ui_hud_hardcore" };

	void sync_dvars( )
	{
		const std::string& text = GET_VARIABLE( g_variables.m_cod4_hud_dvars, std::string );
		if ( text == s_dv_text )
			return;
		s_dv_text = text;
		std::string kept{ };
		for ( std::size_t p = 0; p < text.size( ); ) {
			const std::size_t e    = std::min( text.find( '\n', p ), text.size( ) );
			const std::string line = text.substr( p, e - p );
			p                      = e + 1;
			for ( const char* name : k_user_dvars )
				if ( line.rfind( std::string( name ) + ' ', 0 ) == 0 )
					kept += line + '\n';
		}
		s_dv.load( kept );
		for ( const char* side : { "allies", "axis" } ) {
			const std::string faction = s_dv.s( std::string( "scr_" ) + side );
			const std::string key     = std::string( "g_TeamColor_" ) + ( side[ 1 ] == 'l' ? "Allies" : "Axis" );
			for ( const faction_t& f : k_factions )
				if ( faction == f.m_name ) {
					auto it = s_dv.m_map.find( key );
					if ( it != s_dv.m_map.end( ) )
						it->second.m_v[ 0 ] = f.m_color[ 0 ], it->second.m_v[ 1 ] = f.m_color[ 1 ], it->second.m_v[ 2 ] = f.m_color[ 2 ];
				}
		}
	}

	/* ^ in a name would start a color code */
	std::string clean_name( std::string n )
	{
		std::erase( n, '^' );
		std::erase_if( n, []( char c ) { return static_cast< unsigned char >( c ) < 32; } );
		return n;
	}

	bool s_key_down       = false;
	bool s_fire_logged    = false;

	/* aimSpreadScale state ( game thread ) */
	float s_spread = 0.f, s_spread_real = 0.f;
	float s_spread_view[ 2 ]{ };
	std::uint32_t s_spread_handle = 0;
	int s_spread_clip             = 0;
}

/* ---- game thread ---- */

bool n_oldhuds::cod4::enabled( ) { return GET_VARIABLE( g_variables.m_cod4_hud, bool ) && !g_ctx.m_unloading; }

void n_oldhuds::cod4::paint( )
{
	const bool on = enabled( );
	if ( on && s_load_state == 0 ) {
		s_load_state = 1;
		++workers( );
		std::thread( load_worker ).detach( );
	}

	subject_t sub{ };
	snapshot_t s{ };
	s.m_in_game = on && subject( sub ) && sub.m_local_pawn && convar_int( "cl_drawhud", 1 ) != 0;

	/* hardpoint key: uses the held hardpoint, radar_mp = 30 s uav sweep (_hardpoints.gsc radarViewTime) */
	if ( key_pressed( on ? GET_VARIABLE( g_variables.m_cod4_hud_hardpoint_key, key_bind_t ).m_key : 0, s_key_down ) && s.m_in_game ) {
		std::lock_guard lock( g_lock );
		if ( s_ev.m_hardpoint == 0 )
			s_ev.m_radar_until = now_ms( ) + 30000;
		if ( s_ev.m_hardpoint >= 0 )
			log( "cod4: hardpoint %s used", k_hardpoints[ s_ev.m_hardpoint ] );
		s_ev.m_hardpoint = -1;
	}

	if ( s.m_in_game ) {
		C_BaseEntity* const local = sub.m_local_pawn;
		s.m_alive      = sub.m_local_alive;
		s.m_team       = team( sub.m_local_controller );
		s.m_health     = std::max( local->GetHealth( ), 0 );
		s.m_max_health = 100;
		s.m_armor      = std::clamp( get< int >( local, "C_CSPlayerPawn", "m_ArmorValue" ), 0, 999 );
		s.m_flashed    = get< float >( local, "C_CSPlayerPawnBase", "m_flFlashDuration" ) > 0.f;
		void* const movement = get< void* >( local, "C_BasePlayerPawn", "m_pMovementServices" );
		s.m_ducked     = get< float >( movement, "CCSPlayer_MovementServices", "m_flDuckAmount" ) > 0.5f;
		origin( local, s.m_origin );
		const view_t v = view( );
		s.m_yaw        = v.m_angles[ 1 ];
		/* cg_fov 65 (horizontal at 4:3) -> tan of the vertical half angle the reticle math divides by */
		s.m_tan_half_fov_y = std::tan( 32.5f * 0.0174532924f ) * 0.75f;
		s.m_map            = map( );

		std::uint32_t active = 0;
		const std::vector< n_oldhuds::weapon_t > list = weapons( local, active );
		s.m_weapon_handle      = active;
		int frag_rank = 99, smoke_rank = 99;
		float active_max_speed = 250.f;
		for ( const n_oldhuds::weapon_t& wp : list ) {
			const std::string name    = weapon_class( wp.m_def );
			const n_cod4_data::weapon_t* const cod = weapon_for( name );
			const int cod_index       = cod ? static_cast< int >( cod - k_weapons ) : -1;

			if ( wp.m_def == 49 ) {
				s.m_has_c4   = true;
				s.m_c4_glyph = weapon_icon( wp.m_def );
			}

			if ( is_grenade( wp.m_def ) && cod_index >= 0 ) {
				const int count = std::max( 1, ammo( local, wp.m_ammo_type ) );
				const bool lethal = wp.m_def == 44 || wp.m_def == 46 || wp.m_def == 48;
				static constexpr int k_order[] = { 44, 46, 48, 43, 45, 47 };
				int rank = wp.m_handle == active ? -1 : 50;
				for ( int k = 0; k < 6 && rank == 50; ++k )
					if ( k_order[ k ] == wp.m_def )
						rank = k;
				if ( lethal ) {
					s.m_frag_count += count;
					if ( rank < frag_rank )
						frag_rank = rank, s.m_frag_weapon = cod_index, s.m_frag_glyph = weapon_icon( wp.m_def );
				}
				else {
					s.m_smoke_count += count;
					if ( rank < smoke_rank )
						smoke_rank = rank, s.m_smoke_weapon = cod_index, s.m_smoke_glyph = weapon_icon( wp.m_def );
				}
			}

			if ( wp.m_handle != active )
				continue;
			s.m_weapon      = cod_index;
			s.m_knife       = is_knife( wp.m_def );
			s.m_scoped      = get< bool >( local, "C_CSPlayerPawn", "m_bIsScoped" );
			s.m_sniper      = is_sniper( wp.m_def );
			s.m_clip_max    = std::max( wp.m_clip_max, 0 );
			s.m_clip        = std::max( wp.m_clip, 0 );
			s.m_reserve     = std::max( wp.m_reserve, 0 );
			s.m_reserve_max = std::max( wp.m_reserve_max, 1 );
			s.m_weapon_name = weapon_hud_name( wp.m_def );
			if ( cod && !s.m_knife ) {
				s.m_spread_min = s.m_ducked ? cod->m_hip_ducked_min : cod->m_hip_stand_min;
				s.m_spread_max = s.m_ducked && cod->m_hip_ducked_max > 0.f ? cod->m_hip_ducked_max : cod->m_hip_max;
			}
			active_max_speed = wp.m_max_speed;
		}

		/* aimSpreadScale run like cod4's pmove: every frame, shots = predicted clip drop on the same gun */
		{
			const float real = static_cast< float >( now_ms( ) ) / 1000.f;
			const float dt   = std::clamp( real - s_spread_real, 0.f, 0.25f );
			if ( s.m_alive && s.m_weapon >= 0 && dt > 0.f ) {
				const n_cod4_data::weapon_t& w = k_weapons[ s.m_weapon ];
				const bool hip       = !s.m_scoped;
				const Vector3D vel   = local->GetAbsVelocity( );
				const std::uint64_t b = buttons( );
				aim_spread_in_t in{ };
				in.m_dt         = dt;
				in.m_turn[ 0 ]  = hip ? angle_delta( v.m_angles[ 0 ], s_spread_view[ 0 ] ) : 0.f;
				in.m_turn[ 1 ]  = hip ? angle_delta( v.m_angles[ 1 ], s_spread_view[ 1 ] ) : 0.f;
				in.m_speed      = std::sqrt( vel.x * vel.x + vel.y * vel.y );
				in.m_speed_full = active_max_speed;
				in.m_move_keys  = hip && ( b & ( IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT ) ) != 0;
				in.m_in_air     = hip && !( local->GetFlags( ) & 1 );
				in.m_ducked     = s.m_ducked;
				s_spread        = aim_spread_update( s_spread, w, in );
				if ( hip && active == s_spread_handle && s.m_clip < s_spread_clip )
					s_spread = aim_spread_fire( s_spread, w, std::min( s_spread_clip - s.m_clip, 5 ) );
			}
			if ( dt > 0.f || real < s_spread_real ) {
				s_spread_real = real, s_spread_view[ 0 ] = v.m_angles[ 0 ], s_spread_view[ 1 ] = v.m_angles[ 1 ];
				s_spread_handle = active, s_spread_clip = s.m_clip;
			}
			s.m_spread_scale = s_spread;
		}

		/* team scores ( C_CSTeam ), player scores ( CCSPlayerController m_iScore ) */
		int scores_by_team[ 4 ]{ };
		team_scores( scores_by_team );
		s.m_t_score  = scores_by_team[ 2 ];
		s.m_ct_score = scores_by_team[ 3 ];
		std::vector< int > scores{ };
		for ( int i = 1; i <= 64; ++i ) {
			CCSPlayerController* const c = controller( i );
			if ( !c )
				continue;
			const int score = get< int >( c, "CCSPlayerController", "m_iScore" );
			if ( i == sub.m_local_index )
				s.m_player_score = score;
			scores.push_back( score );

			/* compass actors: alive networked teammates */
			if ( i == sub.m_local_index || team( c ) != s.m_team || !get< bool >( c, "CCSPlayerController", "m_bPawnIsAlive" ) )
				continue;
			C_BaseEntity* const p = player_pawn( c );
			actor_t a{ };
			float o[ 3 ]{ };
			if ( !p || dormant( p ) || !origin( p, o ) )
				continue;
			a.m_index = i;
			a.m_pos[ 0 ] = o[ 0 ], a.m_pos[ 1 ] = o[ 1 ];
			a.m_yaw = eye_yaw( p );
			s.m_actors.push_back( a );
		}
		std::sort( scores.rbegin( ), scores.rend( ) );
		s.m_score_rank1 = scores.size( ) > 0 ? scores[ 0 ] : 0;
		s.m_score_rank2 = scores.size( ) > 1 ? scores[ 1 ] : 0;
		s.m_team_score  = s.m_team == 2 ? s.m_t_score : s.m_ct_score;
		s.m_enemy_score = s.m_team == 2 ? s.m_ct_score : s.m_t_score;
		s.m_score_limit = convar_int( "mp_maxrounds", 30 ) / 2 + 1;

		/* C_CSGameRules: m_fRoundStartTime = freeze end, so freeze time holds the full round time */
		const rules_t r = rules( );
		const float now = curtime( );
		if ( r.m_valid ) {
			s.m_warmup        = r.m_warmup;
			const float round = static_cast< float >( r.m_round_time );
			if ( s.m_warmup )
				s.m_timeleft = std::max( r.m_warmup_end - now, 0.f );
			else if ( round > 0.f )
				s.m_timeleft = std::clamp( round - ( now - r.m_round_start ), 0.f, round );
		}
		static int s_logged = -2;
		const int state     = !r.m_valid ? -1 : s.m_timeleft > 0.f ? 1 : 0;
		if ( state != s_logged ) {
			s_logged = state;
			log( "cod4 clock: rules %d warmup %d round %d start %.1f now %.1f left %.1f", r.m_valid ? 1 : 0, s.m_warmup ? 1 : 0, r.m_round_time, r.m_round_start, now,
			     s.m_timeleft );
		}
	}

	std::lock_guard lock( g_lock );
	if ( s.m_weapon_handle != s_ev.m_last_weapon ) {
		s_ev.m_last_weapon   = s.m_weapon_handle;
		s_ev.m_weapon_switch = now_ms( );
	}
	if ( !s.m_alive )
		s_ev.m_streak = 0;
	g_snapshot = std::move( s );
}

void n_oldhuds::cod4::event( void* event, const char* name_c )
{
	if ( !enabled( ) )
		return;
	const std::string_view name = name_c;
	subject_t sub{ };
	subject( sub );
	const int me   = sub.m_local_index;
	const int now  = now_ms( );
	const auto who = [ & ]( const char* key, C_BaseEntity** pawn_out = nullptr ) {
		C_BaseEntity* const pawn = event_pawn( event, key );
		if ( pawn_out )
			*pawn_out = pawn;
		return pawn ? controller_index( pawn_controller( pawn ) ) : 0;
	};
	const auto team_of = [ ]( int index ) { return team( controller( index ) ); };

	if ( name == "player_death" ) {
		const int victim = who( "userid" ), attacker = who( "attacker" );
		std::string weapon_raw = event_string( event, "weapon" );
		if ( weapon_raw == "inferno" )
			weapon_raw = "molotov";
		else if ( weapon_raw == "planted_c4" )
			weapon_raw = "c4";
		else if ( weapon_raw.rfind( "knifegg", 0 ) == 0 )
			weapon_raw = "knife";
		const bool headshot           = event_bool( event, "headshot" );
		const std::string victim_name = clean_name( n_oldhuds::name( controller( victim ) ) );
		if ( victim_name.empty( ) )
			return;
		std::string attacker_name = attacker > 0 && attacker != victim ? clean_name( n_oldhuds::name( controller( attacker ) ) ) : std::string( );

		std::lock_guard lock( g_lock );
		const int my_team = g_snapshot.m_team;
		const auto color  = [ & ]( int index ) {
            const int t = team_of( index );
            if ( ( t != 2 && t != 3 ) || ( my_team != 2 && my_team != 3 ) )
                return '7';
            return t == my_team ? '8' : '9';
		};

		int material = -1;
		float w = 1.4f, h = 1.4f;
		bool flip        = false;
		const bool melee = weapon_raw.find( "knife" ) != std::string::npos || weapon_raw == "bayonet";
		if ( attacker == victim || attacker <= 0 ) {
			material = material_index( weapon_raw == "world" || weapon_raw == "worldspawn" || weapon_raw.empty( ) ? "killiconfalling" : "killiconsuicide" );
			attacker_name.clear( );
		}
		int extra = -1;
		if ( material == -1 && attacker > 0 )
			if ( const std::uint32_t cp = icon_for_event_weapon( weapon_raw ) ) {
				material = -static_cast< int >( cp );
				if ( headshot )
					extra = material_index( "killiconheadshot" );
			}
		if ( material != -1 ) {
		}
		else if ( melee )
			material = material_index( "killiconmelee" );
		else if ( headshot )
			material = material_index( "killiconheadshot" );
		else if ( const n_cod4_data::weapon_t* wd = weapon_for( "weapon_" + weapon_raw ) ) {
			material = material_index( wd->m_kill_icon ? wd->m_kill_icon : "" );
			kill_icon_ratio( wd->m_kill_icon_ratio, w, h );
			flip = wd->m_flip_kill_icon != 0;
		}
		if ( material == -1 )
			material = material_index( "killicondied" ), w = h = 1.4f, flip = false;

		const bool air = !attacker_name.empty( ) && GET_VARIABLE( g_variables.m_killfeed_air_icon, bool ) && event_bool( event, "attackerinair" );
		s_ev.m_lines.push_back( { 0, obituary_line( attacker_name, color( attacker ), victim_name, color( victim ), material, w, h, flip, extra, air ), now } );

		/* CG_Obituary center print: "You killed X" / "Killed by X" */
		if ( attacker == me && victim != me ) {
			s_ev.m_center      = localize( "CGAME_YOUKILLED", { victim_name } );
			s_ev.m_center_time = now;
			s_ev.m_xp_total += 10;
			s_ev.m_xp_shown = s_ev.m_xp_total;
			s_ev.m_xp_time  = now;
			int& xp         = GET_VARIABLE( g_variables.m_cod4_hud_xp, int );
			xp += 10;

			++s_ev.m_streak;
			for ( int k = 0; k < 3; ++k ) {
				if ( s_ev.m_streak != k_streaks[ k ] )
					continue;
				if ( s_ev.m_hardpoint < k )
					s_ev.m_hardpoint = k;
				const int key = GET_VARIABLE( g_variables.m_cod4_hud_hardpoint_key, key_bind_t ).m_key;
				char kname[ 32 ]{ };
				if ( key > 0 )
					GetKeyNameTextA( static_cast< LONG >( MapVirtualKeyA( static_cast< UINT >( key ), MAPVK_VK_TO_VSC ) << 16 ), kname, sizeof( kname ) );
				s_ev.m_notifies.push_back( { localize( "MP_KILLSTREAK_N", { std::to_string( s_ev.m_streak ) } ), localize( k_hardpoint_hints[ k ], { kname } ), 0, 4000 } );
			}
		}
		else if ( victim == me && attacker > 0 && attacker != me ) {
			s_ev.m_center      = localize( "CGAME_YOUWEREKILLED", { attacker_name } );
			s_ev.m_center_time = now;
		}
		if ( victim == me )
			s_ev.m_streak = 0;
		return;
	}

	if ( name == "player_hurt" ) {
		C_BaseEntity* attacker_pawn = nullptr;
		const int victim = who( "userid" ), attacker = who( "attacker", &attacker_pawn );
		std::lock_guard lock( g_lock );
		if ( attacker == me && victim != me )
			s_ev.m_hit_time = now;
		float from[ 3 ]{}, to[ 3 ]{};
		if ( victim == me && attacker > 0 && attacker != me && attacker_pawn && sub.m_local_pawn && origin( attacker_pawn, from ) && origin( sub.m_local_pawn, to ) )
			/* CG_DamageFeedback: yaw the damage travelled (attacker -> me) */
			s_ev.m_damage_yaws.push_back( std::atan2( to[ 1 ] - from[ 1 ], to[ 0 ] - from[ 0 ] ) * 57.2957795f );
		return;
	}

	if ( name == "weapon_fire" ) {
		const int index = who( "userid" );
		if ( !s_fire_logged ) {
			s_fire_logged = true;
			log( "cod4: weapon_fire reaches the client ( friendly firing pings live )" );
		}
		std::lock_guard lock( g_lock );
		if ( index > 0 && index <= 64 )
			s_ev.m_fire_time[ index ] = now;
		return;
	}

	std::lock_guard lock( g_lock );
	if ( name == "bomb_planted" ) {
		s_ev.m_lines.push_back( { 1, localize( "MP_EXPLOSIVES_PLANTED" ), now } );
		return;
	}
	if ( name == "bomb_defused" ) {
		s_ev.m_lines.push_back( { 1, localize( "MP_EXPLOSIVES_DEFUSED" ), now } );
		return;
	}
	if ( name == "round_end" ) {
		const int winner = event_int( event, "winner" ), reason = event_int( event, "reason" );
		log( "cod4: round_end winner %d reason %d warmup %d", winner, reason, g_snapshot.m_warmup ? 1 : 0 );
		/* csgo RoundEndReason: 10 draw, 16 game commencing */
		if ( g_snapshot.m_warmup || reason == 16 )
			return;
		if ( winner == 2 || winner == 3 )
			s_ev.m_lines.push_back( { 1, localize( winner == g_snapshot.m_team ? "MP_ROUND_WIN" : "MP_ROUND_LOSS" ), now } );
		else if ( reason == 10 )
			s_ev.m_lines.push_back( { 1, localize( "MP_DRAW" ), now } );
		return;
	}
	if ( name == "player_spawn" && me && who( "userid" ) == me ) {
		s_ev.m_streak   = 0;
		s_ev.m_xp_total = 0;
	}
}

void n_oldhuds::cod4::level( )
{
	std::lock_guard lock( g_lock );
	s_ev.m_fire_time.fill( 0 );
}

/* game thread: chat goes to game message window 0 with the obituaries, like cod4's */
void n_oldhuds::cod4::chat( const char* text, const int sender, const bool html )
{
	if ( !n_oldhuds::cod4::enabled( ) || !text || !*text )
		return;
	const int sender_team = !html && sender > 0 && sender <= 64 ? n_oldhuds::team( n_oldhuds::controller( sender ) ) : 0;
	std::lock_guard lock( g_lock );
	std::string line = chat_line( text, html, sender_team, g_snapshot.m_team );
	if ( line.size( ) > 2 )
		s_ev.m_lines.push_back( { 0, std::move( line ), now_ms( ) } );
}

/* ---- render thread ---- */

void n_oldhuds::cod4::render( )
{
	if ( !enabled( ) )
		return;
	sync_dvars( );

	const int now = now_ms( );
	snapshot_t s{ };
	{
		std::lock_guard lock( g_lock );
		if ( !g_snapshot.m_in_game )
			return;
		s = g_snapshot;

		for ( queued_line_t& l : s_ev.m_lines ) {
			const std::string p = "con_gameMsgWindow" + std::to_string( l.m_window );
			s_windows[ l.m_window ].add( std::move( l.m_text ), l.m_time, static_cast< int >( s_dv.f( p + "MsgTime" ) * 1000.f ), s_dv.i( p + "LineCount" ),
			                             static_cast< int >( s_dv.f( p + "FadeOutTime" ) * 1000.f ) );
		}
		s_ev.m_lines.clear( );

		/* 0x442d80: oldest slot, duration cg_hudDamageIconTime, yaw jittered +- 10 */
		for ( const float yaw : s_ev.m_damage_yaws ) {
			damage_slot_t* slot = &s_damage[ 0 ];
			for ( damage_slot_t& d : s_damage )
				if ( d.m_time < slot->m_time )
					slot = &d;
			slot->m_time     = now;
			slot->m_duration = s_dv.i( "cg_hudDamageIconTime" );
			slot->m_yaw      = angle_normalize_360( yaw + ( static_cast< float >( rand( ) ) / static_cast< float >( RAND_MAX ) - 0.5f ) * 20.f );
		}
		s_ev.m_damage_yaws.clear( );

		if ( now - s_ev.m_xp_time >= 1750 )
			s_ev.m_xp_total = 0;

		for ( int i = 1; i <= 64; ++i )
			s_actor_state[ i ].m_fire_time = s_ev.m_fire_time[ i ];

		for ( notify_t& n : s_ev.m_notifies )
			s_notifies.push_back( std::move( n ) );
		s_ev.m_notifies.clear( );
		s_rv = s_ev;
	}
	s_s = s;

	if ( s_load_state != 2 )
		return;

	/* 0x427a20: sweep 0..1 every compassRadarUpdateTime ( enemy pings dropped, the line stays ) */
	if ( now < s_rv.m_radar_until ) {
		const float period = std::max( 0.05f, s_dv.f( "compassRadarUpdateTime" ) ) * 1000.f;
		s_sweep += static_cast< float >( now - s_sweep_last ) / period;
		s_sweep -= std::floor( s_sweep );
	}
	s_sweep_last = now;

	const float w = g_ctx.m_width, h = g_ctx.m_height;
	if ( w <= 0.f || h <= 0.f || !s_dv.b( "cg_draw2D" ) || !s_dv.b( "hud_enable" ) )
		return;
	s_scr  = scr_t::make( w, h );
	s_list = ImGui::GetBackgroundDrawList( );

	ctx_t ctx{ };
	ctx.m_s   = &s;
	ctx.m_now = now;

	/* ads overlay under the hud, low health menu first (hud.txt order), code drawn center pieces, the rest of the menus, hud elems last */
	if ( s.m_alive )
		draw_scope( s );
	paint_menus( ctx, s, now, 0, 1 );
	if ( s.m_alive ) {
		draw_damage( s, now );
		draw_crosshair( s );
	}
	paint_menus( ctx, s, now, 1, static_cast< int >( std::size( k_menus ) ) );
	draw_hit_marker( now );
	draw_xp( now );
	draw_notify( now );
	s_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
}

void n_oldhuds::cod4::release( )
{
	for ( texture_t& t : s_textures ) {
		if ( t.m_texture )
			t.m_texture->Release( );
		t = { };
	}
}

/* ---- options ( visuals tab popup, render thread ) ---- */

void n_cod4_hud::draw_options( )
{
	sync_dvars( );

	const int state = s_load_state;
	if ( state == 2 )
		ImGui::TextDisabled( s_missing ? "cod4: %d images missing" : "cod4: ready", s_missing.load( ) );
	else if ( state == 3 ) {
		ImGui::TextDisabled( "cod4: download failed" );
		if ( ImGui::Button( "retry##cod4", ImVec2( -1.f, 15.f ) ) )
			s_load_state = 0;
	}
	else
		ImGui::TextDisabled( "cod4: loading" );

	static constexpr const char* k_labels[] = { "draw crosshair", "hardcore" };
	for ( std::size_t i = 0; i < std::size( k_user_dvars ); ++i ) {
		auto it = s_dv.m_map.find( k_user_dvars[ i ] );
		if ( it == s_dv.m_map.end( ) )
			continue;
		bool b = it->second.m_v[ 0 ] != 0.f;
		if ( ImGui::Checkbox( k_labels[ i ], &b ) ) {
			it->second.m_v[ 0 ]                                       = b ? 1.f : 0.f;
			GET_VARIABLE( g_variables.m_cod4_hud_dvars, std::string ) = s_dv.save( );
		}
	}
}
